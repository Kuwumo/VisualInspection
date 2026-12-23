#include "ToolboxFixture.h"
#include <iostream>

using namespace vi::core;

template<class F>
void expect(const char* code, F action) {
    try {
        action();
    } catch (const VIFault& fault) {
        if (fault.error().code == code) return;
        std::cerr << fault.error().code << ": " << fault.what() << '\n';
    }
    throw std::runtime_error(code);
}

int main() try {
    auto work = makeWork("vi-toolbox-test");
    VICore core;
    expect("TOOLBOX_REQUIRED", [&] { core.nodeTypes(); });
    expect("TOOLBOX_INVALID", [&] { core.loadToolbox(work / "missing.viconf"); });
    std::filesystem::copy_file(DEFAULT_SOFTWARE_CONFIG, work / "bad.db");
    {
        VICore software;
        auto empty = fixture(work, "DELETE FROM nodes; DELETE FROM node_groups;"
                                   "UPDATE settings SET value='custom' WHERE key='project_directory'");
        expect("TOOLBOX_INVALID", [&] { software.loadSoftwareConfig(work / "absent.viconf"); });
        software.loadSoftwareConfig(empty);
        expect("TOOLBOX_INVALID", [&] { software.loadToolbox(empty); });
        VIToolboxSettings oldSettings = software.settings();
        check(oldSettings.projectDirectory == "custom" && software.nodeTypes().empty() &&
              software.variableTypes().size() == 17, "settings and types independent from toolbox");
        auto project = software.createProject("empty");
        check(software.createVariable(project, {}, "width", VITypeId::Double, {}, false) == 1,
              "project variables without tools");
        VICore legacy;
        legacy.loadToolbox(empty);
        expect("TOOLBOX_INVALID", [&] { legacy.loadSoftwareConfig(empty); });
        check(legacy.settings().projectDirectory == oldSettings.projectDirectory &&
              legacy.variableTypes().size() == software.variableTypes().size(), "compatibility entry point");
    }
    expect("TOOLBOX_INVALID", [&] { core.loadToolbox(work / "bad.db"); });
    for (auto sql : {
        "PRAGMA application_id=0", "PRAGMA user_version=3", "DROP TABLE nodes", "ALTER TABLE nodes ADD COLUMN unexpected TEXT",
        "DELETE FROM settings WHERE key='listen_host'", "UPDATE settings SET value='077' WHERE key='listen_port'",
        "UPDATE settings SET value='../dir' WHERE key='project_directory'",
        "UPDATE settings SET value='0.0.0.0' WHERE key='listen_host'",
        "DELETE FROM variable_types", "DELETE FROM variable_types WHERE name='Bool'",
        "UPDATE nodes SET group_id='bad' WHERE type_key='probe'",
        "UPDATE nodes SET inputs=char(65279)||'[]'",
        "UPDATE nodes SET inputs=replace(inputs,'255','1.0')",
        "UPDATE nodes SET inputs='[}'", "UPDATE nodes SET inputs='[] true'",
        R"(UPDATE nodes SET inputs='[{"slot":1,"slot":2,"name":"v","type":"Bool","required":true}]')",
        R"(UPDATE nodes SET inputs='[{"slot":256,"name":"v","type":"Bool","required":true}]')",
        R"(UPDATE nodes SET inputs=replace(inputs,'255','0'))",
        R"(UPDATE nodes SET inputs=replace(inputs,'Bool','Unknown'))",
        R"(UPDATE nodes SET inputs=replace(inputs,'true','1'))"
    }) {
        auto path = fixture(work, sql);
        expect("TOOLBOX_INVALID", [&] { core.loadToolbox(path); });
    }
    expect("TOOLBOX_VERSION_MISMATCH", [&] {
        core.loadToolbox(fixture(work, "UPDATE settings SET value='old' WHERE key='runtime_version'"));
    });
    auto path = fixture(work, "DELETE FROM variable_types WHERE name='Char';"
                              "UPDATE settings SET value='custom' WHERE key='project_directory';"
                              "UPDATE settings SET value='0' WHERE key='log_enabled'");
    core.loadToolbox(path);
    std::filesystem::remove(path);
    expect("TOOLBOX_INVALID", [&] { core.loadToolbox(DEFAULT_SOFTWARE_CONFIG); });
    check(core.nodeTypes().empty() && core.variableTypes().size() == 16, "snapshot");
    check(core.settings().projectDirectory == "custom" && !core.settings().logEnabled, "settings");
    core.registerNodeType("probe", createProbe, destroyProbe);
    core.registerNodeType("extra", createProbe, destroyProbe);
    auto groups = core.nodeTypes();
    check(groups.size() == 1 && groups[0].types.size() == 1 &&
          groups[0].types[0].inputs.at(0).slot == 0, "intersection and ordering");
    auto id = core.createProject("demo");
    const auto taskId = core.createTask(id, "task");
    for (auto key : {"other", "extra"})
        expect("MISSING_FACTORY", [&] { core.createNode(id, taskId, "n", key, "test"); });
    core.createNode(id, taskId, "n", "probe", "test");
    for (auto type : {VITypeId::Char, VITypeId::Custom})
        expect("INVALID_PARAMS", [&] { core.createVariable(id, {}, "v", type, {}, false); });
    auto project = work / "demo.vipro";
    core.saveProjectAs(id, project, false);
    VICore reopened;
    reopened.registerNodeType("probe", createProbe, destroyProbe);
    reopened.loadSoftwareConfig(DEFAULT_SOFTWARE_CONFIG);
    check(reopened.variableTypes().size() == 17 && reopened.nodeTypes().at(0).types.at(0).typeKey == "System.Text", "default toolbox");
    auto restored = reopened.openProject(project);
    expect("MISSING_FACTORY", [&] { reopened.runTask(restored, taskId, false); });
    reopened.saveProject(restored);
    std::filesystem::remove_all(work);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
