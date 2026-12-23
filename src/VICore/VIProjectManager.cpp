// 作者：YJ
// 修改时间：2026-12-14

#include "VIProjectManager.h"
#include "VIProjectStorage.h"

#include <stdexcept>
#include <utility>

namespace vi::core {
namespace {
std::filesystem::path fullPath(const std::filesystem::path& path) {
    if (path.filename().empty()) {
        throw std::invalid_argument("A project file path is required");
    }
    return std::filesystem::absolute(path).lexically_normal();
}
}

VIProjectManager::Entry::Entry(VIProjectSnapshot data, std::filesystem::path source,
                               const VITask::Factories& factories)
    : path(std::move(source)), runtime(std::move(data), path.empty(), factories) {}

void VIProjectManager::setLogger(vi::log::VILogger* logger) noexcept {
    logger_ = logger;
    for (auto& pair : projects_) {
        pair.second.runtime.setLogger(logger);
    }
}

std::vector<std::string> VIProjectManager::nodeTypes() const {
    std::vector<std::string> keys;
    keys.reserve(factories_.size());
    for (const auto& pair : factories_) {
        keys.push_back(pair.first);
    }
    return keys;
}

const std::filesystem::path& VIProjectManager::path(VIProjectId id) const {
    const auto it = projects_.find(id);
    if (it == projects_.end()) {
        throw std::out_of_range("Project ID not found");
    }
    return it->second.path;
}

void VIProjectManager::registerNodeType(std::string typeKey, VITask::CreateNode create,
                                        VITask::DestroyNode destroy) {
    if (typeKey.empty() || !create || !destroy ||
        !factories_.emplace(std::move(typeKey), VITask::Factory{create, destroy}).second) {
        throw std::invalid_argument("Expected a unique node type and a factory/destructor pair");
    }
}

VIProjectId VIProjectManager::findByPath(const std::filesystem::path& path) const {
    for (const auto& [id, entry] : projects_) {
        std::error_code error;
        if (!entry.path.empty() && (entry.path == path ||
            std::filesystem::equivalent(entry.path, path, error))) {
            return id;
        }
    }
    return 0;
}

void VIProjectManager::activateNew(VIProjectSnapshot data, std::filesystem::path path, const VITask::Factories* allowed) {
    // 文件读取和运行时构造均成功后才切换，原有工程保持原状。
    auto& entry = projects_.try_emplace(nextId_, std::move(data), std::move(path), allowed ? *allowed : factories_).first->second;
    entry.runtime.setLogger(logger_);
    current_ = nextId_++;
}

void VIProjectManager::createProject(std::string name) {
    detail::validateProjectName(name);
    VIProjectSnapshot snapshot;
    snapshot.project.name = std::move(name);
    snapshot.project.identity = {detail::newUuid(), detail::utcNow(), std::nullopt};
    activateNew(std::move(snapshot), {});
}

void VIProjectManager::openProject(const std::filesystem::path& path, ResolveFactory resolve) {
    auto source = fullPath(path);
    if (auto id = findByPath(source)) {
        switchProject(id);
        return;
    }
    auto data = detail::readProject(source);
    VITask::Factories available;
    if (resolve) {
        for (const auto& task : data.project.tasks) {
            for (const auto& node : task.nodes) {
                if (!available.count(node.typeKey))
                    available.emplace(node.typeKey, resolve(node.typeKey));
            }
        }
    }
    activateNew(std::move(data), std::move(source), resolve ? &available : nullptr);
}

void VIProjectManager::switchProject(VIProjectId id) {
    if (!projects_.count(id)) {
        throw std::out_of_range("Project ID not found");
    }
    current_ = id;
}

void VIProjectManager::closeProject(bool discardUnsavedChanges) {
    if (current_ && currentEntry().runtime.isRunning()) {
        throw std::logic_error("Cannot close a running project");
    }
    if (!discardUnsavedChanges && hasUnsavedChanges()) {
        throw std::logic_error("The current project has unsaved changes");
    }
    if (current_) {
        auto closing = projects_.extract(current_);
        current_ = projects_.empty() ? 0 : projects_.rbegin()->first;
    }
}

void VIProjectManager::saveProject() {
    const auto& path = currentEntry().path;
    if (path.empty()) {
        throw std::logic_error("Specify a path for the first project save");
    }
    saveProject(path);
}

void VIProjectManager::saveProject(const std::filesystem::path& path, bool overwrite) {
    auto& entry = currentEntry();
    auto destination = fullPath(path);
    const auto id = findByPath(destination);
    if (id && id != current_) {
        throw std::logic_error("Destination is open in another project");
    }
    const bool inPlace = id == current_;
    if (inPlace) {
        // 保留当前工程路径，避免等价路径改变后续相对输出目录。
        destination = entry.path;
    } else if (!overwrite && std::filesystem::exists(destination)) {
        throw std::filesystem::filesystem_error("Project destination already exists", destination,
                                                std::make_error_code(std::errc::file_exists));
    }
    auto snapshot = entry.runtime.snapshot();
    auto& identity = snapshot.project.identity;
    identity.updatedAt = detail::utcNow();
    if (!entry.path.empty() && !inPlace) {
        identity.uid = detail::newUuid();
        identity.createdAt = identity.updatedAt;
    }
    detail::writeProject(destination, snapshot, !inPlace, entry.runtime.removedKeys_);
    entry.runtime.data_.identity = std::move(identity);
    entry.path = std::move(destination);
    entry.runtime.markSaved(std::move(snapshot.variables));
}

std::vector<VIProjectId> VIProjectManager::projectIds() const {
    std::vector<VIProjectId> ids;
    ids.reserve(projects_.size());
    for (const auto& pair : projects_) {
        ids.push_back(pair.first);
    }
    return ids;
}

const VIProject* VIProjectManager::project(VIProjectId id) const noexcept {
    const auto it = projects_.find(id);
    return it == projects_.end() ? nullptr : &it->second.runtime.data();
}

const std::filesystem::path& VIProjectManager::currentPath() const noexcept {
    static const std::filesystem::path empty;
    return current_ ? projects_.at(current_).path : empty;
}

bool VIProjectManager::hasUnsavedChanges() const noexcept {
    return current_ && projects_.at(current_).runtime.hasUnsavedChanges();
}

VIProjectManager::Entry& VIProjectManager::currentEntry() {
    if (!current_) {
        throw std::logic_error("No current project");
    }
    return projects_.at(current_);
}

VIProjectRuntime& VIProjectManager::requireProject() {
    return currentEntry().runtime;
}
}
