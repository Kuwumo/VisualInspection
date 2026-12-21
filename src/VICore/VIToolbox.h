#pragma once
#include "VICoreTypes.h"
#include <filesystem>
#include <stdexcept>

namespace vi::core::detail {
struct VIToolbox {
    VIToolboxSettings settings;
    std::map<std::string, std::string> values;
    std::vector<VIVariableTypeView> variables;
    std::vector<VINodeGroupView> groups;

    const VINodeTypeView* find(const std::string& key) const;
    const VIVariableTypeView* find(VITypeId id) const;
};

VIToolbox readToolbox(const std::filesystem::path& path, const char* version);
struct VersionMismatch : std::runtime_error {
    using std::runtime_error::runtime_error;
};
}
