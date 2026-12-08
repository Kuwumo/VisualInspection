#ifndef VARIABLE_MODEL_VARIABLE_HPP
#define VARIABLE_MODEL_VARIABLE_HPP

#include <climits>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace variables {

static_assert(CHAR_BIT == 8, "The variable model requires 8-bit bytes");

enum class VariableCategory : std::uint16_t {
    Basic = 1,
    Complex = 2
};

enum class VariableType : std::uint16_t {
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
    Array = 100,
    Struct = 101,
    Enum = 102,
    Custom = 103
};

struct VariableBase {
    virtual ~VariableBase();

    std::uint64_t id() const noexcept { return id_; }
    const std::string& name() const noexcept { return name_; }
    VariableCategory category() const noexcept { return category_; }
    VariableType type() const noexcept { return type_; }

    // Payload bytes only, excluding record fields and the variable name.
    virtual std::size_t byte_length() const noexcept = 0;

protected:
    VariableBase(std::uint64_t id, std::string name,
                 VariableCategory category, VariableType type);
    VariableBase(const VariableBase&) = default;
    VariableBase(VariableBase&&) noexcept = default;
    VariableBase& operator=(const VariableBase&) = default;
    VariableBase& operator=(VariableBase&&) noexcept = default;

private:
    std::uint64_t id_;
    std::string name_;
    VariableCategory category_;
    VariableType type_;
};

namespace detail {

template <typename T>
inline constexpr VariableType basic_type = static_cast<VariableType>(0);

template <> inline constexpr VariableType basic_type<std::int8_t> = VariableType::Int8;
template <> inline constexpr VariableType basic_type<std::uint8_t> = VariableType::UInt8;
template <> inline constexpr VariableType basic_type<std::int16_t> = VariableType::Int16;
template <> inline constexpr VariableType basic_type<std::uint16_t> = VariableType::UInt16;
template <> inline constexpr VariableType basic_type<std::int32_t> = VariableType::Int32;
template <> inline constexpr VariableType basic_type<std::uint32_t> = VariableType::UInt32;
template <> inline constexpr VariableType basic_type<std::int64_t> = VariableType::Int64;
template <> inline constexpr VariableType basic_type<std::uint64_t> = VariableType::UInt64;
template <> inline constexpr VariableType basic_type<float> = VariableType::Float;
template <> inline constexpr VariableType basic_type<double> = VariableType::Double;
template <> inline constexpr VariableType basic_type<bool> = VariableType::Bool;
template <> inline constexpr VariableType basic_type<std::string> = VariableType::String;

}  // namespace detail

template <typename T>
struct BasicVariable final : VariableBase {
    static_assert(detail::basic_type<T> != static_cast<VariableType>(0),
                  "Unsupported BasicVariable type");
    static_assert(!std::is_same_v<T, float> ||
                      (sizeof(T) == 4 && std::numeric_limits<T>::is_iec559),
                  "Float requires IEEE 754 binary32");
    static_assert(!std::is_same_v<T, double> ||
                      (sizeof(T) == 8 && std::numeric_limits<T>::is_iec559),
                  "Double requires IEEE 754 binary64");

    BasicVariable(std::uint64_t id, std::string name, T initial_value)
        : VariableBase(id, std::move(name), VariableCategory::Basic,
                       detail::basic_type<T>),
          value(std::move(initial_value)) {}

    std::size_t byte_length() const noexcept override {
        if constexpr (std::is_same_v<T, std::string>) {
            return value.size();
        } else if constexpr (std::is_same_v<T, bool>) {
            return 1;
        } else {
            return sizeof(T);
        }
    }

    T value;
};

struct ComplexVariable final : VariableBase {
    using Bytes = std::vector<std::uint8_t>;

    ComplexVariable(std::uint64_t id, std::string name,
                    VariableType type, Bytes initial_bytes = {});

    std::size_t byte_length() const noexcept override;

    Bytes bytes;
};

}  // namespace variables

#endif  // VARIABLE_MODEL_VARIABLE_HPP
