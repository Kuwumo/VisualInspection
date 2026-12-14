// 作者：YJ
// 修改时间：2026-12-14

#include "VIProjectRuntime.h"
#include "VIProjectStorage.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace vi::core {
namespace {
auto requireTaskRecord(VIProject& project, std::string_view id) {
    auto& records = project.tasks;
    auto it = std::find_if(records.begin(), records.end(),
                           [id](const auto& record) { return record.id == id; });
    if (it == records.end()) {
        throw std::out_of_range("Task ID not found");
    }
    return it;
}

}

VIProjectRuntime::VIProjectRuntime(VIProject data, bool unsaved)
    : data_(std::move(data)), dirty_(unsaved),
      variables_(VIVariant::Scope::Project, {}, [this](const VIVariant* removing) {
          if (isRunning()) {
              throw std::logic_error("Cannot edit variables in a running project");
          }
          if (removing) {
              for (auto& pair : tasks_) {
                  pair.second.unbind(*removing);
              }
          }
      }) {
    for (const auto& record : data_.tasks) {
        attachTask(record.id);
    }
}

void VIProjectRuntime::attachTask(const std::string& id) {
    auto& task = tasks_.try_emplace(id, id).first->second;
    task.projectVariables_ = &variables_;
}

bool VIProjectRuntime::isRunning() const noexcept {
    return std::any_of(tasks_.begin(), tasks_.end(),
                       [](const auto& pair) { return pair.second.isRunning(); });
}

void VIProjectRuntime::rename(std::string name) {
    detail::validateProjectName(name);
    if (data_.name != name) {
        data_.name = std::move(name);
        dirty_ = true;
    }
}

void VIProjectRuntime::createTask(std::string id) {
    auto& records = data_.tasks;
    if (id.empty() || tasks_.count(id)) {
        throw std::invalid_argument("Expected a nonempty, unique task ID");
    }
    records.push_back({std::move(id)});
    try {
        attachTask(records.back().id);
    } catch (...) {
        records.pop_back();
        throw;
    }
    dirty_ = true;
}

void VIProjectRuntime::removeTask(std::string_view id) {
    auto it = requireTaskRecord(data_, id);
    auto runtime = tasks_.find(it->id);
    runtime->second.release();
    tasks_.erase(runtime);
    data_.tasks.erase(it);
    dirty_ = true;
}

void VIProjectRuntime::setTaskSelected(std::string_view id, bool selected) {
    auto it = requireTaskRecord(data_, id);
    if (it->selected != selected) {
        it->selected = selected;
        dirty_ = true;
    }
}

VITask& VIProjectRuntime::task(std::string_view id) {
    return tasks_.at(std::string(id));
}

std::vector<VITask*> VIProjectRuntime::selectedTasks() {
    std::vector<VITask*> selected;
    for (const auto& record : data_.tasks) {
        if (record.selected) {
            selected.push_back(&tasks_.at(record.id));
        }
    }
    return selected;
}

void VIProjectRuntime::run(VITaskRunner& runner, bool loop) {
    runner.start([this] { return selectedTasks(); }, loop);
}
}
