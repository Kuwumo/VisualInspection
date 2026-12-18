#include "VICore/VIVariableCodec.h"

#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace vi::core;
using detail::decodeValue;
using detail::encodeValue;
using Type = VITypeId;

void check(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

template <class Action>
void rejects(Action action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid variable accepted");
}

void invalid(Type type, const VIStoredValue& value) {
    rejects([&] { decodeValue(type, value); });
}

template <class T>
void scalar(T initial, const VIStoredValue& expected) {
    VIBasicVariant<T> source(0, {}, initial);
    const auto stored = encodeValue(source);
    check(stored == expected, "Wrong scalar storage class or bytes");
    const auto decoded = decodeValue(source.type(), stored);
    check(std::memcmp(&std::get<T>(decoded), &initial, sizeof(T)) == 0,
          "Scalar bit pattern changed");
}

template <class T>
void integerBounds() {
    const std::int64_t low = (std::numeric_limits<T>::min)();
    const std::int64_t high = (std::numeric_limits<T>::max)();
    scalar<T>(static_cast<T>(low), low);
    scalar<T>(static_cast<T>(high), high);
    if constexpr (sizeof(T) < 8) {
        invalid(detail::basicTypeId<T>, low - 1);
        invalid(detail::basicTypeId<T>, high + 1);
    }
}

void integers() {
    check(std::holds_alternative<std::monostate>(encodeValue(VIUnknownVariant{})) &&
          std::holds_alternative<std::monostate>(decodeValue(Type::Unknown, {})), "Unknown");
    integerBounds<std::int8_t>();
    integerBounds<std::uint8_t>();
    integerBounds<std::int16_t>();
    integerBounds<std::uint16_t>();
    integerBounds<std::int32_t>();
    integerBounds<std::uint32_t>();
    integerBounds<std::int64_t>();
    integerBounds<bool>();
    scalar<char>('\0', std::int64_t{0});
    scalar<char>('\xff', std::int64_t{255});
    scalar<std::uint64_t>(0, std::string("0"));
    scalar<std::uint64_t>(UINT64_MAX, std::string("18446744073709551615"));
    for (const auto* text : {"", "00", "01", "+1", "-1", " 1", "1x", "18446744073709551616"}) {
        invalid(Type::UInt64, std::string(text));
    }
    invalid(Type::UInt64, std::string("1\0", 2));
    invalid(Type::UInt64, std::int64_t{1});
    invalid(Type::Char, std::int64_t{-1});
    invalid(Type::Char, std::int64_t{256});
    invalid(Type::Int32, 1.0);
    invalid(Type::Bool, {});
    invalid(Type::Unknown, VIBytes{});
}

void floatingPoint() {
    scalar(0.0f, 0.0);
    scalar(-1.25f, -1.25);
    scalar(2.5, 2.5);
    const auto maxFloat = (std::numeric_limits<float>::max)();
    scalar(maxFloat, static_cast<double>(maxFloat));
    scalar(std::numeric_limits<double>::denorm_min(), std::numeric_limits<double>::denorm_min());
    scalar(-0.0f, VIBytes{0, 0, 0, 128});
    scalar(-0.0, VIBytes{0, 0, 0, 0, 0, 0, 0, 128});
    scalar(std::numeric_limits<float>::infinity(), VIBytes{0, 0, 128, 127});
    scalar(-std::numeric_limits<double>::infinity(), VIBytes{0, 0, 0, 0, 0, 0, 240, 255});
    const std::uint32_t bits32 = 0xffc01234;
    const std::uint64_t bits64 = 0x7ff8000000005678;
    float f;
    double d;
    std::memcpy(&f, &bits32, sizeof(f));
    std::memcpy(&d, &bits64, sizeof(d));
    scalar(f, VIBytes{0x34, 0x12, 0xc0, 0xff});
    scalar(d, VIBytes{0x78, 0x56, 0, 0, 0, 0, 0xf8, 0x7f});
    invalid(Type::Double, std::int64_t{0});
    invalid(Type::Double, std::numeric_limits<double>::infinity());
    invalid(Type::Float, -0.0);
    invalid(Type::Float, (std::numeric_limits<double>::max)());
    invalid(Type::Float, VIBytes(3));
    invalid(Type::Float, VIBytes(4));
    invalid(Type::Double, VIBytes(9));
}

void stringsAndBytes() {
    for (const auto& text : {std::string{}, std::string("x\0y", 3),
                             std::string("\xc2\xa2\xe4\xb8\xad\xf4\x8f\xbf\xbf")}) {
        const auto stored = encodeValue(VIStringVariant(0, {}, text));
        check(std::get<std::string>(stored) == text &&
              std::get<std::string>(decodeValue(Type::String, stored)) == text, "UTF-8 text");
    }
    for (const auto& bytes : {VIBytes{0, 255, 0}, VIBytes{0xc0, 0x80}, VIBytes{0xe0, 0x80, 0x80},
                              VIBytes{0xed, 0xa0, 0x80}, VIBytes{0xf4, 0x90, 0x80, 0x80},
                              VIBytes{0xe1, 0x80}, VIBytes{0xc2, 0x41}}) {
        const std::string text(bytes.begin(), bytes.end());
        check(std::get<VIBytes>(encodeValue(VIStringVariant(0, {}, text))) == bytes &&
              std::get<std::string>(decodeValue(Type::String, bytes)) == text, "Binary string");
        invalid(Type::String, text);
    }
    for (const auto& bytes : {VIBytes{}, VIBytes{0, 1, 255, 0}}) {
        check(std::get<VIBytes>(encodeValue(VIComplexVariant(0, {}, Type::Struct, bytes))) == bytes &&
              std::get<VIBytes>(decodeValue(Type::Struct, bytes)) == bytes, "Struct bytes");
    }
    invalid(Type::String, VIBytes{'a'});
    invalid(Type::Struct, std::string{});
    invalid(Type::Custom, VIBytes{});
    invalid(static_cast<Type>(65535), {});
    rejects([] { encodeValue(VIComplexVariant(0, {}, Type::Custom)); });
}

void malformed(Type type, VIBytes bytes) {
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        invalid(type, VIBytes(bytes.begin(), bytes.begin() + i));
    }
    bytes.push_back(0);
    invalid(type, bytes);
    bytes.pop_back();
    bytes[0] = 2;
    invalid(type, bytes);
    bytes[0] = 1;
    bytes[3] = bytes[4] = bytes[5] = bytes[6] = 255;
    invalid(type, bytes);
}

