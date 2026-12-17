#pragma once

#include "VIProject.h"
#include "VIVariableManager.h"

namespace vi::core::detail {
bool isValidUtf8(std::string_view text) noexcept;

// 对应 variables.value 的实际 SQLite 存储类型。类型或载荷不合法时抛出 invalid_argument。
VIStoredValue encodeValue(const VIVariant& variable);
VIVariableManager::Value decodeValue(VITypeId type, const VIStoredValue& stored);
}
