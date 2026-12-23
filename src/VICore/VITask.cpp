// 作者：YJ
// 修改时间：2026-12-17

#include "VITask.h"
#include "VIProject.h"
#include "VIProjectStorage.h"
#include "VISoftwareConfig.h"
#include "VIBase/VIJson.h"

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

struct FactoryFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// 单独分配，节点列表扩容、删除时不移动已绑定的参数和变量。
// node 最后声明，确保销毁节点时所有绑定仍然有效。
struct TaskNode {
    VINodeArgs args;
    Slots<VINode::inputCount> inputs;
    Slots<VINode::outputCount> outputs;
    const detail::VISoftwareConfig* software = nullptr;
    using Defaults = std::map<unsigned, std::unique_ptr<VIVariant>>;
    Defaults fallback;
    std::map<unsigned, VIVariant*> localInputs, localOutputs;

    void refreshOutputs() noexcept {
        auto effective = outputs.pointers;
        for (const auto& [slot, value] : localOutputs)
            if (effective[slot] == &outputs.defaults[slot]) effective[slot] = value;
        node->setOutputs(effective);
    }

    void attachVariables(VIVariableManager& variables, const VIProjectNode& record) {
        if (!software) return;
        for (const auto& [slot, value] : fallback)
            localInputs[slot] = &variables.ensureSlot({record.id, true, slot}, value->type(), value.get(), false);
        const auto* definition = software->toolbox.find(record.typeKey);
        if (definition) {
            for (const auto& output : definition->outputs) {
                const auto& types = software->variables;
                auto type = std::find_if(types.begin(), types.end(), [&](const auto& v) { return v.type == output.type; });
                if (type != types.end() && type->typeId != VITypeId::Unknown)
                    localOutputs[output.slot] = &variables.ensureSlot({record.id, false, output.slot}, type->typeId, nullptr, false);
            }
        }
        refreshInputs();
        refreshOutputs();
    }
    enum class State { Released, Pending, Initialized };
    State state = State::Released;
    std::unique_ptr<VINode, VITask::DestroyNode> node;

    TaskNode(VINodeArgs arg, VITask::CreateNode create, VITask::DestroyNode destroy)
        : args(std::move(arg)), node(create(), destroy) {
        if (!node) {
            throw FactoryFailure("Node factory returned null");
        }
        node->setNodeArg(&args);
        node->setInputs(inputs.pointers);
        node->setOutputs(outputs.pointers);
    }

    // Keep real bindings separate so defaults never appear in node.bindings.
    void refreshInputs() noexcept {
        auto effective = inputs.pointers;
        for (const auto& [slot, value] : fallback)
            if (effective[slot]->type() == VITypeId::Unknown) {
                auto it = localInputs.find(slot);
                effective[slot] = it == localInputs.end() ? value.get() : it->second;
            }
        node->setInputs(effective);
    }

    // 先生成整套备用值，再由 applyDefaults 替换。
    // 任一槽位解析失败时不会只更新部分默认值。
    Defaults makeDefaults(const VIProjectNode& record) const {
        Defaults values;
        if (!software) return values;
        const auto* definition = software->toolbox.find(record.typeKey);
        const bool legacy = record.usesLegacyInputs();
        // 旧布局跳过工具箱默认值，避免把新版本的选项作为待输出的数据。实例显式设置的值仍单独处理。
        if (definition && !legacy) {
            for (const auto& input : definition->inputs) {
                if (input.defaultJson.empty() || record.inputDefaults.count(input.slot)) continue;
                auto typed = json::Json{{"type",input.type},{"value",json::parse(input.defaultJson)}};
                values[input.slot] = software->inputDefault(record.typeKey, input.slot, typed.dump(), false);
            }
        }
        for (const auto& [slot, typed] : record.inputDefaults)
            values[slot] = software->inputDefault(record.typeKey, slot, typed, legacy);
        return values;
    }

    void applyDefaults(Defaults values) {
        fallback.swap(values);
        refreshInputs();
    }

    void initialize() {
        if (state != State::Initialized) {
            state = State::Pending;
            node->initialize();
            state = State::Initialized;
        }
    }

    void tryInitialize() noexcept {
        try {
            initialize();
        } catch (...) {
            // 创建时工程变量可能尚未绑定。保留待初始化节点，运行时重试并报告错误。
        }
    }

    void release() {
        if (std::exchange(state, State::Released) != State::Released) {
            node->release();
        }
    }

