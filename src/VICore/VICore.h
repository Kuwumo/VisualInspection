// 作者：YJ
// 修改时间：2026-12-08

#pragma once

#include "VIBase/VINode.h"
#include "VIBase/VIVariant.h"
#include "VIProject.h"
#include "vicore_export.h"

#include <filesystem>
#include <string_view>
#include <utility>

namespace vi::core {
// 每个实例独立管理一个当前工程和一个运行时任务。
class VICORE_EXPORT VICore {
public:
    VICore();
    ~VICore();
    VICore(const VICore&) = delete;
    VICore& operator=(const VICore&) = delete;

    static const char* version() noexcept;

    // 工程节点是持久化记录，编辑工程不会改变运行时任务。
    void createProject(std::string name);
    void openProject(const std::filesystem::path& path);
    void closeProject(bool discardUnsavedChanges = false);
    void renameProject(std::string name);
    void addProjectNode(VIProjectNode node);
    void updateProjectNode(VIProjectNode node);
    void removeProjectNode(std::string_view id);
    void saveProject();
    void saveProject(const std::filesystem::path& path);
    // 切换或关闭工程后应重新获取工程指针。
    const VIProject* currentProject() const noexcept;
    const std::filesystem::path& currentPath() const noexcept;
    bool hasUnsavedChanges() const noexcept;

    // 在任务空闲时配置节点。节点 DLL 提供配对的创建和销毁函数。
    using CreateNode = VINode* (*)();
    using DestroyNode = void (*)(VINode*);
    // 创建时尝试初始化，失败时保留节点，运行到该节点时重试。删除时释放资源。
    const VINode& createNode(VINodeArgs args, CreateNode create, DestroyNode destroy);
    template <typename T>
    const VINode& createNode(VINodeArgs args) {
        return createNode(std::move(args), []() -> VINode* { return new T; },
                          [](VINode* node) { delete node; });
    }
    void removeNode(std::string_view id);
    std::size_t nodeCount() const noexcept;

    // 借用工程变量，传入 nullptr 恢复槽位的默认变量。
    void bindInput(std::string_view id, std::size_t index, VIVariant* variable);
    void bindOutput(std::string_view id, std::size_t index, VIVariant* variable);
    // 可选的批量初始化与释放。正常运行无需手动调用。
    void initialize();
    void release();
    // 节点按创建顺序执行，每轮依次调用 preProcess、run、stop、postProcess。
    void runOnce();
    void startLoop();
    bool isRunning() const;
    void stop();
    void wait();

private:
    struct Impl;
    Impl* const impl_;
};
}
