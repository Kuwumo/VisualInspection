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
    // 在打开工程前注册。宿主需保证工厂和销毁函数在节点生命周期内有效。
    void registerNodeType(std::string typeKey, VITask::CreateNode create, VITask::DestroyNode destroy);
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
        Entry(VIProjectSnapshot data, std::filesystem::path source, const VITask::Factories& factories);
        std::filesystem::path path;
        VIProjectRuntime runtime;
    };

    Entry& currentEntry();
    VIProjectId findByPath(const std::filesystem::path& path) const;
    void activateNew(VIProjectSnapshot data, std::filesystem::path path);

    VITask::Factories factories_;
    std::map<VIProjectId, Entry> projects_;
    VIProjectId current_ = 0;
    VIProjectId nextId_ = 1;
};
}
