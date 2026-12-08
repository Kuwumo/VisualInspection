// 作者：YJ
// 修改时间：2026-12-08 13:29（UTC+08:00）
// 版本：0.0.1.0

#pragma once

#include "vilog_export.h"

#include <filesystem>
#include <memory>
#include <string_view>

namespace vi::log {
VILOG_EXPORT const char* version() noexcept;

enum class Level { trace, debug, info, warn, err, critical };

class VILogger {
public:
    VILOG_EXPORT explicit VILogger(const std::filesystem::path& configFile);
    VILOG_EXPORT ~VILogger();

    VILogger(const VILogger&) = delete;
    VILogger& operator=(const VILogger&) = delete;

    // file must remain valid until the queued message has been written.
    VILOG_EXPORT void write(Level level, std::string_view message, const char* file, int line) const;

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
