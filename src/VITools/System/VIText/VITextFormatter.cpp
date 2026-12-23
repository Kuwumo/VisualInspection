#include "VITextConfig.h"
#include <charconv>
#include <cmath>

namespace vi::text {
using namespace vi::core;
namespace {
template<class T>
T scalar(const VIVariant& value) {
    return dynamic_cast<const VIBasicVariant<T>&>(value).value;
}

// 默认模式由 to_chars 选择紧凑表示，指定精度时固定小数位数。
// 两者都不受系统区域设置影响。
template<class T>
std::string decimal(const Item& item, T value) {
    if (!std::isfinite(value)) throw Failure(1007, item.name + ": non-finite value");
    char buffer[384];
    const auto end = buffer + sizeof(buffer);
    auto result = item.precision < 0 ? std::to_chars(buffer, end, value)
        : std::to_chars(buffer, end, value, std::chars_format::fixed, item.precision);
    if (result.ec != std::errc{}) throw Failure(1007, item.name + ": formatting failed");
    return {buffer, result.ptr};
}
}

std::string format(const Item& item, const VIVariant* value) {
    if (!item.input) return item.value;
    // 缺失值在类型检查前处理，默认文本原样输出，不再应用浮点精度或布尔映射。
    if (!value || value->type() == VITypeId::Unknown) {
        if (item.missing == "default") return item.value;
        if (item.missing == "empty") return {};
        throw Failure(1006, item.name + ": missing input " + std::to_string(item.input));
    }
    if (item.precision >= 0 && value->type() != VITypeId::Float && value->type() != VITypeId::Double)
        throw Failure(1007, item.name + ": fixed precision requires Float or Double");
    // 只支持下列标量类型。字符串原样拼接，分隔符、引号和换行不会自动进行 CSV 转义。
    switch (value->type()) {
    case VITypeId::String: return std::string(dynamic_cast<const VIStringVariant&>(*value).value());
    case VITypeId::Bool: return scalar<bool>(*value) ? item.trueText : item.falseText;
    case VITypeId::Int8: return std::to_string(scalar<std::int8_t>(*value));
    case VITypeId::UInt8: return std::to_string(scalar<std::uint8_t>(*value));
    case VITypeId::Int16: return std::to_string(scalar<std::int16_t>(*value));
    case VITypeId::UInt16: return std::to_string(scalar<std::uint16_t>(*value));
    case VITypeId::Int32: return std::to_string(scalar<std::int32_t>(*value));
    case VITypeId::UInt32: return std::to_string(scalar<std::uint32_t>(*value));
    case VITypeId::Int64: return std::to_string(scalar<std::int64_t>(*value));
    case VITypeId::UInt64: return std::to_string(scalar<std::uint64_t>(*value));
    case VITypeId::Float: return decimal(item, scalar<float>(*value));
    case VITypeId::Double: return decimal(item, scalar<double>(*value));
    default: throw Failure(1008, item.name + ": unsupported type");
    }
}
}
