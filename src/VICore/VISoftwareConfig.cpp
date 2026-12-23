#include "VISoftwareConfig.h"
#include "VIPluginManager.h"
#include "VIVariableManager.h"
#include <cmath>
#include <limits>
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

void readSettings(sqlite3* db, VISoftwareSettings& s, const char* version) {
    std::map<std::string, std::string> values;
    Rows rows(db, "SELECT key,value FROM settings");
    while (rows.next()) require(values.emplace(rows.text(0), rows.text(1)).second, "Duplicate setting");
    auto get = [&](const char* key) {
        require(values.count(key), std::string("Missing setting: ") + key);
        return values.at(key);
    };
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

void readVariables(sqlite3* db, VISoftwareConfig& config) {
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
                !config.find(static_cast<VITypeId>(id)), "Invalid or duplicate variable type: " + name);
        config.variables.push_back({name, static_cast<VITypeId>(id), static_cast<VITypeCategory>(category)});
    }
    require(!config.variables.empty(), "Empty variable_types");
}

template<class T>
T integerDefault(const json::Json& value) {
    if constexpr (sizeof(T) == 8) {
        auto s = value.get<std::string>();
        T n{};
        auto result = std::from_chars(s.data(), s.data()+s.size(), n);
        require(result.ec == std::errc{} && std::to_string(n) == s, "Invalid 64-bit default");
        return n;
    }
    require(value.is_number_integer() && value.get<double>() >= (std::numeric_limits<T>::min)() &&
            value.get<double>() <= (std::numeric_limits<T>::max)(), "Integer default out of range");
    return value.get<T>();
}

VIVariableManager::Value scalarDefault(VITypeId type, const json::Json& value) {
    switch (type) {
    case VITypeId::Bool:
        require(value.is_boolean(), "Expected Bool default");
        return value.get<bool>();
    case VITypeId::String: return value.get<std::string>();
    case VITypeId::Int8: return integerDefault<std::int8_t>(value);
    case VITypeId::UInt8: return integerDefault<std::uint8_t>(value);
    case VITypeId::Int16: return integerDefault<std::int16_t>(value);
    case VITypeId::UInt16: return integerDefault<std::uint16_t>(value);
    case VITypeId::Int32: return integerDefault<std::int32_t>(value);
    case VITypeId::UInt32: return integerDefault<std::uint32_t>(value);
    case VITypeId::Int64: return integerDefault<std::int64_t>(value);
    case VITypeId::UInt64: return integerDefault<std::uint64_t>(value);
    case VITypeId::Float:
        require(value.is_number() && std::isfinite(value.get<float>()), "Invalid Float default");
        return value.get<float>();
    case VITypeId::Double:
        require(value.is_number() && std::isfinite(value.get<double>()), "Invalid Double default");
        return value.get<double>();
    default: throw std::invalid_argument("Unsupported input default type");
    }
}

// 把节点的一组端口从 JSON 转成按槽号排序的视图。
// 槽号可以不连续，调用方应按 slot 匹配。
std::vector<VISlotView> readSlots(const std::string& text, const VISoftwareConfig& config, bool input) {
    auto list = json::parse(text);
    require(list.is_array() && list.size() <= 256, "Expected slot array");
    std::vector<VISlotView> slots;
    std::set<unsigned> used;
    for (const auto& item : list) {
        const auto extra = input ? item.count("role") + item.count("defaultValue") : 0;
        require(item.is_object() && item.size() == 4 + extra && item.at("slot").is_number_unsigned() &&
                item.at("slot") <= 255 && item.at("required").is_boolean(), "Invalid slot fields");
        auto slot = item.at("slot").get<unsigned>();
        auto name = item.at("name").get<std::string>();
        VISlotView view{slot, name, {}, item.at("required").get<bool>()};
        require(used.insert(slot).second && !name.empty() && name.find('\0') == name.npos,
                "Duplicate slot or invalid name");
        auto validate = [&](const std::string& type) {
            require(type != "Unknown" && std::any_of(config.variables.begin(), config.variables.end(),
                    [&](const auto& v) { return type == v.type; }), "Invalid slot type: " + type);
        };
        // 多类型端口列出允许绑定的类型，单类型端口直接声明 type。
        if (item.contains("acceptedTypes")) {
            view.acceptedTypes = item.at("acceptedTypes").get<std::vector<std::string>>();
            std::set<std::string> unique;
            require(!view.acceptedTypes.empty(), "Empty acceptedTypes");
            for (const auto& type : view.acceptedTypes) {
                validate(type);
                require(unique.insert(type).second, "Duplicate accepted type");
            }
        } else {
            view.type = item.at("type").get<std::string>();
            validate(view.type);
        }
        if (item.contains("role")) {
            view.role = item.at("role").get<std::string>();
            require(view.role == "data" || view.role == "option", "Invalid input role");
        }
        // 工具箱只保存默认值本身，创建运行时值时要从端口定义补上类型，因此这里要求类型唯一。
        if (item.contains("defaultValue")) {
            require(!view.type.empty(), "Toolbox default needs a single type");
            const auto& value = item.at("defaultValue");
            for (const auto& v : config.variables)
                if (v.type == view.type) scalarDefault(v.typeId, value);
            view.defaultJson = value.dump();
        }
        slots.push_back(std::move(view));
    }
    std::sort(slots.begin(), slots.end(), [](const auto& a, const auto& b) { return a.slot < b.slot; });
    return slots;
}

