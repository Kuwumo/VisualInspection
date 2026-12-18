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
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace vi::protocol {
namespace {
constexpr std::size_t maxFrame = 1048576;
constexpr int maxDepth = 128;
constexpr std::size_t maxIds = 65536;

struct Json {
    enum class Kind { Null, Bool, Number, String, Array, Object } kind = Kind::Null;
    bool boolean = false;
    std::string text;
    std::vector<Json> array;
    std::vector<std::pair<std::string, Json>> object;

    const Json* field(std::string_view key) const {
        for (const auto& item : object) {
            if (item.first == key) {
                return &item.second;
            }
        }
        return nullptr;
    }
};

bool validUtf8(std::string_view text) {
    const auto* data = reinterpret_cast<const unsigned char*>(text.data());
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char lead = data[i];
        std::size_t need = 0;
        if (lead <= 0x7F) {
            need = 1;
        } else if (lead >= 0xC2 && lead <= 0xDF) {
            need = 2;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            need = 3;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            need = 4;
        } else {
            return false;
        }
        if (i + need > text.size()) {
            return false;
        }
        for (std::size_t j = 1; j < need; ++j) {
            if ((data[i + j] & 0xC0) != 0x80) {
                return false;
            }
        }
        if (need == 3) {
            if (lead == 0xE0 && data[i + 1] < 0xA0) return false;
            if (lead == 0xED && data[i + 1] >= 0xA0) return false;
        }
        if (need == 4) {
            if (lead == 0xF0 && data[i + 1] < 0x90) return false;
            if (lead == 0xF4 && data[i + 1] >= 0x90) return false;
        }
        i += need;
    }
    return true;
}

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    Json parse() {
        skip();
        auto value = parseValue(0);
        skip();
        if (pos_ != text_.size()) {
            throw std::invalid_argument("trailing");
        }
        return value;
    }

private:
    Json parseValue(int depth) {
        if (depth > maxDepth) {
            throw std::invalid_argument("depth");
        }
        skip();
        if (pos_ >= text_.size()) {
            throw std::invalid_argument("eof");
        }
        const char ch = text_[pos_];
        if (ch == '{') {
            if (depth + 1 > maxDepth) {
                throw std::invalid_argument("depth");
            }
            return parseObject(depth + 1);
        }
        if (ch == '[') {
            if (depth + 1 > maxDepth) {
                throw std::invalid_argument("depth");
            }
            return parseArray(depth + 1);
        }
        if (ch == '"') {
            Json value;
            value.kind = Json::Kind::String;
            value.text = parseString();
            return value;
        }
        if (ch == 't' || ch == 'f') {
            return parseBool();
        }
        if (ch == 'n') {
            return parseNull();
        }
        return parseNumber();
    }

    Json parseObject(int depth) {
        Json value;
        value.kind = Json::Kind::Object;
        ++pos_;
        skip();
        if (consume('}')) {
            return value;
        }
        std::unordered_set<std::string> keys;
        for (;;) {
            skip();
            if (pos_ >= text_.size() || text_[pos_] != '"') {
                throw std::invalid_argument("key");
            }
            auto key = parseString();
            if (!keys.insert(key).second) {
                throw std::invalid_argument("duplicate");
            }
            skip();
            if (!consume(':')) {
                throw std::invalid_argument("colon");
            }
            value.object.emplace_back(std::move(key), parseValue(depth));
            skip();
            if (consume('}')) {
                return value;
            }
            if (!consume(',')) {
                throw std::invalid_argument("comma");
            }
        }
    }

    Json parseArray(int depth) {
        Json value;
        value.kind = Json::Kind::Array;
        ++pos_;
        skip();
        if (consume(']')) {
            return value;
        }
        for (;;) {
            value.array.push_back(parseValue(depth));
            skip();
            if (consume(']')) {
                return value;
            }
            if (!consume(',')) {
                throw std::invalid_argument("comma");
            }
        }
    }

    std::string parseString() {
        ++pos_;
        std::string result;
        while (pos_ < text_.size()) {
            const unsigned char ch = static_cast<unsigned char>(text_[pos_++]);
            if (ch == '"') {
                return result;
            }
            if (ch == '\\') {
                if (pos_ >= text_.size()) {
                    throw std::invalid_argument("escape");
                }
                const char esc = text_[pos_++];
                switch (esc) {
                case '"':
                case '\\':
                case '/': result.push_back(esc); break;
                case 'b': result.push_back('\b'); break;
                case 'f': result.push_back('\f'); break;
                case 'n': result.push_back('\n'); break;
                case 'r': result.push_back('\r'); break;
                case 't': result.push_back('\t'); break;
                case 'u': {
                    if (pos_ + 4 > text_.size()) {
                        throw std::invalid_argument("unicode");
                    }
                    unsigned code = 0;
                    for (int i = 0; i < 4; ++i) {
                        code = (code << 4) + hex(text_[pos_++]);
                    }
                    if (code >= 0xD800 && code <= 0xDBFF) {
                        if (pos_ + 6 > text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
                            throw std::invalid_argument("unicode");
                        }
                        pos_ += 2;
                        unsigned low = 0;
                        for (int i = 0; i < 4; ++i) {
                            low = (low << 4) + hex(text_[pos_++]);
                        }
                        if (low < 0xDC00 || low > 0xDFFF) {
                            throw std::invalid_argument("unicode");
                        }
                        code = 0x10000 + (((code - 0xD800) << 10) | (low - 0xDC00));
                    } else if (code >= 0xDC00 && code <= 0xDFFF) {
                        throw std::invalid_argument("unicode");
                    }
                    appendUtf8(result, code);
                    break;
                }
                default: throw std::invalid_argument("escape");
                }
            } else if (ch < 0x20) {
                throw std::invalid_argument("control");
            } else {
                result.push_back(static_cast<char>(ch));
            }
        }
        throw std::invalid_argument("string");
    }

    Json parseBool() {
        Json value;
        value.kind = Json::Kind::Bool;
        if (text_.substr(pos_, 4) == "true") {
            value.boolean = true;
            pos_ += 4;
            return value;
        }
        if (text_.substr(pos_, 5) == "false") {
            pos_ += 5;
            return value;
        }
        throw std::invalid_argument("bool");
    }

    Json parseNull() {
        if (text_.substr(pos_, 4) != "null") {
            throw std::invalid_argument("null");
        }
        pos_ += 4;
        return {};
    }

    Json parseNumber() {
        const auto start = pos_;
        if (text_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ >= text_.size() || !std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
            throw std::invalid_argument("number");
        }
        if (text_[pos_] == '0') {
            ++pos_;
        } else {
            while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                ++pos_;
            }
        }
        if (pos_ < text_.size() && text_[pos_] == '.') {
            ++pos_;
            if (pos_ >= text_.size() || !std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                throw std::invalid_argument("number");
            }
            while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                ++pos_;
            }
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) {
                ++pos_;
            }
            if (pos_ >= text_.size() || !std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                throw std::invalid_argument("number");
            }
            while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                ++pos_;
            }
        }
        Json value;
        value.kind = Json::Kind::Number;
        value.text = std::string(text_.substr(start, pos_ - start));
        return value;
    }

    void skip() {
        while (pos_ < text_.size() && std::isspace(static_cast<unsigned char>(text_[pos_]))) {
            ++pos_;
        }
    }

    bool consume(char ch) {
        if (pos_ < text_.size() && text_[pos_] == ch) {
            ++pos_;
            return true;
        }
        return false;
    }

    static unsigned hex(char ch) {
        if (ch >= '0' && ch <= '9') return static_cast<unsigned>(ch - '0');
        if (ch >= 'a' && ch <= 'f') return static_cast<unsigned>(ch - 'a' + 10);
        if (ch >= 'A' && ch <= 'F') return static_cast<unsigned>(ch - 'A' + 10);
        throw std::invalid_argument("hex");
    }

    static void appendUtf8(std::string& out, unsigned code) {
        if (code <= 0x7F) {
            out.push_back(static_cast<char>(code));
        } else if (code <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }

    std::string_view text_;
    std::size_t pos_ = 0;
};

