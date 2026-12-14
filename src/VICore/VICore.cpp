// 作者：YJ
// 修改时间：2026-12-08

#include "VICore.h"
#include "VIProjectManager.h"
#include "VITask.h"

namespace vi::core {
struct VICore::Impl {
    VIProjectManager project;
    VITask task;
};

VICore::VICore() : impl_(new Impl) {}

VICore::~VICore() {
    delete impl_;
}

const char* VICore::version() noexcept {
    return VISUALINSPECTION_CORE_VERSION;
}

void VICore::createProject(std::string name) {
    impl_->project.createProject(std::move(name));
}

void VICore::openProject(const std::filesystem::path& path) {
    impl_->project.openProject(path);
}

void VICore::closeProject(bool discardUnsavedChanges) {
    impl_->project.closeProject(discardUnsavedChanges);
}

void VICore::renameProject(std::string name) {
    impl_->project.renameProject(std::move(name));
}

void VICore::addProjectNode(VIProjectNode node) {
    impl_->project.addNode(std::move(node));
}

void VICore::updateProjectNode(VIProjectNode node) {
    impl_->project.updateNode(std::move(node));
}

void VICore::removeProjectNode(std::string_view id) {
    impl_->project.removeNode(id);
}

void VICore::saveProject() {
    impl_->project.saveProject();
}

void VICore::saveProject(const std::filesystem::path& path) {
    impl_->project.saveProject(path);
}

const VIProject* VICore::currentProject() const noexcept {
    return impl_->project.currentProject();
}

const std::filesystem::path& VICore::currentPath() const noexcept {
    return impl_->project.currentPath();
}

bool VICore::hasUnsavedChanges() const noexcept {
    return impl_->project.hasUnsavedChanges();
}

const VINode& VICore::createNode(VINodeArgs args, CreateNode create, DestroyNode destroy) {
    return impl_->task.createNode(std::move(args), create, destroy);
}

void VICore::removeNode(std::string_view id) {
    impl_->task.removeNode(id);
}

std::size_t VICore::nodeCount() const noexcept {
    return impl_->task.nodeCount();
}

void VICore::bindInput(std::string_view id, std::size_t index, VIVariant* variable) {
    impl_->task.bindInput(id, index, variable);
}

void VICore::bindOutput(std::string_view id, std::size_t index, VIVariant* variable) {
    impl_->task.bindOutput(id, index, variable);
}

void VICore::initialize() {
    impl_->task.initialize();
}

void VICore::release() {
    impl_->task.release();
}

void VICore::runOnce() {
    impl_->task.runOnce();
}

void VICore::startLoop() {
    impl_->task.startLoop();
}

bool VICore::isRunning() const {
    return impl_->task.isRunning();
}

void VICore::stop() {
    impl_->task.stop();
}

void VICore::wait() {
    impl_->task.wait();
}
}
