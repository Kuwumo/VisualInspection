// 作者：YJ
// 修改时间：2026-12-08

#pragma once

#include "VIProject.h"

#include <filesystem>
#include <optional>
#include <string_view>

namespace vi::core {
class VIProjectManager {
public:
    // 新建工程后，内存中已有可编辑的工程，首次保存时需指定路径。
    void createProject(std::string name);
    void openProject(const std::filesystem::path& path);
    void closeProject(bool discardUnsavedChanges = false);

    void renameProject(std::string name);
    void addNode(VIProjectNode node);
    void updateNode(VIProjectNode node);
    void removeNode(std::string_view id);

    void saveProject();
    void saveProject(const std::filesystem::path& path);

    // 返回的指针由管理器持有，切换或关闭工程后应重新获取。
    const VIProject* currentProject() const noexcept;
    const std::filesystem::path& currentPath() const noexcept;
    bool hasUnsavedChanges() const noexcept;

private:
    VIProject& requireProject();
    void requireCleanProject() const;

    std::optional<VIProject> project_;
    std::filesystem::path path_;
    bool dirty_ = false;
};
}
