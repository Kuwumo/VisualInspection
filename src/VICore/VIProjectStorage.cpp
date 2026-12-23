// 作者：YJ
// 修改时间：2026-12-17

#include "VIProjectStorage.h"
#include "VIBase/VIJson.h"
#include "VIVariableCodec.h"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <charconv>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace vi::core::detail {
std::string newUuid() {
    unsigned char bytes[16];
    sqlite3_randomness(sizeof bytes, bytes);
    bytes[6] = (bytes[6] & 15) | 0x40;
    bytes[8] = (bytes[8] & 63) | 0x80;
    constexpr char hex[] = "0123456789abcdef";
    std::string uid;
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) uid += '-';
        uid += hex[bytes[i] >> 4];
        uid += hex[bytes[i] & 15];
    }
    return uid;
}

bool validUid(const std::string& uid) {
    if (uid.size() != 36 || uid[14] != '4' || std::string_view("89ab").find(uid[19]) == std::string_view::npos)
        return false;
    for (size_t i = 0; i < uid.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? uid[i] != '-' : std::string_view("0123456789abcdef").find(uid[i]) == std::string_view::npos)
            return false;
    }
    return true;
}

std::string utcNow() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto whole = time_point_cast<seconds>(now);
    const auto time = system_clock::to_time_t(whole);
    std::tm utc{};
#ifdef _WIN32
    if (gmtime_s(&utc, &time)) throw std::runtime_error("Invalid system time");
#else
    if (!gmtime_r(&time, &utc)) throw std::runtime_error("Invalid system time");
#endif
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S.") << std::setfill('0')
        << std::setw(3) << duration_cast<milliseconds>(now - whole).count() << 'Z';
    return out.str();
}

void validateMetadataKey(std::string_view key) {
    if (key == "author" || key == "remarks") return;
    std::string normalized;
    for (unsigned char c : key) {
        if (c != '_' && c != '-' && c != '.' && !std::isspace(c))
            normalized += static_cast<char>(std::tolower(c));
    }
    static const std::unordered_set<std::string> reserved{
        "", "name", "projectid", "projectuid", "singleton", "createdat", "updatedat",
        "author", "remarks", "pwd", "passwd", "密码", "权限"};
    if (reserved.count(normalized) || normalized.find("password") != std::string::npos ||
        normalized.find("permission") != std::string::npos)
        throw std::invalid_argument("Reserved or unsupported project metadata key");
}

namespace {
bool validTime(const std::string& value) {
    constexpr std::string_view pattern = "####-##-##T##:##:##.###Z";
    if (value.size() != pattern.size()) return false;
    for (size_t i = 0; i < value.size(); ++i) {
        if (pattern[i] == '#' ? (value[i] < '0' || value[i] > '9') : value[i] != pattern[i]) return false;
    }
    const int year = std::stoi(value.substr(0, 4));
    const int month = std::stoi(value.substr(5, 2));
    const int day = std::stoi(value.substr(8, 2));
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    const int days[] = {0,31,leap ? 29 : 28,31,30,31,30,31,31,30,31,30,31};
    return year && month && month <= 12 && day && day <= days[month] &&
           std::stoi(value.substr(11, 2)) < 24 && std::stoi(value.substr(14, 2)) < 60 &&
           std::stoi(value.substr(17, 2)) < 60;
}


constexpr int applicationId = 0x56495052; // VIPR
constexpr int schemaVersion = 10;
constexpr int busyTimeoutMs = 2000;

constexpr auto projectSchema = R"sql(
CREATE TABLE project (
    singleton     INTEGER NOT NULL DEFAULT 1 UNIQUE CHECK (singleton = 1),
    project_id    TEXT NOT NULL PRIMARY KEY CHECK (length(project_id) = 36),
    name          TEXT NOT NULL CHECK (length(name) > 0),
    author        TEXT,
    created_at    TEXT,
    updated_at    TEXT NOT NULL,
    remarks       TEXT,
    password_hash TEXT DEFAULT NULL,
    permissions   TEXT DEFAULT NULL
);

CREATE TABLE project_metadata (
    key   TEXT NOT NULL PRIMARY KEY CHECK (typeof(key) = 'text' AND key <> ''),
    value NOT NULL CHECK (typeof(value) IN ('text', 'blob'))
);
)sql";

constexpr auto createSchema = R"sql(
CREATE TABLE tasks (
    id         TEXT NOT NULL PRIMARY KEY CHECK (id <> ''),
    name       TEXT NOT NULL CHECK (name <> ''),
    position   INTEGER NOT NULL UNIQUE
               CHECK (typeof(position) = 'integer' AND position > 0),
    selected   INTEGER NOT NULL DEFAULT 1 CHECK (selected IN (0, 1))
);

