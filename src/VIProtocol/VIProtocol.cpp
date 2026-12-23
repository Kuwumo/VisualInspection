#include "VIBase/VIJson.h"
// 作者：YJ
// 修改时间：2026-12-18

#include "VIProtocol.h"
#include "VICore/VICore.h"

#ifdef VISUALINSPECTION_HAS_VILOG
#include "VILog/VILogger.h"
#endif

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace vi::protocol {
namespace {
// 单帧按字节限长。请求编号按连接累计，达到上限后要求重连，以限制去重集合占用的内存。
constexpr std::size_t maxFrame = 1048576;
constexpr std::size_t maxIds = 65536;

using json::Json;

const Json* lookup(const Json& object, std::string_view key) {
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &*it;
}

// JSON 库可能把正整数保存为无符号数，转为有符号数前先检查上界，避免大值变成负数。
std::int64_t signedNumber(const Json& value) {
    if (!value.is_number_integer() || (value.is_number_unsigned() && value.get<std::uint64_t>() > INT64_MAX))
        throw vi::core::VIFault({"INVALID_PARAMS", "整数超出范围或格式无效", {}});
    return value.get<std::int64_t>();
}

Json optionalId(const std::optional<std::uint64_t>& id) {
    return id ? Json(std::to_string(*id)) : Json(nullptr);
}

std::string base64Encode(const std::vector<std::uint8_t>& bytes) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const unsigned n = (bytes[i] << 16) | ((i + 1 < bytes.size() ? bytes[i + 1] : 0) << 8) |
                           (i + 2 < bytes.size() ? bytes[i + 2] : 0);
        out.push_back(table[(n >> 18) & 63]);
        out.push_back(table[(n >> 12) & 63]);
        out.push_back(i + 1 < bytes.size() ? table[(n >> 6) & 63] : '=');
        out.push_back(i + 2 < bytes.size() ? table[n & 63] : '=');
    }
    return out;
}

std::vector<std::uint8_t> base64Decode(std::string_view text) {
    auto value = [](char ch) -> int {
        if (ch >= 'A' && ch <= 'Z') return ch - 'A';
        if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
        if (ch >= '0' && ch <= '9') return ch - '0' + 52;
        if (ch == '+') return 62;
        if (ch == '/') return 63;
        return -1;
    };
    if (text.size() % 4 != 0) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "Base64 无效", {}});
    }
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < text.size(); i += 4) {
        const int a = value(text[i]);
        const int b = value(text[i + 1]);
        const int c = text[i + 2] == '=' ? 0 : value(text[i + 2]);
        const int d = text[i + 3] == '=' ? 0 : value(text[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "Base64 无效", {}});
        }
        const unsigned n = (a << 18) | (b << 12) | (c << 6) | d;
        out.push_back(static_cast<std::uint8_t>(n >> 16));
        if (text[i + 2] != '=') out.push_back(static_cast<std::uint8_t>(n >> 8));
        if (text[i + 3] != '=') out.push_back(static_cast<std::uint8_t>(n));
    }
    // 重新编码后逐字节比较，拒绝填充位置或末尾补位不规范的表示。
    if (base64Encode(out) != text) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "Base64 无效", {}});
    }
    return out;
}

std::string errorLine(const std::optional<std::string>& id, std::string_view code, std::string_view message,
                      const std::map<std::string, std::string>& details = {}) {
    Json error = {{"code", code}, {"message", message}, {"details", details}};
    return Json{{"v", 1}, {"id", id ? Json(*id) : Json(nullptr)}, {"ok", false},
                {"error", std::move(error)}}.dump() + '\n';
}

std::string okLine(std::string_view id, Json result) {
    return Json{{"v", 1}, {"id", id}, {"ok", true}, {"result", std::move(result)}}.dump() + '\n';
}

const Json& requireObject(const Json& value) {
    if (!value.is_object()) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "参数必须是对象", {}});
    }
    return value;
}

std::string requireString(const Json& object, std::string_view key, bool allowEmpty = false) {
    const auto* field = lookup(object, key);
    if (!field || !field->is_string() || (!allowEmpty && field->get_ref<const std::string&>().empty())) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少或非法字符串字段", {{"field", std::string("params.") + std::string(key)}}});
    }
    for (unsigned char ch : field->get_ref<const std::string&>()) {
        if (ch < 0x20) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少或非法字符串字段", {{"field", std::string("params.") + std::string(key)}}});
        }
    }
    return field->get<std::string>();
}

bool optionalBool(const Json& object, std::string_view key, bool fallback) {
    const auto* field = lookup(object, key);
    if (!field) return fallback;
    if (!field->is_boolean()) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "布尔字段类型错误", {}});
    }
    return field->get<bool>();
}

// 工程和运行等数值编号采用无前导零的正整数字符串。请求信封中的 id 另有字符规则。
std::uint64_t parseId(std::string_view text) {
    if (text.empty() || text.front() == '0') {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "编号格式无效", {}});
    }
    std::uint64_t value = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9') {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "编号格式无效", {}});
        }
        const auto digit = static_cast<std::uint64_t>(ch - '0');
        if (value > (UINT64_MAX - digit) / 10) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "编号超出范围", {}});
        }
        value = value * 10 + digit;
    }
    return value;
}

std::int64_t parseIndex(const Json& object, std::string_view key) {
    const auto* field = lookup(object, key);
    if (!field) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "下标必须是整数", {}});
    }
    return signedNumber(*field);
}

void rejectUnknown(const Json& object, std::initializer_list<std::string_view> allowed) {
    for (const auto& item : object.items()) {
        bool found = false;
        for (auto key : allowed) {
            if (item.key() == key) found = true;
        }
        if (!found) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "存在未定义字段", {{"field", item.key()}}});
        }
    }
}

vi::core::VITypeId parseType(std::string_view name) {
    using vi::core::VITypeId;
    if (name == "Unknown") return VITypeId::Unknown;
    if (name == "Int8") return VITypeId::Int8;
    if (name == "UInt8") return VITypeId::UInt8;
    if (name == "Int16") return VITypeId::Int16;
    if (name == "UInt16") return VITypeId::UInt16;
    if (name == "Int32") return VITypeId::Int32;
    if (name == "UInt32") return VITypeId::UInt32;
    if (name == "Int64") return VITypeId::Int64;
    if (name == "UInt64") return VITypeId::UInt64;
    if (name == "Float") return VITypeId::Float;
    if (name == "Double") return VITypeId::Double;
    if (name == "Bool") return VITypeId::Bool;
    if (name == "String") return VITypeId::String;
    if (name == "Char") return VITypeId::Char;
    if (name == "Array") return VITypeId::Array;
    if (name == "Struct") return VITypeId::Struct;
    if (name == "Enum") return VITypeId::Enum;
    throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "不支持的变量类型", {}});
}

