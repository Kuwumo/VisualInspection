// 作者：YJ
// 修改时间：2026-12-18

#include "VIBaseLog.h"

namespace vi::core {
namespace {
void* logger_ = nullptr;
VILogWrite write_ = nullptr;
}

void setBaseLogger(void* logger, VILogWrite write) noexcept {
    logger_ = logger;
    write_ = write;
}

void logBase(int level, const char* message, const char* file, int line) {
    if (logger_ && write_ && message) {
        write_(logger_, level, message, file, line);
    }
}
}