CREATE TABLE task_nodes (
    task_id  TEXT NOT NULL,
    id       TEXT NOT NULL CHECK (id <> ''),
    position INTEGER NOT NULL
             CHECK (typeof(position) = 'integer' AND position > 0),
    name     TEXT NOT NULL DEFAULT '',
    type_key TEXT NOT NULL CHECK (type_key <> ''),
    config TEXT NOT NULL DEFAULT '{}',
    bindings TEXT NOT NULL DEFAULT '[]',
    input_defaults TEXT NOT NULL DEFAULT '[]',
    legacy_inputs INTEGER NOT NULL DEFAULT 0 CHECK(legacy_inputs IN (0,1)),
    PRIMARY KEY (task_id, id),
    UNIQUE (task_id, position),
    FOREIGN KEY (task_id) REFERENCES tasks(id) ON DELETE CASCADE
);

)sql";

constexpr auto variableSchema = R"sql(
CREATE TABLE variables (
    is_project   INTEGER NOT NULL CHECK (is_project IN (0, 1)),
    is_task      INTEGER NOT NULL CHECK (is_task IN (0, 1)),
    is_node      INTEGER NOT NULL DEFAULT 0 CHECK (is_node IN (0, 1)),
    task_id      TEXT REFERENCES tasks(id) ON DELETE CASCADE,
    id           TEXT NOT NULL CHECK (
                     typeof(id) = 'text' AND instr(id, char(0)) = 0
                     AND id GLOB '[1-9]*' AND id NOT GLOB '*[^0-9]*'
                     AND (length(id) < 20 OR (length(id) = 20 AND id <= '18446744073709551615'))
                 ),
    name         TEXT NOT NULL CHECK (typeof(name) = 'text' AND name <> ''),
    category     INTEGER NOT NULL,
    type_id      INTEGER NOT NULL CHECK (typeof(type_id) = 'integer'),
    is_temporary INTEGER NOT NULL DEFAULT 0 CHECK (is_temporary IN (0, 1)),
    value,
    initial_value,
    is_auto INTEGER NOT NULL DEFAULT 0 CHECK(is_auto IN (0,1)),
    node_id TEXT,
    direction INTEGER,
    slot INTEGER,
    CHECK (is_project + is_task + is_node = 1),
    CHECK ((is_project = 1 AND task_id IS NULL)
        OR (is_project = 0 AND typeof(task_id) = 'text' AND task_id <> '')),
    CHECK ((is_node = 0 AND is_auto = 0 AND node_id IS NULL AND direction IS NULL AND slot IS NULL)
        OR (is_node = 1 AND is_auto = 1 AND typeof(node_id) = 'text' AND node_id <> ''
            AND direction IS NOT NULL AND direction IN (0,1) AND typeof(slot) = 'integer' AND slot BETWEEN 0 AND 255)),
    FOREIGN KEY (task_id, node_id) REFERENCES task_nodes(task_id, id) ON DELETE CASCADE,
    UNIQUE (task_id, node_id, direction, slot),
    CHECK ((category = 1 AND type_id BETWEEN 0 AND 13)
        OR (category = 2 AND type_id IN (100, 101, 102))),
    CHECK (
           (type_id = 0 AND value IS NULL)
        OR (type_id BETWEEN 1 AND 7 AND typeof(value) = 'integer')
        OR (type_id = 8 AND typeof(value) = 'text')
        OR (type_id IN (9, 10) AND typeof(value) = 'real')
        OR (type_id = 9 AND typeof(value) = 'blob' AND length(value) = 4)
        OR (type_id = 10 AND typeof(value) = 'blob' AND length(value) = 8)
        OR (type_id = 11 AND typeof(value) = 'integer' AND value IN (0, 1))
        OR (type_id = 12 AND typeof(value) IN ('text', 'blob'))
        OR (type_id = 13 AND typeof(value) = 'integer' AND value BETWEEN 0 AND 255)
        OR (category = 2 AND typeof(value) = 'blob')
    )
);

CREATE UNIQUE INDEX variables_owner_id ON variables (COALESCE(task_id, ''), COALESCE(node_id, ''), id);
CREATE UNIQUE INDEX variables_owner_name ON variables (COALESCE(task_id, ''), COALESCE(node_id, ''), name);
CREATE INDEX variables_task ON variables (task_id);
)sql";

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

void execute(sqlite3* database, const char* sql) {
    check(database, sqlite3_exec(database, sql, nullptr, nullptr, nullptr), SQLITE_OK,
          "Cannot execute project database statement");
}

