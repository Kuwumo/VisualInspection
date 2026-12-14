// 作者：YJ
// 修改时间：2026-12-14

#include "VITask.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace vi::core {
namespace {
std::string standaloneTaskId() {
    static std::atomic<std::uint64_t> next{1};
    return "standalone-" + std::to_string(next.fetch_add(1, std::memory_order_relaxed));
}

template <std::size_t Count>
struct Slots {
    std::array<VIUnknownVariant, Count> defaults;
    std::array<VIVariant*, Count> pointers;

    Slots() {
        for (std::size_t i = 0; i < Count; ++i) {
            pointers[i] = &defaults[i];
        }
    }

    bool unbind(const VIVariant& variable) noexcept {
        bool changed = false;
        for (std::size_t i = 0; i < Count; ++i) {
            if (pointers[i] == &variable) {
                pointers[i] = &defaults[i];
                changed = true;
            }
        }
        return changed;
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
    std::atomic<bool> running{false};
    std::vector<std::unique_ptr<TaskNode>> nodes;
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

};

VITask::VITask() : VITask(standaloneTaskId()) {}

VITask::VITask(std::string id)
    : variables_(VIVariant::Scope::Task, std::move(id), [this](const VIVariant* removing) {
          requireIdle();
          if (removing) {
              unbind(*removing);
          }
      }), impl_(std::make_unique<Impl>()) {
    if (this->id().empty()) {
        throw std::invalid_argument("Task ID must not be empty");
    }
}

VITask::~VITask() {
    impl_->releaseAll();
}

bool VITask::isRunning() const noexcept {
    return impl_->running;
}

void VITask::requireIdle() const {
    if (isRunning()) {
        throw std::logic_error("Cannot edit a running task");
    }
}

void VITask::unbind(const VIVariant& variable) noexcept {
    for (auto& entry : impl_->nodes) {
        if (entry->inputs.unbind(variable)) {
            entry->node->setInputs(entry->inputs.pointers);
        }
        if (entry->outputs.unbind(variable)) {
            entry->node->setOutputs(entry->outputs.pointers);
        }
    }
}

const VINode& VITask::createNode(VINodeArgs args, CreateNode create, DestroyNode destroy) {
    requireIdle();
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
    requireIdle();
    auto it = impl_->requireNode(id);
    (*it)->release();
    impl_->nodes.erase(it);
}

std::size_t VITask::nodeCount() const noexcept {
    return impl_->nodes.size();
}

void VITask::validateBinding(const VIVariant* variable) const {
    requireIdle();
    if (!variable) {
        return;
    }
    if (variable->isTaskVariable() && variable->taskId() == id() && variables_.owns(variable)) {
        return;
    }
    if (variable->isProjectVariable() && projectVariables_ && projectVariables_->owns(variable)) {
        return;
    }
    throw std::invalid_argument("Bind a variable owned by this task or its project");
}

void VITask::bindInput(std::string_view id, std::size_t index, VIVariant* variable) {
    validateBinding(variable);
    auto& entry = **impl_->requireNode(id);
    entry.bind(entry.inputs, index, variable, &VINode::setInputs);
}

void VITask::bindOutput(std::string_view id, std::size_t index, VIVariant* variable) {
    validateBinding(variable);
    auto& entry = **impl_->requireNode(id);
    entry.bind(entry.outputs, index, variable, &VINode::setOutputs);
}

void VITask::initialize() {
    requireIdle();
    for (auto& entry : impl_->nodes) {
        entry->initialize();
    }
}

void VITask::release() {
    requireIdle();
    if (auto error = impl_->releaseAll()) {
        std::rethrow_exception(error);
    }
}

struct VITaskRunner::Impl {
    std::vector<VITask*> activeTasks;
    std::vector<TaskNode*> plan;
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

    void clearPlan() noexcept {
        plan.clear();
        for (auto* task : activeTasks) {
            task->impl_->running = false;
        }
        activeTasks.clear();
    }

    void prepare(const std::vector<VITask*>& tasks) {
        activeTasks.reserve(tasks.size());
        try {
            for (auto* task : tasks) {
                if (!task || task->impl_->running.exchange(true)) {
                    throw std::logic_error("Missing or already running task");
                }
                activeTasks.push_back(task);
                for (const auto& entry : task->impl_->nodes) {
                    plan.push_back(entry.get());
                }
            }
        } catch (...) {
            clearPlan();
            throw;
        }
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
                for (auto* entry : plan) {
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
        clearPlan();
        runner = {};
        running = false;
        changed.notify_all();
        if (loop) {
            failure = error;
        } else if (error) {
            std::rethrow_exception(error);
        }
    }

};

VITaskRunner::VITaskRunner() : impl_(std::make_unique<Impl>()) {}

VITaskRunner::~VITaskRunner() {
    try {
        stop();
    } catch (...) {
        // 析构前等待后台执行结束，执行异常由显式 stop 或 wait 传回。
    }
}

VITaskRunner::Edit::Edit(VITaskRunner& runner) : state_(*runner.impl_) {
    std::lock_guard lock(state_.mutex);
    state_.requireIdle();
    state_.editing = true;
}

VITaskRunner::Edit::~Edit() {
    std::lock_guard lock(state_.mutex);
    state_.editing = false;
}

void VITaskRunner::start(const std::function<std::vector<VITask*>()>& select, bool loop) {
    std::unique_lock lock(impl_->mutex);
    impl_->requireIdle();
    impl_->prepare(select());
    if (impl_->plan.empty()) {
        impl_->clearPlan();
        if (loop) {
            throw std::logic_error("Cannot loop without selected nodes");
        }
        return;
    }
    impl_->stopRequested = false;
    impl_->running = true;
    if (!loop) {
        lock.unlock();
        impl_->run(false);
        return;
    }
    try {
        impl_->worker = std::thread([this] { impl_->run(true); });
    } catch (...) {
        impl_->running = false;
        impl_->clearPlan();
        throw;
    }
}

bool VITaskRunner::isRunning() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->running;
}

void VITaskRunner::stop() {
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

void VITaskRunner::wait() {
    std::unique_lock lock(impl_->mutex);
    if (impl_->runner == std::this_thread::get_id() ||
        impl_->stoppingThread == std::this_thread::get_id()) {
        throw std::logic_error("Cannot wait for the current task from its own thread");
    }
    impl_->changed.wait(lock, [this] { return !impl_->running; });
    impl_->collect();
}
}
