// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include "VIProject.h"
#include "VITask.h"

namespace vi::log {
class VILogger;
}

#include <set>
#include <string_view>

namespace vi::core {
// 只负责一个工程的内容与执行，不负责文件路径和工程切换。
class VIProjectRuntime {
public:
    VIProjectRuntime(VIProject data, bool unsaved)
        : VIProjectRuntime({std::move(data), {}}, unsaved, {}) {}
    VIProjectRuntime(VIProjectSnapshot snapshot, bool unsaved, const VITask::Factories& factories);

    const VIProject& data() const noexcept { return data_; }
    bool hasUnsavedChanges() const noexcept;

    void rename(std::string name);
    void setMetadata(std::string key, VIProjectInfo value);
    void removeMetadata(const std::string& key);

    // 工程变量由本工程的所有任务共享，不随单个任务删除。
    VIVariableManager& variables() noexcept { return variables_; }
    const VIVariableManager& variables() const noexcept { return variables_; }
    bool isRunning() const noexcept;
    void setLogger(vi::log::VILogger* logger) noexcept;
    vi::log::VILogger* logger() const noexcept { return logger_; }

    std::string createTask(std::string name);
    void removeTask(std::string_view id);
    void moveTask(std::string_view id, std::size_t index);
    void setTaskSelected(std::string_view id, bool selected);
    VITask& task(std::string_view id);
    void run(VITaskRunner& runner, bool loop);

private:
    friend class VIProjectManager;
    VIVariableManager& ownerOf(const VIStoredVariable& variable);
    const VIVariableManager& ownerOf(const VIStoredVariable& variable) const;
    std::size_t variableCount() const noexcept;
    VIProjectSnapshot snapshot() const;
    void markSaved(std::vector<VIStoredVariable> variables) noexcept;
    std::vector<VIStoredVariable> collectVariables() const;
    void attachNodes(const std::string& id, const VITask::Factories& factories);
    std::vector<VITask*> selectedTasks();

    VIProject data_;
    bool dirty_;
    std::set<std::string> removedKeys_;
    std::vector<VIStoredVariable> savedVariables_;
    VIVariableManager variables_;
    vi::log::VILogger* logger_ = nullptr;
    // 与 SQL 的 task_id 顺序一致，不受任务执行顺序影响。
    std::map<std::string, VITask> tasks_;
};
}