    template <std::size_t Count>
    void bind(Slots<Count>& group, std::size_t index, VIVariant* variable) {
        auto& slot = group.pointers.at(index);
        auto* target = variable ? variable : &group.defaults[index];
        if (target != slot) {
            slot = target;
            if (&group == &inputs) refreshInputs();
            else refreshOutputs();
        }
    }
};

// 缺失工厂时只保留标识和顺序，不分配实例、槽位或默认变量。
struct NodeEntry {
    std::string id;
    std::string typeKey;
    std::unique_ptr<TaskNode> instance;
    std::string error;

    std::string warning(std::string_view taskId) const {
        return "Missing node factory: task=" + std::string(taskId) + ", id=" + id + ", typeKey=" + typeKey +
               (error.empty() ? "" : ", " + error);
    }

    TaskNode& requireInstance(std::string_view taskId) const {
        if (!instance) {
            throw std::logic_error(warning(taskId));
        }
        return *instance;
    }
};

template <typename T>
void moveTo(std::vector<T>& entries, std::size_t from, std::size_t to) {
    auto first = entries.begin();
    if (from < to) {
        std::rotate(first + from, first + from + 1, first + to + 1);
    } else {
        std::rotate(first + to, first + from, first + from + 1);
    }
}
}

struct VITask::Impl {
    std::atomic<bool> running{false};
    std::vector<NodeEntry> nodes;
    vi::log::VILogger* logger = nullptr;
    std::function<VIProjectTask&()> record;
    bool* dirty = nullptr;

    auto find(std::string_view id) {
        return std::find_if(nodes.begin(), nodes.end(),
                            [id](const auto& entry) { return entry.id == id; });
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
                if (it->instance) {
                    it->instance->release();
                }
            } catch (...) {
                if (!error) {
                    error = std::current_exception();
                }
            }
        }
        return error;
    }

};

VITask::VITask() : VITask(detail::newUuid()) {}

VITask::VITask(std::string id)
    : variables_(VIVariant::Scope::Task, std::move(id), [this](const VIVariant* removing) {
          requireIdle();
          if (removing) {
              unbind(*removing);
          }
      }), impl_(std::make_unique<Impl>()) {
    if (!detail::validUid(variables_.origin_.taskId)) {
        throw std::invalid_argument("Expected a task UUID v4");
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

VIVariableManager& VITask::addNodeVariables(const std::string& nodeId) {
    auto manager = std::unique_ptr<VIVariableManager>(new VIVariableManager(
        VIVariant::Scope::Node, std::string(id()), [this](const VIVariant*) { requireIdle(); }, nodeId));
    auto [it, inserted] = nodeVariables_.emplace(nodeId, std::move(manager));
    if (!inserted) throw std::invalid_argument("Duplicate node variable scope");
    return *it->second;
}

const VIVariableManager& VITask::nodeVariables(std::string_view nodeId) const {
    auto it = nodeVariables_.find(nodeId);
    if (it == nodeVariables_.end()) throw std::out_of_range("Task node ID not found");
    return *it->second;
}

VIVariableManager& VITask::nodeVariables(std::string_view nodeId) {
    return const_cast<VIVariableManager&>(std::as_const(*this).nodeVariables(nodeId));
}

void VITask::unbind(const VIVariant& variable) noexcept {
    if (impl_->record) {
        for (auto& node : impl_->record().nodes) {
            auto& list = node.bindings;
            list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& b) {
                return b.nodeId.empty() && b.project == variable.isProjectVariable() && b.variableId == variable.id();
            }), list.end());
        }
    }
    for (auto& item : impl_->nodes) {
        auto& entry = item.instance;
        if (!entry) {
            continue;
        }
        if (entry->inputs.unbind(variable)) {
            entry->refreshInputs();
        }
        if (entry->outputs.unbind(variable)) {
            entry->refreshOutputs();
        }
    }
}

