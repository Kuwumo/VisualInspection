#pragma once
#include "VICoreTypes.h"

namespace vi::core::detail {
struct VIToolbox {
    struct Source {
        std::string library;
        bool enabled = true;
        std::string version;
    };
    std::map<std::string, Source> sources;
    std::vector<VINodeGroupView> groups;

    const VINodeTypeView* find(const std::string& key) const;
};
}
