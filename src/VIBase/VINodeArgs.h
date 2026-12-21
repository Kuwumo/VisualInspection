// 作者：YJ
// 修改时间：2026-12-10

#pragma once

#include "vibase_export.h"

#include <cstddef>
#include <string>

namespace vi::log {
class VILogger;
}

namespace vi::core {
struct VIBASE_EXPORT VINodeArgs {
    std::string name;
    std::string id;

    // 内存由调用方预先分配和释放，大小以字节为单位。
    void* preallocatedMemory = nullptr;
    std::size_t preallocatedMemorySize = 0;

    // 借用调用方提供的日志对象和上下文。
    vi::log::VILogger* logger = nullptr;
    void* userContext = nullptr;

    // UTF-8 JSON 配置。工程另存后，运行前更新文件所在目录。
    std::string config = "{}";
    std::string projectDirectory;
    bool legacyInputs = false;
};
}
