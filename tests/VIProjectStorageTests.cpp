// 作者：YJ
// 修改时间：2026-12-14

#include "VICore/VIProjectManager.h"

#include <sqlite3.h>

#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
using namespace vi::core;
namespace fs = std::filesystem;

void check(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

struct TestFile {
    fs::path directory = fs::temp_directory_path() /
        ("vicore-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path path = directory / "inspection.vipro";

    TestFile() {
        check(fs::create_directory(directory), "Cannot create test directory");
    }
    ~TestFile() {
        std::error_code error;
        fs::remove(path, error);
        fs::remove(directory, error);
    }
};

template<class Action>
void reject(Action action) {
    try {
        action();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("Expected failure");
}

void sql(const fs::path& path, const char* command) {
    sqlite3* handle = nullptr;
    auto result = sqlite3_open(path.u8string().c_str(), &handle);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(handle, sqlite3_close);
    check(result == SQLITE_OK, "Cannot open test database");
    // 每条 SELECT 必须返回真，方便直接核对 SQLite 中的实际值及类型。
    auto verify = [](void*, int count, char** values, char**) {
        return count != 1 || !values[0] || std::string_view(values[0]) != "1" ? 1 : 0;
    };
    check(sqlite3_exec(db.get(), command, verify, nullptr, nullptr) == SQLITE_OK, command);
}

void migrateV8Values() {
    TestFile file;
    VIProjectManager manager;
    manager.createProject("v8");
    auto& vars = manager.requireProject().variables();
    vars.create("ordinary", VITypeId::Int32, std::int32_t{128});
    vars.create("temporary", VITypeId::Int32, std::int32_t{10}, true);
    manager.saveProject(file.path);
    manager.closeProject();
    sql(file.path, "CREATE TABLE legacy_vars AS SELECT is_project,is_task,task_id,id,name,category,type_id,is_temporary,value FROM variables WHERE is_node=0; DROP TABLE variables; ALTER TABLE legacy_vars RENAME TO variables; PRAGMA user_version=8;");
    manager.openProject(file.path);
    check(!manager.hasUnsavedChanges(), "Opening v8 must not dirty the project");
    sql(file.path, "SELECT user_version=8 FROM pragma_user_version;");
    auto& edited = manager.requireProject().variables();
    edited.setValue(1, std::int32_t{140});
    edited.setValue(2, std::int32_t{20});
    manager.saveProject();
    manager.closeProject();
    sql(file.path, "SELECT user_version=10 FROM pragma_user_version;"
                   "SELECT count(*)=1 FROM variables WHERE id='1' AND value=140 AND initial_value=128;"
                   "SELECT count(*)=1 FROM variables WHERE id='2' AND value=20 AND initial_value=10;");
    manager.openProject(file.path);
    auto& restored = manager.requireProject().variables();
    check(static_cast<VIBasicVariant<std::int32_t>&>(*restored.find(2)).value == 20, "Temporary current");
    restored.reset(2);
    check(static_cast<VIBasicVariant<std::int32_t>&>(*restored.find(2)).value == 10, "Temporary reset");
}

void multipleFiles() {
    TestFile a, b;
    vi::core::VIProjectManager manager;
    manager.createProject("A");
    auto first = manager.currentProjectId();
    manager.saveProject(a.path);
    const auto unsavedId = manager.requireProject().createTask("unsaved");
    manager.createProject("B");
    auto second = manager.currentProjectId();
    manager.saveProject(b.path);
    check(manager.currentPath() == b.path && !manager.hasUnsavedChanges(), "Independent file state");
    manager.openProject(a.directory / "." / "inspection.vipro");
    check(manager.currentProjectId() == first && manager.currentPath() == a.path &&
          manager.hasUnsavedChanges() && manager.requireProject().task(unsavedId).nodeCount() == 0 &&
          manager.projectIds().size() == 2, "Reopening an open file preserves its working copy");
    bool rejected = false;
    try {
        manager.saveProject(b.path);
    } catch (const std::logic_error&) {
        rejected = true;
    }
    check(rejected && manager.currentPath() == a.path && manager.hasUnsavedChanges(),
          "Protect the other open file");
    manager.saveProject();
    manager.switchProject(second);
    check(manager.currentPath() == b.path && !manager.hasUnsavedChanges(), "Switch path and dirty flag");
    manager.closeProject();
    manager.openProject(b.path);
    check(manager.currentProjectId() != second && manager.currentProject()->name == "B" &&
          manager.currentProject()->tasks.empty(), "Reopened file is independent");
    manager.closeProject();
    manager.closeProject();
    manager.openProject(a.path);
    check(manager.currentProject()->tasks.at(0).id == unsavedId && manager.currentProject()->tasks.at(0).name == "unsaved", "Save targeted current file");
}

void identityAndMigration() {
    TestFile a, b;
    VIProjectManager manager;
    manager.createProject("同名");
    const auto original = manager.currentProject()->identity;
    check(original.createdAt && !original.updatedAt, "Initial timestamps");
    manager.saveProject(a.path);
    check(manager.currentProject()->identity.uid == original.uid, "First save");
    manager.createProject("同名");
    check(manager.currentProject()->identity.uid != original.uid, "Independent same-name projects");
    manager.closeProject(true);
    manager.saveProject(b.path);
    const auto copy = manager.currentProject()->identity;
    check(copy.uid != original.uid && copy.createdAt == copy.updatedAt, "Save As identity");
    manager.openProject(a.path);
    check(manager.currentProject()->identity.uid == original.uid, "Preserve source");
    manager.closeProject();
    sql(a.path, "INSERT INTO project_metadata VALUES('name','legacy'),('author','张三'),"
                "('remarks','one'||char(10)||'two'),('description',X'00FF');"
                "DROP TABLE project; ALTER TABLE project_metadata RENAME TO project;"
                "CREATE TABLE legacy_vars AS SELECT is_project,is_task,task_id,id,name,category,type_id,is_temporary,value FROM variables WHERE is_node=0; DROP TABLE variables; ALTER TABLE legacy_vars RENAME TO variables; ALTER TABLE tasks DROP COLUMN name; PRAGMA user_version=6; CREATE TRIGGER stop BEFORE INSERT ON tasks "
                "BEGIN SELECT RAISE(ABORT,'rollback'); END;");
    manager.openProject(a.path);
    const auto candidate = manager.currentProject()->identity;
    check(!candidate.createdAt && !candidate.updatedAt, "No invented legacy times");
    manager.requireProject().createTask("t");
    reject([&] { manager.saveProject(); });
    check(manager.hasUnsavedChanges() && !manager.currentProject()->identity.updatedAt &&
          manager.currentProject()->identity.uid == candidate.uid, "Migration rollback");
    sql(a.path, "SELECT user_version=6 FROM pragma_user_version;"
                "SELECT value='legacy' FROM project WHERE key='name'; DROP TRIGGER stop;");
    manager.saveProject();
    manager.closeProject();
    manager.openProject(a.path);
    check(manager.currentProject()->identity.uid == candidate.uid, "Stable migrated identity");
    sql(a.path, "SELECT user_version=10 FROM pragma_user_version;"
                "SELECT author='张三' AND remarks='one'||char(10)||'two' AND created_at IS NULL "
                "AND updated_at IS NOT NULL AND password_hash IS NULL AND permissions IS NULL FROM project;"
                "SELECT count(*)=1 FROM project_metadata WHERE key='description' AND value=X'00FF';");
    for (auto key : {"passwordHash", "permissions", "project_id", "projectUid", "createdAt", "updated_at"})
        reject([&] { manager.requireProject().setMetadata(key, std::string("invalid")); });
    reject([&] { manager.requireProject().setMetadata("author", VIBytes{}); });
    sql(a.path, "UPDATE project SET permissions='unsupported';");
    reject([&] { manager.saveProject(); });
    manager.closeProject();
    reject([&] { manager.openProject(a.path); });
    sql(a.path, "UPDATE project SET permissions=NULL,updated_at='2026-02-29T12:00:00.000Z';");
    reject([&] { manager.openProject(a.path); });
    sql(a.path, "UPDATE project SET updated_at='2026-02-28T12:00:00.000Z',project_id=lower(hex(zeroblob(18)));");
    reject([&] { manager.openProject(a.path); });
}

void metadata() {
    TestFile source, target;
    VIProjectManager manager;
    manager.createProject("Destination");
    manager.requireProject().setMetadata("target-only", std::string("remove"));
    manager.saveProject(target.path);
    manager.closeProject();
    manager.createProject("Source");
    auto& project = manager.requireProject();
    project.setMetadata("author", std::string("Ada"));
    project.setMetadata("empty", VIBytes{});
    reject([&] { project.removeMetadata("name"); });
    manager.saveProject(source.path);
    sql(source.path,
        "SELECT user_version=10 FROM pragma_user_version;"
        "SELECT application_id=0x56495052 FROM pragma_application_id;"
        "SELECT count(*)=4 FROM sqlite_master WHERE type='table' AND "
        "name IN ('project','tasks','task_nodes','variables');"
        "INSERT INTO project_metadata VALUES('unknown',X'00FF');");
    project.rename("Updated");
    manager.saveProject();
    manager.closeProject();
    manager.openProject(source.path);
    const auto& info = manager.currentProject()->metadata;
    check(manager.currentProject()->name == "Updated" &&
          std::get<std::string>(info.at("author")) == "Ada" &&
          std::get<VIBytes>(info.at("empty")).empty() &&
          std::get<VIBytes>(info.at("unknown")) == VIBytes{0,255}, "Preserve metadata types");
    manager.requireProject().removeMetadata("author");
    check(manager.hasUnsavedChanges(), "Metadata delete must mark dirty");
    manager.saveProject();
    sql(source.path, "SELECT author IS NULL FROM project;");
    reject([&] { manager.saveProject(target.path); });
    manager.saveProject(target.path, true);
    sql(target.path,
        "SELECT count(*)=0 FROM project_metadata WHERE key='target-only';"
        "SELECT count(*)=1 FROM project_metadata WHERE key='unknown' AND value=X'00FF';");
}

void migrateTaskIds() {
    TestFile file;
    VIProjectManager manager;
    manager.createProject("legacy");
    auto& project = manager.requireProject();
    const auto old = project.createTask("inspect");
    project.task(old).variables().create("local", VITypeId::Bool);
    manager.saveProject(file.path);
    const auto uid = manager.currentProject()->identity.uid;
    manager.closeProject();
    sql(file.path, "PRAGMA foreign_keys=OFF; CREATE TABLE legacy_vars AS SELECT is_project,is_task,task_id,id,name,category,type_id,is_temporary,value FROM variables WHERE is_node=0; DROP TABLE variables; ALTER TABLE legacy_vars RENAME TO variables; ALTER TABLE tasks DROP COLUMN name;"
                   "UPDATE tasks SET id='inspect'; UPDATE variables SET task_id='inspect';"
                   "INSERT INTO task_nodes(task_id,id,position,type_key) VALUES('inspect','n',1,'probe');"
                   "PRAGMA user_version=7;");
    manager.openProject(file.path);
    const auto task = manager.currentProject()->tasks.at(0);
    check(task.name == "inspect" && task.id.size() == 36 && task.id[14] == '4' &&
          task.nodes.at(0).id == "n" && manager.currentProject()->identity.uid == uid, "v7 identity migration");
    check(manager.requireProject().task(task.id).variables().find("local")->taskId() == task.id, "v7 owner");
    sql(file.path, "SELECT user_version=7 FROM pragma_user_version;");
    manager.saveProject();
    manager.closeProject();
    manager.openProject(file.path);
    check(manager.currentProject()->tasks.at(0).id == task.id && manager.currentProject()->identity.uid == uid,
          "Stable IDs after migration");
    manager.closeProject();
    sql(file.path, "SELECT user_version=10 FROM pragma_user_version;"
                   "PRAGMA foreign_keys=OFF; UPDATE tasks SET id='inspect';"
                   "UPDATE variables SET task_id='inspect'; UPDATE task_nodes SET task_id='inspect';");
    reject([&] { manager.openProject(file.path); });
}

void roundTrip() {
    TestFile file;
    VIProjectManager manager;
    manager.createProject("New");
    auto& project = manager.requireProject();
    const auto aId = project.createTask("a");
    const auto zId = project.createTask("a");
    project.moveTask(zId, 0);
    project.setTaskSelected(aId, false);
    project.task(zId).variables().create("local", VITypeId::Bool);
    manager.saveProject(file.path);
    manager.closeProject();
    manager.openProject(file.path);
    const auto& tasks = manager.currentProject()->tasks;
    check(tasks.size() == 2 && tasks[0].name == "a" && tasks[1].name == "a" && tasks[0].id == zId && tasks[0].selected &&
          tasks[1].id == aId && !tasks[1].selected, "Order and selection after reopen");
    auto& restored = manager.requireProject().task(zId);
    auto* local = restored.variables().find("local");
    check(local && local->isTaskVariable() && local->taskId() == zId, "Task ownership after reopen");
    manager.requireProject().setTaskSelected(zId, true);
    check(!manager.hasUnsavedChanges(), "Same selection must preserve clean state");
    manager.requireProject().setTaskSelected(aId, true);
    check(manager.hasUnsavedChanges(), "Selection change must mark project dirty");
    manager.requireProject().removeTask(zId);
    manager.saveProject();
    manager.closeProject();
    manager.openProject(file.path);
    const auto& remaining = manager.currentProject()->tasks;
    check(remaining.size() == 1 && remaining[0].id == aId && remaining[0].selected,
          "Persist selection and removal");
    sql(file.path, "SELECT count(*)=0 FROM variables;");
}

void variables() {
    TestFile file;
    VIProjectManager manager;
    manager.createProject("Variables");
    auto& project = manager.requireProject();
    const auto aId = project.createTask("a");
    auto& shared = project.variables();
    auto& local = project.task(aId).variables();
    shared.create("same", VITypeId::UInt64, UINT64_MAX);
    local.create("same", VITypeId::Bool, true, true);
    reject([&] { local.create("same", VITypeId::Int8); });
    shared.create("gap", VITypeId::Unknown);
    shared.create("text", VITypeId::String, std::string("a\0b", 3));
    shared.remove(2);
    shared.create("empty", VITypeId::Struct);
    shared.create("enum", VITypeId::Enum, VIVariableManager::EnumOptions{{"A","B"},{7,7},1});
    VIArrayVariant::Elements children;
    children.push_back(std::make_unique<VIStringVariant>(9, "child", "initial"));
    shared.create("array", VITypeId::Array, std::move(children), true);
    shared.create("real", VITypeId::Double, 1.0);
    shared.create("unknown", VITypeId::Unknown);
    manager.saveProject(file.path);
    local.setValue(1, false);
    static_cast<VIArrayVariant&>(*shared.find("array")).takeAt(0);
    check(manager.hasUnsavedChanges(), "Temporary writes must mark dirty");
    manager.saveProject();
    sql(file.path,
        "SELECT count(*)=1 FROM variables WHERE is_project=1 AND is_task=0 AND task_id IS NULL "
        "AND id='1' AND typeof(value)='text' AND value='18446744073709551615';"
        "SELECT count(*)=1 FROM variables WHERE is_project=0 AND is_task=1 AND task_id IS NOT NULL "
        "AND is_temporary=1 AND id='1' AND value=0 AND initial_value=1;"
        "SELECT count(*)=1 FROM variables WHERE name='real' AND typeof(value)='real';"
        "SELECT count(*)=1 FROM variables WHERE name='unknown' AND value IS NULL;");
    reject([&] { sql(file.path, "UPDATE variables SET is_project=1 WHERE task_id IS NOT NULL;"); });
    reject([&] { sql(file.path, "UPDATE variables SET is_task=0 WHERE task_id IS NOT NULL;"); });
    manager.closeProject();
    manager.openProject(file.path);
    auto& vars = manager.requireProject().variables();
    auto& taskVars = manager.requireProject().task(aId).variables();
    check(!manager.hasUnsavedChanges() && !vars.find(2) && vars.find("text")->id() == 3 &&
          static_cast<VIStringVariant&>(*vars.find(3)).value() == std::string_view("a\0b", 3) &&
          static_cast<VIEnumVariant&>(*vars.find("enum")).selectedIndex() == 1 &&
          static_cast<VIArrayVariant&>(*vars.find("array")).size() == 0 &&
          taskVars.isTemporary(1) && !static_cast<VIBasicVariant<bool>&>(*taskVars.find(1)).value,
          "Restore variable data, temporary defaults and IDs");
    vars.reset(vars.find("array")->id());
    check(static_cast<VIArrayVariant&>(*vars.find("array")).at(0).id() == 9, "Independent initial array");
    taskVars.setInitialValue(1, false);
    check(manager.hasUnsavedChanges(), "Editing temporary default must mark dirty");
    check(vars.create("next", VITypeId::Int32).id() == 9, "Resume after largest ID");
    manager.saveProject();
    manager.closeProject();
    sql(file.path, "UPDATE variables SET id='18446744073709551615' WHERE name='next';");
    manager.openProject(file.path);
    auto& reopened = manager.requireProject();
    check(!static_cast<VIBasicVariant<bool>&>(*reopened.task(aId).variables().find(1)).value,
          "Restore edited initial value");
    reject([&] { reopened.variables().create("overflow", VITypeId::Bool); });
    sql(file.path, "PRAGMA foreign_keys=ON;"
                   "INSERT INTO task_nodes(task_id,id,position,type_key) SELECT id,'n',1,'test' FROM tasks;"
                   "DELETE FROM tasks;"
                   "SELECT count(*)=0 FROM task_nodes;"
                   "SELECT count(*)=0 FROM variables WHERE is_task=1;"
                   "SELECT count(*)=8 FROM variables WHERE is_project=1;");
}

void invalidFilesAndRollback() {
    TestFile source, other;
    VIProjectManager manager;
    manager.createProject("Original");
    auto& project = manager.requireProject();
    project.createTask("first");
    project.variables().create("limit", VITypeId::Int8);
    // 建表后写入非法文本引发回滚，修正后可向同一空库重试。
    project.setMetadata("author", std::string("\xff"));
    reject([&] { manager.saveProject(source.path); });
    check(manager.currentPath().empty() && manager.hasUnsavedChanges(), "Failed first save");
    sql(source.path, "SELECT count(*)=0 FROM sqlite_master; SELECT user_version=0 FROM pragma_user_version;");
    project.setMetadata("author", std::string("Ada"));
    manager.saveProject(source.path, true);
    check(manager.currentPath() == source.path && !manager.hasUnsavedChanges(), "Retry first save");
    project.rename("Changed");
    const auto current = manager.currentProjectId();
    sql(other.path, "PRAGMA application_id=0x56495052; PRAGMA user_version=3;");
    reject([&] { manager.openProject(other.path); });
    reject([&] { manager.saveProject(other.path, true); });
    sql(other.path, "SELECT user_version=3 FROM pragma_user_version;");
    check(manager.currentPath() == source.path && manager.hasUnsavedChanges(), "Save As failure");
    sql(source.path, "CREATE TRIGGER fail BEFORE INSERT ON variables BEGIN "
                     "SELECT RAISE(ABORT, 'test rollback'); END;");
    reject([&] { manager.saveProject(); });
    check(manager.hasUnsavedChanges(), "Preserve dirty flag on rollback");
    sql(source.path,
        "SELECT count(*)=1 FROM project WHERE name='Original';"
        "SELECT count(*)=1 FROM tasks; SELECT count(*)=1 FROM variables; DROP TRIGGER fail;");
    manager.saveProject();
    manager.createProject("Other");
    manager.switchProject(current);
    manager.closeProject();
    const auto active = manager.currentProjectId();
    sql(source.path, "UPDATE project SET author=CAST(X'FF' AS TEXT);");
    reject([&] { manager.openProject(source.path); });
    sql(source.path, "UPDATE project SET author=NULL;");
    sql(source.path, "UPDATE variables SET value=128;");
    reject([&] { manager.openProject(source.path); });
    sql(source.path, "UPDATE variables SET category=2,type_id=100,value=X'00';");
    reject([&] { manager.openProject(source.path); });
    sql(source.path, "UPDATE variables SET category=1,type_id=1,value=1;"
                     "DELETE FROM project;");
    reject([&] { manager.openProject(source.path); });
    check(manager.currentProjectId() == active && manager.projectIds().size() == 1,
          "Bad data must not switch the active project");
}

struct Writer : VINode {
    void initialize() override {}
    void preProcess() override {}
    void run() override {
        auto& manager = *static_cast<VIProjectManager*>(getNodeArg()->userContext);
        reject([&] { manager.saveProject(); });
        auto& value = static_cast<VIBasicVariant<std::int32_t>&>(*getOutput(0)).value;
        check(manager.hasUnsavedChanges() == (value == 1), "Keep pre-run variable dirty state");
        value = 42;
    }
    void stop() override {}
    void postProcess() override {}
    void release() override {}
};

void runtimeWrites() {
    TestFile file;
    VIProjectManager manager;
    manager.createProject("Inspection");
    auto& project = manager.requireProject();
    const auto inspectId = project.createTask("inspect");
    auto& task = project.task(inspectId);
    VINodeArgs args;
    args.id = "writer";
    args.userContext = &manager;
    task.createNode(args, []() -> VINode* { return new Writer; },
                    [](VINode* node) { delete node; }, "test.writer");
    task.bindOutput("writer", 0, &project.variables().create("count", VITypeId::Int32));
    manager.saveProject(file.path);
    VITaskRunner runner;
    project.run(runner, false);
    check(manager.hasUnsavedChanges(), "Detect direct node writes");
    manager.saveProject();
    project.variables().setValue(1, std::int32_t{1});
    check(manager.hasUnsavedChanges(), "Detect edit before run");
    project.run(runner, false);
    manager.saveProject();
    manager.closeProject();
    manager.openProject(file.path);
    auto* restored = manager.requireProject().variables().find("count");
    check(restored && static_cast<VIBasicVariant<std::int32_t>&>(*restored).value == 42 &&
          !manager.hasUnsavedChanges(), "Restore saved runtime value");
}
}

int main() {
    try {
        identityAndMigration();
        metadata();
        migrateTaskIds();
        roundTrip();
        variables();
        invalidFilesAndRollback();
        runtimeWrites();
        migrateV8Values();
        multipleFiles();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
