#include "Variable.hpp"

#include <stdexcept>

namespace variables {
namespace {

VariableType checked_complex_type(VariableType type) {
    switch (type) {
    case VariableType::Array:
    case VariableType::Struct:
    case VariableType::Enum:
    case VariableType::Custom:
        return type;
    default:
        throw std::invalid_argument("Invalid concrete type for ComplexVariable");
    }
}

}  // namespace

VariableBase::VariableBase(std::uint64_t id, std::string name,
                           VariableCategory category, VariableType type)
    : id_(id), name_(std::move(name)), category_(category), type_(type) {}

VariableBase::~VariableBase() = default;

ComplexVariable::ComplexVariable(std::uint64_t id, std::string name,
                                 VariableType type, Bytes initial_bytes)
    : VariableBase(id, std::move(name), VariableCategory::Complex,
                   checked_complex_type(type)),
      bytes(std::move(initial_bytes)) {}

std::size_t ComplexVariable::byte_length() const noexcept {
    return bytes.size();
}

}  // namespace variables
