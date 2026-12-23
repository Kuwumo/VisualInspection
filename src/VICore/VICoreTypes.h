// 作者：YJ
// 修改时间：2026-12-18

#pragma once

#include "VIBase/VIType.h"
#include "vicore_export.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace vi::core {
struct VISlotView {
    unsigned slot;
    std::string name;
    std::string type;
    bool required;
    std::vector<std::string> acceptedTypes;
    std::string role;
    std::string defaultJson; // Empty means absent. A literal empty string is encoded as "".
};

struct VINodeTypeView {
    std::string typeKey;
    std::string name;
    std::vector<VISlotView> inputs, outputs;
};

struct VINodeGroupView {
    std::string groupId;
    std::string name;
    std::vector<VINodeTypeView> types;
};

struct VIVariableTypeView {
    std::string type;
    VITypeId typeId;
    VITypeCategory category;
};

struct VIToolboxSettings {
    std::string runtimeVersion, listenHost;
    std::uint16_t listenPort;
    std::string projectDirectory;
    bool logEnabled;
    std::string logConfig;
};

// Preserve the exported settings() return type for existing C++ clients.
using VISoftwareSettings = VIToolboxSettings;

struct VIError {
    std::string code;
    std::string message;
    std::map<std::string, std::string> details;
};

struct VIEnumValue {
    std::vector<std::string> aliases;
    std::vector<std::int64_t> values;
    std::size_t selected = 0;
};

struct VIArrayElement;

struct VIValue {
    VITypeId type = VITypeId::Unknown;
    std::int64_t integer = 0;
    std::uint64_t unsignedInteger = 0;
    double real = 0;
    bool specialReal = false;
    bool boolean = false;
    char character = 0;
    std::string text;
    bool binaryText = false;
    std::vector<std::uint8_t> bytes;
    std::vector<VIArrayElement> array;
    VIEnumValue enumeration;
};

struct VIArrayElement {
    std::uint64_t id = 0;
    std::string name;
    VIValue value;
};

struct VIInputView {
    std::string source;
    std::string instanceDefaultJson;
    VIValue effective;
};

struct VIProjectSummary {
    std::uint64_t projectId = 0;
    std::string name;
    std::string projectUid;
    std::optional<std::string> path;
    bool uidConflict = false;
};

struct VIProjectView : VIProjectSummary {
    std::optional<std::string> author, remarks, createdAt, updatedAt;
    std::optional<bool> dirty;
    bool running = false;
    std::size_t taskCount = 0;
};

struct VITaskView {
    std::string taskId;
    std::string name;
    std::size_t index = 0;
    bool selected = true;
    std::size_t nodeCount = 0;
    bool running = false;
};

struct VINodeView {
    std::string nodeId;
    std::size_t index = 0;
    std::string typeKey;
    std::string name;
    std::string state;
    bool legacyInputs = false;
};

struct VIMissingNode {
    std::string nodeId;
    std::string typeKey;
};

struct VIVariableScope {
    bool project = true;
    std::string taskId;
    std::string nodeId; // Empty for project/task variables.
};

struct VIVariableSummary {
    std::uint64_t variableId = 0;
    std::string name;
    VITypeId type = VITypeId::Unknown;
    bool temporary = false;
    std::string nodeId, direction;
    unsigned slot = 0;
};

struct VIVariableView : VIVariableSummary {
    VIValue value;
    std::optional<VIValue> initialValue;
};

struct VIBindingView {
    std::string direction;
    std::size_t slot = 0;
    VIVariableScope scope;
    std::uint64_t variableId = 0;
};

struct VIRunView {
    std::uint64_t runId = 0;
    std::uint64_t projectId = 0;
    std::optional<std::string> taskId;
    std::optional<std::string> nodeId;
    std::string mode;
    std::string state;
    std::optional<VIError> error;
};

struct VIMetadataValue {
    bool binary = false;
    std::string text;
    std::vector<std::uint8_t> bytes;
};

struct VISystemStatus {
    std::optional<std::uint64_t> currentProjectId;
    std::size_t openProjectCount = 0;
    std::optional<std::uint64_t> activeRunId;
};
}
