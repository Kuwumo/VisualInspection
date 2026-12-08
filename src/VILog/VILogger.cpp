#include "VILogger.h"

#include <spdlog/async.h>
#include <spdlog/details/os.h>
#include <spdlog/formatter.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include <array>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace vi::log {
namespace {
constexpr std::size_t queueCapacity = 8192;
constexpr auto reloadInterval = std::chrono::seconds(1);
constexpr auto logPattern = "[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [thread %t] [%s:%#] %v";

constexpr std::array levelNames{
    std::string_view{"trace"}, std::string_view{"debug"}, std::string_view{"info"},
    std::string_view{"warn"}, std::string_view{"err"}, std::string_view{"critical"}
};
constexpr std::array spdlogLevels{
    spdlog::level::trace, spdlog::level::debug, spdlog::level::info,
    spdlog::level::warn, spdlog::level::err, spdlog::level::critical
};

enum class DirectoryRoll { off, day, hour };

struct Settings {
    spdlog::level::level_enum level = spdlog::level::info;
    bool console = true;
    std::filesystem::path file = "logs/visualinspection.log";
    DirectoryRoll directoryRoll = DirectoryRoll::off;
    std::size_t maxBytes = 5 * 1024 * 1024;
    std::size_t maxFiles = 3;
};

std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

std::string readConfig(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("cannot open VILog configuration");
    }
    file.exceptions(std::ios::badbit);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

spdlog::level::level_enum parseLevel(std::string_view value) {
    for (std::size_t index = 0; index < levelNames.size(); ++index) {
        if (value == levelNames[index]) {
            return spdlogLevels[index];
        }
    }
    throw std::invalid_argument("invalid log level");
}

DirectoryRoll parseDirectoryRoll(std::string_view value) {
    if (value == "off") {
        return DirectoryRoll::off;
    }
    if (value == "day") {
        return DirectoryRoll::day;
    }
    if (value == "hour") {
        return DirectoryRoll::hour;
    }
    throw std::invalid_argument("directory_roll must be off, day or hour");
}

std::size_t parsePositive(std::string_view value) {
    if (value.empty()) {
        throw std::invalid_argument("expected a positive integer");
    }
    std::size_t number = 0;
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end || number == 0) {
        throw std::invalid_argument("expected a positive integer");
    }
    return number;
}

Settings parseConfig(const std::string& text, const std::filesystem::path& configDirectory) {
    Settings settings;
    std::unordered_set<std::string> keys;
    std::istringstream input(text);
    std::string line;
    for (std::size_t lineNumber = 1; std::getline(input, line); ++lineNumber) {
        if (lineNumber == 1 && line.compare(0, 3, "\xef\xbb\xbf") == 0) {
            line.erase(0, 3);
        }
        const auto entry = trim(line);
        if (entry.empty() || entry.front() == '#') {
            continue;
        }

        try {
            const auto separator = entry.find('=');
            if (separator == std::string_view::npos) {
                throw std::invalid_argument("expected key=value");
            }
            const std::string key(trim(entry.substr(0, separator)));
            const auto value = trim(entry.substr(separator + 1));
            if (!keys.insert(key).second) {
                throw std::invalid_argument("duplicate setting: " + key);
            }
            if (key == "level") {
                settings.level = parseLevel(value);
            } else if (key == "console") {
                if (value != "true" && value != "false") {
                    throw std::invalid_argument("console must be true or false");
                }
                settings.console = value == "true";
            } else if (key == "file") {
                if (value.empty() || value.find('\0') != std::string_view::npos) {
                    throw std::invalid_argument("invalid log file path");
                }
                settings.file = std::filesystem::u8path(value.begin(), value.end());
            } else if (key == "directory_roll") {
                settings.directoryRoll = parseDirectoryRoll(value);
            } else if (key == "max_bytes") {
                settings.maxBytes = parsePositive(value);
            } else if (key == "max_files") {
                settings.maxFiles = parsePositive(value);
                if (settings.maxFiles > 200000) {
                    throw std::invalid_argument("max_files exceeds 200000");
                }
            } else {
                throw std::invalid_argument("unknown setting: " + key);
            }
        } catch (const std::invalid_argument& error) {
            throw std::invalid_argument("VILog configuration line " + std::to_string(lineNumber) +
                                        ": " + error.what());
        }
    }
    settings.file = (configDirectory / settings.file).lexically_normal();
    return settings;
}

using RotatingFileSink = spdlog::sinks::rotating_file_sink_mt;

std::unique_ptr<RotatingFileSink> openRotatingFile(
    const std::filesystem::path& file, std::size_t maxBytes, std::size_t maxFiles) {
    return std::make_unique<RotatingFileSink>(
        file.string<spdlog::filename_t::value_type>(), maxBytes, maxFiles);
}

class TimeDirectorySink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    explicit TimeDirectorySink(const Settings& settings)
        : file_(settings.file),
          maxBytes_(settings.maxBytes),
          maxFiles_(settings.maxFiles),
          rollByHour_(settings.directoryRoll == DirectoryRoll::hour) {
        selectFile(spdlog::log_clock::now());
    }

protected:
    void sink_it_(const spdlog::details::log_msg& message) override {
        selectFile(message.time);
        sink_->log(message);
    }

    void flush_() override {
        sink_->flush();
    }

    void set_formatter_(std::unique_ptr<spdlog::formatter> formatter) override {
        sink_->set_formatter(formatter->clone());
        formatter_ = std::move(formatter);
    }