void VITask::attachNodes(std::function<VIProjectTask&()> record, bool& dirty, const Factories& factories) {
    requireIdle();
    if (!record || impl_->record || !impl_->nodes.empty()) {
        throw std::logic_error("Expected a new task and its project record");
    }

    // 先创建全部实例，成功后才初始化。工厂抛错时无需释放半初始化的资源。
    const auto& definitions = record().nodes;
    std::vector<NodeEntry> restored;
    restored.reserve(definitions.size());
    for (const auto& definition : definitions) {
        NodeEntry entry{definition.id, definition.typeKey, nullptr};
        auto it = factories.find(definition.typeKey);
        if (it != factories.end()) {
            const auto& factory = it->second;
            if (!factory.error.empty()) {
                entry.error = factory.error;
                restored.push_back(std::move(entry));
                continue;
            }
            if (!factory.create || !factory.destroy) {
                throw std::invalid_argument("Expected a factory/destructor pair");
            }
            VINodeArgs args;
            args.id = definition.id;
            args.name = definition.name;
            args.config = definition.config;
            args.legacyInputs = definition.legacyInputs;
            args.logger = impl_->logger;
            try {
                entry.instance = std::make_unique<TaskNode>(std::move(args), factory.create, factory.destroy);
                auto& instance = *entry.instance;
                instance.software = factory.software;
                instance.applyDefaults(instance.makeDefaults(definition));
                instance.attachVariables(nodeVariables(definition.id), definition);
                const bool legacy = definition.usesLegacyInputs();
                for (const auto& b : definition.bindings) {
                    auto* owner = b.project ? projectVariables_ :
                                    b.nodeId.empty() ? &variables_ : &nodeVariables(b.nodeId);
                    auto* variable = owner ? owner->find(b.variableId) : nullptr;
                    if (!variable || (factory.software && !factory.software->accepts(definition.typeKey, b.input,
                                                                                   b.slot, variable->type(), legacy)))
                        throw std::runtime_error("Invalid stored binding: " + definition.id);
                    if (b.input) instance.bind(instance.inputs, b.slot, variable);
                    else instance.bind(instance.outputs, b.slot, variable);
                }
            } catch (const FactoryFailure& e) {
                if (factory.library.empty()) throw;
                entry.error = factory.library + ": " + e.what();
            }
        }
        restored.push_back(std::move(entry));
    }
    impl_->record = std::move(record);
    impl_->dirty = &dirty;
    impl_->nodes = std::move(restored);
    for (const auto& entry : impl_->nodes) {
        if (entry.instance) {
            entry.instance->tryInitialize();
        }
    }
}

const VINode& VITask::createNode(VINodeArgs args, CreateNode create, DestroyNode destroy,
                                 std::string typeKey, const detail::VISoftwareConfig* software) {
    requireIdle();
    if (!create || !destroy || args.id.empty() || impl_->find(args.id) != impl_->nodes.end()) {
        throw std::invalid_argument("Expected a unique node ID and a factory/destructor pair");
    }
    if (!args.logger) {
        args.logger = impl_->logger;
    }
    impl_->nodes.push_back({args.id, std::move(typeKey),
                            std::make_unique<TaskNode>(std::move(args), create, destroy)});
    auto& entry = impl_->nodes.back();
    if (impl_->record) {
        try {
            VIProjectNode record{entry.id, entry.instance->args.name, entry.typeKey, entry.instance->args.config};
            record.legacyInputs = entry.instance->args.legacyInputs;
            entry.instance->software = software;
            entry.instance->applyDefaults(entry.instance->makeDefaults(record));
            entry.instance->attachVariables(addNodeVariables(record.id), record);
            impl_->record().nodes.push_back(std::move(record));
        } catch (...) {
            auto nodeId = entry.id;
            impl_->nodes.pop_back();
            nodeVariables_.erase(nodeId);
            throw;
        }
        *impl_->dirty = true;
    }
    auto& created = *entry.instance;
    created.tryInitialize();
    return *created.node;
}

void VITask::removeNode(std::string_view id) {
    requireIdle();
    auto it = impl_->requireNode(id);
    const auto key = it->id;
    if (impl_->record) {
        for (const auto& record : impl_->record().nodes)
            for (const auto& binding : record.bindings)
                if (binding.nodeId == id)
                    throw std::invalid_argument("Unbind downstream inputs before deleting this node");
    }
    if (it->instance) {
        it->instance->release();
    }
    if (impl_->record) {
        auto& definitions = impl_->record().nodes;
        definitions.erase(definitions.begin() + (it - impl_->nodes.begin()));
        *impl_->dirty = true;
    }
    impl_->nodes.erase(it);
    nodeVariables_.erase(key);
}

