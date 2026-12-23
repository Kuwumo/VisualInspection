// 作者：YJ
// 修改时间：2026-12-18

#include "VICore.h"
#include "VISoftwareConfig.h"
#include "VIPluginManager.h"
#include "VIBase/VIJson.h"
#include "VIBase/VIBaseLog.h"
#include "VIBase/VINode.h"
#include "VIBase/VIVariant.h"
#include "VIProjectManager.h"
#include "VIVariableCodec.h"
#include "VIVariableManager.h"

#ifdef VISUALINSPECTION_HAS_VILOG
#include "VILog/VILogger.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace vi::core {
namespace {
[[noreturn]] void fail(std::string code, std::string message,
                       std::map<std::string, std::string> details = {}) {
    throw VIFault(VIError{std::move(code), std::move(message), std::move(details)});
}

void writeInjectedLog(void* logger, int level, const char* message, const char* file, int line) {
#ifdef VISUALINSPECTION_HAS_VILOG
    if (!logger || !message) {
        return;
    }
    const auto mapped = level == 0 ? vi::log::Level::debug
                      : level == 1 ? vi::log::Level::info
                      : level == 2 ? vi::log::Level::warn
                                   : vi::log::Level::err;
    static_cast<vi::log::VILogger*>(logger)->write(mapped, message, file, line);
#else
    (void)logger;
    (void)level;
    (void)message;
    (void)file;
    (void)line;
#endif
}

void bindBaseLogger(vi::log::VILogger* logger) {
    setBaseLogger(logger, logger ? &writeInjectedLog : nullptr);
}

void logAt(vi::log::VILogger* logger, int level, const std::string& message) {
#ifdef VISUALINSPECTION_HAS_VILOG
    if (!logger) {
        return;
    }
    const auto mapped = level == 0 ? vi::log::Level::debug
                      : level == 1 ? vi::log::Level::info
                      : level == 2 ? vi::log::Level::warn
                                   : vi::log::Level::err;
    logger->write(mapped, message, __FILE__, __LINE__);
#else
    (void)logger;
    (void)level;
    (void)message;
#endif
}

const char* stateName(VITask::NodeState state) {
    switch (state) {
    case VITask::NodeState::Initialized: return "initialized";
    case VITask::NodeState::Pending: return "pending";
    case VITask::NodeState::Released: return "released";
    default: return "missing";
    }
}

VIValue fromVariant(const VIVariant& variable);
VIVariableManager::Value toManagerValue(const VIValue& value);

VIValue fromStored(VITypeId type, const VIStoredValue& stored) {
    auto decoded = detail::decodeValue(type, stored);
    auto temporary = VIVariableManager::makeValue(1, "value", type, std::move(decoded));
    return fromVariant(*temporary);
}

VIValue fromVariant(const VIVariant& variable) {
    VIValue value;
    value.type = variable.type();
    switch (variable.type()) {
    case VITypeId::Unknown:
        break;
    case VITypeId::Bool:
        value.boolean = dynamic_cast<const VIBasicVariant<bool>&>(variable).value;
        break;
    case VITypeId::Char:
        value.character = dynamic_cast<const VIBasicVariant<char>&>(variable).value;
        value.integer = static_cast<unsigned char>(value.character);
        break;
    case VITypeId::Float: {
        const auto number = dynamic_cast<const VIBasicVariant<float>&>(variable).value;
        value.real = number;
        value.specialReal = !std::isfinite(number) || (number == 0 && std::signbit(number));
        break;
    }
    case VITypeId::Double: {
        const auto number = dynamic_cast<const VIBasicVariant<double>&>(variable).value;
        value.real = number;
        value.specialReal = !std::isfinite(number) || (number == 0 && std::signbit(number));
        break;
    }
    case VITypeId::UInt64:
        value.unsignedInteger = dynamic_cast<const VIBasicVariant<std::uint64_t>&>(variable).value;
        break;
    case VITypeId::String: {
        const auto text = dynamic_cast<const VIStringVariant&>(variable).value();
        value.text.assign(text.begin(), text.end());
        value.binaryText = !detail::isValidUtf8(text);
        break;
    }
    case VITypeId::Struct:
        value.bytes = dynamic_cast<const VIComplexVariant&>(variable).bytes;
        break;
    case VITypeId::Enum: {
        const auto& item = dynamic_cast<const VIEnumVariant&>(variable);
        value.enumeration.aliases = item.aliases();
        value.enumeration.values = item.values();
        value.enumeration.selected = item.selectedIndex().value_or(0);
        break;
    }
    case VITypeId::Array: {
        const auto& array = dynamic_cast<const VIArrayVariant&>(variable);
        for (std::size_t i = 0; i < array.size(); ++i) {
            VIArrayElement element;
            element.id = array.at(i).id();
            element.name = array.at(i).name();
            element.value = fromVariant(array.at(i));
            value.array.push_back(std::move(element));
        }
        break;
    }
    case VITypeId::UInt8:
    case VITypeId::UInt16:
    case VITypeId::UInt32:
        value.unsignedInteger = [&] {
            switch (variable.type()) {
            case VITypeId::UInt8: return std::uint64_t{dynamic_cast<const VIBasicVariant<std::uint8_t>&>(variable).value};
            case VITypeId::UInt16: return std::uint64_t{dynamic_cast<const VIBasicVariant<std::uint16_t>&>(variable).value};
            default: return std::uint64_t{dynamic_cast<const VIBasicVariant<std::uint32_t>&>(variable).value};
            }
        }();
        value.integer = static_cast<std::int64_t>(value.unsignedInteger);
        break;
    default:
        value.integer = [&] {
            switch (variable.type()) {
            case VITypeId::Int8: return std::int64_t{dynamic_cast<const VIBasicVariant<std::int8_t>&>(variable).value};
            case VITypeId::Int16: return std::int64_t{dynamic_cast<const VIBasicVariant<std::int16_t>&>(variable).value};
            case VITypeId::Int32: return std::int64_t{dynamic_cast<const VIBasicVariant<std::int32_t>&>(variable).value};
            default: return dynamic_cast<const VIBasicVariant<std::int64_t>&>(variable).value;
            }
        }();
        break;
    }
    return value;
}

VIVariableManager::Value toManagerValue(const VIValue& value) {
    switch (value.type) {
    case VITypeId::Unknown: return std::monostate{};
    case VITypeId::Int8: return static_cast<std::int8_t>(value.integer);
    case VITypeId::UInt8: return static_cast<std::uint8_t>(value.unsignedInteger ? value.unsignedInteger : value.integer);
    case VITypeId::Int16: return static_cast<std::int16_t>(value.integer);
    case VITypeId::UInt16: return static_cast<std::uint16_t>(value.unsignedInteger ? value.unsignedInteger : value.integer);
    case VITypeId::Int32: return static_cast<std::int32_t>(value.integer);
    case VITypeId::UInt32: return static_cast<std::uint32_t>(value.unsignedInteger ? value.unsignedInteger : value.integer);
    case VITypeId::Int64: return value.integer;
    case VITypeId::UInt64: return value.unsignedInteger;
    case VITypeId::Float: return static_cast<float>(value.real);
    case VITypeId::Double: return value.real;
    case VITypeId::Bool: return value.boolean;
    case VITypeId::Char: return value.character;
    case VITypeId::String: return value.text;
    case VITypeId::Struct: return value.bytes;
    case VITypeId::Enum:
        return VIVariableManager::EnumOptions{value.enumeration.aliases, value.enumeration.values, value.enumeration.selected};
    case VITypeId::Array: {
        VIArrayVariant::Elements elements;
        for (const auto& element : value.array) {
            elements.push_back(VIVariableManager::makeValue(element.id, element.name, element.value.type,
                                                            toManagerValue(element.value)));
        }
        return elements;
    }
    default:
        fail("INVALID_PARAMS", "不支持的变量类型");
    }
}

VIError mapException(const std::exception& error) {
    const std::string text = error.what();
    if (text == "Unsupported project security settings") {
        return {"UNSUPPORTED_PROJECT_SECURITY", "当前版本不支持此工程的安全设置", {}};
    }
    if (text.find("No current project") != std::string::npos) {
        return {"NO_PROJECT", "当前没有打开的工程", {}};
    }
    if (text.find("not found") != std::string::npos || text.find("Not found") != std::string::npos) {
        return {"NOT_FOUND", "目标不存在", {}};
    }
    if (text.find("unsaved") != std::string::npos) {
        return {"UNSAVED_CHANGES", "工程有未保存修改", {}};
    }
    if (text.find("first project save") != std::string::npos) {
        return {"PATH_REQUIRED", "首次保存需要指定路径", {}};
    }
    if (text.find("open in another project") != std::string::npos) {
        return {"FILE_IN_USE", "目标文件已在其他工程中打开", {}};
    }
    if (text.find("running") != std::string::npos || text.find("busy") != std::string::npos ||
        text.find("Busy") != std::string::npos) {
        return {"BUSY", "工程正在执行", {}};
    }
    if (text.find("Missing node factory") != std::string::npos) {
        return {"MISSING_FACTORY", "缺少节点工厂", {}};
    }
    if (text == "Unbind downstream inputs before deleting this node")
        return {"NODE_IN_USE", "请先解除下游节点对该输出的引用", {}};
    if (text == "The source node must precede its consumer")
        return {"INVALID_BINDING", "移动后来源节点必须仍在使用它的节点之前", {}};
    if (text.find("Bind a variable") != std::string::npos) {
        return {"INVALID_BINDING", "变量不属于当前工程或本任务", {}};
    }
    if (text.find("exhausted") != std::string::npos) {
        return {"ID_EXHAUSTED", "变量编号已用尽", {}};
    }
    if (dynamic_cast<const std::out_of_range*>(&error)) {
        return {"NOT_FOUND", "目标不存在", {}};
    }
    if (dynamic_cast<const std::invalid_argument*>(&error)) {
        return {"INVALID_PARAMS", "参数不合法", {}};
    }
    if (dynamic_cast<const std::logic_error*>(&error)) {
        return {"BUSY", "当前状态不允许该操作", {}};
    }
    return {"INTERNAL_ERROR", "内部错误", {}};
}
}

