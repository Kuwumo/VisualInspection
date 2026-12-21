#include "VIToolbox.h"
#include "VIPluginManager.h"
#include "VIBase/VIJson.h"
#include <sqlite3.h>
#include <algorithm>
#include <charconv>
#include <memory>
#include <set>

namespace vi::core::detail {
namespace {
void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

class Rows {
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt{nullptr, sqlite3_finalize};
public:
    Rows(sqlite3* db, const char* sql) {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db, sql, -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
        stmt.reset(raw);
    }
    bool next() {
        int rc = sqlite3_step(stmt.get());
        if (rc != SQLITE_DONE && rc != SQLITE_ROW)
            throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(stmt.get())));
        return rc == SQLITE_ROW;
    }
    std::string optionalText(int i) {
        return sqlite3_column_type(stmt.get(), i) == SQLITE_NULL ? std::string{} : text(i);
    }
    std::string text(int i) {
        require(sqlite3_column_type(stmt.get(), i) == SQLITE_TEXT, "Expected TEXT");
        auto data = sqlite3_column_text(stmt.get(), i);
        require(data != nullptr, "Cannot read text");
        std::string value(reinterpret_cast<const char*>(data), sqlite3_column_bytes(stmt.get(), i));
        require(!value.empty() && value.find('\0') == value.npos, "Invalid UTF-8 text");
        // SQLite TEXT outside JSON must also contain valid UTF-8.
        (void)json::Json(value).dump();
        return value;
    }
    sqlite3_int64 integer(int i) {
        require(sqlite3_column_type(stmt.get(), i) == SQLITE_INTEGER, "Expected INTEGER");
        return sqlite3_column_int64(stmt.get(), i);
    }
};

unsigned number(const std::string& s, unsigned max) {
    unsigned n = 0;
    auto end = s.data() + s.size();
    auto result = std::from_chars(s.data(), end, n);
    require(result.ec == std::errc{} && result.ptr == end && n <= max && std::to_string(n) == s,
            "Invalid listen_port");
    return n;
}

void checkPath(const std::string& path) {
    require(path.front() != '/' && path.find_first_of(":\\") == path.npos &&
            path.find("..") == path.npos && std::none_of(path.begin(), path.end(),
            [](unsigned char c) { return c < 32 || c == 127; }), "Invalid relative path: " + path);
}

void readSettings(sqlite3* db, VIToolbox& box, const char* version) {
    Rows rows(db, "SELECT key,value FROM settings");
    while (rows.next()) require(box.values.emplace(rows.text(0), rows.text(1)).second, "Duplicate setting");
    auto get = [&](const char* key) {
        require(box.values.count(key), std::string("Missing setting: ") + key);
        return box.values.at(key);
    };
    auto& s = box.settings;
    s.runtimeVersion = get("runtime_version");
    if (s.runtimeVersion != version)
        throw VersionMismatch("runtime_version " + s.runtimeVersion + ", expected " + version);
    s.listenHost = get("listen_host");
    require(s.listenHost == "127.0.0.1", "Invalid listen_host");
    s.listenPort = static_cast<std::uint16_t>(number(get("listen_port"), 65535));
    require(s.listenPort > 0, "Invalid listen_port");
    s.projectDirectory = get("project_directory");
    checkPath(s.projectDirectory);
    s.logConfig = get("log_config");
    checkPath(s.logConfig);
    require(std::filesystem::u8path(s.logConfig).extension() == ".conf", "Invalid log_config");
    auto enabled = get("log_enabled");
    require(enabled == "0" || enabled == "1", "Invalid log_enabled");
    s.logEnabled = enabled == "1";
}