void VITask::renameNode(std::string_view id, std::string name) {
    requireIdle();
    auto it = impl_->requireNode(id);
    if (impl_->record) {
        auto& stored = impl_->record().nodes.at(it - impl_->nodes.begin());
        if (stored.name != name) {
            stored.name = name;
            *impl_->dirty = true;
        }
    }
    if (it->instance) {
        it->instance->args.name = std::move(name);
    }
}

void VITask::moveNode(std::string_view id, std::size_t index) {
    requireIdle();
    auto it = impl_->requireNode(id);
    if (index >= impl_->nodes.size()) {
        throw std::out_of_range("Task node index out of range");
    }
    const auto from = static_cast<std::size_t>(it - impl_->nodes.begin());
    if (from == index) {
        return;
    }
    if (impl_->record) {
        auto& records = impl_->record().nodes;
        // Check all dependencies before moving either the stored or live entry.
        std::vector<std::string_view> order;
        for (const auto& record : records) order.push_back(record.id);
        moveTo(order, from, index);
        std::map<std::string_view, std::size_t> position;
        for (std::size_t i = 0; i < order.size(); ++i) position.emplace(order[i], i);
        for (const auto& record : records)
            for (const auto& binding : record.bindings)
                if (!binding.nodeId.empty() && position.at(binding.nodeId) >= position.at(record.id))
                    throw std::invalid_argument("The source node must precede its consumer");
        moveTo(records, from, index);
        *impl_->dirty = true;
    }
    moveTo(impl_->nodes, from, index);
}

std::size_t VITask::nodeCount() const noexcept {
    return impl_->nodes.size();
}

std::vector<std::string> VITask::missingNodeWarnings() const {
    std::vector<std::string> warnings;
    for (const auto& entry : impl_->nodes) {
        if (!entry.instance) {
            warnings.push_back(entry.warning(id()));
        }
    }
    return warnings;
}

void VITask::validateBinding(std::string_view target, bool input, const VIVariant* variable) const {
    requireIdle();
    if (!variable) {
        return;
    }
    if (variable->isNodeVariable()) {
        const auto source = nodeVariables_.find(variable->nodeId());
        if (input && source != nodeVariables_.end() && source->second->owns(variable)) {
            const auto* slot = source->second->owner(variable->id());
            if (slot && !slot->input && impl_->requireNode(variable->nodeId()) < impl_->requireNode(target))
                return;
        }
        throw std::invalid_argument("Only preceding node outputs in this task can be used as inputs");
    }
    if (variable->isTaskVariable() && variable->taskId() == id() && variables_.owns(variable)) {
        return;
    }
    if (variable->isProjectVariable() && projectVariables_ && projectVariables_->owns(variable)) {
        return;
    }
    throw std::invalid_argument("Bind a variable owned by this task or its project");
}

void VITask::updateBinding(std::string_view id, bool input, std::size_t slot, VIVariant* variable) {
    if (!impl_->record) return;
    auto& bindings = impl_->record().nodes.at(impl_->requireNode(id) - impl_->nodes.begin()).bindings;
    auto it = std::find_if(bindings.begin(), bindings.end(), [&](const auto& b) {
        return b.input == input && b.slot == slot;
    });
    if (!variable) {
        if (it == bindings.end()) return;
        bindings.erase(it);
    } else {
        VIStoredBinding b{input, static_cast<unsigned>(slot), variable->isProjectVariable(), variable->id(), std::string(variable->nodeId())};
        if (it == bindings.end()) bindings.push_back(b);
        else {
            if (it->project == b.project && it->nodeId == b.nodeId && it->variableId == b.variableId) return;
            *it = b;
        }
    }
    *impl_->dirty = true;
}

void VITask::bindInput(std::string_view id, std::size_t index, VIVariant* variable) {
    validateBinding(id, true, variable);
    auto& entry = impl_->requireNode(id)->requireInstance(this->id());
    entry.bind(entry.inputs, index, variable);
    updateBinding(id, true, index, variable);
}

void VITask::bindOutput(std::string_view id, std::size_t index, VIVariant* variable) {
    validateBinding(id, false, variable);
    auto& entry = impl_->requireNode(id)->requireInstance(this->id());
    entry.bind(entry.outputs, index, variable);
    updateBinding(id, false, index, variable);
}

