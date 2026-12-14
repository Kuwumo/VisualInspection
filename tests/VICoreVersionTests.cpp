// 作者：YJ
// 修改时间：2026-12-14

#include "VICore/VICore.h"

int main() {
    const char* version = vi::core::VICore::version();
    return version && *version ? 0 : 1;
}
