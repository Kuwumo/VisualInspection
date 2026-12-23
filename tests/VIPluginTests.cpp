#include "ToolboxFixture.h"
#include "VICore/VIPluginManager.h"
#include <future>
#include <iostream>
#define NOMINMAX
#include <windows.h>

using namespace vi::core;
namespace {
constexpr auto mapping = "UPDATE nodes SET library='Tests/VIPluginProbe.dll' WHERE type_key='probe';";
HMODULE probe() { return GetModuleHandleW(L"VIPluginProbe.dll"); }

template<class F>
void expect(const char* code, F action, const char* reason = nullptr) {
    try { action(); }
    catch (const VIFault& e) {
        check(e.error().code == code, e.what());
        if (reason) check(contains(e.error().details.at("reason"), reason), reason);
        return;
    }
    throw std::runtime_error(code);
}

void concurrentLoad() {
    detail::VIPluginManager loader;
    std::vector<std::future<VITask::Factory>> results;
    for (int i = 0; i < 8; ++i)
        results.push_back(std::async(std::launch::async, [&] { return loader.load("Tests/VIPluginProbe.dll"); }));
    auto factory = results.front().get();
    for (size_t i = 1; i < results.size(); ++i)
        check(results[i].get().create == factory.create, "shared factory");
    auto* node = factory.create();
    check(node != nullptr, "create");
    node->initialize();
    node->release();
    node->initialize();
    node->release();
    factory.destroy(node);
}
}

int main() try {
    auto work = makeWork("vi-plugins-test");
    auto project = work / "demo.vipro";
    concurrentLoad();
    check(!probe(), "unload after concurrent requests");
    for (auto sql : {"UPDATE nodes SET library='../escape.dll' WHERE type_key='probe'",
                     "UPDATE nodes SET library='C:/absolute.dll' WHERE type_key='probe'",
                     "UPDATE nodes SET library=CASE type_key WHEN 'probe' THEN 'A.dll' ELSE 'a.dll' END"}) {
        VICore core;
        expect("TOOLBOX_INVALID", [&] { core.loadToolbox(fixture(work, sql)); });
    }
    {
        VICore core;
        core.registerNodeType("probe", createProbe, destroyProbe);
        expect("TOOLBOX_INVALID", [&] { core.loadToolbox(fixture(work, mapping)); });
        core.loadToolbox(fixture(work, "ALTER TABLE nodes DROP COLUMN library; ALTER TABLE nodes DROP COLUMN enabled;"
                                      "ALTER TABLE nodes DROP COLUMN version; PRAGMA user_version=1;"));
        check(core.nodeTypes().size() == 1, "v1 toolbox");
    }
    {
        VICore core;
        core.loadToolbox(fixture(work, mapping));
        expect("INVALID_PARAMS", [&] { core.registerNodeType("probe", createProbe, destroyProbe); });
        vi::protocol::VIProtocol protocol(core, nullptr, work);
        check(contains(call(protocol, R"({"v":1,"id":"a","cmd":"node.types","params":{}})"), "probe"), "catalog");
        check(!probe(), "catalog must not load plugin");
        auto id = core.createProject("demo");
        const auto taskId = core.createTask(id, "t");
        check(contains(call(protocol, R"({"v":1,"id":"b","cmd":"node.create","params":{"projectId":"1","taskId":")" + taskId + R"(","nodeId":"a","typeKey":"probe","name":"one"}})"), "\"ok\":true"), "protocol create");
        auto counts = reinterpret_cast<int(*)(int)>(GetProcAddress(probe(), "counts"));
        check(counts && counts(0) == 1, "first instance");
        core.createNode(id, taskId, "b", "probe", "two");
        check(counts(0) == 2, "independent instances");
        check(contains(call(protocol, R"({"v":1,"id":"c","cmd":"task.run","params":{"projectId":"1","taskId":")" + taskId + R"(","mode":"once"}})"), "runId"), "run");
        waitReply(protocol, R"({"v":1,"id":"d","cmd":"run.wait","params":{"runId":"1","timeoutMs":3000}})");
        check(counts(1) == 2, "executed both");
        core.saveProjectAs(id, project, false);
        core.closeProject(id, false);
        check(probe() && counts(0) == 0 && counts(2) == 2 && counts(3) == 2, "release and destroy before unload");
    }
    check(!probe(), "unload on core destruction");
    {
        VICore core;
        core.loadToolbox(fixture(work, std::string(mapping) + "UPDATE nodes SET library='Tests/VIPluginThrow.dll' WHERE type_key='other'"));
        auto id = core.openProject(project);
        const auto taskId = core.listTasks(id).at(0).taskId;
        check(probe() && core.missingNodes(id, taskId).empty() && !GetModuleHandleW(L"VIPluginThrow.dll"), "lazy restore");
    }
    for (auto item : {std::pair{"Absent", "GetFileAttributesW"}, {"Old","version"}, {"Missing","createNode"},
                      {"Throw","null"}, {"Probe","Disabled"}}) {
        VICore core;
        const bool disabled = std::string(item.first) == "Probe";
        const bool throwing = std::string(item.first) == "Throw";
        core.loadToolbox(fixture(work, std::string("UPDATE nodes SET library='Tests/VIPlugin") + item.first +
            ".dll',enabled=" + (disabled ? "0" : "1") + " WHERE type_key='probe'"));
        check(core.nodeTypes().empty() == disabled, "enabled filter");
        auto id = core.openProject(project);
        const auto taskId = core.listTasks(id).at(0).taskId;
        check(core.missingNodes(id, taskId).size() == 2, "missing placeholders");
        expect("MISSING_FACTORY", [&] { core.runTask(id, taskId, false); }, item.second);
        expect(throwing ? "NODE_ERROR" : "MISSING_FACTORY", [&] {
            core.createNode(id, taskId, "bad", "probe", "bad");
        }, item.second);
        check(core.listNodes(id, taskId).size() == 2 && !probe(), "no partial node or disabled load");
        check(!GetModuleHandleW(L"VIPluginOld.dll") && !GetModuleHandleW(L"VIPluginMissing.dll"), "invalid DLL released");
    }
    std::filesystem::remove_all(work);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
