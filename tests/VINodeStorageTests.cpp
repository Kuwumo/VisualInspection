// 修改时间：2026-12-17

#include "VICore/VIProjectManager.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace vi::core;
namespace fs = std::filesystem;

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

template <typename Error, typename F>
std::string expectError(F action) {
    try {
        action();
    } catch (const Error& error) {
        return error.what();
    }
    throw std::runtime_error("Missing expected exception");
}

struct TestFile {
    fs::path directory = fs::temp_directory_path() /
        ("vi-nodes-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path path = directory / "nodes.vipro";

    TestFile() { check(fs::create_directory(directory), "Cannot create test directory"); }
    ~TestFile() {
        std::error_code error;
        fs::remove_all(directory, error);
    }
};

using Runs = std::vector<std::string>;
Runs runs;
int live = 0;
int initialized = 0;

struct Probe : VINode {
    explicit Probe(const char* kind) : kind(kind) { ++live; }
    ~Probe() override { --live; }
    void initialize() override { ++initialized; }
    void preProcess() override {}
    void run() override {
        const auto& args = *getNodeArg();
        runs.push_back(std::string(kind) + ":" + args.id + ":" + args.name);
    }
    void stop() override {}
    void postProcess() override {}
    void release() override { --initialized; }
    const char* kind;
};

VINode* basic() { return new Probe("basic"); }
VINode* plugin() { return new Probe("plugin"); }
VINode* failed() { return nullptr; }
void destroy(VINode* node) { delete node; }

VINodeArgs args(const char* id, const char* name = "") {
    VINodeArgs result;
    result.id = id;
    result.name = name;
    return result;
}

void saveNodes(const fs::path& path) {
    VIProjectManager manager;
    manager.createProject("Inspection");
    auto& project = manager.requireProject();
    const auto readyId = project.createTask("ready");
    const auto temporaryId = project.createTask("temporary");
    const auto inspectId = project.createTask("inspect");
    auto& task = project.task(inspectId);
    // 让已绑定的模型记录发生移动，后续节点操作仍须按任务 ID 找到原任务。
    project.removeTask(temporaryId);
    project.task(readyId).createNode(args("a", "first"), basic, destroy, "test.basic");
    manager.saveProject(path);

    const auto& first = task.createNode(args("a", "old"), basic, destroy, "test.basic");
    check(manager.hasUnsavedChanges(), "Create must mark dirty");
    task.createNode(args("b"), basic, destroy, "test.basic");
    task.createNode(args("filter", "original"), plugin, destroy, "test.plugin");
    task.createNode(args("extra"), plugin, destroy, "test.plugin");
    task.createNode(args("discard"), basic, destroy, "test.basic");
    manager.saveProject();
    task.removeNode("discard");
    check(manager.hasUnsavedChanges() && live == 5 && initialized == 5, "Remove and release");
    manager.saveProject();
    task.renameNode("a", "renamed");
    check(manager.hasUnsavedChanges() && first.getNodeArg()->name == "renamed", "Rename live node");
    manager.saveProject();
    task.moveNode("filter", 1);
    check(manager.hasUnsavedChanges(), "Move must mark dirty");
    manager.saveProject();

    task.moveNode("filter", 1);
    task.renameNode("a", "renamed");
    expectError<std::out_of_range>([&] { task.moveNode("a", task.nodeCount()); });
    expectError<std::runtime_error>([&] { task.createNode(args("bad"), failed, destroy, "test.bad"); });
    check(!manager.hasUnsavedChanges() && task.nodeCount() == 4, "Failed or unchanged edit");
    VITaskRunner runner;
    project.run(runner, false);
    check(runs == Runs{"basic:a:first", "basic:a:renamed", "plugin:filter:original", "basic:b:",
                       "plugin:extra:"}, "Live order and names");
    runs.clear();

    task.createNode(args("unkeyed"), basic, destroy);
    check(project.data().tasks.at(1).nodes.at(4).typeKey.empty(), "Do not infer a type key");
    expectError<std::exception>([&] { manager.saveProject(); });
    check(manager.hasUnsavedChanges() && task.nodeCount() == 5, "Reject save without type key");
    manager.closeProject(true);
}

void failedOpen(const fs::path& path) {
    VIProjectManager manager;
    manager.registerNodeType("test.basic", basic, destroy);
    manager.registerNodeType("test.plugin", failed, destroy);
    manager.createProject("Original");
    const auto original = manager.currentProjectId();
    expectError<std::runtime_error>([&] { manager.openProject(path); });
    check(manager.currentProjectId() == original && manager.projectIds().size() == 1 &&
          live == 0 && initialized == 0, "Factory failure must unwind only the new project");
}

void missingFactories(const fs::path& path) {
    VIProjectManager manager;
    manager.registerNodeType("test.basic", basic, destroy);
    manager.openProject(path);
    auto& project = manager.requireProject();
    auto& task = project.task(project.data().tasks.at(1).id);
    const auto& nodes = project.data().tasks.at(1).nodes;
    check(!manager.hasUnsavedChanges() && task.nodeCount() == 4 && nodes.size() == 4 &&
          nodes[0].id == "a" && nodes[1].id == "filter" && nodes[2].id == "b" &&
          nodes[3].id == "extra" && nodes[1].name == "original" && live == 3,
          "Reopen mixed order with placeholders and no unkeyed node");
    const auto warnings = task.missingNodeWarnings();
    check(warnings.size() == 2 && warnings[0].find(project.data().tasks.at(1).id) != std::string::npos &&
          warnings[0].find("filter") != std::string::npos &&
          warnings[0].find("test.plugin") != std::string::npos &&
          warnings[1].find("extra") != std::string::npos, "Missing factory diagnostics");
    expectError<std::invalid_argument>([&] {
        task.createNode(args("filter"), basic, destroy, "test.basic");
    });
    expectError<std::logic_error>([&] { task.bindInput("filter", 0, nullptr); });
    VITaskRunner runner;
    for (bool loop : {false, true}) {
        auto message = expectError<std::logic_error>([&] { project.run(runner, loop); });
        check(message == warnings.front() && runs.empty() && !project.isRunning() &&
              !runner.isRunning() && !manager.hasUnsavedChanges(), "Reject before running any task");
    }
    expectError<std::logic_error>([&] {
        runner.start([&] { return std::vector<VITask*>{&task}; }, false);
    });
    project.setTaskSelected(project.data().tasks.at(1).id, false);
    project.run(runner, false);
    check(runs == Runs{"basic:a:first"}, "Unaffected task must still run");
    runs.clear();
    project.setTaskSelected(project.data().tasks.at(1).id, true);
    manager.saveProject();

    task.renameNode("filter", "restored");
    check(manager.hasUnsavedChanges(), "Rename placeholder");
    manager.saveProject();
    task.moveNode("filter", 3);
    check(manager.hasUnsavedChanges() &&
          task.missingNodeWarnings() == std::vector<std::string>{warnings[1], warnings[0]},
          "Move placeholder and reorder diagnostics");
    manager.saveProject();
    task.removeNode("extra");
    check(manager.hasUnsavedChanges() && task.missingNodeWarnings().size() == 1, "Remove placeholder");
    task.moveNode("b", 0);
    manager.saveProject();

    task.removeNode("filter");
    check(task.missingNodeWarnings().empty(), "Clear final missing factory");
    project.run(runner, false);
    check(runs == Runs{"basic:a:first", "basic:b:", "basic:a:renamed"}, "Recover without reopening");
    runs.clear();
    manager.closeProject(true);
}

void allFactories(const fs::path& path) {
    VIProjectManager manager;
    manager.registerNodeType("test.basic", basic, destroy);
    manager.registerNodeType("test.plugin", plugin, destroy);
    manager.openProject(path);
    auto& project = manager.requireProject();
    const auto& nodes = project.data().tasks.at(1).nodes;
    check(!manager.hasUnsavedChanges() && project.task(project.data().tasks.at(1).id).missingNodeWarnings().empty() &&
          nodes.size() == 3 && nodes[0].id == "b" && nodes[1].id == "a" &&
          nodes[2].id == "filter" && nodes[2].typeKey == "test.plugin" && nodes[2].name == "restored",
          "Resaved placeholder definition and order");
    VITaskRunner runner;
    project.run(runner, false);
    check(runs == Runs{"basic:a:first", "basic:b:", "basic:a:renamed", "plugin:filter:restored"},
          "Restore and execute the registered implementation");
    manager.closeProject();
}
}

int main() {
    try {
        TestFile file;
        saveNodes(file.path);
        failedOpen(file.path);
        missingFactories(file.path);
        allFactories(file.path);
        check(live == 0 && initialized == 0, "Release and destroy restored nodes");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