VIFault::VIFault(VIError error)
    : std::runtime_error(error.message), error_(std::move(error)) {}

struct VICore::Impl {
    explicit Impl(vi::log::VILogger* logger) : logger(logger) {
        manager.setLogger(logger);
        bindBaseLogger(logger);
    }

    vi::log::VILogger* logger = nullptr;
    std::optional<detail::VISoftwareConfig> software;
    const detail::VISoftwareConfig& requireSoftwareConfig() const {
        if (!software) fail("TOOLBOX_REQUIRED", "尚未加载软件配置");
        return *software;
    }
    const detail::VIToolbox& requireToolbox() const {
        return requireSoftwareConfig().toolbox;
    }
    // Members are destroyed in reverse order. All tasks must die before their DLLs.
    detail::VIPluginManager plugins;
    VIProjectManager manager;
    // 创建节点前再解析来源。保留失败原因，便于区分配置缺失、禁用、宿主未注册和插件加载失败。
    VITask::Factory resolve(const std::string& key) {
        if (!software || !software->toolbox.sources.count(key)) return {nullptr, nullptr, {}, "Unknown type"};
        const auto& source = software->toolbox.sources.at(key);
        if (!source.enabled) return {nullptr, nullptr, {}, "Disabled tool"};
        if (source.library.empty()) {
            const auto& factories = manager.factories();
            auto it = factories.find(key);
            if (it != factories.end()) return it->second;
            return {nullptr, nullptr, {}, "Missing host factory"};
        }
        try {
            auto factory = plugins.load(source.library);
            factory.library = source.library;
            return factory;
        } catch (const std::exception& e) {
            auto reason = source.library + ": " + e.what();
            logAt(logger, 3, key + ": " + reason);
            return {nullptr, nullptr, source.library, reason};
        }
    }
    VITaskRunner runner;
    mutable std::mutex mutex;
    std::deque<VIRunView> runs;
    std::uint64_t nextRun = 1;
    std::thread monitor;
    bool stopping = false;

