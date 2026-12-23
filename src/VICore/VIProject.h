// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include "VIBase/VIType.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace vi::core {
// 仅在当前 VICore 实例中有效。0 表示没有当前工程，不写入工程文件。
using VIProjectId = std::uint64_t;

struct VIStoredBinding {
    bool input;
    unsigned slot;
    bool project;
    std::uint64_t variableId;
    std::string nodeId; // Nonempty only for a same-task upstream node output.
};

struct VIProjectNode {
    std::string id;
    std::string name;
    std::string typeKey;
    std::string config = "{}";
    std::vector<VIStoredBinding> bindings;
    std::map<unsigned, std::string> inputDefaults; // slot -> JSON {type, value}
    bool legacyInputs = false;

    bool usesLegacyInputs() const noexcept {
        return legacyInputs || (typeKey == "System.Text" && config != "{}");
    }
};

struct VIProjectTask {
    std::string id;   // 持久 UUID，节点和任务变量通过该键关联。
    std::string name; // 仅用于展示，同一工程内允许重名。
    bool selected = true;
    std::vector<VIProjectNode> nodes;
};

using VIBytes = std::vector<std::uint8_t>;
using VIProjectInfo = std::variant<std::string, VIBytes>;

// 工程的可保存数据，运行时对象由 VIProjectRuntime 持有。
struct VIProjectIdentity {
    std::string uid;
    std::optional<std::string> createdAt, updatedAt;
};

struct VIProject {
    std::string name;
    std::vector<VIProjectTask> tasks;
    std::map<std::string, VIProjectInfo> metadata; // name 以外的基础信息
    VIProjectIdentity identity;
};

// 独立的保存快照，不持有运行时对象或绑定指针。
using VIStoredValue = std::variant<std::monostate, std::int64_t, double, std::string, VIBytes>;

struct VIAutoSlot {
    std::string nodeId;
    bool input;
    unsigned slot;
};

struct VIStoredVariable {
    std::string taskId; // 空串表示工程变量
    std::uint64_t id;
    std::string name;
    VITypeId type;
    bool temporary;
    VIStoredValue value;
    VIStoredValue initial;
    std::optional<VIAutoSlot> owner;
};

struct VIProjectSnapshot {
    VIProject project;
    std::vector<VIStoredVariable> variables;
};
}
