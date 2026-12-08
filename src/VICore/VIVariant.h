// 作者：YJ
// 修改时间：2026-12-08

#pragma once

#include "VIType.h"
#include "vicore_export.h"

#include <cstddef>
#include <limits>
#include <memory>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace vi::core {
// 变量的公共接口。通过基类指针管理派生变量时，虚析构会释放具体载荷。
struct alignas(detail::variableAlignment) VIVariant {
    VICORE_EXPORT virtual ~VIVariant();

    std::uint64_t id() const noexcept { return id_; }
    const std::string& name() const noexcept { return name_; }
    const VIType& typeInfo() const noexcept { return typeInfo_; }
    VITypeCategory category() const noexcept { return typeInfo_.category(); }
    VITypeId type() const noexcept { return typeInfo_.type(); }

    // 计算当前载荷的字节长度，变量名和类型信息不计入。
    virtual std::size_t byte_length() const noexcept = 0;

    // 非拥有指针。标量指向 value，字符串指向 char 数组，复杂变量指向 bytes 容器。
    void* data = nullptr;

protected:
    VICORE_EXPORT VIVariant(std::uint64_t id, std::string name,
                            VITypeCategory category, VITypeId type) noexcept;
    VICORE_EXPORT VIVariant(const VIVariant& other);
    VICORE_EXPORT VIVariant(VIVariant&& other) noexcept;
    VICORE_EXPORT VIVariant& operator=(const VIVariant& other);
    VICORE_EXPORT VIVariant& operator=(VIVariant&& other) noexcept;

private:
    VIType typeInfo_;
    std::uint64_t id_;
    std::string name_;
};

template <typename T>
struct alignas(detail::variableAlignment) VIBasicVariant final : VIVariant {
    static_assert(detail::basicTypeId<T> != VITypeId::Unknown, "Unsupported VIBasicVariant type");
    static_assert(!std::is_same_v<T, float> ||
                      (sizeof(T) == 4 && std::numeric_limits<T>::is_iec559),
                  "Float requires IEEE 754 binary32");
    static_assert(!std::is_same_v<T, double> ||
                      (sizeof(T) == 8 && std::numeric_limits<T>::is_iec559),
                  "Double requires IEEE 754 binary64");

    VIBasicVariant(std::uint64_t id, std::string name, T initialValue)
        : VIVariant(id, std::move(name), VITypeCategory::Basic, detail::basicTypeId<T>),
          value(std::move(initialValue)) {
        data = &value;
    }

    VIBasicVariant(const VIBasicVariant& other) : VIVariant(other), value(other.value) {
        data = &value;
    }

    VIBasicVariant(VIBasicVariant&& other) noexcept
        : VIVariant(std::move(other)), value(std::move(other.value)) {
        data = &value;
    }

    VIBasicVariant& operator=(const VIBasicVariant&) = default;
    VIBasicVariant& operator=(VIBasicVariant&&) noexcept = default;

    std::size_t byte_length() const noexcept override {
        if constexpr (std::is_same_v<T, bool>) {
            return 1;
        } else {
            return sizeof(T);
        }
    }

    T value;
};

// String 变量拥有 char 数组，额外保留一个结尾零字节供 C 字符串接口使用。
template <>
struct alignas(detail::variableAlignment) VIBasicVariant<std::string> final : VIVariant {
    VICORE_EXPORT VIBasicVariant(std::uint64_t id, std::string name, std::string_view initialValue);
    VICORE_EXPORT VIBasicVariant(const VIBasicVariant& other);
    VICORE_EXPORT VIBasicVariant(VIBasicVariant&& other) noexcept;
    VICORE_EXPORT VIBasicVariant& operator=(const VIBasicVariant& other);
    VICORE_EXPORT VIBasicVariant& operator=(VIBasicVariant&& other) noexcept;

    // 长度按字节计，包含载荷中的零字节。返回的视图随数组替换而失效。
    VICORE_EXPORT std::string_view value() const noexcept;
    VICORE_EXPORT void setValue(std::string_view value);
    VICORE_EXPORT std::size_t byte_length() const noexcept override;

private:
    std::unique_ptr<char[]> buffer_;
    std::size_t size_ = 0;
};

using VIStringVariant = VIBasicVariant<std::string>;

// 复杂变量保存原始字节，由调用方定义数组、结构体、枚举或自定义载荷的内部编码。
struct alignas(detail::variableAlignment) VIComplexVariant final : VIVariant {
    using Bytes = std::vector<std::uint8_t>;

    VICORE_EXPORT VIComplexVariant(std::uint64_t id, std::string name,
                                   VITypeId type, Bytes initialBytes = {});
    VICORE_EXPORT VIComplexVariant(const VIComplexVariant& other);
    VICORE_EXPORT VIComplexVariant(VIComplexVariant&& other) noexcept;
    VIComplexVariant& operator=(const VIComplexVariant&) = default;
    VIComplexVariant& operator=(VIComplexVariant&&) noexcept = default;
    VICORE_EXPORT std::size_t byte_length() const noexcept override;

    Bytes bytes;
};

static_assert(alignof(VIVariant) == detail::variableAlignment, "VIVariant requires 8-byte alignment");
static_assert(alignof(VIStringVariant) == detail::variableAlignment,
              "VIStringVariant requires 8-byte alignment");
static_assert(alignof(VIComplexVariant) == detail::variableAlignment,
              "VIComplexVariant requires 8-byte alignment");
}
