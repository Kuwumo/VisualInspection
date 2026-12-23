#include "VIPluginManager.h"
#include "VIBase/VIPluginAPI.h"
#include <algorithm>
#include <stdexcept>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace vi::core::detail {
namespace fs = std::filesystem;

bool PluginPathLess::operator()(const fs::path& a, const fs::path& b) const {
#ifdef _WIN32
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
#else
    return a < b;
#endif
}

fs::path pluginPath(const std::string& library) {
    const auto path = fs::u8path(library);
    auto invalid = [&] { throw std::runtime_error("Invalid plugin path: " + library); };
    if (library.empty() || path.has_root_path() || library.find_first_of(":\\*?\"<>|") != library.npos ||
        library.find("//") != library.npos || std::any_of(library.begin(), library.end(),
            [](unsigned char c) { return c < 32; })) invalid();
    for (const auto& part : path) {
        if (part.empty() || part.native().back() == '.' || part.native().back() == ' ') invalid();
    }
    PluginPathLess less;
    if (less(path.extension(), ".dll") || less(".dll", path.extension())) invalid();
    return path;
}

#ifdef _WIN32
namespace {
[[noreturn]] void winError(const std::string& stage, DWORD code) {
    throw std::runtime_error(stage + " (Win32 " + std::to_string(code) + ")");
}

// 插件根目录跟随宿主可执行文件，切换工作目录或打开其他工程不会改变插件搜索位置。
fs::path resolve(const fs::path& relative) {
    std::wstring exe(32768, L'\0');
    auto size = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!size || size >= exe.size()) winError("GetModuleFileNameW", GetLastError());
    exe.resize(size);
    auto root = fs::path(exe).parent_path() / L"Tools";
    auto file = root / relative;
    // Reject junctions and symlinks at every level, including Tools itself.
    for (auto p = file; p != root.parent_path(); p = p.parent_path()) {
        auto flags = GetFileAttributesW(p.c_str());
        if (flags == INVALID_FILE_ATTRIBUTES) winError("GetFileAttributesW", GetLastError());
        if (flags & FILE_ATTRIBUTE_REPARSE_POINT) throw std::runtime_error("Plugin path crosses reparse point");
    }
    // 按文件系统解析后的实际路径检查目录边界，同时排除目录等非普通文件。
    auto canonical = fs::canonical(file);
    auto suffix = canonical.lexically_relative(fs::canonical(root));
    if (suffix.empty() || *suffix.begin() == ".." || !fs::is_regular_file(canonical))
        throw std::runtime_error("Plugin outside Tools or not a file");
    return canonical;
}

template<class F>
F symbol(HMODULE module, const char* name) {
    auto proc = GetProcAddress(module, name);
    if (!proc) winError(name, GetLastError());
    return reinterpret_cast<F>(proc);
}
}

struct VIPluginManager::Module {
    HMODULE handle = nullptr;
    VITask::Factory factory{};
    ~Module() { if (handle) FreeLibrary(handle); }
};
#endif

VITask::Factory VIPluginManager::load(const std::string& library) {
#ifdef _WIN32
    const auto relative = pluginPath(library);
    std::lock_guard<std::mutex> lock(mutex_);
    // 已加载的模块由管理器缓存，同一插件的多个节点复用创建和销毁函数。
    if (auto it = modules_.find(relative); it != modules_.end()) return it->second->factory;
    const auto file = resolve(relative);
    auto module = std::make_shared<Module>();
    module->handle = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                   LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module->handle) winError("LoadLibraryExW", GetLastError());
    // 先核对插件接口版本，再取得节点工厂，避免用不兼容的接口创建实例。
    const auto version = symbol<plugin::GetApiVersion>(module->handle, "getApiVersion")();
    if (version != plugin::apiVersion)
        throw std::runtime_error("Unsupported plugin API version " + std::to_string(version));
    module->factory = {symbol<plugin::CreateNode>(module->handle, "createNode"),
                       symbol<plugin::DestroyNode>(module->handle, "destroyNode")};
    modules_.emplace(relative, module);
    return module->factory;
#else
    throw std::runtime_error("DLL plugins require Windows: " + library);
#endif
}
}