void readVariables(sqlite3* db, VIToolbox& box) {
    static const std::map<sqlite3_int64, std::string> names = {
        {static_cast<int>(VITypeId::Unknown), "Unknown"},
        {static_cast<int>(VITypeId::Int8), "Int8"},
        {static_cast<int>(VITypeId::UInt8), "UInt8"},
        {static_cast<int>(VITypeId::Int16), "Int16"},
        {static_cast<int>(VITypeId::UInt16), "UInt16"},
        {static_cast<int>(VITypeId::Int32), "Int32"},
        {static_cast<int>(VITypeId::UInt32), "UInt32"},
        {static_cast<int>(VITypeId::Int64), "Int64"},
        {static_cast<int>(VITypeId::UInt64), "UInt64"},
        {static_cast<int>(VITypeId::Float), "Float"},
        {static_cast<int>(VITypeId::Double), "Double"},
        {static_cast<int>(VITypeId::Bool), "Bool"},
        {static_cast<int>(VITypeId::String), "String"},
        {static_cast<int>(VITypeId::Char), "Char"},
        {static_cast<int>(VITypeId::Array), "Array"},
        {static_cast<int>(VITypeId::Struct), "Struct"},
        {static_cast<int>(VITypeId::Enum), "Enum"},
    };
    Rows rows(db, "SELECT type_id,name,category FROM variable_types ORDER BY type_id");
    while (rows.next()) {
        auto id = rows.integer(0);
        auto name = rows.text(1);
        auto category = rows.integer(2);
        require(names.count(id), "Invalid type_id");
        require(category == (id < 100 ? 1 : 2) && name == names.at(id) &&
                !box.find(static_cast<VITypeId>(id)), "Invalid or duplicate variable type: " + name);
        box.variables.push_back({name, static_cast<VITypeId>(id), static_cast<VITypeCategory>(category)});
    }
    require(!box.variables.empty(), "Empty variable_types");
}

std::vector<VISlotView> readSlots(const std::string& text, const VIToolbox& box) {
    auto list = json::parse(text);
    require(list.is_array() && list.size() <= 256, "Expected slot array");
    std::vector<VISlotView> slots;
    std::set<unsigned> used;
    for (const auto& item : list) {
        require(item.is_object() && item.size() == 4 && item.at("slot").is_number_unsigned() &&
                item.at("slot") <= 255 && item.at("required").is_boolean(), "Invalid slot fields");
        auto slot = item.at("slot").get<unsigned>();
        auto name = item.at("name").get<std::string>();
        auto type = item.at("type").get<std::string>();
        require(used.insert(slot).second && !name.empty() && name.find('\0') == name.npos,
                "Duplicate slot or invalid name");
        require(type != "Unknown" && std::any_of(box.variables.begin(), box.variables.end(),
                [&](const auto& v) { return type == v.type; }), "Invalid slot type: " + type);
        slots.push_back({slot, name, type, item.at("required").get<bool>()});
    }
    std::sort(slots.begin(), slots.end(), [](const auto& a, const auto& b) { return a.slot < b.slot; });
    return slots;
}

void readGroups(sqlite3* db, VIToolbox& box, bool v2) {
    std::set<std::filesystem::path, PluginPathLess> libraries;
    std::map<std::string, std::size_t> index;
    std::set<std::string> names, keys;
    Rows groups(db, "SELECT id,name,position FROM node_groups ORDER BY position");
    sqlite3_int64 last = 0;
    while (groups.next()) {
        auto id = groups.text(0), name = groups.text(1);
        require(index.emplace(id, box.groups.size()).second && names.insert(name).second &&
                groups.integer(2) > last, "Invalid group or position");
        last = groups.integer(2);
        box.groups.push_back({id, name, {}});
    }
    std::string query = "SELECT n.type_key,n.group_id,n.name,n.position,n.inputs,n.outputs";
    if (v2) query += ",n.library,n.enabled,n.version";
    query += " FROM nodes n LEFT JOIN node_groups g ON g.id=n.group_id COLLATE BINARY ORDER BY g.position,n.position";
    Rows nodes(db, query.c_str());
    std::vector<sqlite3_int64> positions(box.groups.size());
    while (nodes.next()) {
        auto key = nodes.text(0), group = nodes.text(1);
        require(index.count(group) && keys.insert(key).second, "Unknown group or duplicate node: " + key);
        auto i = index.at(group);
        require(nodes.integer(3) > positions[i], "Invalid node position: " + key);
        positions[i] = nodes.integer(3);
        try {
            auto& source = box.sources[key];
            if (v2) {
                const auto enabled = nodes.integer(7);
                require(enabled == 0 || enabled == 1, "Invalid enabled flag");
                source = {nodes.optionalText(6), enabled == 1, nodes.optionalText(8)};
                if (!source.library.empty()) {
                    auto path = pluginPath(source.library);
                    require(libraries.insert(path).second, "Duplicate library: " + source.library);
                }
            }
            box.groups[i].types.push_back({key, nodes.text(2), readSlots(nodes.text(4), box),
                                           readSlots(nodes.text(5), box)});
        } catch (const std::exception& e) {
            throw std::runtime_error(key + ": " + e.what());
        }
    }
}
}

