// 作者：YJ
// 修改时间：2026-12-14

#include "VICore/VIProjectManager.h"

#include <chrono>
#include <functional>
#include <thread>
#include <future>
#include <iostream>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using namespace vi::core;
using Events = std::vector<std::string>;

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

template <typename Error, typename F>
void expectError(F action) {
    try {
        action();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error("Missing expected exception");
}

struct Context {
    Events& events;
    std::function<void(VINode&)> run;
    std::function<void()> stop;
    bool failInit = false;
    bool failPre = false;
    bool failPost = false;
    bool failRelease = false;
    std::function<void()> pre;
};

VINodeArgs args(const char* id, Context& context) {
    VINodeArgs result;
    result.name = result.id = id;
    result.userContext = &context;
    return result;
}

class Probe : public VINode {
    Context& context() {
        return *static_cast<Context*>(getNodeArg()->userContext);
    }
    void record(const char* event) {
        context().events.push_back(getNodeArg()->id + event);
    }

public:
    void initialize() override {
        record(".init");
        if (context().failInit) {
            throw std::runtime_error("init");
        }
    }
    void preProcess() override {
        record(".pre");
        if (context().failPre) {
            throw std::runtime_error("pre");
        }
        if (context().pre) {
            context().pre();
        }
    }
    void run() override {
        record(".run");
        if (context().run) {
            context().run(*this);
        }
    }
    void stop() override {
        record(".stop");
        if (context().stop) {
            context().stop();
        }
    }
    void postProcess() override {
        record(".post");
        if (context().failPost) {
            throw std::runtime_error("post");
        }
    }
    void release() override {
        record(".release");
        if (context().failRelease) {
            throw std::runtime_error("release");
        }
    }
};

const VINode& createProbe(VITask& task, VINodeArgs arguments) {
    return task.createNode(std::move(arguments), []() -> VINode* { return new Probe; },
                           [](VINode* node) { delete node; });
}

void start(VITaskRunner& runner, VITask& task, bool loop) {
    runner.start([&] { return std::vector<VITask*>{&task}; }, loop);
}

void projectTasks() {
    Events events;
    Context producer{events}, consumer{events};
    VIProjectManager manager;
    VITaskRunner runner;
    expectError<std::logic_error>([&] { manager.requireProject().createTask("source"); });
    manager.createProject("Inspection");
    auto& project = manager.requireProject();
    auto& count = dynamic_cast<VIBasicVariant<std::int32_t>&>(
        project.variables().create("count", VITypeId::Int32));
    const auto sourceId = project.createTask("source");
    project.createTask("empty");
    const auto checkId = project.createTask("check");
    const auto duplicate = project.createTask("source");
    check(duplicate != sourceId && sourceId.size() == 36 && sourceId[14] == '4', "Distinct task UUIDs");
    expectError<std::out_of_range>([&] { project.task("source"); });
    project.removeTask(duplicate);
    expectError<std::invalid_argument>([&] { project.createTask(""); });
    expectError<std::out_of_range>([&] { project.setTaskSelected("unknown", true); });
    const auto& output = createProbe(project.task(sourceId), args("n", producer));
    const auto& input = createProbe(project.task(checkId), args("n", consumer));
    auto* original = input.getInput(255);
    project.task(sourceId).bindOutput("n", 0, &count);
    project.task(checkId).bindInput("n", 255, &count);
    check(output.getOutput(0) == &count && input.getInput(255) == &count, "Shared variable");
    int reads = 0;
    producer.run = [&](VINode& node) {
        ++*static_cast<std::int32_t*>(node.getOutput(0)->data);
    };
    consumer.run = [&](VINode& node) {
        check(*static_cast<std::int32_t*>(node.getInput(255)->data) == ++reads, "Task order");
    };
    project.run(runner, false);
    check(reads == 1 && count.value == 1, "Default selection");
    project.setTaskSelected(sourceId, false);
    project.setTaskSelected(checkId, false);
    events.clear();
    project.run(runner, false);
    check(events.empty(), "No selected nodes");
    expectError<std::logic_error>([&] { project.run(runner, true); });
    project.setTaskSelected(sourceId, true);
    project.run(runner, false);
    check(count.value == 2 && reads == 1, "Skip unselected task");
    start(runner, project.task(checkId), false);
    check(reads == 2, "Explicit execution of one task");
    project.setTaskSelected(checkId, true);
    auto consume = consumer.run;
    consumer.run = [&](VINode& node) {
        consume(node);
        if (reads == 5) {
            runner.stop();
        }
    };
    project.run(runner, true);
    runner.wait();
    check(count.value == 5 && reads == 5 && !runner.isRunning(), "Loop whole project");
    producer.run = [](VINode&) { throw std::runtime_error("source failure"); };
    project.run(runner, true);
    expectError<std::runtime_error>([&] { runner.wait(); });
    check(reads == 5 && events.back() == "n.post", "Project failure must finish cleanup");
    project.task(checkId).bindInput("n", 255, nullptr);
    check(input.getInput(255) == original, "Restore task default");
    project.removeTask(sourceId);
    check(events.back() == "n.release" && project.task(checkId).nodeCount() == 1, "Task removal");
    expectError<std::out_of_range>([&] { project.task(sourceId).nodeCount(); });
    project.task(checkId).removeNode("n");
    check(project.task(checkId).nodeCount() == 0, "Remove named task node");
}

void independentProjects() {
    Events leftEvents, rightEvents;
    Context left{leftEvents}, right{rightEvents};
    VIProjectManager manager;
    VITaskRunner runner;
    check(!manager.currentProjectId() && manager.projectIds().empty(), "Empty project collection");
    auto makeProject = [&](Context& context) {
        context.run = [](VINode& node) {
            ++*static_cast<std::int32_t*>(node.getOutput(0)->data);
        };
        manager.createProject("Same name");
        auto& project = manager.requireProject();
        auto& value = dynamic_cast<VIBasicVariant<std::int32_t>&>(
            project.variables().create("count", VITypeId::Int32));
        const auto taskId = project.createTask("task");
        createProbe(project.task(taskId), args("node", context));
        project.task(taskId).bindOutput("node", 0, &value);
        return &value;
    };
    const auto* a = makeProject(left);
    const auto first = manager.currentProjectId();
    const auto* original = manager.currentProject();
    manager.requireProject().setTaskSelected(manager.currentProject()->tasks.at(0).id, false);
    const auto* b = makeProject(right);
    const auto second = manager.currentProjectId();
    check(first && second && first != second &&
          manager.projectIds() == std::vector<VIProjectId>{first, second}, "Stable project IDs");
    check(manager.project(first) == original && !original->tasks.at(0).selected &&
          manager.project(second)->tasks.at(0).selected, "Separate task selection");
    manager.requireProject().run(runner, false);
    manager.switchProject(first);
    manager.requireProject().run(runner, false);
    check(a->value == 0 && b->value == 1, "Unselected task stayed disabled");
    manager.requireProject().setTaskSelected(manager.currentProject()->tasks.at(0).id, true);
    manager.requireProject().run(runner, false);
    check(a->value == 1 && b->value == 1, "Binding survived switching");
    manager.requireProject().rename("Renamed");
    expectError<std::logic_error>([&] { manager.closeProject(); });
    check(manager.currentProjectId() == first && manager.hasUnsavedChanges(), "Preserve dirty project");
    manager.closeProject(true);
    check(manager.currentProjectId() == second && !manager.project(first) &&
          leftEvents.back() == "node.release" && rightEvents.back() == "node.post",
          "Close releases only one project");
    expectError<std::out_of_range>([&] { manager.switchProject(first); });
    manager.requireProject().run(runner, false);
    check(b->value == 2 && manager.requireProject().task(manager.currentProject()->tasks.at(0).id).nodeCount() == 1, "Surviving project still runnable");
    manager.closeProject(true);
    check(!manager.currentProject() && manager.projectIds().empty() && !manager.currentProjectId(),
          "Closing final project clears current selection");
}

void stopProject() {
    Events events;
    Context first{events}, second{events};
    std::promise<void> entered, stopped;
    auto signal = stopped.get_future();
    first.run = [&](VINode&) {
        entered.set_value();
        signal.wait();
    };
    first.stop = [&] { stopped.set_value(); };
    VIProjectManager manager;
    VITaskRunner runner;
    manager.createProject("Inspection");
    auto& project = manager.requireProject();
    const auto firstId = project.createTask("first");
    const auto secondId = project.createTask("second");
    createProbe(project.task(firstId), args("a", first));
    createProbe(project.task(secondId), args("b", second));
    project.run(runner, true);
    entered.get_future().wait();
    expectError<std::logic_error>([&] { VITaskRunner::Edit edit(runner); });
    expectError<std::logic_error>([&] { project.run(runner, false); });
    runner.stop();
    check(events == Events{"a.init", "b.init", "a.pre", "a.run", "a.stop", "a.post"},
          "Stop must await cleanup and skip later tasks");
    manager.closeProject(true);
    check(events.size() == 8, "Close must release both tasks");
}

void bindings() {
    Events events;
    Context context{events};
    VITask task;
    auto& value = dynamic_cast<VIBasicVariant<std::int32_t>&>(
        task.variables().create("count", VITypeId::Int32, std::int32_t{7}));
    VITaskRunner runner;
    const auto& a = createProbe(task, args("a", context));
    auto* original = a.getOutput(255);
    const auto& b = createProbe(task, args("b", context));
    std::set<const VIVariant*> seen;
    for (const auto* node : {&a, &b}) {
        for (std::size_t i = 0; i < 256; ++i) {
            for (auto* variable : {node->getInput(i), static_cast<const VIVariant*>(node->getOutput(i))}) {
                check(variable && variable->type() == VITypeId::Unknown &&
                      !variable->data && !variable->parent && variable->byte_length() == 0,
                      "Expected empty Unknown variable");
                check(seen.insert(variable).second, "Shared default variable");
            }
        }
    }
    expectError<std::invalid_argument>([&] { createProbe(task, args("a", context)); });
    expectError<std::out_of_range>([&] { task.bindInput("a", 256, &value); });
    expectError<std::out_of_range>([&] { task.removeNode("missing"); });
    check(events == Events{"a.init", "b.init"}, "Initialize on creation");
    auto* input = b.getInput(0);
    task.bindOutput("a", 255, &value);
    task.bindInput("b", 0, &value);
    context.run = [&](VINode& node) {
        if (&node == &a) {
            check(node.getOutput(255) == &value, "Output address");
            ++*static_cast<std::int32_t*>(node.getOutput(255)->data);
        } else {
            check(node.getInput(0) == &value && value.value == 8, "Input address and order");
        }
    };
    start(runner, task, false);
    check(events == Events{"a.init", "b.init", "a.pre", "a.run", "a.stop", "a.post",
                           "b.pre", "b.run", "b.stop", "b.post"}, "Lifecycle order");
    task.bindOutput("a", 255, nullptr);
    check(a.getOutput(255) == original && events.back() == "b.post", "Restore output");
    task.removeNode("a");
    check(task.nodeCount() == 1 && b.getInput(0) == &value && events.back() == "a.release",
          "Release only the removed node");
    task.bindInput("b", 0, nullptr);
    check(b.getInput(0) == input && events.back() == "a.release", "Restore input");
}

void retryInitialization() {
    Events events;
    Context first{events}, second{events};
    VITask task;
    VITaskRunner runner;
    second.failInit = true;
    createProbe(task, args("a", first));
    createProbe(task, args("b", second));
    check(events == Events{"a.init", "b.init"} && task.nodeCount() == 2, "Keep pending node");
    events.clear();
    expectError<std::runtime_error>([&] { start(runner, task, false); });
    check(events == Events{"a.pre", "a.run", "a.stop", "a.post", "b.init"},
          "Retry at the pending node and skip its preProcess on failure");
    events.clear();
    second.failInit = false;
    int rounds = 0;
    second.run = [&](VINode&) {
        if (++rounds == 2) {
            runner.stop();
        }
    };
    start(runner, task, true);
    runner.wait();
    check(events == Events{"a.pre", "a.run", "a.stop", "a.post",
                           "b.init", "b.pre", "b.run", "b.stop", "b.post",
                           "a.pre", "a.run", "a.stop", "a.post",
                           "b.pre", "b.run", "b.stop", "b.post"},
          "Retry once and reuse successful initialization across rounds");
    second.failInit = true;
    events.clear();
    createProbe(task, args("pending", second));
    task.removeNode("pending");
    check(events == Events{"pending.init", "pending.release"}, "Release pending node on removal");
}

void errorsAndCleanup() {
    Events events;
    Context first{events}, second{events};
    VITask task;
    VITaskRunner runner;
    createProbe(task, args("a", first));
    task.createNode(args("b", second), []() -> VINode* { return new Probe; }, [](VINode* node) {
        static_cast<Context*>(node->getNodeArg()->userContext)->events.push_back("b.destroy");
        delete node;
    });
    task.initialize();
    check(events == Events{"a.init", "b.init"}, "Skip already initialized nodes");
    first.failPre = true;
    expectError<std::runtime_error>([&] { start(runner, task, false); });
    check(events.back() == "a.pre", "Failed preProcess must skip run and postProcess");
    first.failPre = false;
    first.run = [](VINode&) { throw std::range_error("run"); };
    first.failPost = true;
    start(runner, task, true);
    expectError<std::range_error>([&] { runner.wait(); });
    check(!runner.isRunning() && events[events.size() - 2] == "a.stop" &&
          events.back() == "a.post", "Cleanup after run error");
    first.failPost = false;
    first.run = {};
    first.stop = [] { throw std::runtime_error("stop"); };
    events.clear();
    expectError<std::runtime_error>([&] { start(runner, task, false); });
    check(events == Events{"a.pre", "a.run", "a.stop", "a.post"}, "Cleanup after stop error");
    first.stop = {};
    start(runner, task, false);
    events.clear();
    second.failRelease = true;
    expectError<std::runtime_error>([&] { task.release(); });
    check(events == Events{"b.release", "a.release"}, "Release all in reverse order");
    second.failRelease = false;
    task.initialize();
    task.removeNode("b");
    check(events[events.size() - 2] == "b.release" && events.back() == "b.destroy",
          "Release before module destruction");
}

void cooperativeStop(bool loop) {
    Events events;
    Context context{events};
    std::promise<void> entered, stopped;
    auto signal = stopped.get_future();
    int runs = 0;
    int stops = 0;
    const int target = loop ? 3 : 1;
    context.run = [&](VINode&) {
        if (++runs == target) {
            entered.set_value();
            signal.wait();
        }
    };
    context.stop = [&] {
        if (++stops == target) {
            stopped.set_value();
        }
    };
    VITask task;
    VITaskRunner runner;
    createProbe(task, args("a", context));
    std::future<void> once;
    if (loop) {
        start(runner, task, true);
    } else {
        once = std::async(std::launch::async, [&] { start(runner, task, false); });
    }
    entered.get_future().wait();
    check(runner.isRunning(), "Expected active task");
    expectError<std::logic_error>([&] { VITaskRunner::Edit edit(runner); });
    expectError<std::logic_error>([&] { start(runner, task, true); });
    runner.stop();
    if (once.valid()) {
        once.get();
    }
    check(!runner.isRunning() && events.back() == "a.post" && runs == target && stops == target,
          "Stop must await cleanup");
    runner.stop();
    context.run = [&](VINode&) { runner.stop(); };
    start(runner, task, true);
    runner.wait();
    check(events.back() == "a.post" && stops == target + 1, "Stop from worker");
}

void stopDuringPreProcess() {
    Events events;
    Context context{events};
    VITask task;
    VITaskRunner runner;
    context.pre = [&] { runner.stop(); };
    createProbe(task, args("a", context));
    createProbe(task, args("b", context));
    task.initialize();
    start(runner, task, false);
    check(events == Events{"a.init", "b.init", "a.pre", "a.post"},
          "Stop during preProcess must clean up and skip later nodes");
}

void serviceStopFailure() {
    Events events;
    Context context{events};
    std::promise<void> entered, release;
    auto signal = release.get_future();
    context.run = [&](VINode&) {
        entered.set_value();
        signal.wait_for(std::chrono::seconds(5));
    };
    context.stop = [] { throw std::runtime_error("stop failed"); };
    VITask task;
    VITaskRunner runner;
    createProbe(task, args("a", context));
    task.initialize();
    const auto select = [&] { return std::vector<VITask*>{&task}; };
    runner.startService(select, false);
    entered.get_future().wait();
    std::exception_ptr failure;
    const bool accepted = runner.requestStop();
    const bool premature = runner.tryCollect(failure);
    release.set_value();
    check(accepted && !premature, "Stop failure must wait for worker cleanup");
    bool reported = false;
    try {
        runner.wait();
    } catch (const std::runtime_error& e) {
        reported = std::string(e.what()) == "stop failed";
    }
    check(reported && events.back() == "a.post", "Collect stop failure after postProcess");
    context.run = {};
    context.stop = {};
    runner.startService(select, false);
    while (runner.isRunning()) std::this_thread::yield();
    check(!runner.requestStop(), "Do not accept stop after natural completion");
    check(runner.tryCollect(failure) && !failure, "Next run completes normally");
}

void destroyRunningTask() {
    Events events;
    Context context{events};
    std::promise<void> entered, stopped;
    auto signal = stopped.get_future();
    context.run = [&](VINode&) {
        entered.set_value();
        signal.wait();
    };
    context.stop = [&] { stopped.set_value(); };
    {
        VITask task;
        VITaskRunner runner;
        createProbe(task, args("a", context));
        task.initialize();
        start(runner, task, true);
        entered.get_future().wait();
    }
    check(events == Events{"a.init", "a.pre", "a.run", "a.stop", "a.post", "a.release"},
          "Destructor must wait before release");
}
}

int main() {
    try {
        projectTasks();
        independentProjects();
        stopProject();
        bindings();
        retryInitialization();
        errorsAndCleanup();
        cooperativeStop(true);
        cooperativeStop(false);
        stopDuringPreProcess();
        serviceStopFailure();
        destroyRunningTask();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