std::string escape(std::string_view text) {
    std::string out = "\"";
    for (unsigned char ch : text) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch < 0x20) {
                const char* hex = "0123456789abcdef";
                out += "\\u00";
                out.push_back(hex[ch >> 4]);
                out.push_back(hex[ch & 0x0F]);
            } else {
                out.push_back(static_cast<char>(ch));
            }
        }
    }
    out.push_back('"');
    return out;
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
    if (base64Encode(out) != text) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "Base64 无效", {}});
    }
    return out;
}

std::string errorLine(const std::optional<std::string>& id, std::string_view code, std::string_view message,
                      const std::map<std::string, std::string>& details = {}) {
    std::ostringstream out;
    out << "{\"v\":1,\"id\":";
    if (id) out << escape(*id); else out << "null";
    out << ",\"ok\":false,\"error\":{\"code\":" << escape(code)
        << ",\"message\":" << escape(message) << ",\"details\":{";
    bool first = true;
    for (const auto& item : details) {
        if (!first) out << ',';
        first = false;
        out << escape(item.first) << ':' << escape(item.second);
    }
    out << "}}}\n";
    return out.str();
}

std::string okLine(std::string_view id, const std::string& result) {
    return std::string("{\"v\":1,\"id\":") + escape(id) + ",\"ok\":true,\"result\":" + result + "}\n";
}

const Json& requireObject(const Json& value) {
    if (value.kind != Json::Kind::Object) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "参数必须是对象", {}});
    }
    return value;
}

std::string requireString(const Json& object, std::string_view key, bool allowEmpty = false) {
    const auto* field = object.field(key);
    if (!field || field->kind != Json::Kind::String || (!allowEmpty && field->text.empty())) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少或非法字符串字段", {{"field", std::string("params.") + std::string(key)}}});
    }
    for (unsigned char ch : field->text) {
        if (ch < 0x20) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少或非法字符串字段", {{"field", std::string("params.") + std::string(key)}}});
        }
    }
    return field->text;
}

bool optionalBool(const Json& object, std::string_view key, bool fallback) {
    const auto* field = object.field(key);
    if (!field) return fallback;
    if (field->kind != Json::Kind::Bool) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "布尔字段类型错误", {}});
    }
    return field->boolean;
}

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
    const auto* field = object.field(key);
    if (!field || field->kind != Json::Kind::Number || field->text.find_first_of(".eE") != std::string::npos) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "下标必须是整数", {}});
    }
    return std::stoll(field->text);
}

void rejectUnknown(const Json& object, std::initializer_list<std::string_view> allowed) {
    for (const auto& item : object.object) {
        bool found = false;
        for (auto key : allowed) {
            if (item.first == key) found = true;
        }
        if (!found) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "存在未定义字段", {{"field", item.first}}});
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

