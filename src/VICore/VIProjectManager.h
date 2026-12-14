// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include "VIProjectRuntime.h"

#include <filesystem>
#include <map>

namespace vi::core {
// 只管理已打开的工程、当前工程和文件路径。
class VIProjectManager {
public:
    void createProject(std::string name);
    void openProject(const std::filesystem::path& path);
    void switchProject(VIProjectId id);
    void closeProject(bool discardUnsavedChanges = false);
    void saveProject();
    void saveProject(const std::filesystem::path& path);

    std::vector<VIProjectId> projectIds() const;
    VIProjectId currentProjectId() const noexcept { return current_; }
    const VIProject* project(VIProjectId id) const noexcept;
    const VIProject* currentProject() const noexcept { return project(current_); }
    const std::filesystem::path& currentPath() const noexcept;
    bool hasUnsavedChanges() const noexcept;
    VIProjectRuntime& requireProject();

private:
    struct Entry {
        Entry(VIProject data, std::filesystem::path source);
        std::filesystem::path path;
        VIProjectRuntime runtime;
    };

    Entry& currentEntry();
    VIProjectId findByPath(const std::filesystem::path& path) const;
    void activateNew(VIProject data, std::filesystem::path path);

    std::map<VIProjectId, Entry> projects_;
    VIProjectId current_ = 0;
    VIProjectId nextId_ = 1;
};
}