Database openDatabase(const std::filesystem::path& path, int flags) {
    sqlite3* handle = nullptr;
    const auto result = sqlite3_open_v2(path.u8string().c_str(), &handle, flags, nullptr);
    Database database(handle, sqlite3_close);
    check(handle, result, SQLITE_OK, "Cannot open project database");
    check(handle, sqlite3_busy_timeout(handle, busyTimeoutMs), SQLITE_OK,
          "Cannot set SQLite busy timeout");
    execute(handle, "PRAGMA foreign_keys = ON");
    return database;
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

void requireType(sqlite3_stmt* statement, int column, int type) {
    if (sqlite3_column_type(statement, column) != type) {
        throw std::runtime_error(std::string("Invalid SQLite type for ") +
                                 sqlite3_column_name(statement, column));
    }
}

std::int64_t readInteger(sqlite3_stmt* statement, int column) {
    requireType(statement, column, SQLITE_INTEGER);
    return sqlite3_column_int64(statement, column);
}

bool readFlag(sqlite3_stmt* statement, int column) {
    const auto value = readInteger(statement, column);
    if (value != 0 && value != 1) {
        throw std::runtime_error(std::string("Expected 0 or 1 for ") +
                                 sqlite3_column_name(statement, column));
    }
    return value == 1;
}

std::int64_t scalar(sqlite3* database, const char* sql) {
    auto statement = prepare(database, sql);
    if (!nextRow(statement.get())) {
        throw std::runtime_error("Missing project database metadata");
    }
    return readInteger(statement.get(), 0);
}

std::string readText(sqlite3_stmt* statement, int column) {
    requireType(statement, column, SQLITE_TEXT);
    const auto* value = sqlite3_column_text(statement, column);
    if (!value) {
        throw std::runtime_error("Cannot read project database text");
    }
    std::string text(reinterpret_cast<const char*>(value),
                     static_cast<std::size_t>(sqlite3_column_bytes(statement, column)));
    if (!isValidUtf8(text)) {
        throw std::runtime_error(std::string("Invalid UTF-8 in ") + sqlite3_column_name(statement, column));
    }
    return text;
}

VIBytes readBlob(sqlite3_stmt* statement, int column) {
    requireType(statement, column, SQLITE_BLOB);
    const auto* data = static_cast<const std::uint8_t*>(sqlite3_column_blob(statement, column));
    const auto size = sqlite3_column_bytes(statement, column);
    if (!data) {
        if (size || sqlite3_errcode(sqlite3_db_handle(statement)) == SQLITE_NOMEM) {
            throw std::runtime_error("Cannot read project database blob");
        }
        return {};
    }
    return VIBytes(data, data + size);
}

VIStoredValue readValue(sqlite3_stmt* statement, int column) {
    switch (sqlite3_column_type(statement, column)) {
    case SQLITE_NULL: return std::monostate{};
    case SQLITE_INTEGER: return readInteger(statement, column);
    case SQLITE_FLOAT: return sqlite3_column_double(statement, column);
    case SQLITE_TEXT: return readText(statement, column);
    case SQLITE_BLOB: return readBlob(statement, column);
    default: throw std::runtime_error("Invalid SQLite storage class");
    }
}

template<typename T>
void bindField(sqlite3_stmt* statement, int index, const T& value) {
    int result;
    if constexpr (std::is_same_v<T, std::optional<std::string>>) {
        if (value) bindField(statement, index, *value);
        else bindField(statement, index, std::monostate{});
        return;
    } else if constexpr (std::is_integral_v<T> || std::is_enum_v<T>) {
        result = sqlite3_bind_int64(statement, index, static_cast<sqlite3_int64>(value));
    } else if constexpr (std::is_same_v<T, double>) {
        result = sqlite3_bind_double(statement, index, value);
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (!isValidUtf8(value)) {
            throw std::runtime_error("Invalid UTF-8 text in project data");
        }
        result = sqlite3_bind_text64(statement, index, value.c_str(), value.size(),
                                     SQLITE_TRANSIENT, SQLITE_UTF8);
    } else if constexpr (std::is_same_v<T, VIBytes>) {
        // 空容器的 data() 可能为 nullptr，不能让 SQLite 将空 BLOB 绑定成 NULL。
        result = value.empty() ? sqlite3_bind_zeroblob(statement, index, 0)
                               : sqlite3_bind_blob64(statement, index, value.data(), value.size(),
                                                     SQLITE_TRANSIENT);
    } else if constexpr (std::is_same_v<T, std::monostate>) {
        result = sqlite3_bind_null(statement, index);
    } else {
        std::visit([&](const auto& field) { bindField(statement, index, field); }, value);
        return;
    }
    check(sqlite3_db_handle(statement), result, SQLITE_OK, "Cannot bind project database field");
}

template<typename... Fields>
void writeRow(const Statement& query, const Fields&... fields) {
    auto* statement = query.get();
    int index = 0;
    (bindField(statement, ++index, fields), ...);
    auto* database = sqlite3_db_handle(statement);
    check(database, sqlite3_step(statement), SQLITE_DONE, "Cannot write project database row");
    check(database, sqlite3_reset(statement), SQLITE_OK, "Cannot reset project database statement");
}

void readMetadata(sqlite3*, VIProject&, bool legacy);

void ensureSchema(sqlite3* database, bool allowCreate) {
    const auto id = scalar(database, "PRAGMA application_id");
    const auto version = scalar(database, "PRAGMA user_version");
    if (id == applicationId && version >= 4 && version <= schemaVersion) {
        if (!allowCreate) return;
        // Validate existing security fields before replacing even an overwrite target.
        VIProject existing;
        readMetadata(database, existing, version < 7);
        if (version == schemaVersion) return;
        if (version == 4) {
            execute(database, "ALTER TABLE task_nodes ADD COLUMN config TEXT NOT NULL DEFAULT '{}';"
                              "ALTER TABLE task_nodes ADD COLUMN bindings TEXT NOT NULL DEFAULT '[]';");
        }
        if (version < 6) {
            execute(database, "ALTER TABLE task_nodes ADD COLUMN input_defaults TEXT NOT NULL DEFAULT '[]';"
                              "ALTER TABLE task_nodes ADD COLUMN legacy_inputs INTEGER NOT NULL DEFAULT 0 CHECK(legacy_inputs IN (0,1));");
        }
        // 旧行会在本事务的 writeContents 中由已转换的快照整体替换。
        if (version < 8) execute(database, "ALTER TABLE tasks ADD COLUMN name TEXT NOT NULL DEFAULT ''");
        // All rows are rewritten from the validated snapshot in the same transaction.
        execute(database, "DROP TABLE variables");
        execute(database, variableSchema);
        if (version >= 7) return;
        execute(database, "ALTER TABLE project RENAME TO legacy_project");
        execute(database, projectSchema);
        execute(database, "INSERT INTO project_metadata SELECT key,value FROM legacy_project "
                          "WHERE key NOT IN ('name','author','remarks'); DROP TABLE legacy_project;");
        return;
    }
    if (!allowCreate || id != 0 || version != 0 ||
        scalar(database, "SELECT EXISTS(SELECT 1 FROM sqlite_master)") != 0) {
        throw std::runtime_error("Expected a VIPR v4 through v10 project database");
    }
    execute(database, projectSchema);
    execute(database, createSchema);
    execute(database, variableSchema);
    const auto marker = "PRAGMA application_id = " + std::to_string(applicationId);
    execute(database, marker.c_str());
}

void checkForeignKeys(sqlite3* database) {
    auto violations = prepare(database, "PRAGMA foreign_key_check");
    if (nextRow(violations.get())) {
        throw std::runtime_error("Invalid foreign key in " + readText(violations.get(), 0));
    }
}

std::uint64_t parseVariableId(const std::string& text) {
    std::uint64_t id = 0;
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, id);
    if (result.ec != std::errc{} || result.ptr != end || id == 0 || text.front() == '0') {
        throw std::runtime_error("Expected a canonical positive uint64 ID");
    }
    return id;
}