// 分两次读取以保留空分组，并让节点通过组 ID 定位到已排好序的分组。
void readGroups(sqlite3* db, VISoftwareConfig& config, bool v2) {
    auto& box = config.toolbox;
    std::set<std::filesystem::path, PluginPathLess> libraries;
    std::map<std::string, std::size_t> index;
    std::set<std::string> names, keys;
    // index 记录组在向量中的下标。position 只决定顺序，无须连续。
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
    // 各组独立检查节点位置递增，不同组可以使用相同的位置编号。
    std::vector<sqlite3_int64> positions(box.groups.size());
    while (nodes.next()) {
        auto key = nodes.text(0), group = nodes.text(1);
        require(index.count(group) && keys.insert(key).second, "Unknown group or duplicate node: " + key);
        auto i = index.at(group);
        require(nodes.integer(3) > positions[i], "Invalid node position: " + key);
        positions[i] = nodes.integer(3);
        try {
            // 旧版没有插件列，沿用 Source 的默认值，由宿主提供工厂。
            auto& source = box.sources[key];
            if (v2) {
                const auto enabled = nodes.integer(7);
                require(enabled == 0 || enabled == 1, "Invalid enabled flag");
                source = {nodes.optionalText(6), enabled == 1, nodes.optionalText(8)};
                if (!source.library.empty()) {
                    // 此处校验路径格式及重复声明，实际加载和 API 版本检查留给插件管理器。
                    auto path = pluginPath(source.library);
                    require(libraries.insert(path).second, "Duplicate library: " + source.library);
                }
            }
            box.groups[i].types.push_back({key, nodes.text(2), readSlots(nodes.text(4), config, true),
                                           readSlots(nodes.text(5), config, false)});
        } catch (const std::exception& e) {
            throw std::runtime_error(key + ": " + e.what());
        }
    }
}
}

// 实例默认值携带 type 和 value。
// 先核对软件支持的类型和端口约束，再构造运行时值。
std::unique_ptr<VIVariant> VISoftwareConfig::inputDefault(const std::string& key, unsigned slot,
                                                   const std::string& typedJson, bool legacy) const {
    auto item = json::parse(typedJson);
    require(item.is_object() && item.size() == 2 && item.at("type").is_string(), "Invalid typed default");
    for (const auto& v : variables) {
        if (v.type == item.at("type") && accepts(key, true, slot, v.typeId, legacy))
            return VIVariableManager::makeValue(0, {}, v.typeId, scalarDefault(v.typeId, item.at("value")));
    }
    throw std::invalid_argument("Default type not accepted at input " + std::to_string(slot));
}

bool VISoftwareConfig::accepts(const std::string& key, bool input, std::size_t slot, VITypeId type, bool legacy) const {
    const auto* node = toolbox.find(key);
    const auto* variable = find(type);
    if (!node || !variable) return false;
    // 旧版文本节点把末尾六个输入当作数据。读取旧工程时不能套用新布局的选项类型限制。
    if (legacy && key == "System.Text" && input && slot >= 250 && slot <= 255)
        return type >= VITypeId::Int8 && type <= VITypeId::String;
    const auto& slots = input ? node->inputs : node->outputs;
    return std::any_of(slots.begin(), slots.end(), [&](const auto& s) {
        return s.slot == slot && (s.type == variable->type ||
            std::find(s.acceptedTypes.begin(), s.acceptedTypes.end(), variable->type) != s.acceptedTypes.end());
    });
}

const VINodeTypeView* VIToolbox::find(const std::string& key) const {
    for (const auto& group : groups)
        for (const auto& node : group.types)
            if (node.typeKey == key) return &node;
    return nullptr;
}

const VIVariableTypeView* VISoftwareConfig::find(VITypeId id) const {
    for (const auto& v : variables)
        if (v.typeId == id) return &v;
    return nullptr;
}

VISoftwareConfig readSoftwareConfig(const std::filesystem::path& path, const char* version) {
    require(path.extension() == ".viconf" && std::filesystem::is_regular_file(path), "Expected .viconf file");
    sqlite3* raw = nullptr;
    int rc = sqlite3_open_v2(path.u8string().c_str(), &raw, SQLITE_OPEN_READONLY, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    require(rc == SQLITE_OK, "Cannot open software configuration");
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
    require(format.next(), "Missing software configuration version");
    const auto revision = format.integer(0);
    require(revision == 1 || revision == 2, "Unsupported software configuration version");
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
    VISoftwareConfig config;
    readSettings(raw, config.settings, version);
    readVariables(raw, config);
    readGroups(raw, config, revision == 2);
    exec("COMMIT");
    return config;
}
}
