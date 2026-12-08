// 作者：YJ
// 修改时间：2026-12-08

#include "VIProjectStorage.h"

#include <sqlite3.h>

#include <cctype>
#include <limits>
#include <memory>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace vi::core::detail {
namespace {
constexpr int applicationId = 0x56495052; // VIPR
constexpr int schemaVersion = 1;
constexpr int busyTimeoutMs = 2000;

using Database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

void requireProjectExtension(const std::filesystem::path& path) {
    auto extension = path.extension().u8string();
    for (auto& character : extension) {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    if (extension != ".vipro") {
        throw std::invalid_argument("Expected a .vipro project file");
    }
}

void check(sqlite3* database, int result, int expected, const char* operation) {
    if (result != expected) {
        const char* message = database ? sqlite3_errmsg(database) : sqlite3_errstr(result);
        throw std::runtime_error(std::string(operation) + ": " + message);
    }
}

Database openDatabase(const std::filesystem::path& path, int flags) {
    sqlite3* handle = nullptr;
    const auto result = sqlite3_open_v2(path.u8string().c_str(), &handle, flags, nullptr);
    Database database(handle, sqlite3_close);
    check(handle, result, SQLITE_OK, "Cannot open project database");
    check(handle, sqlite3_busy_timeout(handle, busyTimeoutMs), SQLITE_OK,
          "Cannot set SQLite busy timeout");
    return database;
}

void execute(sqlite3* database, const char* sql) {
    check(database, sqlite3_exec(database, sql, nullptr, nullptr, nullptr), SQLITE_OK,
          "Cannot execute project database statement");
}

Statement prepare(sqlite3* database, const char* sql) {
    sqlite3_stmt* handle = nullptr;
    const auto result = sqlite3_prepare_v2(database, sql, -1, &handle, nullptr);
    Statement statement(handle, sqlite3_finalize);
    check(database, result, SQLITE_OK, "Cannot prepare project database statement");
    return statement;
}

bool nextRow(sqlite3_stmt* statement) {
    const auto result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        return true;
    }
    check(sqlite3_db_handle(statement), result, SQLITE_DONE, "Cannot read project database row");
    return false;
}

int readInteger(sqlite3* database, const char* sql) {
    auto statement = prepare(database, sql);
    if (!nextRow(statement.get())) {
        throw std::runtime_error("Missing project database metadata");
    }
    return sqlite3_column_int(statement.get(), 0);
}

std::string readText(sqlite3_stmt* statement, int column) {
    if (sqlite3_column_type(statement, column) != SQLITE_TEXT) {
        throw std::runtime_error("Invalid text field in project database");
    }
    const auto* value = sqlite3_column_text(statement, column);
    if (!value) {
        throw std::runtime_error("Cannot read project database text");
    }
    return {reinterpret_cast<const char*>(value),
            static_cast<std::size_t>(sqlite3_column_bytes(statement, column))};
}

void bindText(sqlite3_stmt* statement, int index, const std::string& value) {
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::invalid_argument("Project text field exceeds the SQLite size limit");
    }
    const auto result = sqlite3_bind_text(statement, index, value.c_str(),
                                          static_cast<int>(value.size()), SQLITE_TRANSIENT);
    check(sqlite3_db_handle(statement), result, SQLITE_OK, "Cannot bind project database text");
}

void insert(sqlite3_stmt* statement) {
    auto* database = sqlite3_db_handle(statement);
    check(database, sqlite3_step(statement), SQLITE_DONE, "Cannot write project database row");
    check(database, sqlite3_reset(statement), SQLITE_OK, "Cannot reset project database statement");
}

void ensureSchema(sqlite3* database, bool allowCreate) {
    const auto id = readInteger(database, "PRAGMA application_id");
    const auto version = readInteger(database, "PRAGMA user_version");
    if (id == applicationId && version == schemaVersion) {
        return;
    }
    if (!allowCreate || id != 0 || version != 0 ||
        readInteger(database, "SELECT EXISTS(SELECT 1 FROM sqlite_master)") != 0) {
        throw std::runtime_error("Invalid or unsupported VICore project database");
    }

    execute(database,
        "CREATE TABLE project (id INTEGER PRIMARY KEY CHECK(id = 1), name TEXT NOT NULL);"
        "CREATE TABLE nodes (position INTEGER PRIMARY KEY, id TEXT NOT NULL UNIQUE,"
        "                    name TEXT NOT NULL, type TEXT NOT NULL);");
    const auto marker = "PRAGMA application_id = " + std::to_string(applicationId) +
                        "; PRAGMA user_version = " + std::to_string(schemaVersion);
    execute(database, marker.c_str());
}

VIProject readDatabase(const std::filesystem::path& path) {
    const auto database = openDatabase(path, SQLITE_OPEN_READONLY);
    execute(database.get(), "BEGIN");
    ensureSchema(database.get(), false);

    VIProject project;
    {
        auto record = prepare(database.get(), "SELECT id, name FROM project");
        if (!nextRow(record.get()) || sqlite3_column_int(record.get(), 0) != 1) {
            throw std::runtime_error("Missing project record");
        }
        project.name = readText(record.get(), 1);
        validateProjectName(project.name);
        if (nextRow(record.get())) {
            throw std::runtime_error("Multiple project records");
        }
    }

    auto nodes = prepare(database.get(), "SELECT id, name, type FROM nodes ORDER BY position");
    std::unordered_set<std::string> ids;
    while (nextRow(nodes.get())) {
        VIProjectNode node{readText(nodes.get(), 0), readText(nodes.get(), 1), readText(nodes.get(), 2)};
        validateNode(node);
        if (!ids.insert(node.id).second) {
            throw std::runtime_error("Duplicate node ID in project database");
        }
        project.nodes.push_back(std::move(node));
    }
    execute(database.get(), "COMMIT");
    return project;
}

}

void validateProjectName(std::string_view name) {
    if (name.empty()) {
        throw std::invalid_argument("Project name must not be empty");
    }
}

void validateNode(const VIProjectNode& node) {
    if (node.id.empty() || node.name.empty()) {
        throw std::invalid_argument("Project node ID and name must not be empty");
    }
}

VIProject readProject(const std::filesystem::path& path) {
    requireProjectExtension(path);
    return readDatabase(path);
}

void writeProject(const std::filesystem::path& path, const VIProject& project) {
    requireProjectExtension(path);

    const auto database = openDatabase(path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    // SQLite 在事务提交后才公开整份数据，关闭连接时会回滚未提交的修改。
    execute(database.get(), "BEGIN IMMEDIATE");
    ensureSchema(database.get(), true);
    execute(database.get(), "DELETE FROM nodes; DELETE FROM project;");

    auto record = prepare(database.get(), "INSERT INTO project(id, name) VALUES (1, ?)");
    bindText(record.get(), 1, project.name);
    insert(record.get());

    auto nodes = prepare(database.get(), "INSERT INTO nodes(id, name, type) VALUES (?, ?, ?)");
    for (const auto& node : project.nodes) {
        bindText(nodes.get(), 1, node.id);
        bindText(nodes.get(), 2, node.name);
        bindText(nodes.get(), 3, node.type);
        insert(nodes.get());
    }
    execute(database.get(), "COMMIT");
}
}