// 在转为 VITypeId 前检查完整的 SQLite 整数，避免窄化后误认成支持的类型。
VITypeCategory categoryFor(std::int64_t type) {
    if (type >= 0 && type <= 13) {
        return VITypeCategory::Basic;
    }
    if (type >= 100 && type <= 102) {
        return VITypeCategory::Complex;
    }
    throw std::runtime_error("Unsupported variable type_id " + std::to_string(type));
}

bool matchesStorage(const VIStoredVariable& variable, const VIStoredValue& value) {
    const auto* blob = std::get_if<VIBytes>(&value);
    switch (variable.type) {
    case VITypeId::Unknown: return std::holds_alternative<std::monostate>(value);
    case VITypeId::UInt64: return std::holds_alternative<std::string>(value);
    case VITypeId::Float:
    case VITypeId::Double:
        return std::holds_alternative<double>(value) ||
               (blob && blob->size() == (variable.type == VITypeId::Float ? 4u : 8u));
    case VITypeId::String: return blob || std::holds_alternative<std::string>(value);
    case VITypeId::Array:
    case VITypeId::Struct:
    case VITypeId::Enum: return blob != nullptr;
    default: return std::holds_alternative<std::int64_t>(value);
    }
}

std::string variableContext(const std::string& taskId, const std::string& id) {
    const std::string owner = taskId.empty() ? "Project" : "Task '" + taskId + "'";
    return owner + " variable '" + id + "': ";
}

