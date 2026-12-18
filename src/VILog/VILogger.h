// 作者：YJ
// 修改时间：2026-12-08

#pragma once

#include "vilog_export.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace vi::log {
VILOG_EXPORT const char* version() noexcept;

enum class Level { trace, debug, info, warn, err, critical };

// 当前生效配置。file 使用相对配置目录的 `/` 路径，maxBytes 为字节数字符串。
struct VILogSettings {
    std::string level = "info";
    bool console = true;
    std::string file = "logs/visualinspection.log";
    std::string directoryRoll = "off";
    std::string maxBytes = "5242880";
    std::size_t maxFiles = 3;
};

// 只覆盖给出的字段，省略的键保持原值。
struct VILogUpdate {
    std::optional<std::string> level;
    std::optional<bool> console;
    std::optional<std::string> file;
    std::optional<std::string> directoryRoll;
    std::optional<std::string> maxBytes;
    std::optional<std::size_t> maxFiles;
};

class VILogger {
public:
    VILOG_EXPORT explicit VILogger(const std::filesystem::path& configFile);
    VILOG_EXPORT ~VILogger();

    VILogger(const VILogger&) = delete;
    VILogger& operator=(const VILogger&) = delete;

    // file must remain valid until the queued message has been written.
    VILOG_EXPORT void write(Level level, std::string_view message, const char* file, int line) const;

    VILOG_EXPORT VILogSettings settings() const;
    // 校验并应用变更，成功后写回配置文件。失败时保持原生效配置。
    VILOG_EXPORT VILogSettings update(const VILogUpdate& changes);
    VILOG_EXPORT VILogSettings reload();
    VILOG_EXPORT void flush() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}

#define VI_LOG_TRACE(logger, message) (logger).write(::vi::log::Level::trace, (message), __FILE__, __LINE__)
#define VI_LOG_DEBUG(logger, message) (logger).write(::vi::log::Level::debug, (message), __FILE__, __LINE__)
#define VI_LOG_INFO(logger, message) (logger).write(::vi::log::Level::info, (message), __FILE__, __LINE__)
#define VI_LOG_WARN(logger, message) (logger).write(::vi::log::Level::warn, (message), __FILE__, __LINE__)
#define VI_LOG_ERROR(logger, message) (logger).write(::vi::log::Level::err, (message), __FILE__, __LINE__)
#define VI_LOG_CRITICAL(logger, message) (logger).write(::vi::log::Level::critical, (message), __FILE__, __LINE__)
