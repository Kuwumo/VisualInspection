// 作者：YJ
// 修改时间：2026-12-08

#pragma once

#include "VIProject.h"
#include "vicore_export.h"

#include <filesystem>
#include <optional>
#include <string_view>

namespace vi::core {
class VIProjectManager {
public:
    // 新建工程后，内存中已有可编辑的工程，首次保存时需指定路径。
    VICORE_EXPORT void createProject(std::string name);
    VICORE_EXPORT void openProject(const std::filesystem::path& path);
    VICORE_EXPORT void closeProject(bool discardUnsavedChanges = false);

    VICORE_EXPORT void renameProject(std::string name);
    VICORE_EXPORT void addNode(VIProjectNode node);
    VICORE_EXPORT void updateNode(VIProjectNode node);
    VICORE_EXPORT void removeNode(std::string_view id);

    VICORE_EXPORT void saveProject();
    VICORE_EXPORT void saveProject(const std::filesystem::path& path);

    // 返回的指针由管理器持有，切换或关闭工程后应重新获取。
    VICORE_EXPORT const VIProject* currentProject() const noexcept;
    VICORE_EXPORT const std::filesystem::path& currentPath() const noexcept;
    VICORE_EXPORT bool hasUnsavedChanges() const noexcept;

private:
    VIProject& requireProject();
    void requireCleanProject() const;

    std::optional<VIProject> project_;
    std::filesystem::path path_;
    bool dirty_ = false;
};
}
