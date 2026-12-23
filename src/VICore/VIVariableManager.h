// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include "VIBase/VIVariant.h"
#include "VIProject.h"

#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <variant>

namespace vi::core {
// 一个管理器只负责一个工程或一个任务。ID 在该作用域内从 1 开始分配。
class VIVariableManager {
public:
    using Id = std::uint64_t;
    struct EnumOptions {
        VIEnumVariant::Aliases aliases{"0"};
        VIEnumVariant::Values values{0};
        std::size_t selected = 0;
    };

    // 空值表示使用类型默认值。数组通过移动转移元素所有权。
    using Value = std::variant<std::monostate,
        std::int8_t, std::uint8_t, std::int16_t, std::uint16_t,
        std::int32_t, std::uint32_t, std::int64_t, std::uint64_t,
        float, double, bool, std::string, char,
        VIArrayVariant::Elements, VIComplexVariant::Bytes, EnumOptions>;

    VIVariableManager() = default;
    VIVariableManager(const VIVariableManager&) = delete;
    VIVariableManager& operator=(const VIVariableManager&) = delete;

    VIVariant& create(std::string name, VITypeId type, Value initial = {}, bool temporary = false);
    // 构造无归属的值（如反序列化的数组元素），不在管理器内分配 ID。
    static std::unique_ptr<VIVariant> makeValue(Id id, std::string name, VITypeId type, Value initial);
    bool isTemporary(Id id) const noexcept { return temporary_.count(id) != 0; }
    const VIStoredValue* initialValue(Id id) const noexcept;
    void reset(Id id);
    VIVariant& ensureSlot(const VIAutoSlot& slot, VITypeId type, const VIVariant* seed, bool replace);
    const VIAutoSlot* owner(Id id) const noexcept;
    void setInitialValue(Id id, Value initial);
    // 查询未找到时返回 nullptr。修改名称和值不改变变量对象地址。
    VIVariant* find(Id id) noexcept;
    const VIVariant* find(Id id) const noexcept;
    VIVariant* find(std::string_view name) noexcept;
    const VIVariant* find(std::string_view name) const noexcept;
    std::vector<const VIVariant*> list() const;
    std::size_t size() const noexcept { return variables_.size(); }

    void rename(Id id, std::string name);
    void setValue(Id id, Value value);
    // Only the execution thread publishes explicitly bound results into the node's output.
    static void publishOutput(VIVariant& output, const VIVariant& source);
    void remove(Id id);

private:
    friend class VIProjectRuntime;
    friend class VITask;
    // 所属对象负责检查运行状态。删除时还要解除节点对该变量的引用。
    VIVariableManager(VIVariant::Scope scope, std::string taskId,
                      std::function<void(const VIVariant*)> beforeChange, std::string nodeId = {})
        : origin_{scope, std::move(taskId), std::move(nodeId)}, beforeChange_(std::move(beforeChange)) {}
    bool owns(const VIVariant* variable) const noexcept;
    void beforeChange(const VIVariant* removing = nullptr) const;
    void checkName(std::string_view name) const;
    void eraseSlot(Id id);
    void restore(const VIStoredVariable& record);
    void appendSnapshot(std::vector<VIStoredVariable>& output) const;

    const VIVariant::Origin origin_{};
    std::function<void(const VIVariant*)> beforeChange_;
    std::map<Id, std::unique_ptr<VIVariant>> variables_;
    std::map<Id, VIStoredValue> initialValues_;
    std::map<std::string, Id, std::less<>> names_;
    using SlotKey = std::tuple<std::string, bool, unsigned>;
    std::map<SlotKey, Id> slots_;
    std::set<Id> temporary_;
    std::map<Id, VIAutoSlot> owners_;
    Id nextId_ = 1;
};
}
