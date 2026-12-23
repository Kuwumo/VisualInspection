// 作者：YJ
// 修改时间：2026-12-14

#include "VIProjectRuntime.h"
#include "VIProjectStorage.h"
#include "VIVariableCodec.h"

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

VIProjectRuntime::VIProjectRuntime(VIProjectSnapshot snapshot, bool unsaved,
                                   const VITask::Factories& factories)
    : data_(std::move(snapshot.project)), dirty_(unsaved),
      savedVariables_(std::move(snapshot.variables)),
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
        auto& restored = tasks_.try_emplace(record.id, record.id).first->second;
        restored.projectVariables_ = &variables_;
        for (const auto& node : record.nodes) restored.addNodeVariables(node.id);
    }
    for (const auto& record : savedVariables_) {
        try {
            auto& owner = ownerOf(record);
            owner.restore(record);
        } catch (const std::exception& error) {
            const auto owner = record.taskId.empty() ? "Project" : "Task '" + record.taskId + "'";
            throw std::runtime_error(owner + " variable '" + std::to_string(record.id) +
                                     "': " + error.what());
        }
    }
    for (const auto& record : data_.tasks) {
        attachNodes(record.id, factories);
    }
    // Initializers may write outputs. Reapply the saved payloads in place so bindings stay valid.
    for (const auto& saved : savedVariables_) {
        auto& owner = ownerOf(saved);
        if (detail::encodeValue(*owner.find(saved.id)) != saved.value)
            owner.setValue(saved.id, detail::decodeValue(saved.type, saved.value));
    }
    // Slots synthesized for older projects are part of the load baseline, not user edits.
    if (variableCount() != savedVariables_.size()) savedVariables_ = collectVariables();
}

const VIVariableManager& VIProjectRuntime::ownerOf(const VIStoredVariable& variable) const {
    if (variable.taskId.empty()) return variables_;
    const auto& task = tasks_.at(variable.taskId);
    return variable.owner ? task.nodeVariables(variable.owner->nodeId) : task.variables();
}

VIVariableManager& VIProjectRuntime::ownerOf(const VIStoredVariable& variable) {
    return const_cast<VIVariableManager&>(std::as_const(*this).ownerOf(variable));
}

std::size_t VIProjectRuntime::variableCount() const noexcept {
    auto count = variables_.size();
    for (const auto& pair : tasks_) {
        count += pair.second.variables().size();
        for (const auto& scope : pair.second.nodeVariables_) count += scope.second->size();
    }
    return count;
}

void VIProjectRuntime::setLogger(vi::log::VILogger* logger) noexcept {
    logger_ = logger;
    for (auto& pair : tasks_) {
        pair.second.setLogger(logger);
    }
}

void VIProjectRuntime::attachNodes(const std::string& id, const VITask::Factories& factories) {
    tasks_.at(id).setLogger(logger_);
    tasks_.at(id).attachNodes([this, id]() -> VIProjectTask& {
        return *requireTaskRecord(data_, id);
    }, dirty_, factories);
}

std::vector<VIStoredVariable> VIProjectRuntime::collectVariables() const {
    std::vector<VIStoredVariable> result;
    variables_.appendSnapshot(result);
    for (const auto& pair : tasks_) {
        pair.second.variables().appendSnapshot(result);
        for (const auto& scope : pair.second.nodeVariables_) scope.second->appendSnapshot(result);
    }
    return result;
}

VIProjectSnapshot VIProjectRuntime::snapshot() const {
    if (isRunning()) {
        throw std::logic_error("Cannot save a running project");
    }
    return {data_, collectVariables()};
}

void VIProjectRuntime::markSaved(std::vector<VIStoredVariable> variables) noexcept {
    savedVariables_ = std::move(variables);
    removedKeys_.clear();
    dirty_ = false;
}

bool VIProjectRuntime::hasUnsavedChanges() const noexcept {
    if (dirty_ || isRunning()) {
        // 执行期间节点可能正在改写载荷，不读取共享内存。
        return dirty_;
    }
    // 节点可以直接写入变量，不一定经过 setValue。一次只比较一个值。
    try {
        if (variableCount() != savedVariables_.size()) {
            return true;
        }
        for (const auto& saved : savedVariables_) {
            const auto& owner = ownerOf(saved);
            const auto* current = owner.find(saved.id);
            if (!current || current->name() != saved.name || current->type() != saved.type ||
                owner.isTemporary(saved.id) != saved.temporary) {
                return true;
            }
            if (owner.initialValues_.at(saved.id) != saved.initial ||
                detail::encodeValue(*current) != saved.value) {
                return true;
            }
        }
        return false;
    } catch (...) {
        // 无法编码的值不能视为已保存，显式保存时再报告具体错误。
        return true;
    }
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

void VIProjectRuntime::setMetadata(std::string key, VIProjectInfo value) {
    detail::validateMetadataKey(key);
    if ((key == "author" || key == "remarks") && !std::holds_alternative<std::string>(value)) {
        throw std::invalid_argument("Author and remarks require text");
    }
    const auto it = data_.metadata.find(key);
    if (it == data_.metadata.end() || it->second != value) {
        data_.metadata.insert_or_assign(key, std::move(value));
        removedKeys_.erase(key);
        dirty_ = true;
    }
}

void VIProjectRuntime::removeMetadata(const std::string& key) {
    detail::validateMetadataKey(key);
    if (data_.metadata.count(key)) {
        removedKeys_.insert(key);
        data_.metadata.erase(key);
        dirty_ = true;
    }
}

std::string VIProjectRuntime::createTask(std::string name) {
    auto& records = data_.tasks;
    if (name.empty()) throw std::invalid_argument("Empty task name");
    auto id = detail::newUuid();
    while (tasks_.count(id)) id = detail::newUuid();
    records.push_back({id, std::move(name)});
    try {
        tasks_.try_emplace(id, id).first->second.projectVariables_ = &variables_;
        tasks_.at(id).setLogger(logger_);
        attachNodes(id, {});
    } catch (...) {
        tasks_.erase(id);
        records.pop_back();
        throw;
    }
    dirty_ = true;
    return id;
}

void VIProjectRuntime::removeTask(std::string_view id) {
    auto it = requireTaskRecord(data_, id);
    auto runtime = tasks_.find(it->id);
    runtime->second.release();
    tasks_.erase(runtime);
    data_.tasks.erase(it);
    dirty_ = true;
}

void VIProjectRuntime::moveTask(std::string_view id, std::size_t index) {
    auto& tasks = data_.tasks;
    auto from = requireTaskRecord(data_, id);
    if (index >= tasks.size()) {
        throw std::out_of_range("Task index out of range");
    }
    auto to = tasks.begin() + index;
    if (from != to) {
        if (from < to) {
            std::rotate(from, from + 1, to + 1);
        } else {
            std::rotate(to, from, from + 1);
        }
        dirty_ = true;
    }
}

void VIProjectRuntime::setTaskSelected(std::string_view id, bool selected) {
    auto it = requireTaskRecord(data_, id);
    if (it->selected != selected) {
        it->selected = selected;
        dirty_ = true;
    }
}

VITask& VIProjectRuntime::task(std::string_view id) {
    const auto found = tasks_.find(std::string(id));
    if (found == tasks_.end()) {
        throw std::out_of_range("task not found");
    }
    return found->second;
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
    runner.start([this] {
        // 启动后不能再读变量载荷，先保留本轮开始前已有的修改。
        dirty_ = hasUnsavedChanges();
        return selectedTasks();
    }, loop);
}
}
