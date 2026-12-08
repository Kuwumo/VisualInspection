// 作者：YJ
// 修改时间：2026-12-08

#pragma once

#include "VIType.h"
#include "vicore_export.h"

#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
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

    // 非拥有指针。标量和枚举指向当前值，字符串指向 char 数组，其他复杂变量指向载荷容器。
    void* data = nullptr;

    // 非拥有指针。数组管理子元素的父链接，独立变量的父链接为空。
    VIVariant* parent = nullptr;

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

// Array 按顺序拥有子变量，子变量可以是基础值、复杂值或另一个 Array。
struct alignas(detail::variableAlignment) VIArrayVariant final : VIVariant {
    using Elements = std::vector<std::unique_ptr<VIVariant>>;

    VICORE_EXPORT VIArrayVariant(std::uint64_t id, std::string name) noexcept;
    VICORE_EXPORT VIArrayVariant(VIArrayVariant&& other) noexcept;
    VICORE_EXPORT VIArrayVariant& operator=(VIArrayVariant&& other);
    VIArrayVariant(const VIArrayVariant&) = delete;
    VIArrayVariant& operator=(const VIArrayVariant&) = delete;

    std::size_t size() const noexcept { return elements_.size(); }
    VICORE_EXPORT VIVariant& at(std::size_t index);
    VICORE_EXPORT const VIVariant& at(std::size_t index) const;

    // 校验通过后才接收所有权，元素类型可由调用方的 unique_ptr 推导。
    template <typename T>
    void append(std::unique_ptr<T>&& element) {
        validateElement(element.get());
        elements_.emplace_back(std::move(element));
        elements_.back()->parent = this;
    }

    // 移除指定位置并将所有权移交给调用方。
    VICORE_EXPORT std::unique_ptr<VIVariant> takeAt(std::size_t index);
    VICORE_EXPORT std::size_t byte_length() const noexcept override;

private:
    VICORE_EXPORT void validateElement(const VIVariant* element) const;
    bool contains(const VIArrayVariant& array) const noexcept;
    void reparentElements() noexcept;

    // data 提供载荷容器的地址。元素修改通过 append 和 takeAt 维护所有权。
    Elements elements_;
};

// 两份列表按下标一一对应。当前下标同时决定别名和 64 位有符号枚举值。
struct alignas(detail::variableAlignment) VIEnumVariant final : VIVariant {
    using Value = std::int64_t;
    using Aliases = std::vector<std::string>;
    using Values = std::vector<Value>;

    VICORE_EXPORT VIEnumVariant(std::uint64_t id, std::string name,
                                Aliases aliases, Values values, std::size_t index = 0);
    VICORE_EXPORT VIEnumVariant(const VIEnumVariant& other);
    VICORE_EXPORT VIEnumVariant(VIEnumVariant&& other) noexcept;
    VICORE_EXPORT VIEnumVariant& operator=(const VIEnumVariant& other);
    VICORE_EXPORT VIEnumVariant& operator=(VIEnumVariant&& other) noexcept;

    const Aliases& aliases() const noexcept { return aliases_; }
    const Values& values() const noexcept { return values_; }
    std::optional<std::size_t> selectedIndex() const noexcept { return selectedIndex_; }
    VICORE_EXPORT const std::string& alias() const;
    VICORE_EXPORT Value value() const;

    // 三种方式使用同一选中下标。按值或名称匹配时选择第一项。
    VICORE_EXPORT void select(std::size_t index);
    VICORE_EXPORT void selectByIndex(std::size_t index);
    VICORE_EXPORT void selectByValue(Value value);
    VICORE_EXPORT void selectByName(std::string_view name);
    VICORE_EXPORT std::size_t byte_length() const noexcept override;

private:
    void bindSelectedValue() noexcept;
    void moveOptionsFrom(VIEnumVariant& other) noexcept;

    Aliases aliases_;
    Values values_;
    std::optional<std::size_t> selectedIndex_;
};

// 结构体和自定义变量保存原始字节，由调用方定义载荷的内部编码。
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
static_assert(alignof(VIArrayVariant) == detail::variableAlignment,
              "VIArrayVariant requires 8-byte alignment");
static_assert(alignof(VIEnumVariant) == detail::variableAlignment,
              "VIEnumVariant requires 8-byte alignment");
static_assert(alignof(VIComplexVariant) == detail::variableAlignment,
              "VIComplexVariant requires 8-byte alignment");
}
