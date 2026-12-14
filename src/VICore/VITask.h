// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include "VIBase/VINode.h"
#include "VIBase/VIVariant.h"
#include "VIVariableManager.h"

#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace vi::core {
// 任务独占节点和默认变量。由一个控制线程配置和启动，可从其他线程停止、等待或查询运行状态。
class VITask {
public:
    using CreateNode = VINode* (*)();
    using DestroyNode = void (*)(VINode*);

    VITask();
    explicit VITask(std::string id);
    ~VITask();
    VITask(const VITask&) = delete;
    VITask& operator=(const VITask&) = delete;

    // args.id 在任务内唯一。节点 DLL 提供配对的创建、销毁入口，销毁函数不得抛异常。
    // 创建时尝试初始化，失败后保留节点并在运行时重试。删除时先释放再销毁。
    // 返回的引用在删除节点或销毁任务前有效。配置、读取节点数据时任务应空闲。
    const VINode& createNode(VINodeArgs args, CreateNode create, DestroyNode destroy);
    void removeNode(std::string_view id);
    std::size_t nodeCount() const noexcept;
    bool isRunning() const noexcept;

    std::string_view id() const noexcept { return variables_.origin_.taskId; }
    // 任务变量只供本任务的节点使用，随任务一起释放。
    VIVariableManager& variables() noexcept { return variables_; }
    const VIVariableManager& variables() const noexcept { return variables_; }

    // 只允许绑定所属工程或本任务持有的顶层变量。nullptr 解除绑定并恢复默认变量。
    void bindInput(std::string_view id, std::size_t index, VIVariant* variable);
    void bindOutput(std::string_view id, std::size_t index, VIVariant* variable);

    // 可选的批量操作。运行到每个节点时自动检查初始化状态。
    void initialize();
    void release();

private:
    friend class VITaskRunner;
    friend class VIProjectRuntime;
    void requireIdle() const;
    void validateBinding(const VIVariant* variable) const;
    void unbind(const VIVariant& variable) noexcept;
    struct Impl;
    const VIVariableManager* projectVariables_ = nullptr;
    // 先销毁节点，再销毁其引用的变量。
    VIVariableManager variables_;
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
    bool isRunning() const;
    // stop 请求协作停止并等待本轮清理。节点自身调用时仅请求停止。
    // wait 等待执行结束。两者都会将后台执行异常传回调用方。
    void stop();
    void wait();

private:
    std::unique_ptr<Impl> impl_;
};
}