std::string typeName(vi::core::VITypeId type) {
    using vi::core::VITypeId;
    switch (type) {
    case VITypeId::Unknown: return "Unknown";
    case VITypeId::Int8: return "Int8";
    case VITypeId::UInt8: return "UInt8";
    case VITypeId::Int16: return "Int16";
    case VITypeId::UInt16: return "UInt16";
    case VITypeId::Int32: return "Int32";
    case VITypeId::UInt32: return "UInt32";
    case VITypeId::Int64: return "Int64";
    case VITypeId::UInt64: return "UInt64";
    case VITypeId::Float: return "Float";
    case VITypeId::Double: return "Double";
    case VITypeId::Bool: return "Bool";
    case VITypeId::String: return "String";
    case VITypeId::Char: return "Char";
    case VITypeId::Array: return "Array";
    case VITypeId::Struct: return "Struct";
    case VITypeId::Enum: return "Enum";
    default: return "Unknown";
    }
}

vi::core::VIValue parseValue(vi::core::VITypeId type, const Json& json, int depth);

// 根据调用方声明的类型解释 JSON。数组元素各自携带类型，递归时逐层限制嵌套深度。
vi::core::VIValue parseValue(vi::core::VITypeId type, const Json& json, int depth) {
    vi::core::VIValue value;
    value.type = type;
    using vi::core::VITypeId;
    if (type == VITypeId::Unknown) {
        if (!json.is_null()) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "Unknown 只能是 null", {}});
        return value;
    }
    if (type == VITypeId::Bool) {
        if (!json.is_boolean()) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "布尔值类型错误", {}});
        value.boolean = json.get<bool>();
        return value;
    }
    // 普通字符串直接传文本，含任意字节的字符串可用 base64 对象，并记录其来源供回包时使用。
    if (type == VITypeId::String) {
        if (json.is_string()) {
            value.text = json.get_ref<const std::string&>();
            return value;
        }
        if (json.is_object() && json.contains("base64") && json.size() == 1) {
            const auto bytes = base64Decode(json.at("base64").get_ref<const std::string&>());
            value.text.assign(bytes.begin(), bytes.end());
            value.binaryText = true;
            return value;
        }
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "字符串值无效", {}});
    }
    if (type == VITypeId::Struct) {
        if (!json.is_object() || !json.contains("base64") || json.size() != 1) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "结构体值无效", {}});
        }
        value.bytes = base64Decode(json.at("base64").get_ref<const std::string&>());
        return value;
    }
    // 数组保留元素的编号、名称和类型。元素编号特许使用 "0"，其余编号沿用正整数校验。
    if (type == VITypeId::Array) {
        if (depth >= 32 || !json.is_array()) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "数组无效或嵌套过深", {}});
        }
        for (const auto& item : json) {
            requireObject(item);
            rejectUnknown(item, {"id", "name", "type", "value"});
            vi::core::VIArrayElement element;
            const auto idText = requireString(item, "id");
            element.id = idText == "0" ? 0 : parseId(idText);
            const auto* nameField = lookup(item, "name");
            if (!nameField || !nameField->is_string()) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "数组元素名称无效", {}});
            }
            element.name = nameField->get_ref<const std::string&>();
            if (!item.contains("value")) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "数组元素缺少值", {}});
            }
            element.value = parseValue(parseType(requireString(item, "type")), item.at("value"), depth + 1);
            value.array.push_back(std::move(element));
        }
        return value;
    }
    if (type == VITypeId::Enum) {
        requireObject(json);
        rejectUnknown(json, {"aliases", "values", "selected"});
        const auto* aliases = lookup(json, "aliases");
        const auto* values = lookup(json, "values");
        if (!aliases || !values || !aliases->is_array() || !values->is_array() ||
            aliases->empty() || aliases->size() != values->size()) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "枚举定义无效", {}});
        }
        for (std::size_t i = 0; i < aliases->size(); ++i) {
            if ((*aliases)[i].is_string()) {
                value.enumeration.aliases.push_back((*aliases)[i].get<std::string>());
            } else if ((*aliases)[i].is_object() && (*aliases)[i].contains("base64") &&
                       (*aliases)[i].size() == 1) {
                const auto bytes = base64Decode((*aliases)[i].at("base64").get<std::string>());
                value.enumeration.aliases.emplace_back(bytes.begin(), bytes.end());
            } else {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "枚举别名无效", {}});
            }
            if (!(*values)[i].is_string()) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "枚举值无效", {}});
            }
            value.enumeration.values.push_back(parseValue(VITypeId::Int64, (*values)[i], depth).integer);
        }
        const auto selected = parseIndex(json, "selected");
        if (selected < 0 || static_cast<std::size_t>(selected) >= value.enumeration.aliases.size()) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "枚举下标无效", {}});
        }
        value.enumeration.selected = static_cast<std::size_t>(selected);
        return value;
    }
    if (type == VITypeId::Float || type == VITypeId::Double) {
        // 普通 JSON 数字只接受有限值。
        // bits 用固定宽度的十六进制串表达浮点位型，可传递无穷大等特殊值。
        if (json.is_object() && json.contains("bits")) {
            const auto& bits = json.at("bits").get_ref<const std::string&>();
            const auto width = type == VITypeId::Float ? 8u : 16u;
            if (bits.size() != width) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "浮点位型长度错误", {}});
            std::uint64_t raw = 0;
            for (char ch : bits) {
                raw <<= 4;
                if (ch >= '0' && ch <= '9') raw += static_cast<unsigned>(ch - '0');
                else if (ch >= 'a' && ch <= 'f') raw += static_cast<unsigned>(ch - 'a' + 10);
                else if (ch >= 'A' && ch <= 'F') raw += static_cast<unsigned>(ch - 'A' + 10);
                else throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "浮点位型无效", {}});
            }
            if (type == VITypeId::Float) {
                float number = 0;
                const auto narrowed = static_cast<std::uint32_t>(raw);
                std::memcpy(&number, &narrowed, sizeof(number));
                value.real = number;
            } else {
                double number = 0;
                std::memcpy(&number, &raw, sizeof(number));
                value.real = number;
            }
            value.specialReal = true;
            return value;
        }
        if (!json.is_number()) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "浮点值无效", {}});
        value.real = json.get<double>();
        if (!std::isfinite(value.real)) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "浮点值必须有限", {}});
        if (type == VITypeId::Float) {
            const float narrowed = static_cast<float>(value.real);
            if (!std::isfinite(narrowed)) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "浮点值超出范围", {}});
            value.real = narrowed;
        }
        return value;
    }
    // 64 位整数用十进制字符串传输，避免客户端按双精度浮点数读取时丢失低位。
    if (type == VITypeId::Int64 || type == VITypeId::UInt64) {
        if (!json.is_string()) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "64 位整数必须是字符串", {}});
        const auto& text = json.get_ref<const std::string&>();
        if (type == VITypeId::UInt64) {
            value.unsignedInteger = text == "0" ? 0 : parseId(text);
            return value;
        }
        const bool negative = !text.empty() && text.front() == '-';
        const auto digits = negative ? std::string_view(text).substr(1) : std::string_view(text);
        if (digits.empty() || (digits.size() > 1 && digits.front() == '0') || digits == "0" && negative) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "64 位整数格式无效", {}});
        }
        for (char ch : digits) {
            if (ch < '0' || ch > '9') throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "64 位整数格式无效", {}});
        }
        try {
            value.integer = std::stoll(text);
        } catch (...) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "64 位整数超出范围", {}});
        }
        return value;
    }
    value.integer = signedNumber(json);

    auto rejectRange = [] { throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "整数超出类型范围", {}}); };
    if (type == VITypeId::Int8 && (value.integer < -128 || value.integer > 127)) rejectRange();
    if (type == VITypeId::UInt8 && (value.integer < 0 || value.integer > 255)) rejectRange();
    if (type == VITypeId::Int16 && (value.integer < -32768 || value.integer > 32767)) rejectRange();
    if (type == VITypeId::UInt16 && (value.integer < 0 || value.integer > 65535)) rejectRange();
    if (type == VITypeId::Int32 && (value.integer < -2147483647LL - 1 || value.integer > 2147483647LL)) rejectRange();
    if (type == VITypeId::UInt32 && (value.integer < 0 || value.integer > 4294967295LL)) rejectRange();
    if (type == VITypeId::Char && (value.integer < 0 || value.integer > 255)) rejectRange();
    value.unsignedInteger = value.integer < 0 ? 0 : static_cast<std::uint64_t>(value.integer);
    value.character = static_cast<char>(value.integer);
    return value;
}