const VINodeTypeView* VIToolbox::find(const std::string& key) const {
    for (const auto& group : groups)
        for (const auto& node : group.types)
            if (node.typeKey == key) return &node;
    return nullptr;
}

const VIVariableTypeView* VIToolbox::find(VITypeId id) const {
    for (const auto& v : variables)
        if (v.typeId == id) return &v;
    return nullptr;
}

VIToolbox readToolbox(const std::filesystem::path& path, const char* version) {
    require(path.extension() == ".viconf" && std::filesystem::is_regular_file(path), "Expected .viconf file");
    sqlite3* raw = nullptr;
    int rc = sqlite3_open_v2(path.u8string().c_str(), &raw, SQLITE_OPEN_READONLY, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    require(rc == SQLITE_OK, "Cannot open toolbox");
    auto exec = [&](const char* sql) {
        if (sqlite3_exec(raw, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(raw));
    };
    exec("PRAGMA foreign_keys=ON; PRAGMA trusted_schema=OFF; BEGIN");
    auto check = [&](const char* sql, int expected) {
        Rows rows(raw, sql);
        require(rows.next() && rows.integer(0) == expected, sql);
    };
    check("PRAGMA application_id", 0x56494346);
    Rows format(raw, "PRAGMA user_version");
    require(format.next(), "Missing toolbox version");
    const auto revision = format.integer(0);
    require(revision == 1 || revision == 2, "Unsupported toolbox version");
    check("SELECT count(*) FROM sqlite_schema WHERE type='table' AND name IN "
          "('settings','variable_types','node_groups','nodes')", 4);
    // Check declared columns even when the catalog has no groups or nodes.
    auto schema = [&](const char* table, std::map<std::string, std::string> columns) {
        auto sql = std::string("PRAGMA table_xinfo(") + table + ")";
        Rows rows(raw, sql.c_str());
        while (rows.next()) {
            auto name = rows.text(1);
            auto it = columns.find(name);
            require(it != columns.end() && sqlite3_stricmp(rows.text(2).c_str(), it->second.c_str()) == 0 &&
                    rows.integer(6) == 0, std::string("Invalid column: ") + table + "." + name);
            columns.erase(it);
        }
        require(columns.empty(), std::string("Missing column in ") + table);
    };
    schema("settings", {{"key","TEXT"},{"value","TEXT"}});
    schema("variable_types", {{"type_id","INTEGER"},{"name","TEXT"},{"category","INTEGER"}});
    schema("node_groups", {{"id","TEXT"},{"name","TEXT"},{"position","INTEGER"}});
    std::map<std::string, std::string> columns{{"type_key","TEXT"},{"group_id","TEXT"},{"name","TEXT"},
                                             {"position","INTEGER"},{"inputs","TEXT"},{"outputs","TEXT"}};
    if (revision == 2) columns.insert({{"library","TEXT"},{"enabled","INTEGER"},{"version","TEXT"}});
    schema("nodes", columns);
    VIToolbox box;
    readSettings(raw, box, version);
    readVariables(raw, box);
    readGroups(raw, box, revision == 2);
    exec("COMMIT");
    return box;
}
}
