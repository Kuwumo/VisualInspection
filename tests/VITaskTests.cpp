#include "VICore/VICore.h"

#include <functional>
#include <future>
#include <iostream>
#include <set>
#include <stdexcept>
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

void publicInterface() {
    check(VICore::version()[0] != '\0', "Missing VICore version");
    Events events;
    Context context{events};
    VICore core;
    core.createProject("Inspection");
    core.addProjectNode({"a", "Camera", "source"});
    core.createNode<Probe>(args("a", context));
    core.updateProjectNode({"a", "Line camera", "source"});
    check(core.currentProject()->nodes.at(0).name == "Line camera", "Project node update");
    core.removeProjectNode("a");
    check(core.currentProject()->nodes.empty() && core.nodeCount() == 1,
          "Removing a project record must preserve the runtime node");
    check(core.hasUnsavedChanges() && core.currentPath().empty(), "New project state");
    core.closeProject(true);
    check(!core.currentProject(), "Project close");
    core.removeNode("a");
}

void bindings() {
    Events events;
    Context context{events};
    VIBasicVariant<std::int32_t> value(1, "count", 7);
    VICore task;
    const auto& a = task.createNode<Probe>(args("a", context));
    auto* original = a.getOutput(255);
    const auto& b = task.createNode<Probe>(args("b", context));
    std::set<VIVariant*> seen;
    for (const auto* node : {&a, &b}) {
        for (std::size_t i = 0; i < 256; ++i) {
            for (auto* variable : {node->getInput(i), node->getOutput(i)}) {
                check(variable && variable->type() == VITypeId::Unknown &&
                      !variable->data && !variable->parent && variable->byte_length() == 0,
                      "Expected empty Unknown variable");
                check(seen.insert(variable).second, "Shared default variable");
            }
        }
    }
    expectError<std::invalid_argument>([&] { task.createNode<Probe>(args("a", context)); });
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
    task.runOnce();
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
    VICore task;
    second.failInit = true;
    task.createNode<Probe>(args("a", first));
    task.createNode<Probe>(args("b", second));
    check(events == Events{"a.init", "b.init"} && task.nodeCount() == 2, "Keep pending node");
    events.clear();
    expectError<std::runtime_error>([&] { task.runOnce(); });
    check(events == Events{"a.pre", "a.run", "a.stop", "a.post", "b.init"},
          "Retry at the pending node and skip its preProcess on failure");
    events.clear();
    second.failInit = false;
    int rounds = 0;
    second.run = [&](VINode&) {
        if (++rounds == 2) {
            task.stop();
        }
    };
    task.startLoop();
    task.wait();
    check(events == Events{"a.pre", "a.run", "a.stop", "a.post",
                           "b.init", "b.pre", "b.run", "b.stop", "b.post",
                           "a.pre", "a.run", "a.stop", "a.post",
                           "b.pre", "b.run", "b.stop", "b.post"},
          "Retry once and reuse successful initialization across rounds");
    second.failInit = true;
    events.clear();
    task.createNode<Probe>(args("pending", second));
    task.removeNode("pending");
    check(events == Events{"pending.init", "pending.release"}, "Release pending node on removal");
}

void errorsAndCleanup() {
    Events events;
    Context first{events}, second{events};
    VICore task;
    task.createNode<Probe>(args("a", first));
    task.createNode(args("b", second), []() -> VINode* { return new Probe; }, [](VINode* node) {
        static_cast<Context*>(node->getNodeArg()->userContext)->events.push_back("b.destroy");
        delete node;
    });
    task.initialize();
    check(events == Events{"a.init", "b.init"}, "Skip already initialized nodes");
    first.failPre = true;
    expectError<std::runtime_error>([&] { task.runOnce(); });
    check(events.back() == "a.pre", "Failed preProcess must skip run and postProcess");
    first.failPre = false;
    first.run = [](VINode&) { throw std::range_error("run"); };
    first.failPost = true;
    task.startLoop();
    expectError<std::range_error>([&] { task.wait(); });
    check(!task.isRunning() && events[events.size() - 2] == "a.stop" &&
          events.back() == "a.post", "Cleanup after run error");
    first.failPost = false;
    first.run = {};
    first.stop = [] { throw std::runtime_error("stop"); };
    events.clear();
    expectError<std::runtime_error>([&] { task.runOnce(); });
    check(events == Events{"a.pre", "a.run", "a.stop", "a.post"}, "Cleanup after stop error");
    first.stop = {};
    task.runOnce();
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
    VICore task;
    task.createNode<Probe>(args("a", context));
    std::future<void> once;
    if (loop) {
        task.startLoop();
    } else {
        once = std::async(std::launch::async, [&] { task.runOnce(); });
    }
    entered.get_future().wait();
    check(task.isRunning(), "Expected active task");
    expectError<std::logic_error>([&] { task.removeNode("a"); });
    expectError<std::logic_error>([&] { task.bindInput("a", 0, nullptr); });
    expectError<std::logic_error>([&] { task.startLoop(); });
    task.stop();
    if (once.valid()) {
        once.get();
    }
    check(!task.isRunning() && events.back() == "a.post" && runs == target && stops == target,
          "Stop must await cleanup");
    task.stop();
    context.run = [&](VINode&) { task.stop(); };
    task.startLoop();
    task.wait();
    check(events.back() == "a.post" && stops == target + 1, "Stop from worker");
}

void stopDuringPreProcess() {
    Events events;
    Context context{events};
    VICore task;
    context.pre = [&] { task.stop(); };
    task.createNode<Probe>(args("a", context));
    task.createNode<Probe>(args("b", context));
    task.initialize();
    task.runOnce();
    check(events == Events{"a.init", "b.init", "a.pre", "a.post"},
          "Stop during preProcess must clean up and skip later nodes");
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
        VICore task;
        task.createNode<Probe>(args("a", context));
        task.initialize();
        task.startLoop();
        entered.get_future().wait();
    }
    check(events == Events{"a.init", "a.pre", "a.run", "a.stop", "a.post", "a.release"},
          "Destructor must wait before release");
}
}

int main() {
    try {
        publicInterface();
        bindings();
        retryInitialization();
        errorsAndCleanup();
        cooperativeStop(true);
        cooperativeStop(false);
        stopDuringPreProcess();
        destroyRunningTask();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