vi::core::VIValue parseValue(vi::core::VITypeId type, const Json& json, int depth) {
    vi::core::VIValue value;
    value.type = type;
    using vi::core::VITypeId;
    if (type == VITypeId::Unknown) {
        if (json.kind != Json::Kind::Null) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "Unknown 只能是 null", {}});
        return value;
    }
    if (type == VITypeId::Bool) {
        if (json.kind != Json::Kind::Bool) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "布尔值类型错误", {}});
        value.boolean = json.boolean;
        return value;
    }
    if (type == VITypeId::String) {
        if (json.kind == Json::Kind::String) {
            value.text = json.text;
            return value;
        }
        if (json.kind == Json::Kind::Object && json.field("base64") && json.object.size() == 1) {
            const auto bytes = base64Decode(json.field("base64")->text);
            value.text.assign(bytes.begin(), bytes.end());
            value.binaryText = true;
            return value;
        }
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "字符串值无效", {}});
    }
    if (type == VITypeId::Struct) {
        if (json.kind != Json::Kind::Object || !json.field("base64") || json.object.size() != 1) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "结构体值无效", {}});
        }
        value.bytes = base64Decode(json.field("base64")->text);
        return value;
    }
    if (type == VITypeId::Array) {
        if (depth >= 32 || json.kind != Json::Kind::Array) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "数组无效或嵌套过深", {}});
        }
        for (const auto& item : json.array) {
            requireObject(item);
            rejectUnknown(item, {"id", "name", "type", "value"});
            vi::core::VIArrayElement element;
            const auto idText = requireString(item, "id");
            element.id = idText == "0" ? 0 : parseId(idText);
            const auto* nameField = item.field("name");
            if (!nameField || nameField->kind != Json::Kind::String) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "数组元素名称无效", {}});
            }
            element.name = nameField->text;
            if (!item.field("value")) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "数组元素缺少值", {}});
            }
            element.value = parseValue(parseType(requireString(item, "type")), *item.field("value"), depth + 1);
            value.array.push_back(std::move(element));
        }
        return value;
    }
    if (type == VITypeId::Enum) {
        requireObject(json);
        rejectUnknown(json, {"aliases", "values", "selected"});
        const auto* aliases = json.field("aliases");
        const auto* values = json.field("values");
        if (!aliases || !values || aliases->kind != Json::Kind::Array || values->kind != Json::Kind::Array ||
            aliases->array.empty() || aliases->array.size() != values->array.size()) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "枚举定义无效", {}});
        }
        for (std::size_t i = 0; i < aliases->array.size(); ++i) {
            if (aliases->array[i].kind == Json::Kind::String) {
                value.enumeration.aliases.push_back(aliases->array[i].text);
            } else if (aliases->array[i].kind == Json::Kind::Object && aliases->array[i].field("base64") &&
                       aliases->array[i].object.size() == 1) {
                const auto bytes = base64Decode(aliases->array[i].field("base64")->text);
                value.enumeration.aliases.emplace_back(bytes.begin(), bytes.end());
            } else {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "枚举别名无效", {}});
            }
            if (values->array[i].kind != Json::Kind::String) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "枚举值无效", {}});
            }
            value.enumeration.values.push_back(std::stoll(values->array[i].text));
        }
        const auto selected = parseIndex(json, "selected");
        if (selected < 0 || static_cast<std::size_t>(selected) >= value.enumeration.aliases.size()) {
            throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "枚举下标无效", {}});
        }
        value.enumeration.selected = static_cast<std::size_t>(selected);
        return value;
    }
    if (type == VITypeId::Float || type == VITypeId::Double) {
        if (json.kind == Json::Kind::Object && json.field("bits")) {
            const auto& bits = json.field("bits")->text;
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
        if (json.kind != Json::Kind::Number) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "浮点值无效", {}});
        value.real = std::stod(json.text);
        if (!std::isfinite(value.real)) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "浮点值必须有限", {}});
        if (type == VITypeId::Float) {
            const float narrowed = static_cast<float>(value.real);
            if (!std::isfinite(narrowed)) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "浮点值超出范围", {}});
            value.real = narrowed;
        }
        return value;
    }
    if (type == VITypeId::Int64 || type == VITypeId::UInt64) {
        if (json.kind != Json::Kind::String) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "64 位整数必须是字符串", {}});
        if (type == VITypeId::UInt64) {
            value.unsignedInteger = json.text == "0" ? 0 : parseId(json.text);
            return value;
        }
        const auto& text = json.text;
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
    if (json.kind != Json::Kind::Number || json.text.find_first_of(".eE") != std::string::npos) {
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "整数类型错误", {}});
    }
    value.integer = std::stoll(json.text);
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

