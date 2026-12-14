// 作者：YJ
// 修改时间：2026-12-14

#include "VIVariant.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace vi::core {
namespace {
VITypeId checkedComplexType(VITypeId type) {
    switch (type) {
    case VITypeId::Struct:
    case VITypeId::Custom:
        return type;
    default:
        throw std::invalid_argument("Invalid type for VIComplexVariant");
    }
}
}

VIVariant::VIVariant(std::uint64_t id, std::string name, VITypeCategory category, VITypeId type) noexcept
    : typeInfo_(category, type), id_(id), name_(std::move(name)) {}

// 复制或移动构造得到独立对象，不继承变量表归属和父链接。
VIVariant::VIVariant(const VIVariant& other)
    : typeInfo_(other.typeInfo_), id_(other.id_), name_(other.name_) {}

VIVariant::VIVariant(VIVariant&& other) noexcept
    : typeInfo_(other.typeInfo_), id_(other.id_) {
    if (!other.origin_) {
        name_ = std::move(other.name_);
    }
}

// 受管变量赋值时只更新载荷，保留目标的作用域、ID 和名称。
VIVariant& VIVariant::operator=(const VIVariant& other) {
    if (!origin_) {
        name_ = other.name_;
        typeInfo_ = other.typeInfo_;
        id_ = other.id_;
    }
    return *this;
}

VIVariant& VIVariant::operator=(VIVariant&& other) noexcept {
    if (!origin_) {
        if (!other.origin_) {
            name_ = std::move(other.name_);
        }
        typeInfo_ = other.typeInfo_;
        id_ = other.id_;
    }
    return *this;
}

VIVariant::~VIVariant() = default;

VIUnknownVariant::VIUnknownVariant() noexcept
    : VIVariant(0, {}, VITypeCategory::Basic, VITypeId::Unknown) {}

std::size_t VIUnknownVariant::byte_length() const noexcept {
    return 0;
}

VIBasicVariant<std::string>::VIBasicVariant(std::uint64_t id, std::string name,
                                           std::string_view initialValue)
    : VIVariant(id, std::move(name), VITypeCategory::Basic, VITypeId::String) {
    setValue(initialValue);
}

VIBasicVariant<std::string>::VIBasicVariant(const VIBasicVariant& other) : VIVariant(other) {
    setValue(other.value());
}

VIBasicVariant<std::string>::VIBasicVariant(VIBasicVariant&& other) noexcept
    : VIVariant(std::move(other)), buffer_(std::move(other.buffer_)),
      size_(std::exchange(other.size_, 0)) {
    data = buffer_.get();
    other.data = nullptr;
}

VIStringVariant& VIStringVariant::operator=(const VIStringVariant& other) {
    if (this != &other) {
        *this = VIStringVariant(other);
    }
    return *this;
}

VIStringVariant& VIStringVariant::operator=(VIStringVariant&& other) noexcept {
    if (this != &other) {
        VIVariant::operator=(std::move(other));
        buffer_ = std::move(other.buffer_);
        size_ = std::exchange(other.size_, 0);
        data = buffer_.get();
        other.data = nullptr;
    }
    return *this;
}

VIStringVariant::~VIBasicVariant() = default;

std::string_view VIStringVariant::value() const noexcept {
    return {buffer_ ? buffer_.get() : "", size_};
}

void VIStringVariant::setValue(std::string_view value) {
    if (value.size() == (std::numeric_limits<std::size_t>::max)()) {
        throw std::length_error("VIStringVariant value is too large");
    }

    auto buffer = std::make_unique<char[]>(value.size() + 1);
    if (!value.empty()) {
        std::memcpy(buffer.get(), value.data(), value.size());
    }
    buffer[value.size()] = '\0';

    // 完整复制后再替换旧数组，允许用当前字符串的子视图更新自身。
    size_ = value.size();
    buffer_ = std::move(buffer);
    data = buffer_.get();
}

std::size_t VIStringVariant::byte_length() const noexcept {
    return size_;
}

VIArrayVariant::VIArrayVariant(std::uint64_t id, std::string name) noexcept
    : VIVariant(id, std::move(name), VITypeCategory::Complex, VITypeId::Array) {
    data = &elements_;
}

VIArrayVariant::VIArrayVariant(VIArrayVariant&& other) noexcept
    : VIVariant(std::move(other)), elements_(std::move(other.elements_)) {
    data = &elements_;
    reparentElements();
}

VIArrayVariant& VIArrayVariant::operator=(VIArrayVariant&& other) {
    if (this == &other) {
        return *this;
    }
    // 源和目标共享同一条祖先链时，直接移动可能形成环或销毁赋值源。
    if (other.contains(*this) || contains(other)) {
        throw std::invalid_argument("Cannot move-assign arrays on the same ancestor chain");
    }

    VIVariant::operator=(std::move(other));
    elements_ = std::move(other.elements_);
    reparentElements();
    return *this;
}

VIArrayVariant::~VIArrayVariant() = default;

VIVariant& VIArrayVariant::at(std::size_t index) {
    return *elements_.at(index);
}

const VIVariant& VIArrayVariant::at(std::size_t index) const {
    return *elements_.at(index);
}

std::unique_ptr<VIVariant> VIArrayVariant::takeAt(std::size_t index) {
    auto element = std::move(elements_.at(index));
    elements_.erase(elements_.begin() + static_cast<Elements::difference_type>(index));
    element->parent = nullptr;
    return element;
}

