#include "VITask.h"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace vi::core {
namespace {
template <std::size_t Count>
struct Slots {
    std::array<VIUnknownVariant, Count> defaults;
    std::array<VIVariant*, Count> pointers;

    Slots() {
        for (std::size_t i = 0; i < Count; ++i) {
            pointers[i] = &defaults[i];
        }
    }
};

// 单独分配，节点列表扩容、删除时不移动已绑定的参数和变量。
// node 最后声明，确保销毁节点时所有绑定仍然有效。
struct TaskNode {
    const std::string id;
    VINodeArgs args;
    Slots<VINode::inputCount> inputs;
    Slots<VINode::outputCount> outputs;
    enum class State { Released, Pending, Initialized };
    State state = State::Released;
    std::unique_ptr<VINode, VITask::DestroyNode> node;

    TaskNode(VINodeArgs arg, VITask::CreateNode create, VITask::DestroyNode destroy)
        : id(arg.id), args(std::move(arg)), node(create(), destroy) {
        if (!node) {
            throw std::runtime_error("Node factory returned null");
        }
        node->setNodeArg(&args);
        node->setInputs(inputs.pointers);
        node->setOutputs(outputs.pointers);
    }

    void initialize() {
        if (state != State::Initialized) {
            state = State::Pending;
            node->initialize();
            state = State::Initialized;
        }
    }

    void release() {
        if (std::exchange(state, State::Released) != State::Released) {
            node->release();
        }
    }

    template <std::size_t Count, typename Setter>
    void bind(Slots<Count>& group, std::size_t index, VIVariant* variable, Setter setter) {
        auto& slot = group.pointers.at(index);
        auto* target = variable ? variable : &group.defaults[index];
        if (target != slot) {
            slot = target;
            (node.get()->*setter)(group.pointers);
        }
    }
};
}

struct VITask::Impl {
    std::vector<std::unique_ptr<TaskNode>> nodes;
    std::mutex mutex;
    std::condition_variable changed;
    std::thread worker;
    std::thread::id runner;
    std::exception_ptr failure;
    bool editing = false;
    bool running = false;
    bool stopRequested = false;
    std::thread::id stoppingThread;
    VINode* active = nullptr;

    auto find(std::string_view id) {
        return std::find_if(nodes.begin(), nodes.end(),
                            [id](const auto& entry) { return entry->id == id; });
    }

    auto requireNode(std::string_view id) {
        auto it = find(id);
        if (it == nodes.end()) {
            throw std::out_of_range("Task node ID not found");
        }
        return it;
    }

    // 仅在持锁且执行线程已发出完成通知时回收线程。
    void collect() {
        if (worker.joinable()) {
            worker.join();
        }
        if (failure) {
            std::rethrow_exception(std::exchange(failure, nullptr));
        }
    }

    void requireIdle() {
        if (running || editing) {
            throw std::logic_error("Task is busy");
        }
        collect();
    }

    // 编辑期间禁止重复进入配置或启动任务，但不在节点初始化、释放等回调期间持锁。
    struct Edit {
        Impl& task;
        explicit Edit(Impl& owner) : task(owner) {
            std::lock_guard lock(task.mutex);
            task.requireIdle();
            task.editing = true;
        }
        ~Edit() {
            std::lock_guard lock(task.mutex);
            task.editing = false;
        }
    };

    std::exception_ptr releaseAll() noexcept {
        std::exception_ptr error;
        for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
            try {
                (*it)->release();
            } catch (...) {
                if (!error) {
                    error = std::current_exception();
                }
            }
        }
        return error;
    }

    // run、stop 即使抛出异常也要完成后处理，并保留最先发生的异常。
    void execute(TaskNode& entry) {
        if (entry.state != TaskNode::State::Initialized) {
            entry.initialize();
            std::lock_guard lock(mutex);
            if (stopRequested) {
                return;
            }
        }
        auto& node = *entry.node;
        node.preProcess();
        std::exception_ptr error;
        auto invoke = [&](auto method) {
            try {
                (node.*method)();
            } catch (...) {
                if (!error) {
                    error = std::current_exception();
                }
            }
        };
        {
            std::unique_lock lock(mutex);
            if (!stopRequested) {
                active = &node;
                lock.unlock();
                invoke(&VINode::run);
                lock.lock();
                // 先取走 active 的线程负责本轮唯一一次 stop。
                if (std::exchange(active, nullptr)) {
                    lock.unlock();
                    invoke(&VINode::stop);
                } else {
                    changed.wait(lock, [this] { return stoppingThread == std::thread::id{}; });
                }
            }
        }
        invoke(&VINode::postProcess);
        if (error) {
            std::rethrow_exception(error);
        }
    }

    void run(bool loop) {
        std::unique_lock lock(mutex);
        runner = std::this_thread::get_id();
        std::exception_ptr error;
        try {
            do {
                for (auto& entry : nodes) {
                    if (stopRequested) {
                        break;
                    }
                    lock.unlock();
                    execute(*entry);
                    lock.lock();
                }
            } while (loop && !stopRequested);
        } catch (...) {
            error = std::current_exception();
            lock.lock();
        }
        runner = {};
        running = false;
        changed.notify_all();
        if (loop) {
            failure = error;
        } else if (error) {
            std::rethrow_exception(error);
        }
    }

    void start(bool loop) {
        std::unique_lock lock(mutex);
        requireIdle();
        if (nodes.empty()) {
            throw std::logic_error("Task requires at least one node");
        }
        stopRequested = false;
        running = true;
        if (!loop) {
            lock.unlock();
            run(false);
            return;
        }
        try {
            worker = std::thread([this] { run(true); });
        } catch (...) {
            running = false;
            throw;
        }
    }
};