void validateSnapshot(const VIProjectSnapshot& snapshot) {
    const auto& project = snapshot.project;
    validateProjectName(project.name);
    if (project.metadata.count("") || project.metadata.count("name")) {
        throw std::invalid_argument("Empty or reserved project metadata key");
    }

    std::unordered_map<std::string_view, std::unordered_set<std::string_view>> taskIds;
    for (const auto& task : project.tasks) {
        if (!validUid(task.id) || task.name.empty() || !taskIds.try_emplace(task.id).second) {
            throw std::runtime_error("Empty task name or invalid/duplicate task UUID '" + task.id + "'");
        }
        auto& nodeIds = taskIds.at(task.id);
        for (const auto& node : task.nodes) {
            if (node.id.empty() || !nodeIds.insert(node.id).second || node.typeKey.empty()) {
                throw std::runtime_error("Task '" + task.id + "', node '" + node.id +
                                         "': empty or duplicate ID or missing type_key");
            }
        }
    }

    struct Scope {
        std::unordered_set<std::uint64_t> ids;
        std::unordered_set<std::string_view> names;
    };
    using Key = std::pair<std::string_view, std::string_view>;
    std::map<Key, Scope> scopes;
    std::map<Key, std::set<std::uint64_t>> outputs;
    std::set<std::tuple<std::string, std::string, bool, unsigned>> owned;
    for (const auto& variable : snapshot.variables) {
        try {
            if (!variable.taskId.empty() && !taskIds.count(variable.taskId)) {
                throw std::runtime_error("Owner task does not exist");
            }
            const Key key{variable.taskId, variable.owner ? std::string_view(variable.owner->nodeId) : std::string_view{}};
            auto& scope = scopes[key];
            if (!variable.id || !scope.ids.insert(variable.id).second ||
                variable.name.empty() || !scope.names.insert(variable.name).second) {
                throw std::runtime_error("Invalid or duplicate ID or name");
            }
            categoryFor(static_cast<int>(variable.type));
            if (variable.owner) {
                const auto& slot = *variable.owner;
                if (!slot.input) outputs[key].insert(variable.id);
                if (!variable.temporary || variable.taskId.empty() ||
                    !taskIds.at(variable.taskId).count(slot.nodeId) ||
                    !owned.emplace(variable.taskId, slot.nodeId, slot.input, slot.slot).second)
                    throw std::runtime_error("Invalid automatic variable owner");
            }
            if (!matchesStorage(variable, variable.value) || !matchesStorage(variable, variable.initial)) {
                throw std::runtime_error("SQLite value does not match type_id");
            }
        } catch (const std::runtime_error& error) {
            throw std::runtime_error(variableContext(variable.taskId, std::to_string(variable.id)) +
                                     error.what());
        }
    }
    for (const auto& task : project.tasks) {
        std::set<std::string_view> preceding;
        for (const auto& node : task.nodes) {
            for (const auto& binding : node.bindings) {
                const Key key{binding.project ? std::string_view{} : std::string_view(task.id), binding.nodeId};
                if (!binding.nodeId.empty() && (binding.project || !binding.input ||
                    !preceding.count(binding.nodeId) || !outputs[key].count(binding.variableId)))
                    throw std::runtime_error("Invalid upstream output reference: " + task.id + "/" + node.id);
                const auto owner = scopes.find(key);
                if (owner == scopes.end() || !owner->second.ids.count(binding.variableId))
                    throw std::runtime_error("Missing bound variable: " + task.id + "/" + node.id);
            }
            preceding.insert(node.id);
        }
    }
}

void readMetadata(sqlite3* database, VIProject& project, bool legacy) {
    auto& identity = project.identity;
    if (legacy) {
        identity.uid = newUuid();
    } else {
        const auto record = prepare(database,
            "SELECT singleton,project_id,name,created_at,updated_at,author,remarks,"
            "password_hash IS NOT NULL OR permissions IS NOT NULL FROM project");
        auto* r = record.get();
        if (!nextRow(r) || readInteger(r, 0) != 1) throw std::runtime_error("Missing project record");
        if (readInteger(r, 7)) throw std::runtime_error("Unsupported project security settings");
        identity.uid = readText(r, 1);
        project.name = readText(r, 2);
        if (sqlite3_column_type(r, 3) != SQLITE_NULL) identity.createdAt = readText(r, 3);
        identity.updatedAt = readText(r, 4);
        if (sqlite3_column_type(r, 5) != SQLITE_NULL) project.metadata.emplace("author", readText(r, 5));
        if (sqlite3_column_type(r, 6) != SQLITE_NULL) project.metadata.emplace("remarks", readText(r, 6));
        if (!validUid(identity.uid) || !validTime(*identity.updatedAt) ||
            (identity.createdAt && !validTime(*identity.createdAt)) || nextRow(r))
            throw std::runtime_error("Invalid project identity, timestamp or row count");
    }
    const auto query = prepare(database, legacy ? "SELECT key,value FROM project" :
                                                 "SELECT key,value FROM project_metadata");
    auto* row = query.get();
    while (nextRow(row)) {
        auto key = readText(row, 0);
        if (key == "name") {
            if (!project.name.empty()) {
                throw std::runtime_error("Duplicate project name");
            }
            project.name = readText(row, 1);
            validateProjectName(project.name);
        } else {
            validateMetadataKey(key);
            if ((key == "author" || key == "remarks") && (!legacy || sqlite3_column_type(row, 1) != SQLITE_TEXT))
                throw std::runtime_error("Conflicting project metadata field");
            VIProjectInfo value;
            if (sqlite3_column_type(row, 1) == SQLITE_BLOB) {
                value = readBlob(row, 1);
            } else {
                value = readText(row, 1);
            }
            if (!project.metadata.emplace(key, std::move(value)).second) {
                throw std::runtime_error("Duplicate project key '" + key + "'");
            }
        }
    }
    validateProjectName(project.name);
}

