// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include "vicore_export.h"

namespace vi::core {
class VICORE_EXPORT VICore {
public:
    static const char* version() noexcept;

private:
    // 防止 MSVC 在导出整个类时额外生成并导出赋值运算符。
    VICore& operator=(const VICore&) = delete;
};
}
