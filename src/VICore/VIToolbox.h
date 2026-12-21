#pragma once
#include "VICoreTypes.h"
#include "VIBase/VIVariant.h"
#include <filesystem>
#include <stdexcept>

namespace vi::core::detail {
struct VIToolbox {
    struct Source {
        std::string library;
        bool enabled = true;
        std::string version;
    };
    std::map<std::string, Source> sources;
    VIToolboxSettings settings;
    std::map<std::string, std::string> values;
    std::vector<VIVariableTypeView> variables;
    std::vector<VINodeGroupView> groups;

    const VINodeTypeView* find(const std::string& key) const;
    bool accepts(const std::string& key, bool input, std::size_t slot, VITypeId type, bool legacy = false) const;
    std::unique_ptr<VIVariant> inputDefault(const std::string& key, unsigned slot,
                                            const std::string& typedJson, bool legacy) const;
    const VIVariableTypeView* find(VITypeId id) const;
};

VIToolbox readToolbox(const std::filesystem::path& path, const char* version);
struct VersionMismatch : std::runtime_error {
    using std::runtime_error::runtime_error;
};
}
