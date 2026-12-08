// 作者：YJ
// 修改时间：2026-12-08

#pragma once

#include <string>
#include <vector>

namespace vi::core {
struct VIProjectNode {
    std::string id;
    std::string name;
    std::string type;
};

struct VIProject {
    std::string name;
    std::vector<VIProjectNode> nodes;
};
}