void readTasks(sqlite3* database, VIProject& project, bool legacy) {
    const auto query = prepare(database, legacy
        ? "SELECT id, position, selected, id FROM tasks ORDER BY position"
        : "SELECT id, position, selected, name FROM tasks ORDER BY position");
    auto* row = query.get();
    std::int64_t previous = 0;
    while (nextRow(row)) {
        auto id = readText(row, 0);
        const auto position = readInteger(row, 1);
        if (position <= previous) {
            throw std::runtime_error("Invalid or duplicate position for task '" + id + "'");
        }
        previous = position;
        project.tasks.push_back({std::move(id), readText(row, 3), readFlag(row, 2), {}});
    }
}

void readVariables(sqlite3* database, VIProjectSnapshot& snapshot) {
    const auto version = scalar(database, "PRAGMA user_version");
    const bool legacy = version < 9;
    std::string sql = "SELECT is_project,is_task,task_id,id,name,category,type_id,is_temporary,value,";
    sql += legacy ? "value,0,NULL,NULL,NULL" : "initial_value,is_auto,node_id,direction,slot";
    sql += version < 10 ? ",0" : ",is_node";
    sql += " FROM variables ORDER BY task_id,length(id),id";
    const auto query = prepare(database, sql.c_str());
    auto* row = query.get();
    while (nextRow(row)) {
        const auto ownerType = sqlite3_column_type(row, 2);
        const bool nullOwner = ownerType == SQLITE_NULL;
        const auto taskId = ownerType == SQLITE_TEXT ? readText(row, 2) : std::string{};
        std::string id;
        try {
            id = readText(row, 3);
            const bool node = readFlag(row, 14);
            if (readFlag(row, 0) != nullOwner || readFlag(row, 1) != (!nullOwner && !node) ||
                (version >= 10 && node != readFlag(row, 10)) ||
                (!nullOwner && (ownerType != SQLITE_TEXT || taskId.empty()))) {
                throw std::runtime_error("Invalid variable ownership");
            }
            const auto type = readInteger(row, 6);
            if (readInteger(row, 5) != static_cast<int>(categoryFor(type))) {
                throw std::runtime_error("Invalid category for type_id");
            }
            std::optional<VIAutoSlot> owner;
            if (readFlag(row, 10)) {
                const auto slot = readInteger(row, 13);
                if (slot < 0 || slot >= 256) throw std::runtime_error("Invalid automatic slot");
                owner = VIAutoSlot{readText(row, 11), !readFlag(row, 12), static_cast<unsigned>(slot)};
            } else if (sqlite3_column_type(row, 11) != SQLITE_NULL || sqlite3_column_type(row, 12) != SQLITE_NULL ||
                       sqlite3_column_type(row, 13) != SQLITE_NULL) {
                throw std::runtime_error("Unexpected slot metadata");
            }
            snapshot.variables.push_back({taskId, parseVariableId(id), readText(row, 4),
                                          static_cast<VITypeId>(type), readFlag(row, 7),
                                          readValue(row, 8), readValue(row, 9), std::move(owner)});
        } catch (const std::runtime_error& error) {
            const auto owner = !nullOwner && taskId.empty() ? "<invalid>" : taskId;
            throw std::runtime_error(variableContext(owner, id) + error.what());
        }
    }
}

