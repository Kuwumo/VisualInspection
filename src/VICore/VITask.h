#pragma once

#include "VIBase/VINode.h"
#include "VIBase/VIVariant.h"

#include <memory>
#include <string_view>
#include <utility>

namespace vi::core {
// 任务独占节点和默认变量。由一个控制线程配置和启动，可从其他线程停止、等待或查询运行状态。
class VITask {
public:
    using CreateNode = VINode* (*)();
    using DestroyNode = void (*)(VINode*);

    VITask();
    ~VITask();
    VITask(const VITask&) = delete;
    VITask& operator=(const VITask&) = delete;

    // args.id 在任务内唯一。节点 DLL 提供配对的创建、销毁入口，销毁函数不得抛异常。
    // 创建时尝试初始化，失败后保留节点并在运行时重试。删除时先释放再销毁。
    // 返回的引用在删除节点或销毁任务前有效。配置、读取节点数据时任务应空闲。
    const VINode& createNode(VINodeArgs args, CreateNode create, DestroyNode destroy);
    void removeNode(std::string_view id);
    std::size_t nodeCount() const noexcept;

    // 借用工程变量的地址，调用方保证其有效至解除绑定或节点销毁。nullptr 恢复默认变量。
    void bindInput(std::string_view id, std::size_t index, VIVariant* variable);
    void bindOutput(std::string_view id, std::size_t index, VIVariant* variable);

    // 可选的批量操作。运行到每个节点时自动检查初始化状态。
    void initialize();
    void release();
    void runOnce();   // 同步执行一轮
    void startLoop(); // 在后台连续执行
    bool isRunning() const;
    // stop 请求协作停止并等待本轮清理。节点自身调用时仅请求停止。
    // wait 等待执行结束。两者都会将后台执行异常传回调用方。
    void stop();
    void wait();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