std::string encodeValue(const vi::core::VIValue& value) {
    using vi::core::VITypeId;
    switch (value.type) {
    case VITypeId::Unknown: return "null";
    case VITypeId::Bool: return value.boolean ? "true" : "false";
    case VITypeId::Char: return std::to_string(static_cast<unsigned char>(value.character));
    case VITypeId::Int64: return escape(std::to_string(value.integer));
    case VITypeId::UInt64: return escape(std::to_string(value.unsignedInteger));
    case VITypeId::Float:
    case VITypeId::Double:
        if (value.specialReal) {
            std::ostringstream bits;
            bits << "{\"bits\":\"";
            if (value.type == VITypeId::Float) {
                float number = static_cast<float>(value.real);
                std::uint32_t raw = 0;
                std::memcpy(&raw, &number, sizeof(raw));
                char buffer[9];
                std::snprintf(buffer, sizeof(buffer), "%08x", raw);
                bits << buffer;
            } else {
                std::uint64_t raw = 0;
                std::memcpy(&raw, &value.real, sizeof(raw));
                char buffer[17];
                std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(raw));
                bits << buffer;
            }
            bits << "\"}";
            return bits.str();
        }
        return std::to_string(value.real);
    case VITypeId::String:
        if (value.binaryText) {
            return std::string("{\"base64\":") + escape(base64Encode(std::vector<std::uint8_t>(value.text.begin(), value.text.end()))) + "}";
        }
        return escape(value.text);
    case VITypeId::Struct:
        return std::string("{\"base64\":") + escape(base64Encode(value.bytes)) + "}";
    case VITypeId::Enum: {
        std::ostringstream out;
        out << "{\"aliases\":[";
        for (std::size_t i = 0; i < value.enumeration.aliases.size(); ++i) {
            if (i) out << ',';
            out << escape(value.enumeration.aliases[i]);
        }
        out << "],\"values\":[";
        for (std::size_t i = 0; i < value.enumeration.values.size(); ++i) {
            if (i) out << ',';
            out << escape(std::to_string(value.enumeration.values[i]));
        }
        out << "],\"selected\":" << value.enumeration.selected << '}';
        return out.str();
    }
    case VITypeId::Array: {
        std::ostringstream out;
        out << '[';
        for (std::size_t i = 0; i < value.array.size(); ++i) {
            if (i) out << ',';
            out << "{\"id\":" << escape(std::to_string(value.array[i].id))
                << ",\"name\":" << escape(value.array[i].name)
                << ",\"type\":" << escape(typeName(value.array[i].value.type))
                << ",\"value\":" << encodeValue(value.array[i].value) << '}';
        }
        out << ']';
        return out.str();
    }
    default:
        if (value.type == VITypeId::UInt8 || value.type == VITypeId::UInt16 || value.type == VITypeId::UInt32) {
            return std::to_string(value.unsignedInteger);
        }
        return std::to_string(value.integer);
    }
}

std::string encodeError(const vi::core::VIError& error) {
    std::ostringstream out;
    out << "{\"code\":" << escape(error.code) << ",\"message\":" << escape(error.message) << ",\"details\":{";
    bool first = true;
    for (const auto& item : error.details) {
        if (!first) out << ',';
        first = false;
        out << escape(item.first) << ':' << escape(item.second);
    }
    out << "}}";
    return out.str();
}

