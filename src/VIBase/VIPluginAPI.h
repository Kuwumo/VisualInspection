#pragma once
#include "VINode.h"

#ifdef _WIN32
#define VI_PLUGIN_CALL __cdecl
#define VI_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
#define VI_PLUGIN_CALL
#define VI_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace vi::plugin {
inline constexpr unsigned int apiVersion = 1;
using GetApiVersion = unsigned int (VI_PLUGIN_CALL*)() noexcept;
using CreateNode = vi::core::VINode* (VI_PLUGIN_CALL*)() noexcept;
using DestroyNode = void (VI_PLUGIN_CALL*)(vi::core::VINode*) noexcept;
}

// Invoke once at global scope in one translation unit per DLL.
#define VI_EXPORT_NODE(NodeType)                                                   \
    VI_PLUGIN_EXPORT unsigned int VI_PLUGIN_CALL getApiVersion() noexcept {         \
        return ::vi::plugin::apiVersion;                                           \
    }                                                                              \
    VI_PLUGIN_EXPORT ::vi::core::VINode* VI_PLUGIN_CALL createNode() noexcept {     \
        try { return new NodeType(); }                                             \
        catch (...) { return nullptr; }                                            \
    }                                                                              \
    VI_PLUGIN_EXPORT void VI_PLUGIN_CALL destroyNode(::vi::core::VINode* p) noexcept { \
        delete p;                                                                  \
    }
