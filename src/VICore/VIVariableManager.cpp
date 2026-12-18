// 作者：YJ
// 修改时间：2026-12-14

#include "VIVariableManager.h"
#include "VIVariableCodec.h"

#include <stdexcept>

namespace vi::core {
namespace {
using Value = VIVariableManager::Value;

template <typename T>
T take(Value& value) {
    if (std::holds_alternative<std::monostate>(value)) {
        return T{};
    }
    if (auto* input = std::get_if<T>(&value)) {
        return std::move(*input);
    }
    throw std::invalid_argument("Variable value does not match the declared type");
}

void validateElement(const VIVariant* item) {
    if (!item || item->type() == VITypeId::Custom) {
        throw std::invalid_argument("Invalid or unsupported array element");
    }
    if (auto* array = dynamic_cast<const VIArrayVariant*>(item)) {
        for (std::size_t i = 0; i < array->size(); ++i) {
            validateElement(&array->at(i));
        }
    }
}

// 先构造并校验完整的新值，再交给创建或原位更新操作。
template <typename Store>
void buildValue(VITypeId type, Value& input, Store store) {
    switch (type) {
    case VITypeId::Unknown:
        if (!std::holds_alternative<std::monostate>(input)) {
            throw std::invalid_argument("Unknown variables have no payload");
        }
        return store(VIUnknownVariant{});
    case VITypeId::Int8:   return store(VIBasicVariant<std::int8_t>(0, {}, take<std::int8_t>(input)));
    case VITypeId::UInt8:  return store(VIBasicVariant<std::uint8_t>(0, {}, take<std::uint8_t>(input)));
    case VITypeId::Int16:  return store(VIBasicVariant<std::int16_t>(0, {}, take<std::int16_t>(input)));
    case VITypeId::UInt16: return store(VIBasicVariant<std::uint16_t>(0, {}, take<std::uint16_t>(input)));
    case VITypeId::Int32:  return store(VIBasicVariant<std::int32_t>(0, {}, take<std::int32_t>(input)));
    case VITypeId::UInt32: return store(VIBasicVariant<std::uint32_t>(0, {}, take<std::uint32_t>(input)));
    case VITypeId::Int64:  return store(VIBasicVariant<std::int64_t>(0, {}, take<std::int64_t>(input)));
    case VITypeId::UInt64: return store(VIBasicVariant<std::uint64_t>(0, {}, take<std::uint64_t>(input)));
    case VITypeId::Float:  return store(VIBasicVariant<float>(0, {}, take<float>(input)));
    case VITypeId::Double: return store(VIBasicVariant<double>(0, {}, take<double>(input)));
    case VITypeId::Bool:   return store(VIBasicVariant<bool>(0, {}, take<bool>(input)));
    case VITypeId::Char:   return store(VIBasicVariant<char>(0, {}, take<char>(input)));
    case VITypeId::String: return store(VIStringVariant(0, {}, take<std::string>(input)));
    case VITypeId::Struct:
        return store(VIComplexVariant(0, {}, type, take<VIComplexVariant::Bytes>(input)));
    case VITypeId::Enum: {
        auto options = take<VIVariableManager::EnumOptions>(input);
        return store(VIEnumVariant(0, {}, std::move(options.aliases),
                                   std::move(options.values), options.selected));
    }
    case VITypeId::Array: {
        auto elements = take<VIArrayVariant::Elements>(input);
        VIArrayVariant array(0, {});
        for (auto& element : elements) {
            validateElement(element.get());
            array.append(std::move(element));
        }
        return store(std::move(array));
    }
    default:
        throw std::invalid_argument("Unsupported variable type");
    }
}
}

bool VIVariableManager::owns(const VIVariant* variable) const noexcept {
    // 不同工程可有相同的任务 ID，只有本表创建的变量才持有本表的归属信息。
    return variable && variable->origin_ == &origin_;
}

void VIVariableManager::beforeChange(const VIVariant* removing) const {
    if (beforeChange_) {
        beforeChange_(removing);
    }
}

void VIVariableManager::checkName(std::string_view name) const {
    if (name.empty() || find(name)) {
        throw std::invalid_argument("Expected a nonempty, unique variable name");
    }
}

std::unique_ptr<VIVariant> VIVariableManager::makeValue(Id id, std::string name,
                                                       VITypeId type, Value initial) {
    std::unique_ptr<VIVariant> variable;
    buildValue(type, initial, [&](auto&& value) {
        variable = std::make_unique<std::decay_t<decltype(value)>>(std::move(value));
    });
    variable->id_ = id;
    variable->name_ = std::move(name);
    return variable;
}

VIVariant& VIVariableManager::create(std::string name, VITypeId type, Value initial, bool temporary) {
    beforeChange();
    checkName(name);
    if (!nextId_) {
        throw std::overflow_error("Variable IDs exhausted");
    }
    auto variable = makeValue(nextId_, std::move(name), type, std::move(initial));
    variable->origin_ = &origin_;
    auto it = variables_.emplace(nextId_, std::move(variable)).first;
    if (temporary) {
        try {
            initialValues_.emplace(nextId_, detail::encodeValue(*it->second));
        } catch (...) {
            variables_.erase(it);
            throw;
        }
    }
    ++nextId_;
    return *it->second;
}

const VIStoredValue* VIVariableManager::initialValue(Id id) const noexcept {
    const auto it = initialValues_.find(id);
    return it == initialValues_.end() ? nullptr : &it->second;
}

void VIVariableManager::setInitialValue(Id id, Value initial) {
    beforeChange();
    auto& stored = initialValues_.at(id);
    const auto type = variables_.at(id)->type();
    stored = detail::encodeValue(*makeValue(id, {}, type, std::move(initial)));
}

void VIVariableManager::restore(const VIStoredVariable& record) {
    // 存储层已经校验作用域内名称、ID 唯一；保留删除变量留下的 ID 缺口。
    auto variable = makeValue(record.id, record.name, record.type,
                              detail::decodeValue(record.type, record.value));
    variable->origin_ = &origin_;
    if (!record.id || !variables_.emplace(record.id, std::move(variable)).second) {
        throw std::invalid_argument("Invalid or duplicate variable ID");
    }
    if (record.temporary) {
        initialValues_.emplace(record.id, record.value);
    }
    if (nextId_ && record.id >= nextId_) {
        nextId_ = record.id + 1; // UINT64_MAX 的下一个值为 0，表示不能新增。
    }
}

void VIVariableManager::appendSnapshot(std::vector<VIStoredVariable>& output) const {
    for (const auto& [id, variable] : variables_) {
        const auto initial = initialValues_.find(id);
        const bool temporary = initial != initialValues_.end();
        output.push_back({origin_.taskId, id, variable->name(), variable->type(), temporary,
                          temporary ? initial->second : detail::encodeValue(*variable)});
    }
}

const VIVariant* VIVariableManager::find(Id id) const noexcept {
    auto it = variables_.find(id);
    return it == variables_.end() ? nullptr : it->second.get();
}

VIVariant* VIVariableManager::find(Id id) noexcept {
    return const_cast<VIVariant*>(std::as_const(*this).find(id));
}

const VIVariant* VIVariableManager::find(std::string_view name) const noexcept {
    for (const auto& pair : variables_) {
        if (pair.second->name() == name) {
            return pair.second.get();
        }
    }
    return nullptr;
}

VIVariant* VIVariableManager::find(std::string_view name) noexcept {
    return const_cast<VIVariant*>(std::as_const(*this).find(name));
}

std::vector<const VIVariant*> VIVariableManager::list() const {
    std::vector<const VIVariant*> result;
    result.reserve(variables_.size());
    for (const auto& pair : variables_) {
        result.push_back(pair.second.get());
    }
    return result;
}

void VIVariableManager::rename(Id id, std::string name) {
    beforeChange();
    auto& variable = *variables_.at(id);
    if (name != variable.name()) {
        checkName(name);
        variable.name_ = std::move(name);
    }
}

void VIVariableManager::setValue(Id id, Value input) {
    beforeChange();
    auto& variable = *variables_.at(id);
    buildValue(variable.type(), input, [&](auto&& replacement) {
        static_cast<std::decay_t<decltype(replacement)>&>(variable) = std::move(replacement);
    });
}

void VIVariableManager::remove(Id id) {
    auto& variable = *variables_.at(id);
    beforeChange(&variable);
    initialValues_.erase(id);
    variables_.erase(id);
}
}