std::size_t VIArrayVariant::byte_length() const noexcept {
    std::size_t length = 0;
    const auto maxLength = (std::numeric_limits<std::size_t>::max)();
    for (const auto& element : elements_) {
        const auto elementLength = element->byte_length();
        if (elementLength > maxLength - length) {
            return maxLength;
        }
        length += elementLength;
    }
    return length;
}

void VIArrayVariant::validateElement(const VIVariant* element) const {
    if (!element) {
        throw std::invalid_argument("Array element must not be null");
    }
    const auto* array = dynamic_cast<const VIArrayVariant*>(element);
    if (array && array->contains(*this)) {
        throw std::invalid_argument("Array element would create an ownership cycle");
    }
}

bool VIArrayVariant::contains(const VIArrayVariant& array) const noexcept {
    if (this == &array) {
        return true;
    }
    for (const auto& element : elements_) {
        const auto* child = dynamic_cast<const VIArrayVariant*>(element.get());
        if (child && child->contains(array)) {
            return true;
        }
    }
    return false;
}

void VIArrayVariant::reparentElements() noexcept {
    // 只需重绑直接子元素，更深层元素的父对象地址没有变化。
    for (auto& element : elements_) {
        element->parent = this;
    }
}

VIEnumVariant::VIEnumVariant(std::uint64_t id, std::string name,
                             Aliases aliases, Values values, std::size_t index)
    : VIVariant(id, std::move(name), VITypeCategory::Complex, VITypeId::Enum),
      aliases_(std::move(aliases)), values_(std::move(values)) {
    if (aliases_.size() != values_.size()) {
        throw std::invalid_argument("Enum alias and value lists must have the same length");
    }
    if (values_.empty()) {
        throw std::invalid_argument("Enum must have at least one option");
    }
    select(index);
}

VIEnumVariant::VIEnumVariant(const VIEnumVariant& other)
    : VIVariant(other), aliases_(other.aliases_), values_(other.values_),
      selectedIndex_(other.selectedIndex_) {
    bindSelectedValue();
}

VIEnumVariant::VIEnumVariant(VIEnumVariant&& other) noexcept : VIVariant(std::move(other)) {
    moveOptionsFrom(other);
}

VIEnumVariant& VIEnumVariant::operator=(const VIEnumVariant& other) {
    if (this != &other) {
        *this = VIEnumVariant(other);
    }
    return *this;
}

VIEnumVariant& VIEnumVariant::operator=(VIEnumVariant&& other) noexcept {
    if (this != &other) {
        VIVariant::operator=(std::move(other));
        moveOptionsFrom(other);
    }
    return *this;
}

const std::string& VIEnumVariant::alias() const {
    return aliases_[selectedIndex_.value()];
}

VIEnumVariant::~VIEnumVariant() = default;

VIEnumVariant::Value VIEnumVariant::value() const {
    return values_[selectedIndex_.value()];
}

void VIEnumVariant::select(std::size_t index) {
    selectByIndex(index);
}

void VIEnumVariant::selectByIndex(std::size_t index) {
    if (index >= values_.size()) {
        throw std::out_of_range("Enum option index out of range");
    }
    selectedIndex_ = index;
    bindSelectedValue();
}

void VIEnumVariant::selectByValue(Value value) {
    const auto found = std::find(values_.cbegin(), values_.cend(), value);
    if (found == values_.cend()) {
        throw std::out_of_range("Enum option value not found");
    }
    selectByIndex(static_cast<std::size_t>(found - values_.cbegin()));
}

void VIEnumVariant::selectByName(std::string_view name) {
    const auto found = std::find_if(aliases_.cbegin(), aliases_.cend(),
        [name](const std::string& alias) { return std::string_view(alias) == name; });
    if (found == aliases_.cend()) {
        throw std::out_of_range("Enum option name not found");
    }
    selectByIndex(static_cast<std::size_t>(found - aliases_.cbegin()));
}

std::size_t VIEnumVariant::byte_length() const noexcept {
    // 当前枚举值是载荷，选项列表用于解释该值。
    return selectedIndex_ ? sizeof(Value) : 0;
}

void VIEnumVariant::bindSelectedValue() noexcept {
    data = selectedIndex_ ? &values_[*selectedIndex_] : nullptr;
}

void VIEnumVariant::moveOptionsFrom(VIEnumVariant& other) noexcept {
    aliases_ = std::move(other.aliases_);
    values_ = std::move(other.values_);
    selectedIndex_ = std::exchange(other.selectedIndex_, std::nullopt);
    bindSelectedValue();
    other.aliases_.clear();
    other.values_.clear();
    other.bindSelectedValue();
}

VIComplexVariant::VIComplexVariant(std::uint64_t id, std::string name,
                                   VITypeId type, Bytes initialBytes)
    : VIVariant(id, std::move(name), VITypeCategory::Complex, checkedComplexType(type)),
      bytes(std::move(initialBytes)) {
    data = &bytes;
}

VIComplexVariant::VIComplexVariant(const VIComplexVariant& other)
    : VIVariant(other), bytes(other.bytes) {
    data = &bytes;
}

VIComplexVariant::VIComplexVariant(VIComplexVariant&& other) noexcept
    : VIVariant(std::move(other)), bytes(std::move(other.bytes)) {
    data = &bytes;
}

VIComplexVariant::~VIComplexVariant() = default;

std::size_t VIComplexVariant::byte_length() const noexcept {
    return bytes.size();
}
}
