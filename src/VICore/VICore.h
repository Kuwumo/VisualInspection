// 作者：YJ
// 修改时间：2026-12-18

#pragma once

#include "VICoreTypes.h"
#include "vicore_export.h"

#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace vi::log {
class VILogger;
}

namespace vi::core {
class VINode;

class VICORE_EXPORT VIFault : public std::runtime_error {
public:
    explicit VIFault(VIError error);
    const VIError& error() const noexcept { return error_; }

private:
    VIError error_;
};

// 持有工程运行时。协议层只通过本类访问 Runtime，不接触内部指针。
class VICORE_EXPORT VICore {
public:
    static const char* version() noexcept;

    explicit VICore(vi::log::VILogger* logger = nullptr);
    ~VICore();
    VICore(const VICore&) = delete;
    VICore& operator=(const VICore&) = delete;

    void setLogger(vi::log::VILogger* logger) noexcept;
    void registerNodeType(std::string typeKey, VINode* (*create)(), void (*destroy)(VINode*));
    // Explicit paths never fall back to another file.
    void loadSoftwareConfig(const std::filesystem::path& path);
    void loadToolbox(const std::filesystem::path& path); // Compatibility entry point.
    std::vector<VINodeGroupView> nodeTypes() const;
    std::vector<VIVariableTypeView> variableTypes() const;
    VISoftwareSettings settings() const;
    VISystemStatus status() const;
    bool logEnabled() const noexcept;

    std::uint64_t createProject(std::string name);
    std::uint64_t openProject(const std::filesystem::path& path);
    std::vector<VIProjectSummary> listProjects() const;
    std::optional<VIProjectView> currentProject() const;
    void switchProject(std::uint64_t projectId);
    void renameProject(std::uint64_t projectId, std::string name);
    std::string saveProject(std::uint64_t projectId);
    std::string saveProjectAs(std::uint64_t projectId, const std::filesystem::path& path, bool overwrite);
    std::optional<std::uint64_t> closeProject(std::uint64_t projectId, bool discardUnsavedChanges);
    std::vector<std::string> metadataKeys(std::uint64_t projectId) const;
    VIMetadataValue metadata(std::uint64_t projectId, const std::string& key) const;
    void setMetadata(std::uint64_t projectId, std::string key, VIMetadataValue value);
    void removeMetadata(std::uint64_t projectId, const std::string& key);

    // 返回系统生成的任务 UUID，后续操作只接受此标识。名称允许重复。
    std::string createTask(std::uint64_t projectId, std::string name);
    std::vector<VITaskView> listTasks(std::uint64_t projectId) const;
    VITaskView task(std::uint64_t projectId, const std::string& taskId) const;
    void moveTask(std::uint64_t projectId, const std::string& taskId, std::size_t index);
    void setTaskSelected(std::uint64_t projectId, const std::string& taskId, bool selected);
    void removeTask(std::uint64_t projectId, const std::string& taskId);
    void initializeTask(std::uint64_t projectId, const std::string& taskId);
    void releaseTask(std::uint64_t projectId, const std::string& taskId);
    std::vector<VIMissingNode> missingNodes(std::uint64_t projectId, const std::string& taskId) const;

    std::string createNode(std::uint64_t projectId, const std::string& taskId, std::string nodeId,
                           std::string typeKey, std::string name);
    std::vector<VINodeView> listNodes(std::uint64_t projectId, const std::string& taskId) const;
    VINodeView node(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId) const;
    void renameNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId, std::string name);
    void moveNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId, std::size_t index);
    void removeNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId);
    void initializeNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId);
    std::string nodeConfig(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId) const;
    VIInputView inputDefault(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId,
                             unsigned slot) const;
    // typedJson is {"type": "...", "value": ...}. Empty optional clears the override.
    void setInputDefault(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId,
                         unsigned slot, std::optional<std::string> typedJson);
    void setNodeConfig(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId,
                       const std::string& config);
    void releaseNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId);
    void bindNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId,
                  const std::string& direction, std::size_t slot, VIVariableScope scope, std::uint64_t variableId);
    void unbindNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId,
                    const std::string& direction, std::size_t slot);
    std::vector<VIBindingView> bindings(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId) const;

    std::uint64_t createVariable(std::uint64_t projectId, VIVariableScope scope, std::string name,
                                 VITypeId type, VIValue value, bool temporary,
                                 std::optional<VIValue> initial = std::nullopt);
    std::vector<VIVariableSummary> listVariables(std::uint64_t projectId, VIVariableScope scope) const;
    VIVariableView variable(std::uint64_t projectId, VIVariableScope scope,
                            std::optional<std::uint64_t> variableId, const std::optional<std::string>& name) const;
    void renameVariable(std::uint64_t projectId, VIVariableScope scope, std::uint64_t variableId, std::string name);
    void setVariableValue(std::uint64_t projectId, VIVariableScope scope, std::uint64_t variableId, VIValue value);
    void setVariableInitialValue(std::uint64_t projectId, VIVariableScope scope, std::uint64_t variableId, VIValue value);
    void resetVariable(std::uint64_t projectId, VIVariableScope scope, std::uint64_t variableId);
    void removeVariable(std::uint64_t projectId, VIVariableScope scope, std::uint64_t variableId);

    std::uint64_t runProject(std::uint64_t projectId, bool loop);
    std::uint64_t runTask(std::uint64_t projectId, const std::string& taskId, bool loop);
    std::uint64_t runNode(std::uint64_t projectId, const std::string& taskId, const std::string& nodeId, bool loop);
    VIRunView runStatus(std::uint64_t runId) const;
    VIRunView stopRun(std::uint64_t runId);
    std::optional<VIRunView> latestRun() const;
    void shutdown();

private:
    struct Impl;
    Impl* impl_;
};
}