    void refresh() {
        std::exception_ptr failure;
        if (!runner.tryCollect(failure)) {
            return;
        }
        if (runs.empty()) {
            return;
        }
        auto& run = runs.back();
        if (run.state != "running" && run.state != "stopping") {
            return;
        }
        if (failure) {
            run.state = "failed";
            run.error = VIError{"RUN_FAILED", "执行失败", {}};
            try { std::rethrow_exception(failure); }
            catch (const std::exception& e) {
                if (detail::isValidUtf8(e.what())) run.error->details["reason"] = e.what();
            } catch (...) {}
            if (run.taskId) {
                run.error->details["taskId"] = *run.taskId;
            }
            if (run.nodeId) {
                run.error->details["nodeId"] = *run.nodeId;
            }
            logAt(logger, 3, "执行失败 runId=" + std::to_string(run.runId));
        } else if (run.state == "stopping") {
            run.state = "stopped";
            logAt(logger, 1, "执行已停止 runId=" + std::to_string(run.runId));
        } else {
            run.state = "succeeded";
            logAt(logger, 1, "执行完成 runId=" + std::to_string(run.runId));
        }
        trim();
    }

    void trim() {
        std::size_t finished = 0;
        for (const auto& run : runs) {
            if (run.state != "running" && run.state != "stopping") {
                ++finished;
            }
        }
        while (finished > 100) {
            if (runs.front().state == "running" || runs.front().state == "stopping") {
                break;
            }
            runs.pop_front();
            --finished;
        }
    }

    bool active() const {
        return !runs.empty() && (runs.back().state == "running" || runs.back().state == "stopping");
    }

    void requireEditable() {
        refresh();
        if (active() || runner.isRunning()) {
            fail("BUSY", "工程正在执行");
        }
    }

    VIProjectRuntime& requireProject(std::uint64_t projectId, bool editable) {
        if (editable) {
            requireEditable();
        } else {
            refresh();
        }
        if (!manager.currentProjectId()) {
            fail("NO_PROJECT", "当前没有打开的工程");
        }
        if (manager.currentProjectId() != projectId) {
            fail("PROJECT_MISMATCH", "工程不是当前工程", {{"projectId", std::to_string(projectId)}});
        }
        return manager.requireProject();
    }

    VIVariableManager& variables(VIProjectRuntime& project, const VIVariableScope& scope) {
        if (scope.project) {
            if (!scope.taskId.empty() || !scope.nodeId.empty()) {
                fail("INVALID_PARAMS", "工程变量不能带任务编号");
            }
            return project.variables();
        }
        if (scope.taskId.empty()) {
            fail("INVALID_PARAMS", "任务变量需要任务编号");
        }
        try {
            auto& task = project.task(scope.taskId);
            return scope.nodeId.empty() ? task.variables() : task.nodeVariables(scope.nodeId);
        } catch (const std::exception& error) {
            throw VIFault(mapException(error));
        }
    }

    VIRunView* findRun(std::uint64_t runId) {
        for (auto& run : runs) {
            if (run.runId == runId) {
                return &run;
            }
        }
        return nullptr;
    }

    std::uint64_t startRun(std::uint64_t projectId, std::optional<std::string> taskId,
                           std::optional<std::string> nodeId, bool loop) {
        requireEditable();
        auto& project = requireProject(projectId, false);
        std::vector<VITask*> selected;
        if (!taskId) {
            for (const auto& record : project.data().tasks) {
                if (record.selected) {
                    selected.push_back(&project.task(record.id));
                }
            }
        } else {
            try {
                selected.push_back(&project.task(*taskId));
            } catch (const std::exception& error) {
                throw VIFault(mapException(error));
            }
        }
        std::size_t nodes = 0;
        for (auto* task : selected) {
            task->setProjectDirectory(manager.path(projectId).parent_path().u8string());
            if (nodeId) {
                VITask::NodeView view;
                try {
                    view = task->nodeView(*nodeId);
                } catch (const std::out_of_range&) {
                    fail("NOT_FOUND", "节点不存在", {{"nodeId", *nodeId}, {"taskId", std::string(task->id())}});
                }
                if (view.state == VITask::NodeState::Missing) {
                    fail("MISSING_FACTORY", "缺少节点工厂", {{"nodeId", *nodeId}, {"typeKey", view.typeKey}});
                }
                ++nodes;
            } else {
                const auto warnings = task->missingNodeWarnings();
                if (!warnings.empty()) {
                    fail("MISSING_FACTORY", "任务包含缺失工厂的节点", {{"taskId", std::string(task->id())}, {"reason", warnings.front()}});
                }
                nodes += task->nodeCount();
            }
        }
        if (nodes == 0) {
            fail("EMPTY_PLAN", "没有可执行的节点");
        }
        try {
            runner.startService([selected] { return selected; }, loop, nodeId.value_or(""));
        } catch (const std::exception& error) {
            throw VIFault(mapException(error));
        }
        VIRunView run;
        run.runId = nextRun++;
        run.projectId = projectId;
        run.taskId = std::move(taskId);
        run.nodeId = std::move(nodeId);
        run.mode = loop ? "loop" : "once";
        run.state = "running";
        runs.push_back(run);
        logAt(logger, 1, "开始执行 runId=" + std::to_string(run.runId));
        return run.runId;
    }
};