VITask::VITask() : impl_(std::make_unique<Impl>()) {}

VITask::~VITask() {
    try {
        stop();
    } catch (...) {
        // stop 已等待执行结束，析构时仍需释放每个节点。
    }
    impl_->releaseAll();
}

const VINode& VITask::createNode(VINodeArgs args, CreateNode create, DestroyNode destroy) {
    Impl::Edit edit(*impl_);
    if (!create || !destroy || args.id.empty() || impl_->find(args.id) != impl_->nodes.end()) {
        throw std::invalid_argument("Expected a unique node ID and a factory/destructor pair");
    }
    auto entry = std::make_unique<TaskNode>(std::move(args), create, destroy);
    impl_->nodes.push_back(std::move(entry));
    auto& created = *impl_->nodes.back();
    try {
        created.initialize();
    } catch (...) {
        // 创建时工程变量可能尚未绑定。保留待初始化节点，运行时重试并报告错误。
    }
    return *created.node;
}

void VITask::removeNode(std::string_view id) {
    Impl::Edit edit(*impl_);
    auto it = impl_->requireNode(id);
    (*it)->release();
    impl_->nodes.erase(it);
}

std::size_t VITask::nodeCount() const noexcept {
    return impl_->nodes.size();
}

void VITask::bindInput(std::string_view id, std::size_t index, VIVariant* variable) {
    Impl::Edit edit(*impl_);
    auto& entry = **impl_->requireNode(id);
    entry.bind(entry.inputs, index, variable, &VINode::setInputs);
}

void VITask::bindOutput(std::string_view id, std::size_t index, VIVariant* variable) {
    Impl::Edit edit(*impl_);
    auto& entry = **impl_->requireNode(id);
    entry.bind(entry.outputs, index, variable, &VINode::setOutputs);
}

void VITask::initialize() {
    Impl::Edit edit(*impl_);
    for (auto& entry : impl_->nodes) {
        entry->initialize();
    }
}

void VITask::release() {
    Impl::Edit edit(*impl_);
    if (auto error = impl_->releaseAll()) {
        std::rethrow_exception(error);
    }
}

void VITask::runOnce() {
    impl_->start(false);
}

void VITask::startLoop() {
    impl_->start(true);
}

bool VITask::isRunning() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->running;
}

void VITask::stop() {
    std::unique_lock lock(impl_->mutex);
    std::exception_ptr error;
    if (impl_->running) {
        impl_->stopRequested = true;
        if (impl_->runner == std::this_thread::get_id() ||
            impl_->stoppingThread == std::this_thread::get_id()) {
            return;
        }
        if (impl_->active) {
            auto* node = std::exchange(impl_->active, nullptr);
            impl_->stoppingThread = std::this_thread::get_id();
            lock.unlock();
            try {
                node->stop();
            } catch (...) {
                error = std::current_exception();
            }
            lock.lock();
            impl_->stoppingThread = {};
            impl_->changed.notify_all();
        }
    }
    impl_->changed.wait(lock, [this] { return !impl_->running; });
    impl_->collect();
    if (error) {
        std::rethrow_exception(error);
    }
}

void VITask::wait() {
    std::unique_lock lock(impl_->mutex);
    if (impl_->runner == std::this_thread::get_id() ||
        impl_->stoppingThread == std::this_thread::get_id()) {
        throw std::logic_error("Cannot wait for the current task from its own thread");
    }
    impl_->changed.wait(lock, [this] { return !impl_->running; });
    impl_->collect();
}
}