// 与 parseValue 的表示保持对应，尤其要区分数值、十进制字符串和携带原始字节的对象。
Json encodeValue(const vi::core::VIValue& value) {
    using vi::core::VITypeId;
    switch (value.type) {
    case VITypeId::Unknown: return nullptr;
    case VITypeId::Bool: return value.boolean;
    case VITypeId::Char: return static_cast<unsigned char>(value.character);
    case VITypeId::Int64: return std::to_string(value.integer);
    case VITypeId::UInt64: return std::to_string(value.unsignedInteger);
    case VITypeId::Float:
    case VITypeId::Double:
        if (value.specialReal) {
            char buffer[17];
            if (value.type == VITypeId::Float) {
                float number = static_cast<float>(value.real);
                std::uint32_t raw = 0;
                std::memcpy(&raw, &number, sizeof(raw));
                std::snprintf(buffer, sizeof(buffer), "%08x", raw);
            } else {
                std::uint64_t raw = 0;
                std::memcpy(&raw, &value.real, sizeof(raw));
                std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(raw));
            }
            return Json{{"bits", buffer}};
        }
        return value.real;
    case VITypeId::String:
        if (value.binaryText) {
            return Json{{"base64", base64Encode({value.text.begin(), value.text.end()})}};
        }
        return value.text;
    case VITypeId::Struct:
        return Json{{"base64", base64Encode(value.bytes)}};
    case VITypeId::Enum: {
        Json aliases = Json::array(), values = Json::array();
        for (const auto& alias : value.enumeration.aliases) {
            try {
                (void)Json(alias).dump();
                aliases.push_back(alias);
            } catch (const Json::type_error&) {
                aliases.push_back(Json{{"base64", base64Encode({alias.begin(), alias.end()})}});
            }
        }
        for (auto number : value.enumeration.values) values.push_back(std::to_string(number));
        return Json{{"aliases", std::move(aliases)}, {"values", std::move(values)},
                    {"selected", value.enumeration.selected}};
    }
    case VITypeId::Array: {
        Json elements = Json::array();
        for (const auto& item : value.array) {
            elements.push_back(Json{{"id", std::to_string(item.id)}, {"name", item.name},
                                    {"type", typeName(item.value.type)}, {"value", encodeValue(item.value)}});
        }
        return elements;
    }
    default:
        if (value.type == VITypeId::UInt8 || value.type == VITypeId::UInt16 || value.type == VITypeId::UInt32)
            return value.unsignedInteger;
        return value.integer;
    }
}

Json encodeRun(const vi::core::VIRunView& run, bool statusShape) {
    Json result = {{"runId", std::to_string(run.runId)}, {"state", run.state}, {"error", nullptr}};
    if (run.error) {
        result["error"] = {{"code", run.error->code}, {"message", run.error->message},
                           {"details", run.error->details}};
    }
    if (statusShape) {
        result["projectId"] = std::to_string(run.projectId);
        result["taskId"] = run.taskId ? Json(*run.taskId) : Json(nullptr);
        result["nodeId"] = run.nodeId ? Json(*run.nodeId) : Json(nullptr);
        result["mode"] = run.mode;
    }
    return result;
}

Json waitResult(const vi::core::VIRunView& run, bool timedOut) {
    auto result = encodeRun(run, false);
    result["timedOut"] = timedOut;
    return result;
}
}

// 每条控制连接独占一份会话状态。
// 宿主在同一事件循环中依次调用 feed、poll 和 disconnect。
struct VIProtocol::Impl {
    Impl(vi::core::VICore& core, vi::log::VILogger* logger, std::filesystem::path work)
        : core(core), logger(logger), work(std::move(work)) {}

    vi::core::VICore& core;
    vi::log::VILogger* logger = nullptr;
    std::filesystem::path work;
    std::string buffer;
    std::unordered_set<std::string> ids;
    bool close = false;
    struct Wait {
        std::string id;
        std::uint64_t runId = 0;
        std::chrono::steady_clock::time_point deadline;
    };
    std::optional<Wait> waiting;

    void log(int level, const std::string& message) {
#ifdef VISUALINSPECTION_HAS_VILOG
        if (!logger) return;
        logger->write(level == 0 ? vi::log::Level::debug : level == 1 ? vi::log::Level::info : vi::log::Level::err,
                      message, __FILE__, __LINE__);
#else
        (void)level;
        (void)message;
#endif
    }

    std::filesystem::path resolveProject(const std::string& relative) {
        if (relative.empty() || relative.find("..") != std::string::npos || relative.find(':') != std::string::npos ||
            relative.front() == '/' || relative.front() == '\\' || relative.size() < 7 ||
            relative.substr(relative.size() - 6) != ".vipro") {
            throw vi::core::VIFault(vi::core::VIError{"PATH_DENIED", "工程路径不被允许", {}});
        }
        for (unsigned char ch : relative) {
            if (ch < 0x20) {
                throw vi::core::VIFault(vi::core::VIError{"PATH_DENIED", "工程路径不被允许", {}});
            }
        }
        // 已有文件直接解析实际路径。新工程尚无文件可解析，先确认父目录存在，再拼回文件名。
        const auto root = std::filesystem::weakly_canonical(work / std::filesystem::u8path(core.settings().projectDirectory));
        auto path = work / std::filesystem::u8path(core.settings().projectDirectory) / std::filesystem::u8path(relative);
        std::filesystem::path resolved;
        if (std::filesystem::exists(path)) {
            resolved = std::filesystem::weakly_canonical(path);
        } else {
            const auto parent = path.parent_path();
            if (!std::filesystem::exists(parent)) {
                throw vi::core::VIFault(vi::core::VIError{"PATH_DENIED", "工程路径不被允许", {}});
            }
            resolved = std::filesystem::weakly_canonical(parent) / path.filename();
        }
        const auto rootText = root.generic_string();
        const auto pathText = resolved.generic_string();
        // 比较时保留目录分隔符，避免把与根目录同名前缀的相邻目录误判为其子目录。
        if (pathText != rootText && pathText.rfind(rootText + "/", 0) != 0) {
            throw vi::core::VIFault(vi::core::VIError{"PATH_DENIED", "工程路径不被允许", {}});
        }
        return resolved;
    }

