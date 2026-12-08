// 作者：YJ
// 修改时间：2026-12-08

#include "VIVariant.h"

#include <cstring>
#include <stdexcept>

namespace vi::core {
namespace {
VITypeId checkedComplexType(VITypeId type) {
    switch (type) {
    case VITypeId::Array:
    case VITypeId::Struct:
    case VITypeId::Enum:
    case VITypeId::Custom:
        return type;
    default:
        throw std::invalid_argument("Invalid type for VIComplexVariant");
    }
}
}

VIVariant::VIVariant(std::uint64_t id, std::string name, VITypeCategory category, VITypeId type) noexcept
    : typeInfo_(category, type), id_(id), name_(std::move(name)) {}

VIVariant::VIVariant(const VIVariant& other)
    : typeInfo_(other.typeInfo_), id_(other.id_), name_(other.name_) {}

VIVariant::VIVariant(VIVariant&& other) noexcept
    : typeInfo_(other.typeInfo_), id_(other.id_), name_(std::move(other.name_)) {}

// 赋值只转移变量信息，数据指针继续指向目标对象自己的载荷成员。
VIVariant& VIVariant::operator=(const VIVariant& other) {
    name_ = other.name_;
    typeInfo_ = other.typeInfo_;
    id_ = other.id_;
    return *this;
}

VIVariant& VIVariant::operator=(VIVariant&& other) noexcept {
    name_ = std::move(other.name_);
    typeInfo_ = other.typeInfo_;
    id_ = other.id_;
    return *this;
}

VIVariant::~VIVariant() = default;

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

std::size_t VIComplexVariant::byte_length() const noexcept {
    return bytes.size();
}
}
