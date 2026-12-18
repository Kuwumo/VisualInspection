// 作者：YJ
// 修改时间：2026-12-18

#pragma once

#include "vibase_export.h"

namespace vi::core {
using VILogWrite = void (*)(void* logger, int level, const char* message, const char* file, int line);

// 借用宿主日志。logger 为空时不写日志。level：0 debug，1 info，2 warn，3 err。
VIBASE_EXPORT void setBaseLogger(void* logger, VILogWrite write) noexcept;
VIBASE_EXPORT void logBase(int level, const char* message, const char* file, int line);
}