    std::string resolveLog(const std::string& relative) {
        if (relative.rfind("logs/", 0) != 0 || relative.find("..") != std::string::npos || relative.size() < 10 ||
            relative.substr(relative.size() - 4) != ".log") {
            throw vi::core::VIFault(vi::core::VIError{"PATH_DENIED", "日志路径不被允许", {}});
        }
        for (unsigned char ch : relative) {
            if (ch < 0x20) {
                throw vi::core::VIFault(vi::core::VIError{"PATH_DENIED", "日志路径不被允许", {}});
            }
        }
        const auto root = std::filesystem::weakly_canonical(work / "logs");
        auto path = work / std::filesystem::u8path(relative);
        std::filesystem::path resolved;
        if (std::filesystem::exists(path)) {
            resolved = std::filesystem::weakly_canonical(path);
        } else {
            const auto parent = path.parent_path();
            if (!std::filesystem::exists(parent)) {
                std::filesystem::create_directories(parent);
            }
            resolved = std::filesystem::weakly_canonical(parent) / path.filename();
        }
        const auto rootText = root.generic_string();
        const auto pathText = resolved.generic_string();
        if (pathText != rootText && pathText.rfind(rootText + "/", 0) != 0) {
            throw vi::core::VIFault(vi::core::VIError{"PATH_DENIED", "日志路径不被允许", {}});
        }
        return relative;
    }

    std::string relativeProject(const std::string& absolute) const {
        const auto root = std::filesystem::absolute(work / std::filesystem::u8path(core.settings().projectDirectory)).lexically_normal();
        return std::filesystem::relative(std::filesystem::u8path(absolute), root).generic_u8string();
    }