std::string encodeRun(const vi::core::VIRunView& run, bool statusShape) {
    std::ostringstream out;
    out << "{\"runId\":" << escape(std::to_string(run.runId));
    if (statusShape) {
        out << ",\"projectId\":" << escape(std::to_string(run.projectId))
            << ",\"taskId\":" << (run.taskId ? escape(*run.taskId) : "null")
            << ",\"nodeId\":" << (run.nodeId ? escape(*run.nodeId) : "null")
            << ",\"mode\":" << escape(run.mode);
    }
    out << ",\"state\":" << escape(run.state)
        << ",\"error\":" << (run.error ? encodeError(*run.error) : "null") << '}';
    return out.str();
}
}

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
        const auto root = std::filesystem::weakly_canonical(work / "projects");
        auto path = work / "projects" / std::filesystem::u8path(relative);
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
        const auto root = std::filesystem::absolute(work / "projects").lexically_normal();
        return std::filesystem::relative(absolute, root).generic_string();
    }

    std::string handle(const std::string& line) {
        if (!validUtf8(line) || line.empty()) {
            return errorLine(std::nullopt, "INVALID_JSON", "无法解析请求");
        }
        Json request;
        try {
            request = Parser(line).parse();
        } catch (...) {
            return errorLine(std::nullopt, "INVALID_JSON", "无法解析请求");
        }
        if (request.kind != Json::Kind::Object) {
            return errorLine(std::nullopt, "INVALID_REQUEST", "请求必须是对象");
        }
        const auto* idField = request.field("id");
        std::optional<std::string> id;
        if (idField && idField->kind == Json::Kind::String) {
            id = idField->text;
        }
        try {
            for (const auto& item : request.object) {
                if (item.first != "v" && item.first != "id" && item.first != "cmd" && item.first != "params") {
                    throw vi::core::VIFault(vi::core::VIError{"INVALID_REQUEST", "请求信封不合法", {}});
                }
            }
            const auto* version = request.field("v");
            const auto* cmd = request.field("cmd");
            const auto* params = request.field("params");
            if (!version || version->kind != Json::Kind::Number || !id || !cmd || cmd->kind != Json::Kind::String ||
                !params || params->kind != Json::Kind::Object) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_REQUEST", "请求信封不合法", {}});
            }
            if (version->text != "1") {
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
            if (ids.size() >= maxIds) {
                close = true;
                return errorLine(id, "RECONNECT_REQUIRED", "请求编号已用尽");
            }
            if (!ids.insert(*id).second) {
                throw vi::core::VIFault(vi::core::VIError{"DUPLICATE_ID", "请求编号重复", {}});
            }
            log(0, "收到指令 " + cmd->text + " id=" + *id);
            auto result = dispatch(cmd->text, *params, *id);
            if (!result) {
                return {};
            }
            auto reply = okLine(*id, *result);
            if (reply.size() > maxFrame + 1) {
                return errorLine(id, "RESULT_TOO_LARGE", "回复超过长度上限");
            }
            return reply;
        } catch (const vi::core::VIFault& fault) {
            log(2, std::string("指令失败 ") + fault.error().code);
            return errorLine(id, fault.error().code, fault.error().message, fault.error().details);
        } catch (const std::exception&) {
            return errorLine(id, "INTERNAL_ERROR", "内部错误");
        }
    }

    std::optional<std::string> dispatch(const std::string& cmd, const Json& params, const std::string& id) {
        if (cmd == "system.ping") {
            rejectUnknown(params, {});
            return std::string("{\"pong\":true}");
        }
        if (cmd == "system.version") {
            rejectUnknown(params, {});
            std::string logVersion = "null";
#ifdef VISUALINSPECTION_HAS_VILOG
            logVersion = escape(vi::log::version());
#endif
            return std::string("{\"protocol\":1,\"coreVersion\":") + escape(vi::core::VICore::version()) +
                   ",\"logVersion\":" + logVersion + "}";
        }
        if (cmd == "system.status") {
            rejectUnknown(params, {});
            const auto status = core.status();
            std::ostringstream out;
            out << "{\"currentProjectId\":" << (status.currentProjectId ? escape(std::to_string(*status.currentProjectId)) : "null")
                << ",\"openProjectCount\":" << status.openProjectCount
                << ",\"activeRunId\":" << (status.activeRunId ? escape(std::to_string(*status.activeRunId)) : "null")
                << ",\"logEnabled\":" << (logger ? "true" : "false") << '}';
            return out.str();
        }
        const bool allowedWhileRunning = cmd.rfind("run.", 0) == 0 || cmd.rfind("log.", 0) == 0 ||
            cmd == "project.list" || cmd == "project.current" || cmd == "task.list" || cmd == "task.get" ||
            cmd == "node.types";
        if (!allowedWhileRunning && core.status().activeRunId) {
            throw vi::core::VIFault(vi::core::VIError{"BUSY", "工程正在执行", {}});
        }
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

    std::optional<std::string> projectCommand(const std::string& cmd, const Json& params) {
        if (cmd == "project.create") {
            rejectUnknown(params, {"name"});
            return std::string("{\"projectId\":") + escape(std::to_string(core.createProject(requireString(params, "name")))) + "}";
        }
        if (cmd == "project.open") {
            rejectUnknown(params, {"path"});
            const auto path = resolveProject(requireString(params, "path"));
            return std::string("{\"projectId\":") + escape(std::to_string(core.openProject(path))) + "}";
        }
        if (cmd == "project.list") {
            rejectUnknown(params, {});
            const auto status = core.status();
            std::ostringstream out;
            out << "{\"currentProjectId\":" << (status.currentProjectId ? escape(std::to_string(*status.currentProjectId)) : "null")
                << ",\"projects\":[";
            const auto projects = core.listProjects();
            for (std::size_t i = 0; i < projects.size(); ++i) {
                if (i) out << ',';
                out << "{\"projectId\":" << escape(std::to_string(projects[i].projectId))
                    << ",\"name\":" << escape(projects[i].name) << '}';
            }
            out << "]}";
            return out.str();
        }
        if (cmd == "project.current") {
            rejectUnknown(params, {});
            const auto view = core.currentProject();
            if (!view) return std::string("{\"project\":null}");
            std::ostringstream out;
            out << "{\"project\":{\"projectId\":" << escape(std::to_string(view->projectId))
                << ",\"name\":" << escape(view->name)
                << ",\"path\":" << (view->path ? escape(relativeProject(*view->path)) : "null")
                << ",\"dirty\":" << (view->dirty ? (*view->dirty ? "true" : "false") : "null")
                << ",\"running\":" << (view->running ? "true" : "false")
                << ",\"taskCount\":" << view->taskCount << "}}";
            return out.str();
        }
        if (cmd == "project.switch") {
            rejectUnknown(params, {"projectId"});
            const auto id = projectId(params);
            core.switchProject(id);
            return std::string("{\"projectId\":") + escape(std::to_string(id)) + "}";
        }
        if (cmd == "project.rename") {
            rejectUnknown(params, {"projectId", "name"});
            core.renameProject(projectId(params), requireString(params, "name"));
            return std::string("{}");
        }
        if (cmd == "project.saveAs") {
            rejectUnknown(params, {"projectId", "path", "overwrite"});
            const auto path = resolveProject(requireString(params, "path"));
            const auto saved = core.saveProjectAs(projectId(params), path, optionalBool(params, "overwrite", false));
            return std::string("{\"path\":") + escape(relativeProject(saved)) + ",\"dirty\":false}";
        }
        if (cmd == "project.save") {
            rejectUnknown(params, {"projectId"});
            const auto saved = core.saveProject(projectId(params));
            return std::string("{\"path\":") + escape(relativeProject(saved)) + ",\"dirty\":false}";
        }
        if (cmd == "project.close") {
            rejectUnknown(params, {"projectId", "discardUnsavedChanges"});
            const auto current = core.closeProject(projectId(params), optionalBool(params, "discardUnsavedChanges", false));
            return std::string("{\"currentProjectId\":") + (current ? escape(std::to_string(*current)) : "null") + "}";
        }
        if (cmd == "project.metadata.list") {
            rejectUnknown(params, {"projectId"});
            std::ostringstream out;
            out << "{\"keys\":[";
            const auto keys = core.metadataKeys(projectId(params));
            for (std::size_t i = 0; i < keys.size(); ++i) {
                if (i) out << ',';
                out << escape(keys[i]);
            }
            out << "]}";
            return out.str();
        }
        if (cmd == "project.metadata.get") {
            rejectUnknown(params, {"projectId", "key"});
            const auto value = core.metadata(projectId(params), requireString(params, "key"));
            if (value.binary) {
                return std::string("{\"value\":{\"base64\":") + escape(base64Encode(value.bytes)) + "}}";
            }
            return std::string("{\"value\":{\"text\":") + escape(value.text) + "}}";
        }
        if (cmd == "project.metadata.set") {
            rejectUnknown(params, {"projectId", "key", "value"});
            const auto* value = params.field("value");
            if (!value || value->kind != Json::Kind::Object) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "元数据值无效", {}});
            }
            vi::core::VIMetadataValue metadata;
            if (value->field("text") && value->object.size() == 1) {
                if (value->field("text")->kind != Json::Kind::String) {
                    throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "元数据值无效", {}});
                }
                metadata.text = value->field("text")->text;
            } else if (value->field("base64") && value->object.size() == 1) {
                metadata.binary = true;
                metadata.bytes = base64Decode(value->field("base64")->text);
            } else {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "元数据值无效", {}});
            }
            core.setMetadata(projectId(params), requireString(params, "key"), std::move(metadata));
            return std::string("{}");
        }
        if (cmd == "project.metadata.remove") {
            rejectUnknown(params, {"projectId", "key"});
            core.removeMetadata(projectId(params), requireString(params, "key"));
            return std::string("{}");
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    std::string taskJson(const vi::core::VITaskView& task) {
        std::ostringstream out;
        out << "{\"taskId\":" << escape(task.taskId) << ",\"index\":" << task.index
            << ",\"selected\":" << (task.selected ? "true" : "false")
            << ",\"nodeCount\":" << task.nodeCount
            << ",\"running\":" << (task.running ? "true" : "false") << '}';
        return out.str();
    }

    std::optional<std::string> taskCommand(const std::string& cmd, const Json& params) {
        if (cmd == "task.create") {
            rejectUnknown(params, {"projectId", "taskId"});
            core.createTask(projectId(params), requireString(params, "taskId"));
            return std::string("{}");
        }
        if (cmd == "task.list") {
            rejectUnknown(params, {"projectId"});
            std::ostringstream out;
            out << "{\"tasks\":[";
            const auto tasks = core.listTasks(projectId(params));
            for (std::size_t i = 0; i < tasks.size(); ++i) {
                if (i) out << ',';
                out << taskJson(tasks[i]);
            }
            out << "]}";
            return out.str();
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
            return std::string("{}");
        }
        if (cmd == "task.setSelected") {
            rejectUnknown(params, {"projectId", "taskId", "selected"});
            if (!params.field("selected")) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少 selected", {{"field", "params.selected"}}});
            }
            core.setTaskSelected(projectId(params), requireString(params, "taskId"), optionalBool(params, "selected", true));
            return std::string("{}");
        }
        if (cmd == "task.remove") {
            rejectUnknown(params, {"projectId", "taskId"});
            core.removeTask(projectId(params), requireString(params, "taskId"));
            return std::string("{}");
        }
        if (cmd == "task.initialize") {
            rejectUnknown(params, {"projectId", "taskId"});
            core.initializeTask(projectId(params), requireString(params, "taskId"));
            return std::string("{}");
        }
        if (cmd == "task.release") {
            rejectUnknown(params, {"projectId", "taskId"});
            core.releaseTask(projectId(params), requireString(params, "taskId"));
            return std::string("{}");
        }
        if (cmd == "task.missingNodes") {
            rejectUnknown(params, {"projectId", "taskId"});
            std::ostringstream out;
            out << "{\"missing\":[";
            const auto missing = core.missingNodes(projectId(params), requireString(params, "taskId"));
            for (std::size_t i = 0; i < missing.size(); ++i) {
                if (i) out << ',';
                out << "{\"nodeId\":" << escape(missing[i].nodeId) << ",\"typeKey\":" << escape(missing[i].typeKey) << '}';
            }
            out << "]}";
            return out.str();
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    std::string nodeJson(const vi::core::VINodeView& node) {
        std::ostringstream out;
        out << "{\"nodeId\":" << escape(node.nodeId) << ",\"index\":" << node.index
            << ",\"typeKey\":" << escape(node.typeKey) << ",\"name\":" << escape(node.name)
            << ",\"state\":" << escape(node.state) << '}';
        return out.str();
    }

    std::optional<std::string> nodeCommand(const std::string& cmd, const Json& params) {
        if (cmd == "node.types") {
            rejectUnknown(params, {});
            std::ostringstream out;
            out << "{\"typeKeys\":[";
            const auto keys = core.nodeTypes();
            for (std::size_t i = 0; i < keys.size(); ++i) {
                if (i) out << ',';
                out << escape(keys[i]);
            }
            out << "],\"inputCount\":256,\"outputCount\":256}";
            return out.str();
        }
        if (cmd == "node.create") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "typeKey", "name"});
            const auto name = params.field("name") ? requireString(params, "name", true) : std::string{};
            const auto state = core.createNode(projectId(params), requireString(params, "taskId"),
                                               requireString(params, "nodeId"), requireString(params, "typeKey"), name);
            return std::string("{\"state\":") + escape(state) + "}";
        }
        if (cmd == "node.list") {
            rejectUnknown(params, {"projectId", "taskId"});
            std::ostringstream out;
            out << "{\"nodes\":[";
            const auto nodes = core.listNodes(projectId(params), requireString(params, "taskId"));
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                if (i) out << ',';
                out << nodeJson(nodes[i]);
            }
            out << "]}";
            return out.str();
        }
        if (cmd == "node.get") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            return nodeJson(core.node(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId")));
        }
        if (cmd == "node.rename") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "name"});
            core.renameNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"),
                            requireString(params, "name", true));
            return std::string("{}");
        }
        if (cmd == "node.move") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "index"});
            const auto index = parseIndex(params, "index");
            if (index < 0 || static_cast<std::size_t>(index) >= core.listNodes(projectId(params), requireString(params, "taskId")).size()) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "节点下标无效", {{"field", "params.index"}}});
            }
            core.moveNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"),
                          static_cast<std::size_t>(index));
            return std::string("{}");
        }
        if (cmd == "node.remove") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            core.removeNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"));
            return std::string("{}");
        }
        if (cmd == "node.initialize") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            core.initializeNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"));
            return std::string("{}");
        }
        if (cmd == "node.release") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            core.releaseNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"));
            return std::string("{}");
        }
        if (cmd == "node.bind") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "direction", "slot", "variable"});
            const auto* variable = params.field("variable");
            if (!variable) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少变量", {}});
            requireObject(*variable);
            vi::core::VIVariableScope scope;
            const auto scopeName = requireString(*variable, "scope");
            scope.project = scopeName == "project";
            if (!scope.project && scopeName != "task") throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "作用域无效", {}});
            if (scope.project) {
                rejectUnknown(*variable, {"scope", "variableId"});
            } else {
                rejectUnknown(*variable, {"scope", "taskId", "variableId"});
                scope.taskId = requireString(*variable, "taskId");
            }
            const auto slot = parseIndex(params, "slot");
            if (slot < 0 || slot > 255) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "输出槽位必须在 0 到 255 之间", {{"field", "params.slot"}}});
            }
            core.bindNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"),
                          requireString(params, "direction"), static_cast<std::size_t>(slot),
                          scope, parseId(requireString(*variable, "variableId")));
            return std::string("{}");
        }
        if (cmd == "node.unbind") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "direction", "slot"});
            const auto slot = parseIndex(params, "slot");
            if (slot < 0 || slot > 255) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "槽位必须在 0 到 255 之间", {{"field", "params.slot"}}});
            }
            core.unbindNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"),
                            requireString(params, "direction"), static_cast<std::size_t>(slot));
            return std::string("{}");
        }
        if (cmd == "node.bindings") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId"});
            std::ostringstream out;
            out << "{\"bindings\":[";
            const auto bindings = core.bindings(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"));
            for (std::size_t i = 0; i < bindings.size(); ++i) {
                if (i) out << ',';
                out << "{\"direction\":" << escape(bindings[i].direction) << ",\"slot\":" << bindings[i].slot
                    << ",\"variable\":{\"scope\":" << escape(bindings[i].scope.project ? "project" : "task");
                if (!bindings[i].scope.project) {
                    out << ",\"taskId\":" << escape(bindings[i].scope.taskId);
                }
                out << ",\"variableId\":" << escape(std::to_string(bindings[i].variableId)) << "}}";
            }
            out << "]}";
            return out.str();
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    vi::core::VIVariableScope scopeOf(const Json& params) {
        vi::core::VIVariableScope scope;
        const auto name = requireString(params, "scope");
        scope.project = name == "project";
        if (!scope.project && name != "task") throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "作用域无效", {}});
        if (scope.project && params.field("taskId")) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "工程变量不能带任务编号", {}});
        if (!scope.project) scope.taskId = requireString(params, "taskId");
        return scope;
    }

    std::optional<std::string> variableCommand(const std::string& cmd, const Json& params) {
        if (cmd == "variable.create") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "name", "type", "temporary", "value"});
            const auto type = parseType(requireString(params, "type"));
            const auto* value = params.field("value");
            if (!value) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少变量值", {}});
            const auto id = core.createVariable(projectId(params), scopeOf(params), requireString(params, "name"),
                                                type, parseValue(type, *value, 0), optionalBool(params, "temporary", false));
            return std::string("{\"variableId\":") + escape(std::to_string(id)) + "}";
        }
        if (cmd == "variable.list") {
            rejectUnknown(params, {"projectId", "scope", "taskId"});
            std::ostringstream out;
            out << "{\"variables\":[";
            const auto variables = core.listVariables(projectId(params), scopeOf(params));
            for (std::size_t i = 0; i < variables.size(); ++i) {
                if (i) out << ',';
                out << "{\"variableId\":" << escape(std::to_string(variables[i].variableId))
                    << ",\"name\":" << escape(variables[i].name)
                    << ",\"type\":" << escape(typeName(variables[i].type))
                    << ",\"temporary\":" << (variables[i].temporary ? "true" : "false") << '}';
            }
            out << "]}";
            return out.str();
        }
        if (cmd == "variable.get") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "variableId", "name"});
            std::optional<std::uint64_t> id;
            std::optional<std::string> name;
            if (params.field("variableId") && params.field("name")) {
                throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "变量编号和名称只能选一个", {}});
            }
            if (params.field("variableId")) id = parseId(requireString(params, "variableId"));
            else name = requireString(params, "name");
            const auto view = core.variable(projectId(params), scopeOf(params), id, name);
            std::ostringstream out;
            out << "{\"variableId\":" << escape(std::to_string(view.variableId))
                << ",\"name\":" << escape(view.name)
                << ",\"type\":" << escape(typeName(view.type))
                << ",\"temporary\":" << (view.temporary ? "true" : "false")
                << ",\"value\":" << encodeValue(view.value);
            if (view.initialValue) {
                out << ",\"initialValue\":" << encodeValue(*view.initialValue);
            }
            out << '}';
            return out.str();
        }
        if (cmd == "variable.rename") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "variableId", "name"});
            core.renameVariable(projectId(params), scopeOf(params), parseId(requireString(params, "variableId")),
                                requireString(params, "name"));
            return std::string("{}");
        }
        if (cmd == "variable.setValue" || cmd == "variable.setInitialValue") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "variableId", "value"});
            const auto scope = scopeOf(params);
            const auto id = parseId(requireString(params, "variableId"));
            const auto current = core.variable(projectId(params), scope, id, std::nullopt);
            const auto* value = params.field("value");
            if (!value) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "缺少变量值", {}});
            auto parsed = parseValue(current.type, *value, 0);
            if (cmd == "variable.setValue") core.setVariableValue(projectId(params), scope, id, std::move(parsed));
            else core.setVariableInitialValue(projectId(params), scope, id, std::move(parsed));
            return std::string("{}");
        }
        if (cmd == "variable.remove") {
            rejectUnknown(params, {"projectId", "scope", "taskId", "variableId"});
            core.removeVariable(projectId(params), scopeOf(params), parseId(requireString(params, "variableId")));
            return std::string("{}");
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    bool loopMode(const Json& params) {
        const auto mode = requireString(params, "mode");
        if (mode == "once") return false;
        if (mode == "loop") return true;
        throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "执行模式无效", {}});
    }

    std::optional<std::string> runCommand(const std::string& cmd, const Json& params, const std::string& id) {
        if (cmd == "project.run") {
            rejectUnknown(params, {"projectId", "mode"});
            return std::string("{\"runId\":") + escape(std::to_string(core.runProject(projectId(params), loopMode(params)))) + "}";
        }
        if (cmd == "task.run") {
            rejectUnknown(params, {"projectId", "taskId", "mode"});
            return std::string("{\"runId\":") + escape(std::to_string(core.runTask(projectId(params), requireString(params, "taskId"), loopMode(params)))) + "}";
        }
        if (cmd == "node.run") {
            rejectUnknown(params, {"projectId", "taskId", "nodeId", "mode"});
            return std::string("{\"runId\":") + escape(std::to_string(
                core.runNode(projectId(params), requireString(params, "taskId"), requireString(params, "nodeId"), loopMode(params)))) + "}";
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
            if (!latest) return std::string("{\"run\":null}");
            return std::string("{\"run\":") + encodeRun(*latest, true) + "}";
        }
        if (cmd == "run.wait") {
            rejectUnknown(params, {"runId", "timeoutMs"});
            if (waiting) throw vi::core::VIFault(vi::core::VIError{"BUSY", "已有等待中的请求", {}});
            const auto runId = parseId(requireString(params, "runId"));
            const auto timeout = parseIndex(params, "timeoutMs");
            if (timeout < 0 || timeout > 60000) throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "等待超时无效", {}});
            const auto status = core.runStatus(runId);
            const bool done = status.state != "running" && status.state != "stopping";
            if (done || timeout == 0) {
                std::ostringstream out;
                out << "{\"runId\":" << escape(std::to_string(runId))
                    << ",\"state\":" << escape(status.state)
                    << ",\"timedOut\":" << (!done && timeout == 0 ? "true" : "false")
                    << ",\"error\":" << (status.error ? encodeError(*status.error) : "null") << '}';
                return out.str();
            }
            waiting = Wait{id, runId, std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout)};
            return std::nullopt;
        }
        throw vi::core::VIFault(vi::core::VIError{"UNKNOWN_COMMAND", "未知指令", {}});
    }

    std::optional<std::string> logCommand(const std::string& cmd, const Json& params) {
#ifndef VISUALINSPECTION_HAS_VILOG
        (void)cmd;
        (void)params;
        throw vi::core::VIFault(vi::core::VIError{"NOT_SUPPORTED", "日志模块未启用", {}});
#else
        if (!logger) throw vi::core::VIFault(vi::core::VIError{"NOT_SUPPORTED", "日志模块未启用", {}});
        auto encodeSettings = [](const vi::log::VILogSettings& settings) {
            std::ostringstream out;
            out << "{\"level\":" << escape(settings.level)
                << ",\"console\":" << (settings.console ? "true" : "false")
                << ",\"file\":" << escape(settings.file)
                << ",\"directory_roll\":" << escape(settings.directoryRoll)
                << ",\"max_bytes\":" << escape(settings.maxBytes)
                << ",\"max_files\":" << settings.maxFiles << '}';
            return out.str();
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
                const auto* changes = params.field("changes");
                if (!changes || changes->kind != Json::Kind::Object || changes->object.empty()) {
                    throw vi::core::VIFault(vi::core::VIError{"INVALID_PARAMS", "日志变更不能为空", {}});
                }
                rejectUnknown(*changes, {"level", "console", "file", "directory_roll", "max_bytes", "max_files"});
                vi::log::VILogUpdate update;
                if (changes->field("level")) update.level = requireString(*changes, "level");
                if (changes->field("console")) update.console = optionalBool(*changes, "console", true);
                if (changes->field("file")) {
                    update.file = resolveLog(requireString(*changes, "file"));
                }
                if (changes->field("directory_roll")) update.directoryRoll = requireString(*changes, "directory_roll");
                if (changes->field("max_bytes")) update.maxBytes = requireString(*changes, "max_bytes");
                if (changes->field("max_files")) update.maxFiles = static_cast<std::size_t>(parseIndex(*changes, "max_files"));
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
                return std::string("{}");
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
        std::ostringstream out;
        out << "{\"runId\":" << escape(std::to_string(impl_->waiting->runId))
            << ",\"state\":" << escape(status.state)
            << ",\"timedOut\":" << (!done && timeout ? "true" : "false")
            << ",\"error\":" << (status.error ? encodeError(*status.error) : "null") << '}';
        replies.push_back(okLine(impl_->waiting->id, out.str()));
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