const char* VICore::version() noexcept {
    return VISUALINSPECTION_CORE_VERSION;
}

VICore::VICore(vi::log::VILogger* logger) : impl_(new Impl(logger)) {}

VICore::~VICore() {
    try {
        shutdown();
    } catch (...) {
    }
    delete impl_;
}

void VICore::setLogger(vi::log::VILogger* logger) noexcept {
    impl_->logger = logger;
    impl_->manager.setLogger(logger);
    bindBaseLogger(logger);
}

void VICore::registerNodeType(std::string typeKey, VINode* (*create)(), void (*destroy)(VINode*)) {
    if (impl_->software && impl_->software->toolbox.sources.count(typeKey) &&
        !impl_->software->toolbox.sources.at(typeKey).library.empty())
        fail("INVALID_PARAMS", "节点类型已指定插件", {{"typeKey", typeKey}});
    try {
        impl_->manager.registerNodeType(std::move(typeKey), create, destroy);
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::loadToolbox(const std::filesystem::path& path) {
    loadSoftwareConfig(path);
}

void VICore::loadSoftwareConfig(const std::filesystem::path& path) {
    if (impl_->software) fail("TOOLBOX_INVALID", "软件配置已加载");
    try {
        // 先在局部配置中检查插件与宿主工厂是否重名，全部通过后才让核心持有这份配置。
        auto config = detail::readSoftwareConfig(path, version());
        for (const auto& [key, source] : config.toolbox.sources)
            if (!source.library.empty() && impl_->manager.factories().count(key))
                throw std::runtime_error("Plugin conflicts with host factory: " + key);
        impl_->software.emplace(std::move(config));
    } catch (const detail::VersionMismatch& e) {
        fail("TOOLBOX_VERSION_MISMATCH", path.u8string() + ": " + e.what());
    } catch (const std::exception& e) {
        fail("TOOLBOX_INVALID", path.u8string() + ": " + e.what());
    }
}

// 列表按配置顺序过滤禁用项、缺少工厂的宿主类型和空组。
// 枚举不会加载 DLL，插件可见也可能加载失败。
std::vector<VINodeGroupView> VICore::nodeTypes() const {
    std::vector<VINodeGroupView> result;
    const auto& toolbox = impl_->requireToolbox();
    for (const auto& group : toolbox.groups) {
        VINodeGroupView available{group.groupId, group.name, {}};
        for (const auto& node : group.types) {
            const auto& source = toolbox.sources.at(node.typeKey);
            if (source.enabled && (!source.library.empty() || impl_->manager.factories().count(node.typeKey)))
                available.types.push_back(node);
        }
        if (!available.types.empty()) result.push_back(std::move(available));
    }
    return result;
}

std::vector<VIVariableTypeView> VICore::variableTypes() const {
    return impl_->requireSoftwareConfig().variables;
}

VISoftwareSettings VICore::settings() const {
    return impl_->requireSoftwareConfig().settings;
}

VISystemStatus VICore::status() const {
    impl_->refresh();
    VISystemStatus status;
    if (impl_->manager.currentProjectId()) {
        status.currentProjectId = impl_->manager.currentProjectId();
    }
    status.openProjectCount = impl_->manager.projectIds().size();
    if (impl_->active()) {
        status.activeRunId = impl_->runs.back().runId;
    }
    return status;
}

bool VICore::logEnabled() const noexcept {
    return impl_->logger != nullptr;
}

std::uint64_t VICore::createProject(std::string name) {
    impl_->requireEditable();
    try {
        impl_->manager.createProject(std::move(name));
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
    logAt(impl_->logger, 1, "已创建工程");
    return impl_->manager.currentProjectId();
}

std::uint64_t VICore::openProject(const std::filesystem::path& path) {
    impl_->requireEditable();
    try {
        impl_->manager.openProject(path, [this](const auto& key) {
            auto factory = impl_->resolve(key);
            if (impl_->software) factory.software = &*impl_->software;
            return factory;
        });
    } catch (const std::exception& error) {
        auto mapped = mapException(error);
        if (mapped.code == "INTERNAL_ERROR" || mapped.code == "INVALID_PARAMS") {
            mapped = {"INVALID_PROJECT", "无法打开工程", {}};
        }
        throw VIFault(std::move(mapped));
    }
    logAt(impl_->logger, 1, "已打开工程");
    return impl_->manager.currentProjectId();
}

std::vector<VIProjectSummary> VICore::listProjects() const {
    impl_->refresh();
    std::vector<VIProjectSummary> result;
    for (auto id : impl_->manager.projectIds()) {
        const auto* project = impl_->manager.project(id);
        VIProjectSummary summary{id, project->name, project->identity.uid};
        const auto& path = impl_->manager.path(id);
        if (!path.empty()) summary.path = path.generic_u8string();
        for (auto& other : result) {
            if (other.projectUid == summary.projectUid) other.uidConflict = summary.uidConflict = true;
        }
        result.push_back(std::move(summary));
    }
    return result;
}

std::optional<VIProjectView> VICore::currentProject() const {
    impl_->refresh();
    const auto id = impl_->manager.currentProjectId();
    if (!id) {
        return std::nullopt;
    }
    const auto* project = impl_->manager.currentProject();
    VIProjectView view;
    view.projectId = id;
    view.name = project->name;
    view.projectUid = project->identity.uid;
    view.createdAt = project->identity.createdAt;
    view.updatedAt = project->identity.updatedAt;
    for (auto other : impl_->manager.projectIds()) {
        if (other != id && impl_->manager.project(other)->identity.uid == view.projectUid)
            view.uidConflict = true;
    }
    const auto& info = project->metadata;
    if (info.count("author")) view.author = std::get<std::string>(info.at("author"));
    if (info.count("remarks")) view.remarks = std::get<std::string>(info.at("remarks"));
    const auto& path = impl_->manager.currentPath();
    if (!path.empty()) {
        view.path = path.generic_u8string();
    }
    view.running = impl_->active() || impl_->manager.requireProject().isRunning();
    if (!view.running) {
        view.dirty = impl_->manager.hasUnsavedChanges();
    }
    view.taskCount = project->tasks.size();
    return view;
}

void VICore::switchProject(std::uint64_t projectId) {
    impl_->requireEditable();
    try {
        impl_->manager.switchProject(projectId);
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::renameProject(std::uint64_t projectId, std::string name) {
    impl_->requireProject(projectId, true).rename(std::move(name));
}

std::string VICore::saveProject(std::uint64_t projectId) {
    impl_->requireProject(projectId, true);
    try {
        impl_->manager.saveProject();
    } catch (const std::exception& error) {
        auto mapped = mapException(error);
        throw VIFault(std::move(mapped));
    }
    logAt(impl_->logger, 1, "已保存工程");
    return impl_->manager.currentPath().generic_u8string();
}

std::string VICore::saveProjectAs(std::uint64_t projectId, const std::filesystem::path& path, bool overwrite) {
    impl_->requireProject(projectId, true);
    try {
        impl_->manager.saveProject(path, overwrite);
    } catch (const std::filesystem::filesystem_error& error) {
        if (error.code() == std::errc::file_exists) {
            fail("ALREADY_EXISTS", "目标文件已存在，请选择其他文件名或确认覆盖");
        }
        throw VIFault(mapException(error));
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
    logAt(impl_->logger, 1, "已保存工程");
    return impl_->manager.currentPath().generic_u8string();
}

std::optional<std::uint64_t> VICore::closeProject(std::uint64_t projectId, bool discardUnsavedChanges) {
    impl_->requireProject(projectId, true);
    try {
        impl_->manager.closeProject(discardUnsavedChanges);
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
    logAt(impl_->logger, 1, "已关闭工程");
    if (!impl_->manager.currentProjectId()) {
        return std::nullopt;
    }
    return impl_->manager.currentProjectId();
}

std::vector<std::string> VICore::metadataKeys(std::uint64_t projectId) const {
    const auto& project = impl_->requireProject(projectId, false);
    std::vector<std::string> keys;
    for (const auto& pair : project.data().metadata) {
        keys.push_back(pair.first);
    }
    return keys;
}

VIMetadataValue VICore::metadata(std::uint64_t projectId, const std::string& key) const {
    const auto& project = impl_->requireProject(projectId, false);
    const auto it = project.data().metadata.find(key);
    if (it == project.data().metadata.end()) {
        fail("NOT_FOUND", "元数据不存在");
    }
    VIMetadataValue value;
    if (const auto* text = std::get_if<std::string>(&it->second)) {
        value.text = *text;
    } else {
        value.binary = true;
        value.bytes = std::get<VIBytes>(it->second);
    }
    return value;
}

void VICore::setMetadata(std::uint64_t projectId, std::string key, VIMetadataValue value) {
    auto& project = impl_->requireProject(projectId, true);
    try {
        if (value.binary) {
            project.setMetadata(std::move(key), value.bytes);
        } else {
            project.setMetadata(std::move(key), value.text);
        }
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::removeMetadata(std::uint64_t projectId, const std::string& key) {
    auto& project = impl_->requireProject(projectId, true);
    try {
        project.removeMetadata(key);
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

std::string VICore::createTask(std::uint64_t projectId, std::string name) {
    std::string id;
    try {
        id = impl_->requireProject(projectId, true).createTask(std::move(name));
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
    logAt(impl_->logger, 1, "已创建任务");
    return id;
}

std::vector<VITaskView> VICore::listTasks(std::uint64_t projectId) const {
    auto& project = impl_->requireProject(projectId, false);
    std::vector<VITaskView> result;
    const auto& records = project.data().tasks;
    for (std::size_t index = 0; index < records.size(); ++index) {
        auto& task = project.task(records[index].id);
        result.push_back({records[index].id, records[index].name, index, records[index].selected, task.nodeCount(), task.isRunning()});
    }
    return result;
}

VITaskView VICore::task(std::uint64_t projectId, const std::string& taskId) const {
    for (const auto& item : listTasks(projectId)) {
        if (item.taskId == taskId) {
            return item;
        }
    }
    fail("NOT_FOUND", "任务不存在", {{"taskId", taskId}});
}

void VICore::moveTask(std::uint64_t projectId, const std::string& taskId, std::size_t index) {
    try {
        impl_->requireProject(projectId, true).moveTask(taskId, index);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::setTaskSelected(std::uint64_t projectId, const std::string& taskId, bool selected) {
    try {
        impl_->requireProject(projectId, true).setTaskSelected(taskId, selected);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::removeTask(std::uint64_t projectId, const std::string& taskId) {
    try {
        impl_->requireProject(projectId, true).removeTask(taskId);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::initializeTask(std::uint64_t projectId, const std::string& taskId) {
    try {
        impl_->requireProject(projectId, true).task(taskId).initialize();
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        auto mapped = mapException(error);
        if (mapped.code != "NOT_FOUND" && mapped.code != "MISSING_FACTORY") {
            mapped.code = "NODE_ERROR";
        }
        throw VIFault(std::move(mapped));
    }
}

void VICore::releaseTask(std::uint64_t projectId, const std::string& taskId) {
    try {
        impl_->requireProject(projectId, true).task(taskId).release();
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        auto mapped = mapException(error);
        if (mapped.code != "NOT_FOUND" && mapped.code != "MISSING_FACTORY") {
            mapped.code = "NODE_ERROR";
        }
        throw VIFault(std::move(mapped));
    }
}

std::vector<VIMissingNode> VICore::missingNodes(std::uint64_t projectId, const std::string& taskId) const {
    VITask* taskPtr = nullptr;
    try {
        taskPtr = &impl_->requireProject(projectId, false).task(taskId);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
    auto& task = *taskPtr;
    std::vector<VIMissingNode> missing;
    for (const auto& node : task.nodeViews()) {
        if (node.state == VITask::NodeState::Missing) {
            missing.push_back({node.id, node.typeKey});
        }
    }
    return missing;
}

std::string VICore::createNode(std::uint64_t projectId, const std::string& taskId, std::string nodeId,
                               std::string typeKey, std::string name) {
    impl_->requireToolbox();
    auto& project = impl_->requireProject(projectId, true);
    const auto factory = impl_->resolve(typeKey);
    if (!factory.error.empty()) {
        fail("MISSING_FACTORY", "缺少节点工厂", {{"typeKey", typeKey}, {"reason", factory.error}});
    }
    VINodeArgs args;
    args.id = nodeId;
    args.name = std::move(name);
    args.logger = impl_->logger;
    if (typeKey == "System.Text") {
        const auto& inputs = impl_->requireToolbox().find(typeKey)->inputs;
        args.legacyInputs = std::none_of(inputs.begin(), inputs.end(), [](const auto& s) {
            return s.slot == 250 && s.role == "option";
        });
    }
    try {
        project.task(taskId).createNode(std::move(args), factory.create, factory.destroy, typeKey, &impl_->requireSoftwareConfig());
        return stateName(project.task(taskId).nodeView(nodeId).state);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        auto mapped = mapException(error);
        if (mapped.code != "NOT_FOUND" && mapped.code != "MISSING_FACTORY") {
            mapped.code = "NODE_ERROR";
            if (!factory.library.empty()) {
                mapped.details["typeKey"] = typeKey;
                mapped.details["library"] = factory.library;
                mapped.details["reason"] = error.what();
            }
        }
        throw VIFault(std::move(mapped));
    }
}

std::vector<VINodeView> VICore::listNodes(std::uint64_t projectId, const std::string& taskId) const {
    VITask* taskPtr = nullptr;
    try {
        taskPtr = &impl_->requireProject(projectId, false).task(taskId);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
    auto& task = *taskPtr;
    std::vector<VINodeView> result;
    const auto views = task.nodeViews();
    for (std::size_t index = 0; index < views.size(); ++index) {
        result.push_back({views[index].id, index, views[index].typeKey, views[index].name,
                          stateName(views[index].state), views[index].legacyInputs});
    }
    return result;
}

VINodeView VICore::node(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId) const {
    for (const auto& item : listNodes(projectId, taskId)) {
        if (item.nodeId == nodeId) {
            return item;
        }
    }
    fail("NOT_FOUND", "节点不存在", {{"nodeId", nodeId}});
}

void VICore::renameNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId, std::string name) {
    try {
        impl_->requireProject(projectId, true).task(taskId).renameNode(nodeId, std::move(name));
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::moveNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId, std::size_t index) {
    try {
        impl_->requireProject(projectId, true).task(taskId).moveNode(nodeId, index);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::removeNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId) {
    try {
        impl_->requireProject(projectId, true).task(taskId).removeNode(nodeId);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::initializeNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId) {
    try {
        impl_->requireProject(projectId, true).task(taskId).initializeNode(nodeId);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        auto mapped = mapException(error);
        if (mapped.code != "MISSING_FACTORY" && mapped.code != "NOT_FOUND") {
            mapped.code = "NODE_ERROR";
        }
        throw VIFault(std::move(mapped));
    }
}

void VICore::releaseNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId) {
    try {
        impl_->requireProject(projectId, true).task(taskId).releaseNode(nodeId);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        auto mapped = mapException(error);
        if (mapped.code != "MISSING_FACTORY" && mapped.code != "NOT_FOUND") {
            mapped.code = "NODE_ERROR";
        }
        throw VIFault(std::move(mapped));
    }
}

namespace {
void validateInput(const detail::VIToolbox& box, const VIProjectNode& record, unsigned slot) {
    const auto* definition = box.find(record.typeKey);
    if (!definition) fail("MISSING_FACTORY", "工具箱未声明该节点");
    if (std::none_of(definition->inputs.begin(), definition->inputs.end(),
                     [&](const auto& input) { return input.slot == slot; }))
        fail("INVALID_PARAMS", "输入槽位未定义", {{"slot", std::to_string(slot)}});
}
}

VIInputView VICore::inputDefault(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId,
                                 unsigned slot) const {
    impl_->requireEditable();
    auto& project = impl_->requireProject(projectId, false);
    try {
        const auto& task = project.task(taskId);
        const auto& record = task.definition(nodeId);
        validateInput(impl_->requireToolbox(), record, slot);
        VIInputView view;
        // 实例默认值和当前生效值分别返回，客户端可在槽位已绑定变量时查看解除绑定后的备用配置。
        if (auto it = record.inputDefaults.find(slot); it != record.inputDefaults.end())
            view.instanceDefaultJson = it->second;
        const auto* value = task.effectiveInput(nodeId, slot);
        if (value && value->type() != VITypeId::Unknown) {
            view.effective = fromVariant(*value);
            const bool upstream = value->isNodeVariable() && value->nodeId() != nodeId;
            if (upstream || value->isProjectVariable() || value->isTaskVariable()) view.source = "variable";
            else view.source = view.instanceDefaultJson.empty() ? "toolbox" : "instance";
        } else view.source = "unset";
        return view;
    } catch (const VIFault&) { throw; }
    catch (const std::exception& e) { throw VIFault(mapException(e)); }
}

void VICore::setInputDefault(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId,
                            unsigned slot, std::optional<std::string> typedJson) {
    auto& project = impl_->requireProject(projectId, true);
    try {
        auto& task = project.task(taskId);
        validateInput(impl_->requireToolbox(), task.definition(nodeId), slot);
        task.setInputDefault(nodeId, slot, typedJson ? json::parse(*typedJson).dump() : std::string{});
    } catch (const VIFault&) { throw; }
    catch (const std::exception& e) {
        auto mapped = mapException(e);
        if (mapped.code == "NOT_FOUND" || mapped.code == "MISSING_FACTORY") throw VIFault(std::move(mapped));
        fail("INVALID_PARAMS", "输入默认值无效", {{"slot",std::to_string(slot)},{"reason",e.what()}});
    }
}

std::string VICore::nodeConfig(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId) const {
    auto& project = impl_->requireProject(projectId, false);
    try { return project.task(taskId).nodeConfig(nodeId); }
    catch (const std::exception& e) { throw VIFault(mapException(e)); }
}

void VICore::setNodeConfig(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId,
                           const std::string& config) {
    auto& project = impl_->requireProject(projectId, true);
    try {
        auto parsed = json::parse(config);
        if (!parsed.is_object()) throw std::invalid_argument("Expected a JSON object");
        project.task(taskId).setNodeConfig(nodeId, parsed.dump());
    } catch (const std::exception& e) {
        auto mapped = mapException(e);
        if (mapped.code == "NOT_FOUND" || mapped.code == "MISSING_FACTORY") throw VIFault(std::move(mapped));
        fail("INVALID_PARAMS", "节点配置无效", {{"reason", e.what()}});
    }
}

void VICore::bindNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId,
                      const std::string& direction, std::size_t slot, VIVariableScope scope, std::uint64_t variableId) {
    const auto& software = impl_->requireSoftwareConfig();
    auto& project = impl_->requireProject(projectId, true);
    if (!scope.nodeId.empty() && (scope.taskId != taskId || direction != "input" || scope.nodeId == nodeId))
        fail("INVALID_BINDING", "只能引用本任务上游节点的输出");
    auto* variable = impl_->variables(project, scope).find(variableId);
    if (!variable) {
        fail("NOT_FOUND", "变量不存在");
    }
    try {
        const auto view = project.task(taskId).nodeView(nodeId);
        const auto* definition = software.toolbox.find(view.typeKey);
        if (!definition) fail("MISSING_FACTORY", "工具箱未声明该节点");
        if (direction != "input" && direction != "output") fail("INVALID_PARAMS", "绑定方向无效");
        if (!software.accepts(view.typeKey, direction == "input", slot, variable->type(), view.legacyInputs)) {
            fail("INVALID_BINDING", "槽位未定义或变量类型不匹配");
        }
        if (direction == "input") {
            project.task(taskId).bindInput(nodeId, slot, variable);
        } else {
            project.task(taskId).bindOutput(nodeId, slot, variable);
        }
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        auto mapped = mapException(error);
        if (mapped.code == "INVALID_PARAMS") {
            mapped.code = "INVALID_BINDING";
        }
        throw VIFault(std::move(mapped));
    }
}

void VICore::unbindNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId,
                        const std::string& direction, std::size_t slot) {
    auto& project = impl_->requireProject(projectId, true);
    try {
        if (direction == "input") {
            project.task(taskId).bindInput(nodeId, slot, nullptr);
        } else if (direction == "output") {
            project.task(taskId).bindOutput(nodeId, slot, nullptr);
        } else {
            fail("INVALID_PARAMS", "绑定方向无效");
        }
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

std::vector<VIBindingView> VICore::bindings(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId) const {
    VITask* taskPtr = nullptr;
    try {
        taskPtr = &impl_->requireProject(projectId, false).task(taskId);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
    auto& task = *taskPtr;
    std::vector<VIBindingView> result;
    try {
        for (const auto& item : task.bindings(nodeId)) {
            VIBindingView view;
            view.direction = item.input ? "input" : "output";
            view.slot = item.slot;
            view.scope.project = item.project;
            view.scope.taskId = item.taskId;
            view.scope.nodeId = item.nodeId;
            view.variableId = item.variableId;
            result.push_back(std::move(view));
        }
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
    return result;
}

std::uint64_t VICore::createVariable(std::uint64_t projectId, VIVariableScope scope, std::string name,
                                     VITypeId type, VIValue value, bool temporary, std::optional<VIValue> initial) {
    if (!scope.nodeId.empty()) fail("READ_ONLY", "节点变量由所属节点管理");
    if (!impl_->requireSoftwareConfig().find(type)) fail("INVALID_PARAMS", "软件配置不支持该变量类型");
    auto& project = impl_->requireProject(projectId, true);
    value.type = type;
    try {
        auto& manager = impl_->variables(project, scope);
        const auto id = manager.create(std::move(name), type, toManagerValue(value), temporary).id();
        if (initial) {
            try {
                initial->type = type;
                manager.setInitialValue(id, toManagerValue(*initial));
            } catch (...) {
                manager.remove(id);
                throw;
            }
        }
        return id;
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

static VIVariableSummary describeVariable(const VIVariableManager& manager, const VIVariant& item) {
    VIVariableSummary result{item.id(), item.name(), item.type(), manager.isTemporary(item.id())};
    if (const auto* owner = manager.owner(item.id())) {
        result.nodeId = owner->nodeId;
        result.direction = owner->input ? "input" : "output";
        result.slot = owner->slot;
    }
    return result;
}

std::vector<VIVariableSummary> VICore::listVariables(std::uint64_t projectId, VIVariableScope scope) const {
    auto& project = const_cast<Impl*>(impl_)->requireProject(projectId, false);
    auto& manager = const_cast<Impl*>(impl_)->variables(project, scope);
    std::vector<VIVariableSummary> result;
    for (const auto* item : manager.list()) {
        if (!scope.nodeId.empty()) {
            const auto* slot = manager.owner(item->id());
            if (!slot || slot->input) continue;
        }
        result.push_back(describeVariable(manager, *item));
    }
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left.variableId < right.variableId;
    });
    return result;
}

VIVariableView VICore::variable(std::uint64_t projectId, VIVariableScope scope,
                                std::optional<std::uint64_t> variableId, const std::optional<std::string>& name) const {
    auto& project = const_cast<Impl*>(impl_)->requireProject(projectId, false);
    auto& manager = const_cast<Impl*>(impl_)->variables(project, scope);
    const VIVariant* item = nullptr;
    if (variableId) {
        item = manager.find(*variableId);
    } else if (name) {
        item = manager.find(*name);
    }
    if (!item) {
        fail("NOT_FOUND", "变量不存在");
    }
    if (!scope.nodeId.empty()) {
        const auto* slot = manager.owner(item->id());
        if (!slot || slot->input) fail("NOT_FOUND", "节点输出不存在");
    }
    VIVariableView view;
    static_cast<VIVariableSummary&>(view) = describeVariable(manager, *item);
    view.value = fromVariant(*item);
    view.initialValue = fromStored(item->type(), *manager.initialValue(item->id()));
    return view;
}

void VICore::renameVariable(std::uint64_t projectId, VIVariableScope scope, std::uint64_t variableId, std::string name) {
    if (!scope.nodeId.empty()) fail("READ_ONLY", "节点变量由所属节点管理");
    auto& project = impl_->requireProject(projectId, true);
    try {
        impl_->variables(project, scope).rename(variableId, std::move(name));
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::setVariableValue(std::uint64_t projectId, VIVariableScope scope, std::uint64_t variableId, VIValue value) {
    if (!scope.nodeId.empty()) fail("READ_ONLY", "节点变量由所属节点管理");
    auto& project = impl_->requireProject(projectId, true);
    auto& manager = impl_->variables(project, scope);
    const auto* item = manager.find(variableId);
    if (!item) {
        fail("NOT_FOUND", "变量不存在");
    }
    value.type = item->type();
    try {
        manager.setValue(variableId, toManagerValue(value));
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::setVariableInitialValue(std::uint64_t projectId, VIVariableScope scope, std::uint64_t variableId, VIValue value) {
    if (!scope.nodeId.empty()) fail("READ_ONLY", "节点变量由所属节点管理");
    auto& project = impl_->requireProject(projectId, true);
    auto& manager = impl_->variables(project, scope);
    const auto* item = manager.find(variableId);
    if (!item) {
        fail("NOT_FOUND", "变量不存在");
    }
    value.type = item->type();
    try {
        manager.setInitialValue(variableId, toManagerValue(value));
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::resetVariable(std::uint64_t projectId, VIVariableScope scope, std::uint64_t variableId) {
    if (!scope.nodeId.empty()) fail("READ_ONLY", "节点变量由所属节点管理");
    auto& project = impl_->requireProject(projectId, true);
    auto& manager = impl_->variables(project, scope);
    if (!manager.find(variableId)) fail("NOT_FOUND", "变量不存在");
    try {
        manager.reset(variableId);
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

void VICore::removeVariable(std::uint64_t projectId, VIVariableScope scope, std::uint64_t variableId) {
    if (!scope.nodeId.empty()) fail("READ_ONLY", "节点变量由所属节点管理");
    auto& project = impl_->requireProject(projectId, true);
    try {
        impl_->variables(project, scope).remove(variableId);
    } catch (const VIFault&) {
        throw;
    } catch (const std::exception& error) {
        throw VIFault(mapException(error));
    }
}

std::uint64_t VICore::runProject(std::uint64_t projectId, bool loop) {
    return impl_->startRun(projectId, std::nullopt, std::nullopt, loop);
}

std::uint64_t VICore::runTask(std::uint64_t projectId, const std::string& taskId, bool loop) {
    impl_->requireProject(projectId, false);
    return impl_->startRun(projectId, taskId, std::nullopt, loop);
}

std::uint64_t VICore::runNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId, bool loop) {
    impl_->requireProject(projectId, false);
    return impl_->startRun(projectId, taskId, nodeId, loop);
}

VIRunView VICore::runStatus(std::uint64_t runId) const {
    impl_->refresh();
    if (auto* run = impl_->findRun(runId)) {
        return *run;
    }
    fail("NOT_FOUND", "运行记录不存在", {{"runId", std::to_string(runId)}});
}

VIRunView VICore::stopRun(std::uint64_t runId) {
    impl_->refresh();
    auto* run = impl_->findRun(runId);
    if (!run) {
        fail("NOT_FOUND", "运行记录不存在", {{"runId", std::to_string(runId)}});
    }
    if (run->state == "running" && impl_->runner.requestStop()) {
        run->state = "stopping";
    }
    impl_->refresh();
    return *impl_->findRun(runId);
}

std::optional<VIRunView> VICore::latestRun() const {
    impl_->refresh();
    if (impl_->runs.empty()) {
        return std::nullopt;
    }
    return impl_->runs.back();
}

void VICore::shutdown() {
    if (!impl_) {
        return;
    }
    impl_->refresh();
    if (impl_->active()) {
        try {
            impl_->runner.requestStop();
        } catch (...) {
        }
        for (int i = 0; i < 500 && impl_->runner.isRunning(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        impl_->refresh();
    }
    impl_->runner.stop();
}
}