void readNodes(sqlite3* database, VIProject& project) {
    std::unordered_map<std::string_view, VIProjectTask*> tasks;
    for (auto& task : project.tasks) {
        tasks.emplace(task.id, &task);
    }
    const auto version = scalar(database, "PRAGMA user_version");
    std::string sql = "SELECT task_id,id,position,name,type_key,";
    sql += version == 4 ? "'{}','[]'," : "config,bindings,";
    sql += version < 6 ? "'[]',0" : "input_defaults,legacy_inputs";
    sql += " FROM task_nodes ORDER BY task_id COLLATE BINARY,position";
    const auto query = prepare(database, sql.c_str());
    auto* row = query.get();
    VIProjectTask* previousTask = nullptr;
    std::int64_t previous = 0;
    while (nextRow(row)) {
        const auto taskId = readText(row, 0);
        auto id = readText(row, 1);
        const auto owner = tasks.find(taskId);
        if (owner == tasks.end()) {
            throw std::runtime_error("Node '" + id + "' references missing task '" + taskId + "'");
        }
        auto* task = owner->second;
        const auto position = readInteger(row, 2);
        if (position <= 0 || (task == previousTask && position <= previous)) {
            throw std::runtime_error("Invalid position for task '" + taskId + "', node '" + id + "'");
        }
        previousTask = task;
        previous = position;
        task->nodes.push_back({std::move(id), readText(row, 3), readText(row, 4)});
        auto& node = task->nodes.back();
        node.config = json::parse(readText(row, 5)).dump();
        const auto legacy = readInteger(row, 8);
        if (legacy != 0 && legacy != 1) throw std::runtime_error("Invalid input layout");
        node.legacyInputs = legacy != 0;
        const auto defaults = json::parse(readText(row, 7));
        if (!defaults.is_array() || defaults.size() > 256) throw std::runtime_error("Invalid input defaults");
        for (const auto& item : defaults) {
            if (!item.is_object() || item.size() != 2 || !item.at("slot").is_number_unsigned() ||
                item.at("slot") > 255 || !item.at("default").is_object() ||
                !node.inputDefaults.emplace(item.at("slot").get<unsigned>(), item.at("default").dump()).second)
                throw std::runtime_error("Invalid or duplicate input default: " + node.id);
        }
        const auto bindings = json::parse(readText(row, 6));
        if (!json::parse(node.config).is_object() || !bindings.is_array() || bindings.size() > 512)
            throw std::runtime_error("Invalid node configuration: " + node.id);
        std::set<std::pair<bool, unsigned>> used;
        for (const auto& item : bindings) {
            const bool fromNode = version >= 10 && item.contains("nodeId");
            if (!item.is_object() || item.size() != (fromNode ? 5 : 4) || !item.at("slot").is_number_unsigned() ||
                item.at("slot") > 255 || !item.at("id").is_number_unsigned() || item.at("id") == 0 ||
                !item.at("input").is_boolean() || !item.at("project").is_boolean())
                throw std::runtime_error("Invalid binding: " + node.id);
            VIStoredBinding binding{item.at("input"), item.at("slot"), item.at("project"), item.at("id")};
            if (fromNode) {
                binding.nodeId = item.at("nodeId").get<std::string>();
                if (binding.nodeId.empty()) throw std::runtime_error("Empty binding source");
            }
            if (!used.emplace(binding.input, binding.slot).second)
                throw std::runtime_error("Duplicate binding: " + node.id);
            node.bindings.push_back(binding);
            if (version < 6 && node.typeKey == "System.Text" && binding.input && binding.slot >= 250)
                node.legacyInputs = true;
        }
    }
}

void writeMetadata(sqlite3* database, const VIProject& project, bool replaceMetadata,
                   const std::set<std::string>& removedKeys) {
    const auto text = [&](const char* key) -> std::optional<std::string> {
        const auto it = project.metadata.find(key);
        if (it == project.metadata.end()) return std::nullopt;
        return std::get<std::string>(it->second);
    };
    execute(database, "DELETE FROM project");
    writeRow(prepare(database, "INSERT INTO project(project_id,name,author,created_at,updated_at,remarks)"
                               " VALUES(?,?,?,?,?,?)"),
             project.identity.uid, project.name, text("author"), project.identity.createdAt,
             project.identity.updatedAt, text("remarks"));
    if (replaceMetadata) {
        execute(database, "DELETE FROM project_metadata");
    } else if (!removedKeys.empty()) {
        const auto remove = prepare(database, "DELETE FROM project_metadata WHERE key = ?");
        for (const auto& key : removedKeys) {
            if (key != "name" && !project.metadata.count(key)) {
                writeRow(remove, key);
            }
        }
    }
    const auto upsert = prepare(database,
        "INSERT INTO project_metadata(key, value) VALUES(?, ?) "
        "ON CONFLICT(key) DO UPDATE SET value = excluded.value");
    for (const auto& [key, value] : project.metadata) {
        validateMetadataKey(key);
        if (key != "author" && key != "remarks") writeRow(upsert, key, value);
    }
}