std::vector<VITask::NodeView> VITask::nodeViews() const {
    std::vector<NodeView> views;
    views.reserve(impl_->nodes.size());
    for (const auto& entry : impl_->nodes) {
        NodeView view;
        view.id = entry.id;
        view.typeKey = entry.typeKey;
        if (!entry.instance) {
            view.state = NodeState::Missing;
        } else {
            view.name = entry.instance->args.name;
            switch (entry.instance->state) {
            case TaskNode::State::Initialized: view.state = NodeState::Initialized; break;
            case TaskNode::State::Pending: view.state = NodeState::Pending; break;
            case TaskNode::State::Released: view.state = NodeState::Released; break;
            }
        }
        if (impl_->record) {
            const auto& nodes = impl_->record().nodes;
            for (const auto& node : nodes) {
                if (node.id == entry.id) {
                    view.name = node.name;
                    view.legacyInputs = node.usesLegacyInputs();
                    break;
                }
            }
        }
        views.push_back(std::move(view));
    }
    return views;
}

VITask::NodeView VITask::nodeView(std::string_view id) const {
    for (auto view : nodeViews()) {
        if (view.id == id) {
            return view;
        }
    }
    throw std::out_of_range("Task node ID not found");
}

std::vector<VITask::BindingView> VITask::bindings(std::string_view id) const {
    auto& entry = impl_->requireNode(id)->requireInstance(this->id());
    std::vector<BindingView> result;
    auto collect = [&](const auto& slots, bool input) {
        for (std::size_t slot = 0; slot < slots.pointers.size(); ++slot) {
            const auto* variable = slots.pointers[slot];
            if (!variable || variable == &slots.defaults[slot]) {
                continue;
            }
            BindingView view;
            view.input = input;
            view.slot = slot;
            view.variableId = variable->id();
            view.project = variable->isProjectVariable();
            view.taskId = std::string(variable->taskId());
            view.nodeId = std::string(variable->nodeId());
            result.push_back(std::move(view));
        }
    };
    collect(entry.inputs, true);
    collect(entry.outputs, false);
    return result;
}

void VITask::setProjectDirectory(const std::string& directory) {
    requireIdle();
    for (auto& entry : impl_->nodes)
        if (entry.instance) entry.instance->args.projectDirectory = directory;
}

std::string VITask::nodeConfig(std::string_view id) const {
    auto entry = impl_->requireNode(id);
    if (impl_->record) return impl_->record().nodes.at(entry - impl_->nodes.begin()).config;
    return entry->requireInstance(this->id()).args.config;
}

const VIProjectNode& VITask::definition(std::string_view id) const {
    if (!impl_->record) throw std::logic_error("Expected a project node");
    return impl_->record().nodes.at(impl_->requireNode(id) - impl_->nodes.begin());
}

const VIVariant* VITask::effectiveInput(std::string_view id, unsigned slot) const {
    requireIdle();
    return impl_->requireNode(id)->requireInstance(this->id()).node->getInput(slot);
}

void VITask::setInputDefault(std::string_view id, unsigned slot, const std::string& typedJson) {
    requireIdle();
    auto entry = impl_->requireNode(id);
    auto& instance = entry->requireInstance(this->id());
    auto current = definition(id);
    if (typedJson.empty()) current.inputDefaults.erase(slot);
    else current.inputDefaults[slot] = typedJson;
    auto& record = impl_->record().nodes.at(entry - impl_->nodes.begin());
    if (record.inputDefaults == current.inputDefaults) return;
    auto defaults = instance.makeDefaults(current);
    const auto next = defaults.find(slot);
    const auto old = instance.localInputs.find(slot);
    if (old != instance.localInputs.end() &&
        (next == defaults.end() || old->second->type() != next->second->type())) {
        const auto key = old->second->id();
        instance.localInputs.erase(old);
        instance.refreshInputs();
        nodeVariables(id).eraseSlot(key);
    }
    if (next != defaults.end()) {
        auto& value = nodeVariables(id).ensureSlot({record.id, true, slot}, next->second->type(), next->second.get(), true);
        instance.localInputs[slot] = &value;
    }
    instance.applyDefaults(std::move(defaults));
    record.inputDefaults.swap(current.inputDefaults);
    *impl_->dirty = true;
}

