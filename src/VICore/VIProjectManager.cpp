// 作者：YJ
// 修改时间：2026-12-08

#include "VIProjectManager.h"
#include "VIProjectStorage.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace vi::core {
namespace {
auto findNode(VIProject& project, std::string_view id) {
    return std::find_if(project.nodes.begin(), project.nodes.end(),
                        [id](const VIProjectNode& node) { return node.id == id; });
}

std::filesystem::path fullPath(const std::filesystem::path& path) {
    if (path.filename().empty()) {
        throw std::invalid_argument("A project file path is required");
    }
    return std::filesystem::absolute(path);
}

}

void VIProjectManager::createProject(std::string name) {
    requireCleanProject();
    detail::validateProjectName(name);
    project_ = VIProject{std::move(name), {}};
    path_.clear();
    dirty_ = true;
}

void VIProjectManager::openProject(const std::filesystem::path& path) {
    requireCleanProject();
    auto source = fullPath(path);
    auto project = detail::readProject(source);
    // 通过全部校验后再替换当前工程，打开失败时保留原工程。
    project_ = std::move(project);
    path_ = std::move(source);
    dirty_ = false;
}

void VIProjectManager::closeProject(bool discardUnsavedChanges) {
    if (!discardUnsavedChanges) {
        requireCleanProject();
    }
    project_.reset();
    path_.clear();
    dirty_ = false;
}

void VIProjectManager::renameProject(std::string name) {
    auto& project = requireProject();
    detail::validateProjectName(name);
    if (project.name != name) {
        project.name = std::move(name);
        dirty_ = true;
    }
}

void VIProjectManager::addNode(VIProjectNode node) {
    auto& project = requireProject();
    detail::validateNode(node);
    if (findNode(project, node.id) != project.nodes.end()) {
        throw std::invalid_argument("Project node ID already exists");
    }
    project.nodes.push_back(std::move(node));
    dirty_ = true;
}

void VIProjectManager::updateNode(VIProjectNode node) {
    auto& project = requireProject();
    detail::validateNode(node);
    const auto current = findNode(project, node.id);
    if (current == project.nodes.end()) {
        throw std::out_of_range("Project node ID not found");
    }
    if (current->name != node.name || current->type != node.type) {
        *current = std::move(node);
        dirty_ = true;
    }
}

void VIProjectManager::removeNode(std::string_view id) {
    auto& project = requireProject();
    const auto current = findNode(project, id);
    if (current == project.nodes.end()) {
        throw std::out_of_range("Project node ID not found");
    }
    project.nodes.erase(current);
    dirty_ = true;
}

void VIProjectManager::saveProject() {
    requireProject();
    if (path_.empty()) {
        throw std::logic_error("Specify a path for the first project save");
    }
    saveProject(path_);
}

void VIProjectManager::saveProject(const std::filesystem::path& path) {
    const auto& project = requireProject();
    auto destination = fullPath(path);
    detail::writeProject(destination, project);
    path_ = std::move(destination);
    dirty_ = false;
}

const VIProject* VIProjectManager::currentProject() const noexcept {
    return project_ ? &*project_ : nullptr;
}

const std::filesystem::path& VIProjectManager::currentPath() const noexcept {
    return path_;
}

bool VIProjectManager::hasUnsavedChanges() const noexcept {
    return dirty_;
}

VIProject& VIProjectManager::requireProject() {
    if (!project_) {
        throw std::logic_error("No current project");
    }
    return *project_;
}

void VIProjectManager::requireCleanProject() const {
    if (dirty_) {
        throw std::logic_error("The current project has unsaved changes");
    }
}
}