    // 一次只处理去掉行尾的一帧。尽早提取字符串 id，使信封校验失败时也能关联原请求。
    std::string handle(const std::string& line) {

        Json request;
        try {
            request = json::parse(line);
        } catch (...) {
            return errorLine(std::nullopt, "INVALID_JSON", "无法解析请求");
        }
        if (!request.is_object()) {
            return errorLine(std::nullopt, "INVALID_REQUEST", "请求必须是对象");
        }
        const auto* idField = lookup(request, "id");
        std::optional<std::string> id;
        if (idField && idField->is_string()) {
            id = idField->get_ref<const std::string&>();
        }
        try {
            for (const auto& item : request.items()) {
                if (item.key() != "v" && item.key() != "id" && item.key() != "cmd" && item.key() != "params") {
                    throw vi::core::VIFault(vi::core::VIError{"INVALID_REQUEST", "请求信封不合法", {}});
                }
            }
            const auto* version = lookup(request, "v");
            const auto* cmd = lookup(request, "cmd");
            const auto* params = lookup(request, "params");
            if (!version || !version->is_number() || !id || !cmd || !cmd->is_string() ||
                !params || !params->is_object()) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_REQUEST", "请求信封不合法", {}});
            }
            if (!version->is_number_integer() || *version != 1) {
                throw vi::core::VIFault(vi::core::VIError{"UNSUPPORTED_VERSION", "不支持的协议版本", {}});
            }
            if (id->empty() || id->size() > 64) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_REQUEST", "请求编号不合法", {}});
            }
            for (char ch : *id) {
                if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-')) {
                    throw vi::core::VIFault(vi::core::VIError{"INVALID_REQUEST", "请求编号不合法", {}});
                }
            }
            // 通过信封校验后、执行命令前登记编号。即使命令失败或延迟回复，同一连接也不能复用该编号。
            if (ids.size() >= maxIds) {
                close = true;
                return errorLine(id, "RECONNECT_REQUIRED", "请求编号已用尽");
            }
            if (!ids.insert(*id).second) {
                throw vi::core::VIFault(vi::core::VIError{"DUPLICATE_ID", "请求编号重复", {}});
            }
            const auto& command = cmd->get_ref<const std::string&>();
            log(0, "收到指令 " + command + " id=" + *id);
            auto result = dispatch(command, *params, *id);
            // 空的 optional 表示稍后由 poll 回复，避免把等待中的请求提前包装成成功响应。
            if (!result) {
                return {};
            }
            auto reply = okLine(*id, std::move(*result));
            if (reply.size() > maxFrame + 1) {
                return errorLine(id, "RESULT_TOO_LARGE", "回复超过长度上限");
            }
            return reply;
        } catch (const vi::core::VIFault& fault) {
            log(2, std::string("指令失败 ") + fault.error().code);
            return errorLine(id, fault.error().code, fault.error().message, fault.error().details);
        } catch (const Json::exception&) {
            return errorLine(id, "INVALID_PARAMS", "字段类型错误");
        } catch (const std::exception&) {
            return errorLine(id, "INTERNAL_ERROR", "内部错误");
        }
    }

    std::optional<Json> dispatch(const std::string& cmd, const Json& params, const std::string& id) {
        if (cmd == "system.ping") {
            rejectUnknown(params, {});
            return Json{{"pong", true}};
        }
        if (cmd == "system.version") {
            rejectUnknown(params, {});
            Json logVersion = nullptr;
#ifdef VISUALINSPECTION_HAS_VILOG
            logVersion = vi::log::version();
#endif
            return Json{{"protocol", 1}, {"coreVersion", vi::core::VICore::version()}, {"logVersion", logVersion}};
        }
        if (cmd == "system.status") {
            rejectUnknown(params, {});
            const auto status = core.status();
            return Json{{"currentProjectId", optionalId(status.currentProjectId)},
                        {"openProjectCount", status.openProjectCount}, {"activeRunId", optionalId(status.activeRunId)},
                        {"logEnabled", logger != nullptr}};
        }
        if (cmd == "system.settings") {
            rejectUnknown(params, {});
            const auto s = core.settings();
            return Json{{"runtimeVersion", s.runtimeVersion}, {"listenHost", s.listenHost}, {"listenPort", s.listenPort},
                        {"projectDirectory", s.projectDirectory}, {"logEnabled", s.logEnabled}, {"logConfig", s.logConfig}};
        }
        if (cmd == "variable.types") {
            rejectUnknown(params, {});
            Json types = Json::array();
            for (const auto& type : core.variableTypes()) {
                types.push_back(Json{{"type", type.type}, {"typeId", static_cast<unsigned>(type.typeId)},
                    {"category", type.category == vi::core::VITypeCategory::Basic ? "Basic" : "Complex"}});
            }
            return Json{{"types", std::move(types)}};
        }
        // 前面的系统查询等命令已直接返回。
        // 其余命令在运行期间按此清单放行，随后才进入各自的参数校验。
        const bool allowedWhileRunning = cmd.rfind("run.", 0) == 0 || cmd.rfind("log.", 0) == 0 ||
            cmd == "project.list" || cmd == "project.current" || cmd == "task.list" || cmd == "task.get" ||
            cmd == "node.types";
        if (!allowedWhileRunning && core.status().activeRunId) {
            throw vi::core::VIFault(vi::core::VIError{"BUSY", "工程正在执行", {}});
        }
        // 三种启动命令与运行控制共用处理入口，必须先于按工程、任务和节点前缀的分发。
        if (cmd.rfind("run.", 0) == 0 || cmd == "project.run" || cmd == "task.run" || cmd == "node.run") {
            return runCommand(cmd, params, id);
        }
        if (cmd.rfind("project.", 0) == 0) return projectCommand(cmd, params);
        if (cmd.rfind("task.", 0) == 0) return taskCommand(cmd, params);
        if (cmd.rfind("node.", 0) == 0) return nodeCommand(cmd, params);
        if (cmd.rfind("variable.", 0) == 0) return variableCommand(cmd, params);
        if (cmd.rfind("log.", 0) == 0) return logCommand(cmd, params);
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    std::uint64_t projectId(const Json& params) {
        return parseId(requireString(params, "projectId"));
    }

    Json projectIdentity() {
        const auto view = core.currentProject().value();
        return Json{{"projectId", std::to_string(view.projectId)}, {"projectUid", view.projectUid},
                    {"uidConflict", view.uidConflict}};
    }

    std::optional<Json> projectCommand(const std::string& cmd, const Json& params) {
        if (cmd == "project.create") {
            rejectUnknown(params, {"name"});
            core.createProject(requireString(params, "name"));
            return projectIdentity();
        }
        if (cmd == "project.open") {
            rejectUnknown(params, {"path"});
            const auto path = resolveProject(requireString(params, "path"));
            core.openProject(path);
            return projectIdentity();
        }
        if (cmd == "project.list") {
            rejectUnknown(params, {});
            const auto status = core.status();
            Json projects = Json::array();
            for (const auto& project : core.listProjects()) {
                projects.push_back(Json{{"projectId", std::to_string(project.projectId)}, {"name", project.name},
                                        {"projectUid", project.projectUid}, {"uidConflict", project.uidConflict},
                                        {"path", project.path ? Json(relativeProject(*project.path)) : Json(nullptr)}});
            }
            return Json{{"currentProjectId", optionalId(status.currentProjectId)}, {"projects", std::move(projects)}};
        }
        if (cmd == "project.current") {
            rejectUnknown(params, {});
            const auto view = core.currentProject();
            if (!view) return Json{{"project", nullptr}};
            Json project = {{"projectId", std::to_string(view->projectId)}, {"name", view->name},
                            {"path", view->path ? Json(relativeProject(*view->path)) : Json(nullptr)},
                            {"projectUid", view->projectUid}, {"uidConflict", view->uidConflict},
                            {"author", view->author ? Json(*view->author) : Json(nullptr)},
                            {"remarks", view->remarks ? Json(*view->remarks) : Json(nullptr)},
                            {"createdAt", view->createdAt ? Json(*view->createdAt) : Json(nullptr)},
                            {"updatedAt", view->updatedAt ? Json(*view->updatedAt) : Json(nullptr)},
                            {"dirty", view->dirty ? Json(*view->dirty) : Json(nullptr)},
                            {"running", view->running}, {"taskCount", view->taskCount}};
            return Json{{"project", std::move(project)}};
        }
        if (cmd == "project.switch") {
            rejectUnknown(params, {"projectId"});
            const auto id = projectId(params);
            core.switchProject(id);
            return Json{{"projectId", std::to_string(id)}};
        }
        if (cmd == "project.rename") {
            rejectUnknown(params, {"projectId", "name"});
            core.renameProject(projectId(params), requireString(params, "name"));
            return Json::object();
        }
        if (cmd == "project.saveAs") {
            rejectUnknown(params, {"projectId", "path", "overwrite"});
            const auto path = resolveProject(requireString(params, "path"));
            const auto saved = core.saveProjectAs(projectId(params), path, optionalBool(params, "overwrite", false));
            auto result = projectIdentity();
            result["path"] = relativeProject(saved);
            result["dirty"] = false;
            return result;
        }
        if (cmd == "project.save") {
            rejectUnknown(params, {"projectId"});
            const auto saved = core.saveProject(projectId(params));
            auto result = projectIdentity();
            result["path"] = relativeProject(saved);
            result["dirty"] = false;
            return result;
        }
        if (cmd == "project.close") {
            rejectUnknown(params, {"projectId", "discardUnsavedChanges"});
            const auto current = core.closeProject(projectId(params), optionalBool(params, "discardUnsavedChanges", false));
            return Json{{"currentProjectId", optionalId(current)}};
        }
        if (cmd == "project.metadata.list") {
            rejectUnknown(params, {"projectId"});
            return Json{{"keys", core.metadataKeys(projectId(params))}};
        }
        if (cmd == "project.metadata.get") {
            rejectUnknown(params, {"projectId", "key"});
            const auto value = core.metadata(projectId(params), requireString(params, "key"));
            if (value.binary) {
                return Json{{"value", Json{{"base64", base64Encode(value.bytes)}}}};
            }
            return Json{{"value", Json{{"text", value.text}}}};
        }
        if (cmd == "project.metadata.set") {
            rejectUnknown(params, {"projectId", "key", "value"});
            const auto* value = lookup(params, "value");
            if (!value || !value->is_object()) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "元数据值无效", {}});
            }
            vi::core::VIMetadataValue metadata;
            if (value->contains("text") && value->size() == 1) {
                if (!value->at("text").is_string()) {
                    throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "元数据值无效", {}});
                }
                metadata.text = value->at("text").get_ref<const std::string&>();
            } else if (value->contains("base64") && value->size() == 1) {
                metadata.binary = true;
                metadata.bytes = base64Decode(value->at("base64").get_ref<const std::string&>());
            } else {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "元数据值无效", {}});
            }
            core.setMetadata(projectId(params), requireString(params, "key"), std::move(metadata));
            return Json::object();
        }
        if (cmd == "project.metadata.remove") {
            rejectUnknown(params, {"projectId", "key"});
            core.removeMetadata(projectId(params), requireString(params, "key"));
            return Json::object();
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    Json taskJson(const vi::core::VITaskView& task) {
        return Json{{"taskId", task.taskId}, {"name", task.name}, {"index", task.index}, {"selected", task.selected},
                    {"nodeCount", task.nodeCount}, {"running", task.running}};
    }

    std::optional<Json> taskCommand(const std::string& cmd, const Json& params) {
        if (cmd == "task.create") {
            rejectUnknown(params, {"projectId", "name"});
            return Json{{"taskId", core.createTask(projectId(params), requireString(params, "name"))}};
        }
        if (cmd == "task.list") {
            rejectUnknown(params, {"projectId"});
            Json tasks = Json::array();
            for (const auto& task : core.listTasks(projectId(params))) tasks.push_back(taskJson(task));
            return Json{{"tasks", std::move(tasks)}};
        }
        if (cmd == "task.get") {
            rejectUnknown(params, {"projectId", "taskId"});
            return taskJson(core.task(projectId(params), requireString(params, "taskId")));
        }
        if (cmd == "task.move") {
            rejectUnknown(params, {"projectId", "taskId", "index"});
            const auto index = parseIndex(params, "index");
            if (index < 0 || static_cast<std::size_t>(index) >= core.listTasks(projectId(params)).size()) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "任务下标无效", {{"field", "params.index"}}});
            }
            core.moveTask(projectId(params), requireString(params, "taskId"), static_cast<std::size_t>(index));
            return Json::object();
        }
        if (cmd == "task.setSelected") {
            rejectUnknown(params, {"projectId", "taskId", "selected"});
            if (!params.contains("selected")) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少 selected", {{"field", "params.selected"}}});
            }
            core.setTaskSelected(projectId(params), requireString(params, "taskId"), optionalBool(params, "selected", true));
            return Json::object();
        }
        if (cmd == "task.remove") {
            rejectUnknown(params, {"projectId", "taskId"});
            core.removeTask(projectId(params), requireString(params, "taskId"));
            return Json::object();
        }
        if (cmd == "task.initialize") {
            rejectUnknown(params, {"projectId", "taskId"});
            core.initializeTask(projectId(params), requireString(params, "taskId"));
            return Json::object();
        }
        if (cmd == "task.release") {
            rejectUnknown(params, {"projectId", "taskId"});
            core.releaseTask(projectId(params), requireString(params, "taskId"));
            return Json::object();
        }
        if (cmd == "task.missingNodes") {
            rejectUnknown(params, {"projectId", "taskId"});
            Json missing = Json::array();
            for (const auto& node : core.missingNodes(projectId(params), requireString(params, "taskId"))) {
                missing.push_back(Json{{"nodeId", node.nodeId}, {"typeKey", node.typeKey}});
            }
            return Json{{"missing", std::move(missing)}};
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    Json nodeJson(const vi::core::VINodeView& node) {
        Json result{{"nodeId", node.nodeId}, {"index", node.index}, {"typeKey", node.typeKey},
                    {"name", node.name}, {"state", node.state}};
        if (node.legacyInputs) {
            result["legacyInputs"] = true;
            result["warning"] = "旧版文本布局，输入 250～255 仍为数据槽位";
        }
        return result;
    }

    std::optional<Json> nodeCommand(const std::string& cmd, const Json& params) {
        if (cmd == "node.types") {
            rejectUnknown(params, {});
            // 只输出客户端需要的端口定义。
            // 单类型与候选类型列表分开编码，默认值还原为 JSON 值以保留类型。
            auto encodeSlots = [](const auto& slots) {
                Json result = Json::array();
                for (const auto& slot : slots) {
                    Json entry{{"slot", slot.slot}, {"name", slot.name}, {"required", slot.required}};
                    if (slot.acceptedTypes.empty()) entry["type"] = slot.type;
                    else entry["acceptedTypes"] = slot.acceptedTypes;
                    if (!slot.role.empty()) entry["role"] = slot.role;
                    if (!slot.defaultJson.empty()) entry["defaultValue"] = vi::json::parse(slot.defaultJson);
                    result.push_back(std::move(entry));
                }
                return result;
            };
            Json groups = Json::array();
            for (const auto& group : core.nodeTypes()) {
                Json types = Json::array();
                for (const auto& node : group.types) {
                    types.push_back(Json{{"typeKey", node.typeKey}, {"name", node.name},
                                         {"inputs", encodeSlots(node.inputs)}, {"outputs", encodeSlots(node.outputs)}});
                }
                groups.push_back(Json{{"groupId", group.groupId}, {"name", group.name}, {"types", std::move(types)}});
            }
            return Json{{"groups", std::move(groups)}};
        }
        if (cmd == "node.create") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "typeKey", "name"});
            const auto name = params.contains("name") ? requireString(params, "name", true) : std::string{};
            const auto state = core.createNode(projectId(params), requireString(params, "taskId"),
                                               requireString(params, "nodeId"), requireString(params, "typeKey"), name);
            return Json{{"state", state}};
        }
        if (cmd == "node.list") {
            rejectUnknown(params, {"projectId", "taskId"});
            Json nodes = Json::array();
            for (const auto& node : core.listNodes(projectId(params), requireString(params, "taskId")))
                nodes.push_back(nodeJson(node));
            return Json{{"nodes", std::move(nodes)}};
        }
        if (cmd == "node.get") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            return nodeJson(core.node(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId")));
        }
        if (cmd == "node.default.get" || cmd == "node.default.set" || cmd == "node.default.clear") {
            const bool set = cmd == "node.default.set";
            if (set) rejectUnknown(params, {"projectId","taskId","nodeId","slot","type","value"});
            else rejectUnknown(params, {"projectId","taskId","nodeId","slot"});
            const auto id = projectId(params);
            const auto task = requireString(params, "taskId");
            const auto node = requireString(params, "nodeId");
            const auto index = parseIndex(params, "slot");
            if (index < 0 || index > 255)
                throw vi::core::VIFault({"INVALID_PARAMS", "输入槽位必须在 0 到 255 之间", {}});
            const auto slot = static_cast<unsigned>(index);
            if (cmd != "node.default.get") {
                std::optional<std::string> typed;
                if (set) {
                    if (!params.contains("value")) throw vi::core::VIFault({"INVALID_PARAMS", "缺少 value", {}});
                    typed = Json{{"type",requireString(params,"type")},{"value",params.at("value")}}.dump();
                }
                core.setInputDefault(id, task, node, slot, std::move(typed));
                return Json::object();
            }
            const auto view = core.inputDefault(id, task, node, slot);
            Json result{{"slot",slot},{"source",view.source},{"instanceDefault",nullptr}};
            if (!view.instanceDefaultJson.empty()) result["instanceDefault"] = vi::json::parse(view.instanceDefaultJson);
            if (view.source != "unset") {
                result["type"] = typeName(view.effective.type);
                result["value"] = encodeValue(view.effective);
            }
            return result;
        }
        if (cmd == "node.config.get") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            return Json{{"config", vi::json::parse(core.nodeConfig(projectId(params), requireString(params, "taskId"),
                                                                  requireString(params, "nodeId")))}};
        }
        if (cmd == "node.config.set") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "config"});
            if (!params.contains("config") || !params.at("config").is_object())
                throw vi::core::VIFault({"INVALID_PARAMS", "config 必须是对象", {}});
            core.setNodeConfig(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"),
                               params.at("config").dump());
            return Json::object();
        }
        if (cmd == "node.rename") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "name"});
            core.renameNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"),
                            requireString(params, "name", true));
            return Json::object();
        }
        if (cmd == "node.move") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "index"});
            const auto index = parseIndex(params, "index");
            if (index < 0 || static_cast<std::size_t>(index) >= core.listNodes(projectId(params), requireString(params, "taskId")).size()) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "节点下标无效", {{"field", "params.index"}}});
            }
            core.moveNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"),
                          static_cast<std::size_t>(index));
            return Json::object();
        }
        if (cmd == "node.remove") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            core.removeNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"));
            return Json::object();
        }
        if (cmd == "node.initialize") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            core.initializeNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"));
            return Json::object();
        }
        if (cmd == "node.release") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            core.releaseNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"));
            return Json::object();
        }
        if (cmd == "node.bind") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "direction", "slot", "variable"});
            const auto* variable = lookup(params, "variable");
            if (!variable) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少变量", {}});
            requireObject(*variable);
            rejectUnknown(*variable, {"scope", "taskId", "nodeId", "variableId"});
            auto scope = scopeOf(*variable);
            const auto slot = parseIndex(params, "slot");
            if (slot < 0 || slot > 255) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "输出槽位必须在 0 到 255 之间", {{"field", "params.slot"}}});
            }
            core.bindNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"),
                          requireString(params, "direction"), static_cast<std::size_t>(slot),
                          scope, parseId(requireString(*variable, "variableId")));
            return Json::object();
        }
        if (cmd == "node.unbind") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "direction", "slot"});
            const auto slot = parseIndex(params, "slot");
            if (slot < 0 || slot > 255) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "槽位必须在 0 到 255 之间", {{"field", "params.slot"}}});
            }
            core.unbindNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"),
                            requireString(params, "direction"), static_cast<std::size_t>(slot));
            return Json::object();
        }
        if (cmd == "node.bindings") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            Json bindings = Json::array();
            for (const auto& binding : core.bindings(projectId(params), requireString(params, "taskId"),
                                                       requireString(params, "nodeId"))) {
                Json variable = {{"scope", binding.scope.project ? "project" : binding.scope.nodeId.empty() ? "task" : "node"},
                                 {"variableId", std::to_string(binding.variableId)}};
                if (!binding.scope.project) variable["taskId"] = binding.scope.taskId;
                if (!binding.scope.nodeId.empty()) variable["nodeId"] = binding.scope.nodeId;
                bindings.push_back(Json{{"direction", binding.direction}, {"slot", binding.slot},
                                        {"variable", std::move(variable)}});
            }
            return Json{{"bindings", std::move(bindings)}};
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    // 工程变量由整个工程共享，任务变量还需 taskId 定位。
    // 拒绝作用域和任务编号互相矛盾的请求。
    vi::core::VIVariableScope scopeOf(const Json& params) {
        vi::core::VIVariableScope scope;
        const auto name = requireString(params, "scope");
        scope.project = name == "project";
        if (!scope.project && name != "task" && name != "node") throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "作用域无效", {}});
        if (scope.project && params.contains("taskId")) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "工程变量不能带任务编号", {}});
        if (!scope.project) scope.taskId = requireString(params, "taskId");
        if (name == "node") {
            scope.nodeId = requireString(params, "nodeId");
            if (scope.nodeId.empty()) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少节点编号", {}});
        } else if (params.contains("nodeId")) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "只有节点作用域可指定节点编号", {}});
        }
        return scope;
    }

    static Json describeVariable(const vi::core::VIVariableSummary& item) {
        Json result{{"variableId", std::to_string(item.variableId)}, {"name", item.name},
                    {"type", typeName(item.type)}, {"temporary", item.temporary}, {"isAuto", !item.nodeId.empty()}};
        if (!item.nodeId.empty()) {
            result["nodeId"] = item.nodeId;
            result["direction"] = item.direction;
            result["slot"] = item.slot;
        }
        return result;
    }

    std::optional<Json> variableCommand(const std::string& cmd, const Json& params) {
        if (cmd != "variable.get" && cmd != "variable.list" && params.contains("nodeId") &&
            !scopeOf(params).nodeId.empty())
            throw vi::core::VIFault(vi::core::VIError{"READ_ONLY", "节点输出只读，输入请通过节点参数配置", {}});
        if (cmd == "variable.create") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "nodeId", "name", "type", "temporary", "value", "initialValue"});
            const auto type = parseType(requireString(params, "type"));
            const auto* value = lookup(params, "value");
            const auto* initial = lookup(params, "initialValue");
            if (!value) value = initial;
            auto current = value ? parseValue(type, *value, 0) : vi::core::VIValue{};
            if (!value && type == vi::core::VITypeId::Enum) current.enumeration = {{"0"}, {0}, 0};
            std::optional<vi::core::VIValue> separate;
            if (initial && initial != value) separate = parseValue(type, *initial, 0);
            const auto id = core.createVariable(projectId(params), scopeOf(params), requireString(params, "name"),
                                                type, std::move(current), optionalBool(params, "temporary", false),
                                                std::move(separate));
            return Json{{"variableId", std::to_string(id)}};
        }
        if (cmd == "variable.list") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "nodeId"});
            Json variables = Json::array();
            for (const auto& variable : core.listVariables(projectId(params), scopeOf(params))) {
                variables.push_back(describeVariable(variable));
            }
            return Json{{"variables", std::move(variables)}};
        }
        if (cmd == "variable.get") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "nodeId", "variableId", "name"});
            std::optional<std::uint64_t> id;
            std::optional<std::string> name;
            if (params.contains("variableId") && params.contains("name")) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "变量编号和名称只能选一个", {}});
            }
            if (params.contains("variableId")) id = parseId(requireString(params, "variableId"));
            else name = requireString(params, "name");
            const auto view = core.variable(projectId(params), scopeOf(params), id, name);
            auto result = describeVariable(view);
            result["value"] = encodeValue(view.value);
            if (view.initialValue) result["initialValue"] = encodeValue(*view.initialValue);
            return result;
        }
        if (cmd == "variable.rename") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "nodeId", "variableId", "name"});
            core.renameVariable(projectId(params), scopeOf(params), parseId(requireString(params, "variableId")),
                                requireString(params, "name"));
            return Json::object();
        }
        if (cmd == "variable.setValue" || cmd == "variable.setInitialValue") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "nodeId", "variableId", "value"});
            const auto scope = scopeOf(params);
            const auto id = parseId(requireString(params, "variableId"));
            const auto current = core.variable(projectId(params), scope, id, std::nullopt);
            const auto* value = lookup(params, "value");
            if (!value) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少变量值", {}});
            auto parsed = parseValue(current.type, *value, 0);
            if (cmd == "variable.setValue") core.setVariableValue(projectId(params), scope, id, std::move(parsed));
            else core.setVariableInitialValue(projectId(params), scope, id, std::move(parsed));
            return Json::object();
        }
        if (cmd == "variable.reset") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "nodeId", "variableId"});
            core.resetVariable(projectId(params), scopeOf(params), parseId(requireString(params, "variableId")));
            return Json::object();
        }
        if (cmd == "variable.remove") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "nodeId", "variableId"});
            core.removeVariable(projectId(params), scopeOf(params), parseId(requireString(params, "variableId")));
            return Json::object();
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    bool loopMode(const Json& params) {
        const auto mode = requireString(params, "mode");
        if (mode == "once") return false;
        if (mode == "loop") return true;
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "执行模式无效", {}});
    }

    std::optional<Json> runCommand(const std::string& cmd, const Json& params, const std::string& id) {
        if (cmd == "project.run") {
            rejectUnknown(params, {"projectId", "mode"});
            return Json{{"runId", std::to_string(core.runProject(projectId(params), loopMode(params)))}};
        }
        if (cmd == "task.run") {
            rejectUnknown(params, {"projectId", "taskId", "mode"});
            return Json{{"runId", std::to_string(core.runTask(projectId(params), requireString(params, "taskId"), loopMode(params)))}};
        }
        if (cmd == "node.run") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "mode"});
            auto runId = core.runNode(projectId(params), requireString(params, "taskId"),
                                      requireString(params, "nodeId"), loopMode(params));
            return Json{{"runId", std::to_string(runId)}};
        }
        if (cmd == "run.status") {
            rejectUnknown(params, {"runId"});
            return encodeRun(core.runStatus(parseId(requireString(params, "runId"))), true);
        }
        if (cmd == "run.stop") {
            rejectUnknown(params, {"runId"});
            return encodeRun(core.stopRun(parseId(requireString(params, "runId"))), false);
        }
        if (cmd == "run.latest") {
            rejectUnknown(params, {});
            const auto latest = core.latestRun();
            return Json{{"run", latest ? encodeRun(*latest, true) : Json(nullptr)}};
        }
        if (cmd == "run.wait") {
            rejectUnknown(params, {"runId", "timeoutMs"});
            if (waiting) throw vi::core::VIFault(vi::core::VIError{"BUSY", "已有等待中的请求", {}});
            const auto runId = parseId(requireString(params, "runId"));
            const auto timeout = parseIndex(params, "timeoutMs");
            if (timeout < 0 || timeout > 60000) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "等待超时无效", {}});
            const auto status = core.runStatus(runId);
            const bool done = status.state != "running" && status.state != "stopping";
            // 已结束或零超时就立即返回。
            // 其余情况只保存请求编号、运行编号和单调时钟截止时间，不阻塞收包。
            if (done || timeout == 0) {
                return waitResult(status, !done);
            }
            waiting = Wait{id, runId, std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout)};
            return std::nullopt;
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    std::optional<Json> logCommand(const std::string& cmd, const Json& params) {
#ifndef VISUALINSPECTION_HAS_VILOG
        (void)cmd;
        (void)params;
        throw vi::core::VIFault(vi::core::VIError{"NOT_SUPPORTED", "日志模块未启用", {}});
#else
        if (!logger) throw vi::core::VIFault(vi::core::VIError{"NOT_SUPPORTED", "日志模块未启用", {}});
        auto encodeSettings = [](const vi::log::VILogSettings& settings) {
            return Json{{"level", settings.level}, {"console", settings.console}, {"file", settings.file},
                        {"directory_roll", settings.directoryRoll}, {"max_bytes", settings.maxBytes},
                        {"max_files", settings.maxFiles}};
        };
        try {
            if (cmd == "log.get") {
                rejectUnknown(params, {});
                return encodeSettings(logger->settings());
            }
            if (cmd == "log.reload") {
                rejectUnknown(params, {});
                return encodeSettings(logger->reload());
            }
            if (cmd == "log.update") {
                rejectUnknown(params, {"changes"});
                const auto* changes = lookup(params, "changes");
                if (!changes || !changes->is_object() || changes->empty()) {
                    throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "日志变更不能为空", {}});
                }
                rejectUnknown(*changes, {"level", "console", "file", "directory_roll", "max_bytes", "max_files"});
                vi::log::VILogUpdate update;
                if (changes->contains("level")) update.level = requireString(*changes, "level");
                if (changes->contains("console")) update.console = optionalBool(*changes, "console", true);
                if (changes->contains("file")) {
                    update.file = resolveLog(requireString(*changes, "file"));
                }
                if (changes->contains("directory_roll")) update.directoryRoll = requireString(*changes, "directory_roll");
                if (changes->contains("max_bytes")) update.maxBytes = requireString(*changes, "max_bytes");
                if (changes->contains("max_files")) update.maxFiles = static_cast<std::size_t>(parseIndex(*changes, "max_files"));
                return encodeSettings(logger->update(update));
            }
            if (cmd == "log.write") {
                rejectUnknown(params, {"level", "message"});
                const auto level = requireString(params, "level");
                const auto message = requireString(params, "message");
                vi::log::Level mapped = vi::log::Level::info;
                if (level == "trace") mapped = vi::log::Level::trace;
                else if (level == "debug") mapped = vi::log::Level::debug;
                else if (level == "info") mapped = vi::log::Level::info;
                else if (level == "warn") mapped = vi::log::Level::warn;
                else if (level == "err") mapped = vi::log::Level::err;
                else if (level == "critical") mapped = vi::log::Level::critical;
                else throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "日志级别无效", {}});
                logger->write(mapped, "client: " + message, __FILE__, __LINE__);
                return Json::object();
            }
        } catch (const vi::core::VIFault&) {
            throw;
        } catch (const std::runtime_error&) {
            throw vi::core::VIFault(vi::core::VIError{"IO_ERROR", "日志配置写入失败", {}});
        } catch (const std::exception&) {
            throw vi::core::VIFault(vi::core::VIError{"LOG_CONFIG_ERROR", "日志配置无效", {}});
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
#endif
    }
};

