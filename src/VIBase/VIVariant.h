// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include "VIType.h"
#include "vibase_export.h"

#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace vi::core {
// 变量的公共接口。虚析构会释放具体载荷。
// 节点从输入和输出槽位取得的变量指针由绑定方管理生命周期。
struct VIBASE_EXPORT VIVariant {
    enum class Scope { Unscoped, Project, Task, Node };

    virtual ~VIVariant();

    std::uint64_t id() const noexcept { return id_; }
    const std::string& name() const noexcept { return name_; }
    // 归属由变量管理器确定。独立对象和默认槽位没有归属，节点变量同时保留所属任务和节点 ID。
    Scope scope() const noexcept { return origin_ ? origin_->scope : Scope::Unscoped; }
    bool isProjectVariable() const noexcept { return scope() == Scope::Project; }
    bool isNodeVariable() const noexcept { return scope() == Scope::Node; }
    std::string_view nodeId() const noexcept {
        return isNodeVariable() ? std::string_view(origin_->nodeId) : std::string_view{};
    }
    bool isTaskVariable() const noexcept { return scope() == Scope::Task; }
    std::string_view taskId() const noexcept {
        return isTaskVariable() || isNodeVariable() ? std::string_view(origin_->taskId) : std::string_view{};
    }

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
    VIVariant(std::uint64_t id, std::string name,
              VITypeCategory category, VITypeId type) noexcept;
    VIVariant(const VIVariant& other);
    VIVariant(VIVariant&& other) noexcept;
    VIVariant& operator=(const VIVariant& other);
    VIVariant& operator=(VIVariant&& other) noexcept;

private:
    // 变量管理器维护作用域内的唯一标识和名称，节点只能读取这些元数据。
    friend class VIVariableManager;
    // 同一变量表共享一份归属信息，其生命周期覆盖表内所有变量。
    struct Origin {
        Scope scope = Scope::Unscoped;
        std::string taskId, nodeId;
    };
    const Origin* origin_ = nullptr;
    VIType typeInfo_;
    std::uint64_t id_;
    std::string name_;
};

// 未引用工程变量时，每个节点槽位使用独立的空变量。
struct VIBASE_EXPORT VIUnknownVariant final : VIVariant {
    VIUnknownVariant() noexcept;
    std::size_t byte_length() const noexcept override;
};

template <typename T>
struct VIBasicVariant final : VIVariant {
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
struct VIBASE_EXPORT VIBasicVariant<std::string> final : VIVariant {
    VIBasicVariant(std::uint64_t id, std::string name, std::string_view initialValue);
    ~VIBasicVariant() override;
    VIBasicVariant(const VIBasicVariant& other);
    VIBasicVariant(VIBasicVariant&& other) noexcept;
    VIBasicVariant& operator=(const VIBasicVariant& other);
    VIBasicVariant& operator=(VIBasicVariant&& other) noexcept;

    // 长度按字节计，包含载荷中的零字节。返回的视图随数组替换而失效。
    std::string_view value() const noexcept;
    void setValue(std::string_view value);
    std::size_t byte_length() const noexcept override;

private:
    std::unique_ptr<char[]> buffer_;
    std::size_t size_ = 0;
};

using VIStringVariant = VIBasicVariant<std::string>;

// Array 按顺序拥有子变量，子变量可以是基础值、复杂值或另一个 Array。
struct VIBASE_EXPORT VIArrayVariant final : VIVariant {
    using Elements = std::vector<std::unique_ptr<VIVariant>>;

    VIArrayVariant(std::uint64_t id, std::string name) noexcept;
    ~VIArrayVariant() override;
    VIArrayVariant(VIArrayVariant&& other) noexcept;
    VIArrayVariant& operator=(VIArrayVariant&& other);
    VIArrayVariant(const VIArrayVariant&) = delete;
    VIArrayVariant& operator=(const VIArrayVariant&) = delete;

    std::size_t size() const noexcept { return elements_.size(); }
    VIVariant& at(std::size_t index);
    const VIVariant& at(std::size_t index) const;

    // 校验通过后才接收所有权，元素类型可由调用方的 unique_ptr 推导。
    template <typename T>
    void append(std::unique_ptr<T>&& element) {
        validateElement(element.get());
        elements_.emplace_back(std::move(element));
        elements_.back()->parent = this;
    }

    // 移除指定位置并将所有权移交给调用方。
    std::unique_ptr<VIVariant> takeAt(std::size_t index);
    std::size_t byte_length() const noexcept override;

private:
    void validateElement(const VIVariant* element) const;
    bool contains(const VIArrayVariant& array) const noexcept;
    void reparentElements() noexcept;

    // data 提供载荷容器的地址。元素修改通过 append 和 takeAt 维护所有权。
    Elements elements_;
};

// 两份列表按下标一一对应。当前下标同时决定别名和 64 位有符号枚举值。
struct VIBASE_EXPORT VIEnumVariant final : VIVariant {
    using Value = std::int64_t;
    using Aliases = std::vector<std::string>;
    using Values = std::vector<Value>;

    VIEnumVariant(std::uint64_t id, std::string name,
                  Aliases aliases, Values values, std::size_t index = 0);
    ~VIEnumVariant() override;
    VIEnumVariant(const VIEnumVariant& other);
    VIEnumVariant(VIEnumVariant&& other) noexcept;
    VIEnumVariant& operator=(const VIEnumVariant& other);
    VIEnumVariant& operator=(VIEnumVariant&& other) noexcept;

    const Aliases& aliases() const noexcept { return aliases_; }
    const Values& values() const noexcept { return values_; }
    std::optional<std::size_t> selectedIndex() const noexcept { return selectedIndex_; }
    const std::string& alias() const;
    Value value() const;

    // 三种方式使用同一选中下标。按值或名称匹配时选择第一项。
    void select(std::size_t index);
    void selectByIndex(std::size_t index);
    void selectByValue(Value value);
    void selectByName(std::string_view name);
    std::size_t byte_length() const noexcept override;

private:
    void bindSelectedValue() noexcept;
    void moveOptionsFrom(VIEnumVariant& other) noexcept;

    Aliases aliases_;
    Values values_;
    std::optional<std::size_t> selectedIndex_;
};

// 结构体和自定义变量保存原始字节，由调用方定义载荷的内部编码。
struct VIBASE_EXPORT VIComplexVariant final : VIVariant {
    using Bytes = std::vector<std::uint8_t>;

    VIComplexVariant(std::uint64_t id, std::string name,
                     VITypeId type, Bytes initialBytes = {});
    ~VIComplexVariant() override;
    VIComplexVariant(const VIComplexVariant& other);
    VIComplexVariant(VIComplexVariant&& other) noexcept;
    VIComplexVariant& operator=(const VIComplexVariant&) = default;
    VIComplexVariant& operator=(VIComplexVariant&&) noexcept = default;
    std::size_t byte_length() const noexcept override;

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
