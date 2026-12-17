#include "VIVariableCodec.h"

#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace vi::core::detail {
namespace {
using Value = VIVariableManager::Value;
using Type = VITypeId;
constexpr unsigned maxArrayDepth = 32;
constexpr std::uint8_t blobVersion = 1;

void require(bool valid, const char* message) {
    if (!valid) {
        throw std::invalid_argument(message);
    }
}

template <class T>
const T& field(const VIStoredValue& stored) {
    const auto* p = std::get_if<T>(&stored);
    require(p != nullptr, "Unexpected variable storage class");
    return *p;
}

template <class T>
const T& scalar(const VIVariant& v) {
    return dynamic_cast<const VIBasicVariant<T>&>(v).value;
}

template <class T>
T integer(std::int64_t n) {
    require(n >= (std::numeric_limits<T>::min)() && n <= (std::numeric_limits<T>::max)(),
            "Variable integer out of range");
    return static_cast<T>(n);
}

std::uint64_t unsignedDecimal(const std::string& text) {
    std::uint64_t n = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, n);
    require(result.ec == std::errc{} && result.ptr == end &&
            (text.size() == 1 || text.front() != '0'), "Invalid UInt64 text");
    return n;
}

}

bool isValidUtf8(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i++]);
        if (lead < 0x80) {
            continue;
        }
        if (lead < 0xc2 || lead > 0xf4) {
            return false;
        }
        const unsigned count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (text.size() - i < count) {
            return false;
        }
        // 排除过长编码、代理项以及超过 U+10FFFF 的码点。
        const auto next = static_cast<unsigned char>(text[i]);
        if ((lead == 0xe0 && next < 0xa0) || (lead == 0xed && next >= 0xa0) ||
            (lead == 0xf0 && next < 0x90) || (lead == 0xf4 && next >= 0x90)) {
            return false;
        }
        for (unsigned j = 0; j < count; ++j) {
            if ((text[i++] & 0xc0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}

namespace {
// 仅复制等宽标量的位模式，字节序由 Writer/Reader 显式处理。
template <class To, class From>
To bits(const From& from) {
    static_assert(sizeof(To) == sizeof(From));
    To to;
    std::memcpy(&to, &from, sizeof(to));
    return to;
}

std::int64_t encodeInteger(const VIVariant& v) {
    switch (v.type()) {
    case Type::Int8:   return scalar<std::int8_t>(v);
    case Type::UInt8:  return scalar<std::uint8_t>(v);
    case Type::Int16:  return scalar<std::int16_t>(v);
    case Type::UInt16: return scalar<std::uint16_t>(v);
    case Type::Int32:  return scalar<std::int32_t>(v);
    case Type::UInt32: return scalar<std::uint32_t>(v);
    case Type::Int64:  return scalar<std::int64_t>(v);
    case Type::Bool:   return scalar<bool>(v);
    case Type::Char:   return static_cast<unsigned char>(scalar<char>(v));
    default: throw std::invalid_argument("Unsupported variable type");
    }
}

Value decodeInteger(Type type, std::int64_t n) {
    switch (type) {
    case Type::Int8:   return integer<std::int8_t>(n);
    case Type::UInt8:  return integer<std::uint8_t>(n);
    case Type::Int16:  return integer<std::int16_t>(n);
    case Type::UInt16: return integer<std::uint16_t>(n);
    case Type::Int32:  return integer<std::int32_t>(n);
    case Type::UInt32: return integer<std::uint32_t>(n);
    case Type::Int64:  return n;
    case Type::Bool:
        require(n == 0 || n == 1, "Invalid boolean value");
        return n != 0;
    case Type::Char:   return bits<char>(integer<std::uint8_t>(n));
    default: throw std::invalid_argument("Unsupported variable type");
    }
}

template <class T>
using RealBits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;

// 复合 BLOB：版本 u8、根类型 u16、载荷。数量和字节串长度均为 u32，小端。
// Enum：数量、下标 u32、逐项 (别名, i64)。Array：数量、逐项 (id u64, 名称, 类型 u16, 载荷)。
// 子数组共用同一缓冲区和版本；整数统一占 8 字节，浮点保留原宽度，Unknown 不占载荷。
struct Writer {
    VIBytes bytes;

    void put(std::uint64_t n, unsigned width = 8) {
        for (unsigned i = 0; i < width; ++i) {
            bytes.push_back(static_cast<std::uint8_t>(n));
            n >>= 8;
        }
    }

    void length(std::size_t n) {
        require(n <= UINT32_MAX, "Variable field too large");
        put(n, 4);
    }

    template <class Range>
    void block(const Range& data) {
        length(data.size());
        bytes.insert(bytes.end(), data.begin(), data.end());
    }

    void payload(const VIVariant& v, unsigned depth) {
        switch (v.type()) {
        case Type::Array: {
            require(depth < maxArrayDepth, "Array nesting too deep");
            const auto& a = dynamic_cast<const VIArrayVariant&>(v);
            length(a.size());
            for (std::size_t i = 0; i < a.size(); ++i) {
                const auto& child = a.at(i);
                put(child.id());
                block(child.name());
                put(static_cast<std::uint16_t>(child.type()), 2);
                payload(child, depth + 1);
            }
            return;
        }
        case Type::Enum: {
            const auto& e = dynamic_cast<const VIEnumVariant&>(v);
            const auto index = e.selectedIndex();
            require(index && *index < e.values().size() && e.aliases().size() == e.values().size(),
                    "Invalid enum options");
            length(e.values().size());
            length(*index);
            for (std::size_t i = 0; i < e.values().size(); ++i) {
                block(e.aliases()[i]);
                put(static_cast<std::uint64_t>(e.values()[i]));
            }
            return;
        }
        case Type::Unknown: return;
        case Type::String:  return block(dynamic_cast<const VIStringVariant&>(v).value());
        case Type::Struct:  return block(dynamic_cast<const VIComplexVariant&>(v).bytes);
        case Type::UInt64:  return put(scalar<std::uint64_t>(v));
        case Type::Float:   return put(bits<std::uint32_t>(scalar<float>(v)), 4);
        case Type::Double:  return put(bits<std::uint64_t>(scalar<double>(v)));
        default:            return put(static_cast<std::uint64_t>(encodeInteger(v)));
        }
    }
};

struct Reader {
    const VIBytes& bytes;
    std::size_t pos = 0;

    std::uint64_t get(unsigned width = 8) {
        require(width <= bytes.size() - pos, "Truncated variable payload");
        std::uint64_t n = 0;
        for (unsigned i = 0; i < width; ++i) {
            n |= std::uint64_t{bytes[pos++]} << (8 * i);
        }
        return n;
    }

    template <class T>
    T block() {
        const auto size = static_cast<std::size_t>(get(4));
        require(size <= bytes.size() - pos, "Invalid variable field length");
        const auto start = bytes.begin() + pos;
        pos += size;
        return T(start, start + size);
    }

    Value payload(Type type, unsigned depth) {
        switch (type) {
        case Type::Array: {
            require(depth < maxArrayDepth, "Array nesting too deep");
            const auto count = get(4);
            require(count <= (bytes.size() - pos) / 14, "Invalid array count");
            VIArrayVariant::Elements elements;
            for (std::uint64_t i = 0; i < count; ++i) {
                const auto id = get();
                auto name = block<std::string>();
                const auto child = static_cast<Type>(get(2));
                elements.push_back(VIVariableManager::makeValue(
                    id, std::move(name), child, payload(child, depth + 1)));
            }
            return Value{std::move(elements)};
        }
        case Type::Enum: {
            const auto count = get(4);
            const auto index = get(4);
            require(index < count && count <= (bytes.size() - pos) / 12, "Invalid enum header");
            VIVariableManager::EnumOptions options{{}, {}, static_cast<std::size_t>(index)};
            for (std::uint64_t i = 0; i < count; ++i) {
                options.aliases.push_back(block<std::string>());
                options.values.push_back(bits<std::int64_t>(get()));
            }
            return options;
        }
        case Type::Unknown: return std::monostate{};
        case Type::String:  return block<std::string>();
        case Type::Struct:  return block<VIBytes>();
        case Type::UInt64:  return get();
        case Type::Float:   return bits<float>(static_cast<std::uint32_t>(get(4)));
        case Type::Double:  return bits<double>(get());
        default:            return decodeInteger(type, bits<std::int64_t>(get()));
        }
    }
};

template <class T>
bool special(T n) {
    return !std::isfinite(n) || (n == 0 && std::signbit(n));
}

template <class T>
VIStoredValue encodeReal(const VIVariant& v) {
    const auto& n = scalar<T>(v);
    if (!special(n)) {
        return static_cast<double>(n);
    }
    Writer writer;
    writer.put(bits<RealBits<T>>(n), sizeof(T));
    return std::move(writer.bytes);
}

template <class T>
T decodeReal(const VIStoredValue& stored) {
    if (const auto* real = std::get_if<double>(&stored)) {
        require(!special(*real) && std::abs(*real) <= (std::numeric_limits<T>::max)(),
                "Invalid real variable");
        const auto n = static_cast<T>(*real);
        require(static_cast<double>(n) == *real, "Inexact real variable");
        return n;
    }
    Reader reader{field<VIBytes>(stored)};
    require(reader.bytes.size() == sizeof(T), "Invalid floating-point size");
    const auto n = bits<T>(static_cast<RealBits<T>>(reader.get(sizeof(T))));
    require(special(n), "Expected nonfinite value or negative zero");
    return n;
}
}

VIStoredValue encodeValue(const VIVariant& v) {
    switch (v.type()) {
    case Type::Unknown: return std::monostate{};
    case Type::UInt64:  return std::to_string(scalar<std::uint64_t>(v));
    case Type::Float:   return encodeReal<float>(v);
    case Type::Double:  return encodeReal<double>(v);
    case Type::String: {
        const auto text = dynamic_cast<const VIStringVariant&>(v).value();
        if (isValidUtf8(text)) {
            return std::string(text);
        }
        return VIBytes(text.begin(), text.end());
    }
    case Type::Struct: return dynamic_cast<const VIComplexVariant&>(v).bytes;
    case Type::Enum:
    case Type::Array: {
        Writer writer;
        writer.put(blobVersion, 1);
        writer.put(static_cast<std::uint16_t>(v.type()), 2);
        writer.payload(v, 0);
        return std::move(writer.bytes);
    }
    default: return encodeInteger(v);
    }
}

Value decodeValue(VITypeId type, const VIStoredValue& stored) {
    switch (type) {
    case Type::Unknown: return field<std::monostate>(stored);
    case Type::UInt64:  return unsignedDecimal(field<std::string>(stored));
    case Type::Float:   return decodeReal<float>(stored);
    case Type::Double:  return decodeReal<double>(stored);
    case Type::String: {
        if (const auto* text = std::get_if<std::string>(&stored)) {
            require(isValidUtf8(*text), "Invalid UTF-8 string");
            return *text;
        }
        const auto& bytes = field<VIBytes>(stored);
        std::string text(bytes.begin(), bytes.end());
        require(!isValidUtf8(text), "Expected binary string");
        return text;
    }
    case Type::Struct: return field<VIBytes>(stored);
    case Type::Enum:
    case Type::Array: {
        Reader reader{field<VIBytes>(stored)};
        require(reader.get(1) == blobVersion && reader.get(2) == static_cast<std::uint16_t>(type),
                "Invalid variable BLOB header");
        auto result = reader.payload(type, 0);
        require(reader.pos == reader.bytes.size(), "Trailing variable data");
        return result;
    }
    default: return decodeInteger(type, field<std::int64_t>(stored));
    }
}
}
