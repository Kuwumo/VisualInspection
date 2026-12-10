// 作者：YJ
// 修改时间：2026-12-08

#pragma once

#include "vibase_export.h"

#include <climits>
#include <cstddef>
#include <cstdint>
#include <string>

namespace vi::core {
static_assert(CHAR_BIT == 8, "VIBase variable types require 8-bit bytes");

namespace detail {
// 统一规定变量结构体的对象对齐边界。持久化格式仍需按字段编码。
inline constexpr std::size_t variableAlignment = 8;
}

enum class VITypeCategory : std::uint16_t {
    Basic = 1,
    Complex = 2
};

// 类型编号与参考模型一致，便于后续按编号持久化。
enum class VITypeId : std::uint16_t {
    Unknown = 0,
    Int8 = 1,
    UInt8 = 2,
    Int16 = 3,
    UInt16 = 4,
    Int32 = 5,
    UInt32 = 6,
    Int64 = 7,
    UInt64 = 8,
    Float = 9,
    Double = 10,
    Bool = 11,
    String = 12,
    Char = 13,
    Array = 100,
    Struct = 101,
    Enum = 102,
    Custom = 103
};

// 变量的只读类型信息，由 VIVariant 作为成员持有。
struct VIBASE_EXPORT VIType {
    VITypeCategory category() const noexcept { return category_; }
    VITypeId type() const noexcept { return type_; }

private:
    friend struct VIVariant;

    VIType(VITypeCategory category, VITypeId type) noexcept : category_(category), type_(type) {}
    VIType(const VIType&) = default;
    VIType(VIType&&) noexcept = default;
    VIType& operator=(const VIType&) = default;
    VIType& operator=(VIType&&) noexcept = default;
    ~VIType() = default;

    alignas(detail::variableAlignment) VITypeCategory category_;
    VITypeId type_;
};

static_assert(alignof(VIType) == detail::variableAlignment, "VIType requires 8-byte alignment");

namespace detail {
template <typename T>
inline constexpr VITypeId basicTypeId = VITypeId::Unknown;

template <> inline constexpr VITypeId basicTypeId<std::int8_t> = VITypeId::Int8;
template <> inline constexpr VITypeId basicTypeId<std::uint8_t> = VITypeId::UInt8;
template <> inline constexpr VITypeId basicTypeId<std::int16_t> = VITypeId::Int16;
template <> inline constexpr VITypeId basicTypeId<std::uint16_t> = VITypeId::UInt16;
template <> inline constexpr VITypeId basicTypeId<std::int32_t> = VITypeId::Int32;
template <> inline constexpr VITypeId basicTypeId<std::uint32_t> = VITypeId::UInt32;
template <> inline constexpr VITypeId basicTypeId<std::int64_t> = VITypeId::Int64;
template <> inline constexpr VITypeId basicTypeId<std::uint64_t> = VITypeId::UInt64;
template <> inline constexpr VITypeId basicTypeId<float> = VITypeId::Float;
template <> inline constexpr VITypeId basicTypeId<double> = VITypeId::Double;
template <> inline constexpr VITypeId basicTypeId<bool> = VITypeId::Bool;
template <> inline constexpr VITypeId basicTypeId<std::string> = VITypeId::String;
template <> inline constexpr VITypeId basicTypeId<char> = VITypeId::Char;
}
}
