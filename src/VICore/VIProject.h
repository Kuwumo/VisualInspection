// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vi::core {
// 仅在当前 VICore 实例中有效。0 表示没有当前工程，不写入工程文件。
using VIProjectId = std::uint64_t;

struct VIProjectTask {
    std::string id;
    bool selected = true;
};

// 工程的可保存数据，运行时对象由 VIProjectRuntime 持有。
struct VIProject {
    std::string name;
    std::vector<VIProjectTask> tasks;
};
}