void composites() {
    const VIBytes singleOption{1, 102, 0, 1, 0, 0, 0, 0, 0, 0, 0,
                               1, 0, 0, 0, 'a', 2, 1, 0, 0, 0, 0, 0, 0};
    check(std::get<VIBytes>(encodeValue(VIEnumVariant(0, {}, {"a"}, {258}))) == singleOption,
          "Little-endian enum layout");
    VIEnumVariant mode(7, "mode", {"", std::string("a\0b", 3), "last"},
                       {INT64_MIN, INT64_MIN, INT64_MAX}, 1);
    auto encoded = std::get<VIBytes>(encodeValue(mode));
    const auto options = std::get<VIVariableManager::EnumOptions>(decodeValue(Type::Enum, encoded));
    check(options.aliases == mode.aliases() && options.values == mode.values() &&
          options.selected == 1, "Duplicate enum value lost selected index");
    malformed(Type::Enum, encoded);
    invalid(Type::Array, encoded);
    encoded[7] = 3; // selected == count
    invalid(Type::Enum, encoded);
    encoded[7] = 1;
    encoded[14] = 255; // oversized first alias
    invalid(Type::Enum, encoded);

    VIArrayVariant root(0, {});
    check(std::get<VIBytes>(encodeValue(root)) == VIBytes{1, 100, 0, 0, 0, 0, 0}, "Empty array");
    auto nested = std::make_unique<VIArrayVariant>(UINT64_MAX, std::string("x\0y", 3));
    nested->append(VIVariableManager::makeValue(42, "unknown", Type::Unknown, {}));
    nested->append(std::make_unique<VIEnumVariant>(mode));
    nested->append(std::make_unique<VIStringVariant>(0, "", std::string("\xff\0", 2)));
    nested->append(std::make_unique<VIComplexVariant>(3, "s", Type::Struct, VIBytes{0, 255}));
    nested->append(std::make_unique<VIBasicVariant<std::uint64_t>>(4, "u", UINT64_MAX));
    nested->append(std::make_unique<VIBasicVariant<std::int64_t>>(5, "i", INT64_MIN));
    nested->append(std::make_unique<VIBasicVariant<float>>(6, "f", -0.0f));
    nested->append(std::make_unique<VIBasicVariant<double>>(7, "d", 1.25));
    root.append(std::move(nested));
    root.append(std::make_unique<VIBasicVariant<char>>(0, "", '\xff'));
    encoded = std::get<VIBytes>(encodeValue(root));
    auto rebuilt = VIVariableManager::makeValue(0, {}, Type::Array, decodeValue(Type::Array, encoded));
    const auto& array = dynamic_cast<const VIArrayVariant&>(*rebuilt);
    const auto& child = dynamic_cast<const VIArrayVariant&>(array.at(0));
    check(array.size() == 2 && child.id() == UINT64_MAX && child.name() == std::string("x\0y", 3) &&
          child.parent == &array && child.scope() == VIVariant::Scope::Unscoped, "Array metadata");
    const auto& source = dynamic_cast<const VIArrayVariant&>(root.at(0));
    check(child.size() == source.size(), "Nested array count");
    for (std::size_t i = 0; i < child.size(); ++i) {
        const auto& actual = child.at(i);
        const auto& expected = source.at(i);
        check(actual.parent == &child && actual.scope() == VIVariant::Scope::Unscoped &&
              actual.id() == expected.id() && actual.name() == expected.name() &&
              actual.type() == expected.type() && encodeValue(actual) == encodeValue(expected),
              "Nested element metadata or payload");
    }
    check(encodeValue(array) == VIStoredValue{encoded}, "Array re-encoding");
    malformed(Type::Array, encoded);
    encoded[18] = 255; // oversized first name
    invalid(Type::Array, encoded);
    encoded[18] = 0;
    encoded[22] = 103; // Custom
    invalid(Type::Array, encoded);
    VIBytes arrayBool{1, 100, 0, 1, 0, 0, 0, 2, 1, 0, 0, 0, 0, 0, 0,
                      0, 0, 0, 0, 11, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    auto items = std::get<VIArrayVariant::Elements>(decodeValue(Type::Array, arrayBool));
    check(items.size() == 1 && items[0]->id() == 258 &&
          dynamic_cast<VIBasicVariant<bool>&>(*items[0]).value, "Little-endian array layout");
    arrayBool[21] = 2;
    invalid(Type::Array, arrayBool);
}

void depthLimit() {
    auto array = std::make_unique<VIArrayVariant>(0, "");
    for (int i = 1; i <= 32; ++i) {
        auto parent = std::make_unique<VIArrayVariant>(0, "");
        parent->append(std::move(array));
        array = std::move(parent);
    }
    rejects([&] { encodeValue(*array); });
    auto bytes = std::get<VIBytes>(encodeValue(array->at(0)));
    check(std::get<VIArrayVariant::Elements>(decodeValue(Type::Array, bytes)).size() == 1,
          "Maximum allowed nesting rejected");
    // 增加一个只有单个子数组的外层，保留原来的根类型和版本。
    bytes.insert(bytes.begin() + 3, {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 100, 0});
    invalid(Type::Array, bytes);
}
}

int main() {
    try {
        integers();
        floatingPoint();
        stringsAndBytes();
        composites();
        depthLimit();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
