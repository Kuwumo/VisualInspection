// 作者：YJ
// 修改时间：2026-12-14

#include "VICore/VIProjectManager.h"

#include <sqlite3.h>

#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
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

void createLegacyProject(const fs::path& path, int version) {
    sqlite3* handle = nullptr;
    auto result = sqlite3_open(path.u8string().c_str(), &handle);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(handle, sqlite3_close);
    check(result == SQLITE_OK, "Cannot open legacy project");
    check(sqlite3_exec(db.get(),
        "PRAGMA application_id = 0x56495052; PRAGMA user_version = 1;"
        "CREATE TABLE project(id INTEGER PRIMARY KEY, name TEXT);"
        "CREATE TABLE nodes(position INTEGER PRIMARY KEY, id TEXT, name TEXT, type TEXT);"
        "INSERT INTO project VALUES(1, 'Legacy');"
        "INSERT INTO nodes VALUES(1, 'n', 'Camera', 'source');",
        nullptr, nullptr, nullptr) == SQLITE_OK, "Cannot create legacy project");
    if (version == 2) {
        check(sqlite3_exec(db.get(),
            "PRAGMA user_version = 2;"
            "CREATE TABLE tasks(position INTEGER PRIMARY KEY, id TEXT, selected INTEGER);"
            "INSERT INTO tasks VALUES(1, 'legacy', 0);",
            nullptr, nullptr, nullptr) == SQLITE_OK, "Cannot create version 2 project");
    }
}

void checkSchema(const fs::path& path, int version, bool legacy) {
    sqlite3* handle = nullptr;
    auto result = sqlite3_open_v2(path.u8string().c_str(), &handle, SQLITE_OPEN_READONLY, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(handle, sqlite3_close);
    check(result == SQLITE_OK, "Cannot inspect saved project");
    auto scalar = [&](const char* sql) {
        sqlite3_stmt* raw = nullptr;
        auto status = sqlite3_prepare_v2(db.get(), sql, -1, &raw, nullptr);
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, sqlite3_finalize);
        check(status == SQLITE_OK && sqlite3_step(raw) == SQLITE_ROW, "Cannot inspect schema");
        return sqlite3_column_int(raw, 0);
    };
    check(scalar("PRAGMA user_version") == version, "Unexpected schema version");
    if (legacy) {
        check(scalar("SELECT count(*) FROM nodes WHERE id='n' AND name='Camera' AND type='source'") == 1,
              "In-place save must leave legacy data untouched");
    } else {
        check(scalar("SELECT count(*) FROM sqlite_master WHERE type='table' AND name='nodes'") == 0,
              "New files must not contain a nodes table");
    }
}

void multipleFiles() {
    TestFile a, b;
    vi::core::VIProjectManager manager;
    manager.createProject("A");
    auto first = manager.currentProjectId();
    manager.saveProject(a.path);
    manager.requireProject().createTask("unsaved");
    manager.createProject("B");
    auto second = manager.currentProjectId();
    manager.saveProject(b.path);
    check(manager.currentPath() == b.path && !manager.hasUnsavedChanges(), "Independent file state");
    manager.openProject(a.directory / "." / "inspection.vipro");
    check(manager.currentProjectId() == first && manager.currentPath() == a.path &&
          manager.hasUnsavedChanges() && manager.requireProject().task("unsaved").nodeCount() == 0 &&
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
    check(manager.currentProject()->tasks.at(0).id == "unsaved", "Save targeted current file");
}

void roundTrip(int legacyVersion) {
    TestFile file;
    vi::core::VIProjectManager manager;
    if (legacyVersion) {
        createLegacyProject(file.path, legacyVersion);
        manager.openProject(file.path);
        checkSchema(file.path, legacyVersion, true);
        if (legacyVersion == 2) {
            const auto& tasks = manager.currentProject()->tasks;
            check(tasks.size() == 1 && tasks[0].id == "legacy" && !tasks[0].selected,
                  "Load existing version 2 tasks without converting legacy records");
            manager.saveProject();
            manager.closeProject();
            manager.openProject(file.path);
            check(!manager.currentProject()->tasks.at(0).selected, "Retain version 2 selection");
            manager.requireProject().removeTask("legacy");
        }
        check(manager.currentProject()->tasks.empty(), "Unexpected extra task");
    } else {
        manager.createProject("New");
    }
    manager.requireProject().createTask("z");
    manager.requireProject().createTask("a");
    manager.requireProject().setTaskSelected("a", false);
    manager.saveProject(file.path);
    checkSchema(file.path, 3, legacyVersion != 0);
    manager.closeProject();
    manager.openProject(file.path);
    const auto& tasks = manager.currentProject()->tasks;
    check(tasks.size() == 2 && tasks[0].id == "z" && tasks[0].selected &&
          tasks[1].id == "a" && !tasks[1].selected, "Order and selection after reopen");
    auto& restored = manager.requireProject().task("z");
    check(restored.nodeCount() == 0, "Runtime nodes are not persisted");
    auto& local = restored.variables().create("local", vi::core::VITypeId::Bool);
    check(local.isTaskVariable() && local.taskId() == "z", "Task ownership after reopen");
    manager.requireProject().setTaskSelected("z", true);
    check(!manager.hasUnsavedChanges(), "Same selection must preserve clean state");
    manager.requireProject().setTaskSelected("a", true);
    check(manager.hasUnsavedChanges(), "Selection change must mark project dirty");
    manager.requireProject().removeTask("z");
    manager.saveProject();
    manager.closeProject();
    manager.openProject(file.path);
    const auto& remaining = manager.currentProject()->tasks;
    check(remaining.size() == 1 && remaining[0].id == "a" && remaining[0].selected,
          "Persist selection and removal");
}
}

int main() {
    try {
        roundTrip(0);
        roundTrip(1);
        roundTrip(2);
        multipleFiles();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