private:
    void selectFile(spdlog::log_clock::time_point timestamp) {
        const auto local = spdlog::details::os::localtime(spdlog::log_clock::to_time_t(timestamp));
        const std::array period{local.tm_year, local.tm_yday, rollByHour_ ? local.tm_hour : 0};
        if (sink_ && period == period_) {
            return;
        }

        char directory[32];
        const char* format = rollByHour_ ? "%Y-%m-%d/%H" : "%Y-%m-%d";
        if (std::strftime(directory, sizeof(directory), format, &local) == 0) {
            throw std::runtime_error("cannot format VILog directory");
        }
        auto next = openRotatingFile(file_.parent_path() / directory / file_.filename(),
                                     maxBytes_, maxFiles_);
        next->set_formatter(formatter_->clone());
        if (sink_) {
            sink_->flush();
        }
        sink_ = std::move(next);
        period_ = period;
    }

    const std::filesystem::path file_;
    const std::size_t maxBytes_;
    const std::size_t maxFiles_;
    const bool rollByHour_;
    std::array<int, 3> period_{};
    std::unique_ptr<RotatingFileSink> sink_;
};

std::vector<spdlog::sink_ptr> makeSinks(const Settings& settings) {
    std::vector<spdlog::sink_ptr> sinks;
    if (settings.console) {
        sinks.push_back(std::make_shared<spdlog::sinks::stdout_color_sink_mt>());
    }
    if (settings.directoryRoll == DirectoryRoll::off) {
        sinks.push_back(openRotatingFile(settings.file, settings.maxBytes, settings.maxFiles));
    } else {
        sinks.push_back(std::make_shared<TimeDirectorySink>(settings));
    }
    for (const auto& sink : sinks) {
        sink->set_pattern(logPattern);
    }
    return sinks;
}

std::shared_ptr<spdlog::async_logger> makeLogger(
    const std::vector<spdlog::sink_ptr>& sinks,
    const std::shared_ptr<spdlog::details::thread_pool>& pool,
    spdlog::level::level_enum level) {
    auto logger = std::make_shared<spdlog::async_logger>(
        "VILog", sinks.begin(), sinks.end(), pool, spdlog::async_overflow_policy::block);
    logger->set_level(level);
    logger->flush_on(spdlog::level::err);
    return logger;
}
}

struct VILogger::Impl {
    explicit Impl(const std::filesystem::path& file)
        : configFile(std::filesystem::absolute(file)) {
        auto contents = readConfig(configFile);
        const auto settings = parseConfig(contents, configFile.parent_path());
        pool = std::make_shared<spdlog::details::thread_pool>(queueCapacity, 1);
        logger = makeLogger(makeSinks(settings), pool, settings.level);
        watcher = std::thread(&Impl::watchConfig, this, std::move(contents));
    }

    ~Impl() {
        {
            const std::lock_guard lock(mutex);
            stopping = true;
        }
        wakeup.notify_one();
        watcher.join();
        logger->flush();
        pool.reset();
    }

    void apply(const Settings& settings) {
        const std::lock_guard lock(mutex);
        auto nextPool = std::make_shared<spdlog::details::thread_pool>(queueCapacity, 1);
        auto fallback = makeLogger(logger->sinks(), nextPool, logger->level());

        // Finish pending writes before reopening a rotating file. Keep the old sinks
        // on the new queue if opening the replacement sinks fails.
        logger->flush();
        pool.reset();
        pool = std::move(nextPool);
        logger = std::move(fallback);
        logger = makeLogger(makeSinks(settings), pool, settings.level);
    }

    void watchConfig(std::string applied) {
        std::string previousError;
        for (;;) {
            {
                std::unique_lock lock(mutex);
                if (wakeup.wait_for(lock, reloadInterval, [this] { return stopping; })) {
                    return;
                }
            }

            try {
                auto contents = readConfig(configFile);
                if (contents != applied) {
                    apply(parseConfig(contents, configFile.parent_path()));
                    applied = std::move(contents);
                }
                previousError.clear();
            } catch (const std::exception& error) {
                if (previousError != error.what()) {
                    std::fprintf(stderr, "VILog: configuration reload failed: %s\n", error.what());
                    previousError = error.what();
                }
            }
        }
    }

    const std::filesystem::path configFile;
    std::mutex mutex;
    std::condition_variable wakeup;
    bool stopping = false;
    std::shared_ptr<spdlog::details::thread_pool> pool;
    std::shared_ptr<spdlog::async_logger> logger;
    std::thread watcher;
};

const char* version() noexcept {
    return VISUALINSPECTION_LOG_VERSION;
}

VILogger::VILogger(const std::filesystem::path& configFile)
    : impl_(std::make_unique<Impl>(configFile)) {}

VILogger::~VILogger() = default;

void VILogger::write(Level level, std::string_view message, const char* file, int line) const {
    const auto index = static_cast<std::size_t>(level);
    if (index >= spdlogLevels.size()) {
        return;
    }
    const std::lock_guard lock(impl_->mutex);
    impl_->logger->log(spdlog::source_loc{file, line, ""},
                       spdlogLevels[index],
                       spdlog::string_view_t{message.empty() ? "" : message.data(), message.size()});
}
}