void writeContents(sqlite3* database, const VIProjectSnapshot& snapshot) {
    execute(database, "DELETE FROM variables; DELETE FROM task_nodes; DELETE FROM tasks;");
    const auto tasks = prepare(database, "INSERT INTO tasks(id, name, position, selected) VALUES(?, ?, ?, ?)");
    std::int64_t position = 0;
    for (const auto& task : snapshot.project.tasks) {
        writeRow(tasks, task.id, task.name, ++position, task.selected);
    }
    const auto nodes = prepare(database,
        "INSERT INTO task_nodes(task_id,id,position,name,type_key,config,bindings,input_defaults,legacy_inputs)"
        " VALUES(?,?,?,?,?,?,?,?,?)");
    for (const auto& task : snapshot.project.tasks) {
        position = 0;
        for (const auto& node : task.nodes) {
            auto bindings = json::Json::array();
            for (const auto& b : node.bindings) {
                bindings.push_back({{"input", b.input}, {"slot", b.slot}, {"project", b.project}, {"id", b.variableId}});
                if (!b.nodeId.empty()) bindings.back()["nodeId"] = b.nodeId;
            }
            auto defaults = json::Json::array();
            for (const auto& [slot, typed] : node.inputDefaults)
                defaults.push_back({{"slot",slot},{"default",json::parse(typed)}});
            writeRow(nodes, task.id, node.id, ++position, node.name, node.typeKey, node.config, bindings.dump(),
                     defaults.dump(), node.legacyInputs);
        }
    }
    const auto variables = prepare(database,
        "INSERT INTO variables(is_project, is_task, is_node, task_id, id, name, category, type_id, "
        "is_temporary,value,initial_value,is_auto,node_id,direction,slot) "
        "VALUES(?,?,?,NULLIF(?,''),?,?,?,?,?,?,?,?,NULLIF(?,''),NULLIF(?,-1),NULLIF(?,-1))");
    for (const auto& variable : snapshot.variables) {
        const bool project = variable.taskId.empty();
        const auto id = std::to_string(variable.id);
        try {
            writeRow(variables, project, !project && !variable.owner, variable.owner.has_value(), variable.taskId, id, variable.name,
                     categoryFor(static_cast<int>(variable.type)), variable.type,
                     variable.temporary, variable.value, variable.initial, variable.owner.has_value(),
                     variable.owner ? variable.owner->nodeId : std::string{},
                     variable.owner ? int(!variable.owner->input) : -1,
                     variable.owner ? int(variable.owner->slot) : -1);
        } catch (const std::runtime_error& error) {
            throw std::runtime_error(variableContext(variable.taskId, id) + error.what());
        }
    }
}

}

void validateProjectName(std::string_view name) {
    if (name.empty()) {
        throw std::invalid_argument("Project name must not be empty");
    }
}

VIProjectSnapshot readProject(const std::filesystem::path& path) {
    requireProjectExtension(path);
    const auto database = openDatabase(path, SQLITE_OPEN_READONLY);
    execute(database.get(), "BEGIN");
    ensureSchema(database.get(), false);
    VIProjectSnapshot snapshot;
    const auto version = scalar(database.get(), "PRAGMA user_version");
    readMetadata(database.get(), snapshot.project, version < 7);
    readTasks(database.get(), snapshot.project, version < 8);
    readVariables(database.get(), snapshot);
    readNodes(database.get(), snapshot.project);
    if (version == 9) {
        // In v9 automatic variables shared their task's ID namespace.
        std::map<std::pair<std::string, std::uint64_t>, std::string> nodes;
        for (const auto& v : snapshot.variables)
            if (v.owner) nodes.emplace(std::make_pair(v.taskId, v.id), v.owner->nodeId);
        for (auto& task : snapshot.project.tasks)
            for (auto& node : task.nodes)
                for (auto& binding : node.bindings) {
                    if (binding.project) continue;
                    auto it = nodes.find({task.id, binding.variableId});
                    if (it != nodes.end()) binding.nodeId = it->second;
                }
    }
    if (version < 8) {
        // 节点已按旧键挂到任务上。保留旧键作为显示名，并同步转换独立存放的任务变量。
        std::unordered_map<std::string, std::string> ids;
        for (auto& task : snapshot.project.tasks) {
            if (!ids.emplace(task.id, newUuid()).second) throw std::runtime_error("Duplicate legacy task ID");
            task.id = ids.at(task.id);
        }
        for (auto& variable : snapshot.variables) {
            if (!variable.taskId.empty()) variable.taskId = ids.at(variable.taskId);
        }
        // 与运行时收集变量的顺序一致，避免只因 ID 更新就把工程标记为已编辑。
        std::stable_sort(snapshot.variables.begin(), snapshot.variables.end(),
            [](const auto& a, const auto& b) { return a.taskId < b.taskId; });
    }
    validateSnapshot(snapshot);
    checkForeignKeys(database.get());
    execute(database.get(), "COMMIT");
    return snapshot;
}

void writeProject(const std::filesystem::path& path, const VIProjectSnapshot& snapshot,
                  bool replaceMetadata, const std::set<std::string>& removedKeys) {
    requireProjectExtension(path);
    validateSnapshot(snapshot);

    const auto database = openDatabase(path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    // SQLite 在事务提交后才公开整份数据，关闭连接时会回滚未提交的修改。
    execute(database.get(), "BEGIN IMMEDIATE");
    ensureSchema(database.get(), true);
    writeMetadata(database.get(), snapshot.project, replaceMetadata, removedKeys);
    writeContents(database.get(), snapshot);
    VIProject saved;
    readMetadata(database.get(), saved, false);
    if (saved.name != snapshot.project.name || saved.identity.uid != snapshot.project.identity.uid ||
        saved.identity.createdAt != snapshot.project.identity.createdAt ||
        saved.identity.updatedAt != snapshot.project.identity.updatedAt)
        throw std::runtime_error("Invalid saved project record");
    checkForeignKeys(database.get());
    execute(database.get(), "PRAGMA user_version = 10");
    execute(database.get(), "COMMIT");
}
}
