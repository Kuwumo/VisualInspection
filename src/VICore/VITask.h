// 作者：YJ
// 修改时间：2026-12-17

#pragma once

#include "VIBase/VINode.h"

namespace vi::log {
class VILogger;
}
#include "VIBase/VIVariant.h"
#include "VIVariableManager.h"

#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace vi::core {
namespace detail { struct VISoftwareConfig; }
struct VIProjectTask;

// 任务独占节点和默认变量。由一个控制线程配置和启动，可从其他线程停止、等待或查询运行状态。
class VITask {
public:
    using CreateNode = VINode* (*)();
    using DestroyNode = void (*)(VINode*);
    struct Factory {
        CreateNode create = nullptr;
        DestroyNode destroy = nullptr;
        std::string library;
        std::string error;
        const detail::VISoftwareConfig* software = nullptr;
    };
    using Factories = std::map<std::string, Factory>;

    VITask();
    explicit VITask(std::string id);
    ~VITask();
    VITask(const VITask&) = delete;
    VITask& operator=(const VITask&) = delete;

    // args.id 在任务内唯一。节点 DLL 提供配对的创建、销毁入口，销毁函数不得抛异常。
    // 创建时尝试初始化，失败后保留节点并在运行时重试。删除时先释放再销毁。
    // 返回的引用在删除节点或销毁任务前有效。配置、读取节点数据时任务应空闲。
    // 保存工程时 typeKey 必填。ID 和类型键固定，改显示名请调用 renameNode。
    const VINode& createNode(VINodeArgs args, CreateNode create, DestroyNode destroy,
                             std::string typeKey = {}, const detail::VISoftwareConfig* software = nullptr);
    void removeNode(std::string_view id);
    void renameNode(std::string_view id, std::string name);
    // index 为移动后的下标，从 0 开始。缺失工厂的节点也计入顺序和数量。
    void moveNode(std::string_view id, std::size_t index);
    std::size_t nodeCount() const noexcept;
    // 按节点顺序返回缺失工厂提示。任务含占位节点时，执行器启动前同步拒绝执行。
    std::vector<std::string> missingNodeWarnings() const;
    bool isRunning() const noexcept;

    enum class NodeState { Initialized, Pending, Released, Missing };
    struct NodeView {
        std::string id;
        std::string name;
        std::string typeKey;
        NodeState state = NodeState::Missing;
        bool legacyInputs = false;
    };
    struct BindingView {
        bool input = true;
        std::size_t slot = 0;
        std::uint64_t variableId = 0;
        bool project = false;
        std::string taskId, nodeId;
    };
    std::vector<NodeView> nodeViews() const;
    NodeView nodeView(std::string_view id) const;
    std::vector<BindingView> bindings(std::string_view id) const;
    void initializeNode(std::string_view id);
    void setProjectDirectory(const std::string& directory);
    std::string nodeConfig(std::string_view id) const;
    const VIProjectNode& definition(std::string_view id) const;
    void setInputDefault(std::string_view id, unsigned slot, const std::string& typedJson);
    const VIVariant* effectiveInput(std::string_view id, unsigned slot) const;
    void setNodeConfig(std::string_view id, std::string config);
    void releaseNode(std::string_view id);
    void setLogger(vi::log::VILogger* logger) noexcept;

    std::string_view id() const noexcept { return variables_.origin_.taskId; }
    // 任务变量只供本任务的节点使用，随任务一起释放。
    VIVariableManager& variables() noexcept { return variables_; }
    const VIVariableManager& variables() const noexcept { return variables_; }

    VIVariableManager& nodeVariables(std::string_view nodeId);
    const VIVariableManager& nodeVariables(std::string_view nodeId) const;

    // 输入还可引用同任务上游节点的输出。nullptr 解除绑定并恢复默认变量。
    void bindInput(std::string_view id, std::size_t index, VIVariant* variable);
    void bindOutput(std::string_view id, std::size_t index, VIVariant* variable);

    // 可选的批量操作。运行到每个节点时自动检查初始化状态。
    void initialize();
    void release();

private:
    friend class VITaskRunner;
    friend class VIProjectRuntime;
    // 变量恢复后调用一次。record 每次按 ID 重新查找，dirty 与所属工程同寿命。
    void attachNodes(std::function<VIProjectTask&()> record, bool& dirty, const Factories& factories);
    VIVariableManager& addNodeVariables(const std::string& nodeId);
    void requireIdle() const;
    void validateBinding(std::string_view target, bool input, const VIVariant* variable) const;
    void updateBinding(std::string_view id, bool input, std::size_t slot, VIVariant* variable);
    void unbind(const VIVariant& variable) noexcept;
    struct Impl;
    VIVariableManager* projectVariables_ = nullptr;
    // 先销毁节点，再销毁其引用的变量。
    VIVariableManager variables_;
    std::map<std::string, std::unique_ptr<VIVariableManager>, std::less<>> nodeVariables_;
    std::unique_ptr<Impl> impl_;
};

// 独立任务和工程共用一个执行器，按顺序执行选中的任务，避免任务间切换时丢失停止请求。
class VITaskRunner {
    struct Impl;
public:
    VITaskRunner();
    ~VITaskRunner();

    // 配置期间和执行期间互斥。执行器持有的节点地址仅在运行期间使用。
    class Edit {
    public:
        explicit Edit(VITaskRunner& runner);
        ~Edit();
        Edit(const Edit&) = delete;
        Edit& operator=(const Edit&) = delete;
    private:
        Impl& state_;
    };

    // 在锁内获取任务列表，直到所有节点结束前禁止编辑。
    void start(const std::function<std::vector<VITask*>()>& select, bool loop);
    // 服务路径：单次和循环都在后台线程执行。onlyNode 非空时只执行该节点。
    void startService(const std::function<std::vector<VITask*>()>& select, bool loop,
                      std::string onlyNode = {});
    // Returns false if execution already ended. Stop errors are collected with the worker.
    bool requestStop();
    bool tryCollect(std::exception_ptr& failure);
    bool isRunning() const;
    // stop 请求协作停止并等待本轮清理。节点自身调用时仅请求停止。
    // wait 等待执行结束。两者都会将后台执行异常传回调用方。
    void stop();
    void wait();

private:
    std::unique_ptr<Impl> impl_;
};
}
