// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include "VIProject.h"
#include "VITask.h"

#include <string_view>
#include <unordered_map>

namespace vi::core {
// 只负责一个工程的内容与执行，不负责文件路径和工程切换。
class VIProjectRuntime {
public:
    VIProjectRuntime(VIProject data, bool unsaved);

    const VIProject& data() const noexcept { return data_; }
    bool hasUnsavedChanges() const noexcept { return dirty_; }
    void markSaved() noexcept { dirty_ = false; }

    void rename(std::string name);

    // 工程变量由本工程的所有任务共享，不随单个任务删除。
    VIVariableManager& variables() noexcept { return variables_; }
    const VIVariableManager& variables() const noexcept { return variables_; }
    bool isRunning() const noexcept;

    void createTask(std::string id);
    void removeTask(std::string_view id);
    void setTaskSelected(std::string_view id, bool selected);
    VITask& task(std::string_view id);
    void run(VITaskRunner& runner, bool loop);

private:
    void attachTask(const std::string& id);
    std::vector<VITask*> selectedTasks();

    VIProject data_;
    bool dirty_;
    VIVariableManager variables_;
    std::unordered_map<std::string, VITask> tasks_;
};
}
