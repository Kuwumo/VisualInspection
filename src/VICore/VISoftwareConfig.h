#pragma once
#include "VIToolbox.h"
#include "VIBase/VIVariant.h"
#include <filesystem>
#include <stdexcept>

namespace vi::core::detail {
// One immutable snapshot per VICore. The toolbox and project share the type list.
struct VISoftwareConfig {
    VISoftwareSettings settings;
    std::vector<VIVariableTypeView> variables;
    VIToolbox toolbox;

    const VIVariableTypeView* find(VITypeId id) const;
    bool accepts(const std::string& key, bool input, std::size_t slot, VITypeId type, bool legacy = false) const;
    std::unique_ptr<VIVariant> inputDefault(const std::string& key, unsigned slot,
                                           const std::string& typedJson, bool legacy) const;
};

VISoftwareConfig readSoftwareConfig(const std::filesystem::path& path, const char* version);
struct VersionMismatch : std::runtime_error {
    using std::runtime_error::runtime_error;
};
}
