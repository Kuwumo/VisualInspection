#pragma once
#include "VITask.h"
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>

namespace vi::core::detail {
struct PluginPathLess {
    bool operator()(const std::filesystem::path& a, const std::filesystem::path& b) const;
};
std::filesystem::path pluginPath(const std::string& library);

class VIPluginManager {
public:
    VITask::Factory load(const std::string& library);
private:
    struct Module;
    std::mutex mutex_;
    std::map<std::filesystem::path, std::shared_ptr<Module>, PluginPathLess> modules_;
};
}
