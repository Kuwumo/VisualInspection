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
    try {
        initialValues_.emplace(nextId_, detail::encodeValue(*it->second));
        names_.emplace(it->second->name(), nextId_);
        if (temporary) temporary_.insert(nextId_);
    } catch (...) {
        names_.erase(it->second->name());
        initialValues_.erase(nextId_);
        variables_.erase(it);
        throw;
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

VIVariant& VIVariableManager::ensureSlot(const VIAutoSlot& slot, VITypeId type,
                                          const VIVariant* seed, bool replace) {
    if (origin_.scope != VIVariant::Scope::Node || origin_.nodeId != slot.nodeId)
        throw std::invalid_argument("Slot must belong to its node");
    const SlotKey key{slot.nodeId, slot.input, slot.slot};
    if (auto it = slots_.find(key); it != slots_.end()) {
        const auto id = it->second;
        auto& variable = *variables_.at(id);
        if (variable.type() != type) throw std::invalid_argument("Automatic slot type mismatch");
        if (replace && seed) {
            auto encoded = detail::encodeValue(*seed);
            setValue(id, detail::decodeValue(type, encoded));
            initialValues_.at(id) = std::move(encoded);
        }
        return variable;
    }
    auto name = slot.nodeId + (slot.input ? ".input." : ".output.") + std::to_string(slot.slot);
    while (find(name)) name += "_";
    auto& value = create(name, type, seed ? detail::decodeValue(type, detail::encodeValue(*seed)) : Value{}, true);
    try {
        owners_.emplace(value.id(), slot);
        slots_.emplace(key, value.id());
    } catch (...) {
        owners_.erase(value.id());
        remove(value.id());
        throw;
    }
    return value;
}

void VIVariableManager::eraseSlot(Id id) {
    beforeChange();
    if (const auto* slot = owner(id)) {
        slots_.erase({slot->nodeId, slot->input, slot->slot});
        owners_.erase(id);
        remove(id);
    }
}

void VIVariableManager::reset(Id id) {
    setValue(id, detail::decodeValue(variables_.at(id)->type(), initialValues_.at(id)));
}

const VIAutoSlot* VIVariableManager::owner(Id id) const noexcept {
    const auto it = owners_.find(id);
    return it == owners_.end() ? nullptr : &it->second;
}

void VIVariableManager::restore(const VIStoredVariable& record) {
    // 存储层已经校验作用域内名称、ID 唯一；保留删除变量留下的 ID 缺口。
    auto variable = makeValue(record.id, record.name, record.type,
                              detail::decodeValue(record.type, record.value));
    variable->origin_ = &origin_;
    if (!record.id || !variables_.emplace(record.id, std::move(variable)).second) {
        throw std::invalid_argument("Invalid or duplicate variable ID");
    }
    detail::decodeValue(record.type, record.initial);
    initialValues_.emplace(record.id, record.initial);
    if (record.temporary) temporary_.insert(record.id);
    names_.emplace(record.name, record.id);
    if (record.owner) {
        const auto& slot = *record.owner;
        owners_.emplace(record.id, slot);
        slots_.emplace(SlotKey{slot.nodeId, slot.input, slot.slot}, record.id);
    }
    if (nextId_ && record.id >= nextId_) {
        nextId_ = record.id + 1; // UINT64_MAX 的下一个值为 0，表示不能新增。
    }
}

void VIVariableManager::appendSnapshot(std::vector<VIStoredVariable>& output) const {
    for (const auto& [id, variable] : variables_) {
        const auto* slot = owner(id);
        output.push_back({origin_.taskId, id, variable->name(), variable->type(), isTemporary(id),
                          detail::encodeValue(*variable), initialValues_.at(id),
                          slot ? std::optional<VIAutoSlot>(*slot) : std::nullopt});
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
    const auto it = names_.find(name);
    return it == names_.end() ? nullptr : find(it->second);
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
        names_.emplace(name, id);
        names_.erase(variable.name());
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

void VIVariableManager::publishOutput(VIVariant& output, const VIVariant& source) {
    if (!output.isNodeVariable() || output.type() != source.type())
        throw std::invalid_argument("Invalid output type");
    auto value = detail::decodeValue(source.type(), detail::encodeValue(source));
    buildValue(output.type(), value, [&](auto&& replacement) {
        static_cast<std::decay_t<decltype(replacement)>&>(output) = std::move(replacement);
    });
}

void VIVariableManager::remove(Id id) {
    auto& variable = *variables_.at(id);
    if (owner(id)) throw std::invalid_argument("Remove the owning node instead");
    beforeChange(&variable);
    names_.erase(variable.name());
    temporary_.erase(id);
    initialValues_.erase(id);
    variables_.erase(id);
}
}