void VITask::setNodeConfig(std::string_view id, std::string config) {
    requireIdle();
    auto entry = impl_->requireNode(id);
    auto& instance = entry->requireInstance(this->id());
    if (instance.args.config == config) return;
    auto saved = config;
    TaskNode::Defaults next;
    if (impl_->record) {
        auto record = definition(id);
        if (record.typeKey == "System.Text" && !record.legacyInputs &&
            (record.config == "{}") != (config == "{}")) {
            for (const auto& b : record.bindings)
                if (b.input && b.slot >= 250) throw std::invalid_argument("Unbind slots 250..255 before changing layout");
            if (!record.inputDefaults.empty() && record.inputDefaults.rbegin()->first >= 250)
                throw std::invalid_argument("Clear defaults 250..255 before changing layout");
        }
        record.config = config;
        next = instance.makeDefaults(record);
    }
    const auto oldState = instance.state;
    instance.release();
    instance.args.config.swap(config);
    next.swap(instance.fallback);
    instance.refreshInputs();
    try {
        instance.initialize();
    } catch (...) {
        try { instance.release(); } catch (...) {}
        instance.args.config.swap(config);
        instance.applyDefaults(std::move(next));
        if (oldState != TaskNode::State::Released) instance.tryInitialize();
        throw;
    }
    if (impl_->record) {
        auto& record = impl_->record().nodes.at(entry - impl_->nodes.begin());
        record.config.swap(saved);
        instance.attachVariables(nodeVariables(id), record);
        *impl_->dirty = true;
    }
}

void VITask::initializeNode(std::string_view id) {
    requireIdle();
    impl_->requireNode(id)->requireInstance(this->id()).initialize();
}

void VITask::releaseNode(std::string_view id) {
    requireIdle();
    impl_->requireNode(id)->requireInstance(this->id()).release();
}

void VITask::setLogger(vi::log::VILogger* logger) noexcept {
    impl_->logger = logger;
    for (auto& entry : impl_->nodes) {
        if (entry.instance) {
            entry.instance->args.logger = logger;
        }
    }
}

void VITask::initialize() {
    requireIdle();
    for (auto& entry : impl_->nodes) {
        if (entry.instance) {
            entry.instance->initialize();
        }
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
    bool service = false;
    bool stopRequested = false;
    std::string onlyNode;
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
                    if (!onlyNode.empty() && entry.id != onlyNode) {
                        continue;
                    }
                    plan.push_back(&entry.requireInstance(task->id()));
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
        // Explicit destinations still receive plugin writes directly. Downstream readers
        // always point at the producing node's own output, even after a later unbind.
        try {
            for (auto [slot, output] : entry.localOutputs) {
                const auto* written = node.getOutput(slot);
                if (written && written != output) VIVariableManager::publishOutput(*output, *written);
            }
        } catch (...) {
            if (!error) error = std::current_exception();
        }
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
        if (loop || service) {
            // A concurrent stop callback may have already recorded an exception.
            if (!failure) failure = error;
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
    impl_->service = false;
    impl_->onlyNode.clear();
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

void VITaskRunner::startService(const std::function<std::vector<VITask*>()>& select, bool loop,
                                std::string onlyNode) {
    std::unique_lock lock(impl_->mutex);
    impl_->requireIdle();
    impl_->service = true;
    impl_->onlyNode = std::move(onlyNode);
    impl_->prepare(select());
    impl_->onlyNode.clear();
    if (impl_->plan.empty()) {
        impl_->clearPlan();
        impl_->service = false;
        throw std::logic_error("Cannot run an empty plan");
    }
    impl_->stopRequested = false;
    impl_->running = true;
    try {
        impl_->worker = std::thread([this, loop] { impl_->run(loop); });
    } catch (...) {
        impl_->running = false;
        impl_->service = false;
        impl_->clearPlan();
        throw;
    }
}

bool VITaskRunner::requestStop() {
    std::unique_lock lock(impl_->mutex);
    if (!impl_->running) {
        return false;
    }
    impl_->stopRequested = true;
    if (impl_->active) {
        auto* node = std::exchange(impl_->active, nullptr);
        impl_->stoppingThread = std::this_thread::get_id();
        lock.unlock();
        std::exception_ptr error;
        try {
            node->stop();
        } catch (...) {
            error = std::current_exception();
        }
        lock.lock();
        if (error) impl_->failure = error;
        impl_->stoppingThread = {};
        impl_->changed.notify_all();
    }
    return true;
}

bool VITaskRunner::tryCollect(std::exception_ptr& failure) {
    std::lock_guard lock(impl_->mutex);
    if (impl_->running) {
        return false;
    }
    if (impl_->worker.joinable()) {
        impl_->worker.join();
    }
    failure = std::exchange(impl_->failure, nullptr);
    impl_->service = false;
    return true;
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