VIProtocol::VIProtocol(vi::core::VICore& core, vi::log::VILogger* logger, std::filesystem::path workDirectory)
    : impl_(new Impl(core, logger, std::move(workDirectory))) {}

VIProtocol::~VIProtocol() { delete impl_; }

std::vector<std::string> VIProtocol::feed(std::string_view bytes) {
    std::vector<std::string> replies;
    impl_->buffer.append(bytes);
    for (;;) {
        // TCP 读取边界与请求边界无关。
        // 循环取出完整行，未找到 LF 时保留尾部，超长则要求断开。
        const auto newline = impl_->buffer.find('\n');
        if (newline == std::string::npos) {
            if (impl_->buffer.size() > maxFrame) {
                replies.push_back(errorLine(std::nullopt, "FRAME_TOO_LARGE", "请求超过长度上限"));
                impl_->close = true;
                impl_->buffer.clear();
            }
            break;
        }
        std::string line = impl_->buffer.substr(0, newline);
        impl_->buffer.erase(0, newline + 1);
        // 兼容 CRLF。此时已取到完整行，去掉末尾的 CR 后再检查正文长度。
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.size() > maxFrame) {
            replies.push_back(errorLine(std::nullopt, "FRAME_TOO_LARGE", "请求超过长度上限"));
            impl_->close = true;
            break;
        }
        auto reply = impl_->handle(line);
        if (!reply.empty()) {
            replies.push_back(std::move(reply));
        }
        if (impl_->close) {
            break;
        }
    }
    return replies;
}

std::vector<std::string> VIProtocol::poll() {
    std::vector<std::string> replies;
    if (!impl_->waiting) {
        return replies;
    }
    try {
        const auto status = impl_->core.runStatus(impl_->waiting->runId);
        const bool done = status.state != "running" && status.state != "stopping";
        const bool timeout = std::chrono::steady_clock::now() >= impl_->waiting->deadline;
        if (!done && !timeout) {
            return replies;
        }
        // 同一次轮询中若既已结束又到达截止时间，以结束为准。等待超时不会停止运行。
        replies.push_back(okLine(impl_->waiting->id, waitResult(status, !done)));

        impl_->waiting.reset();
    } catch (const vi::core::VIFault& fault) {
        replies.push_back(errorLine(impl_->waiting->id, fault.error().code, fault.error().message, fault.error().details));
        impl_->waiting.reset();
    }
    return replies;
}

std::string VIProtocol::busyReply() const {
    return errorLine(std::nullopt, "SERVER_BUSY", "已有控制连接");
}

void VIProtocol::disconnect() {
    impl_->buffer.clear();
    impl_->ids.clear();
    impl_->waiting.reset();
    impl_->close = false;
}

bool VIProtocol::closeRequested() const noexcept {
    return impl_->close;
}
}
