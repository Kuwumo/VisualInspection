// 作者：YJ
// 修改时间：2026-12-18

#include "VILogger.h"

#include <spdlog/async.h>
#include <spdlog/details/os.h>
#include <spdlog/formatter.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <unordered_set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace vi::log {
namespace {
// 每个 VILogger 实例拥有独立的异步队列和配置监视线程。
constexpr std::size_t queueCapacity = 8192;
constexpr auto reloadInterval = std::chrono::seconds(1);

// 格式依次为本地时间（含毫秒）、级别、调用线程 ID、源文件名、行号和消息。
// %^ 和 %$ 标记终端颜色范围，%s 只保留源文件的基本名称。
constexpr auto logPattern = "[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [thread %t] [%s:%#] %v";

// 两张表按公开枚举 Level 的顺序排列，同一索引对应配置名称和 spdlog 级别。
constexpr std::array levelNames{
    std::string_view{"trace"}, std::string_view{"debug"}, std::string_view{"info"},
    std::string_view{"warn"}, std::string_view{"err"}, std::string_view{"critical"}
};
constexpr std::array spdlogLevels{
    spdlog::level::trace, spdlog::level::debug, spdlog::level::info,
    spdlog::level::warn, spdlog::level::err, spdlog::level::critical
};

enum class DirectoryRoll { off, day, hour };

// 每次解析都从默认值开始。maxBytes 统一存储字节数，maxFiles 只计滚动备份。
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
    // 用二进制模式读取完整内容，监视线程据此判断配置文本是否变化。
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
    // 要求整个字段都是可表示的正整数，避免把部分内容当成合法数值。
    if (result.ec != std::errc{} || result.ptr != end || number == 0) {
        throw std::invalid_argument("expected a positive integer");
    }
    return number;
}

std::size_t parseFileSize(std::string_view value) {
    // 拆分数字和单位。单位前允许空白，纯数字和 B 均表示字节。
    const auto digits = value.substr(0, value.find_first_not_of("0123456789"));
    const auto size = parsePositive(digits);
    std::string unit(trim(value.substr(digits.size())));
    for (char& character : unit) {
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    }

    std::size_t bytesPerUnit = 1;
    if (unit == "K" || unit == "KB") {
        bytesPerUnit = 1024;
    } else if (unit == "M" || unit == "MB") {
        bytesPerUnit = 1024 * 1024;
    } else if (unit == "G" || unit == "GB") {
        bytesPerUnit = 1024 * 1024 * 1024;
    } else if (!unit.empty() && unit != "B") {
        throw std::invalid_argument("max_bytes unit must be B, K, KB, M, MB, G or GB");
    }

    // 先检查乘法上限，再按 1024 的幂换算为字节。
    if (size > std::numeric_limits<std::size_t>::max() / bytesPerUnit) {
        throw std::invalid_argument("max_bytes exceeds the supported range");
    }
    return size * bytesPerUnit;
}

Settings parseConfig(const std::string& text, const std::filesystem::path& configDirectory) {
    // 先解析出一份完整候选配置，校验通过后由调用方应用。
    Settings settings;
    std::unordered_set<std::string> keys;
    std::istringstream input(text);
    std::string line;
    for (std::size_t lineNumber = 1; std::getline(input, line); ++lineNumber) {
        // 支持带 UTF-8 BOM 的配置文件，同时跳过空行和以 # 开头的注释行。
        if (lineNumber == 1 && line.compare(0, 3, "\xef\xbb\xbf") == 0) {
            line.erase(0, 3);
        }
        const auto entry = trim(line);
        if (entry.empty() || entry.front() == '#') {
            continue;
        }

        try {
            // 只按第一个等号拆分，因此日志文件路径中可以包含等号。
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
                settings.maxBytes = parseFileSize(value);
            } else if (key == "max_files") {
                settings.maxFiles = parsePositive(value);
                // 此上限与 spdlog 滚动文件输出端一致。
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
    // 相对日志路径始终以配置文件目录为基准，并且必须落在 logs/ 内。
    settings.file = (configDirectory / settings.file).lexically_normal();
    std::filesystem::create_directories(configDirectory / "logs");
    const auto root = std::filesystem::weakly_canonical(configDirectory / "logs");
    const auto resolved = std::filesystem::exists(settings.file)
        ? std::filesystem::weakly_canonical(settings.file)
        : std::filesystem::weakly_canonical(settings.file.parent_path()) / settings.file.filename();
    const auto rootText = root.generic_string();
    const auto pathText = resolved.generic_string();
    if (settings.file.extension() != ".log" ||
        (pathText != rootText && pathText.rfind(rootText + "/", 0) != 0)) {
        throw std::invalid_argument("invalid log file path");
    }
    settings.file = resolved;
    return settings;
}

const char* levelName(spdlog::level::level_enum level) {
    for (std::size_t index = 0; index < spdlogLevels.size(); ++index) {
        if (spdlogLevels[index] == level) {
            return levelNames[index].data();
        }
    }
    return "info";
}

const char* rollName(DirectoryRoll roll) {
    switch (roll) {
    case DirectoryRoll::day: return "day";
    case DirectoryRoll::hour: return "hour";
    default: return "off";
    }
}

VILogSettings toPublic(const Settings& settings, const std::filesystem::path& directory) {
    VILogSettings result;
    result.level = levelName(settings.level);
    result.console = settings.console;
    auto relative = std::filesystem::relative(settings.file, directory);
    result.file = relative.generic_string();
    result.directoryRoll = rollName(settings.directoryRoll);
    result.maxBytes = std::to_string(settings.maxBytes);
    result.maxFiles = settings.maxFiles;
    return result;
}

std::string formatConfig(const Settings& settings, const std::filesystem::path& directory) {
    const auto published = toPublic(settings, directory);
    std::ostringstream output;
    output << "level=" << published.level << '\n'
           << "console=" << (published.console ? "true" : "false") << '\n'
           << "file=" << published.file << '\n'
           << "directory_roll=" << published.directoryRoll << '\n'
           << "max_bytes=" << published.maxBytes << '\n'
           << "max_files=" << published.maxFiles << '\n';
    return output.str();
}

using RotatingFileSink = spdlog::sinks::rotating_file_sink_mt;

std::unique_ptr<RotatingFileSink> openRotatingFile(
    const std::filesystem::path& file, std::size_t maxBytes, std::size_t maxFiles) {
    // 由 spdlog 负责创建父目录、打开文件和按大小保留滚动备份。
    return std::make_unique<RotatingFileSink>(
        file.string<spdlog::filename_t::value_type>(), maxBytes, maxFiles);
}

// 外层按本地日期或小时选择目录，内层交给 spdlog 按文件大小滚动。
class TimeDirectorySink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    explicit TimeDirectorySink(const Settings& settings)
        : file_(settings.file),
          maxBytes_(settings.maxBytes),
          maxFiles_(settings.maxFiles),
          rollByHour_(settings.directoryRoll == DirectoryRoll::hour) {
        // 构造时打开当前周期的文件，让初次加载或热更新可以尽早发现路径错误。
        selectFile(spdlog::log_clock::now());
    }

protected:
    void sink_it_(const spdlog::details::log_msg& message) override {
        // 使用消息入队时的时间，确保跨小时或跨午夜积压的消息归入正确目录。
        selectFile(message.time);
        sink_->log(message);
    }

    void flush_() override {
        sink_->flush();
    }

    void set_formatter_(std::unique_ptr<spdlog::formatter> formatter) override {
        // 当前文件和以后打开的文件各持有同一格式的独立副本。
        sink_->set_formatter(formatter->clone());
        formatter_ = std::move(formatter);
    }

private:
    void selectFile(spdlog::log_clock::time_point timestamp) {
        const auto local = spdlog::details::os::localtime(spdlog::log_clock::to_time_t(timestamp));
        // 用年份、年内日期和小时标识当前周期。按天归档时将小时固定为 0。
        const std::array period{local.tm_year, local.tm_yday, rollByHour_ ? local.tm_hour : 0};
        if (sink_ && period == period_) {
            return;
        }

        char directory[32];
        const char* format = rollByHour_ ? "%Y-%m-%d/%H" : "%Y-%m-%d";
        if (std::strftime(directory, sizeof(directory), format, &local) == 0) {
            throw std::runtime_error("cannot format VILog directory");
        }
        // 将时间目录插入原有父目录与文件名之间。新文件就绪并刷新旧文件后再切换。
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

#ifdef _WIN32
// Windows 控制台默认代码页通常是 936。日志正文是 UTF-8，WriteConsoleA 会按当前代码页解释字节，中文就会乱码。
// 这里把 UTF-8 转成 UTF-16 后用 WriteConsoleW 输出；重定向到文件或管道时仍写 UTF-8 字节。
class Utf8ConsoleSink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    Utf8ConsoleSink()
        : handle_(GetStdHandle(STD_OUTPUT_HANDLE)) {
        DWORD mode = 0;
        isConsole_ = handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE &&
                     GetConsoleMode(handle_, &mode) != 0;
        colors_[spdlog::level::trace] = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
        colors_[spdlog::level::debug] = FOREGROUND_GREEN | FOREGROUND_BLUE;
        colors_[spdlog::level::info] = FOREGROUND_GREEN;
        colors_[spdlog::level::warn] = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY;
        colors_[spdlog::level::err] = FOREGROUND_RED | FOREGROUND_INTENSITY;
        colors_[spdlog::level::critical] = BACKGROUND_RED | FOREGROUND_RED | FOREGROUND_GREEN |
                                          FOREGROUND_BLUE | FOREGROUND_INTENSITY;
    }

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        if (handle_ == nullptr || handle_ == INVALID_HANDLE_VALUE) {
            return;
        }
        msg.color_range_start = 0;
        msg.color_range_end = 0;
        spdlog::memory_buf_t formatted;
        formatter_->format(msg, formatted);
        if (!isConsole_) {
            DWORD written = 0;
            WriteFile(handle_, formatted.data(), static_cast<DWORD>(formatted.size()), &written, nullptr);
            return;
        }
        if (msg.color_range_end > msg.color_range_start) {
            writeWide(formatted, 0, msg.color_range_start);
            const WORD original = setForeground(colors_[static_cast<std::size_t>(msg.level)]);
            writeWide(formatted, msg.color_range_start, msg.color_range_end);
            SetConsoleTextAttribute(handle_, original);
            writeWide(formatted, msg.color_range_end, formatted.size());
            return;
        }
        writeWide(formatted, 0, formatted.size());
    }

    void flush_() override {}

private:
    WORD setForeground(WORD color) const {
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (!GetConsoleScreenBufferInfo(handle_, &info)) {
            return FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
        }
        const WORD next = static_cast<WORD>(color | (info.wAttributes & 0xfff0));
        SetConsoleTextAttribute(handle_, next);
        return info.wAttributes;
    }

    void writeWide(const spdlog::memory_buf_t& formatted, std::size_t start, std::size_t end) const {
        if (end <= start) {
            return;
        }
        const int bytes = static_cast<int>(end - start);
        const int chars = MultiByteToWideChar(CP_UTF8, 0, formatted.data() + start, bytes, nullptr, 0);
        if (chars <= 0) {
            return;
        }
        std::wstring wide(static_cast<std::size_t>(chars), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, formatted.data() + start, bytes, wide.data(), chars);
        DWORD written = 0;
        WriteConsoleW(handle_, wide.data(), static_cast<DWORD>(wide.size()), &written, nullptr);
    }

    HANDLE handle_;
    bool isConsole_ = false;
    std::array<WORD, spdlog::level::n_levels> colors_{};
};
#endif

std::vector<spdlog::sink_ptr> makeSinks(const Settings& settings) {
    // 文件输出始终启用。控制台输出由配置决定，两者使用相同的日志格式。
    std::vector<spdlog::sink_ptr> sinks;
    if (settings.console) {
#ifdef _WIN32
        sinks.push_back(std::make_shared<Utf8ConsoleSink>());
#else
        sinks.push_back(std::make_shared<spdlog::sinks::stdout_color_sink_mt>());
#endif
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
    // 队列满时等待空间，避免覆盖或丢弃消息。
    auto logger = std::make_shared<spdlog::async_logger>(
        "VILog", sinks.begin(), sinks.end(), pool, spdlog::async_overflow_policy::block);
    logger->set_level(level);
    // 后台线程写入 err 或 critical 后立即刷新各输出端。
    logger->flush_on(spdlog::level::err);
    return logger;
}
}

// 管理异步日志实例和配置监视线程。业务线程入队与配置切换共用一把互斥锁。
struct VILogger::Impl {
    explicit Impl(const std::filesystem::path& file)
        : configFile(std::filesystem::absolute(file)) {
        auto contents = readConfig(configFile);
        const auto settings = parseConfig(contents, configFile.parent_path());
        // 单个日志工作线程按入队顺序处理消息。日志实例就绪后才启动配置监视。
        pool = std::make_shared<spdlog::details::thread_pool>(queueCapacity, 1);
        logger = makeLogger(makeSinks(settings), pool, settings.level);
        current = settings;
        applied = contents;
        watcher = std::thread(&Impl::watchConfig, this);
    }

    ~Impl() {
        // 先停止配置监视，随后把刷新请求排到队列尾部。
        // 线程池析构会处理剩余队列并等待日志工作线程退出。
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

        // 先用旧输出端处理完待写消息，再尝试打开新输出端。
        // 若新文件打开失败，复用旧输出端的临时日志实例会继续在新队列上工作。
        logger->flush();
        pool.reset();
        pool = std::move(nextPool);
        logger = std::move(fallback);
        logger = makeLogger(makeSinks(settings), pool, settings.level);
    }

    void watchConfig() {
        std::string previousError;
        for (;;) {
            {
                std::unique_lock lock(mutex);
                // 平时每秒检查一次。销毁实例时可提前唤醒，立即退出等待。
                if (wakeup.wait_for(lock, reloadInterval, [this] { return stopping; })) {
                    return;
                }
            }

            try {
                reloadFromDisk();
                previousError.clear();
            } catch (const std::exception& error) {
                // 相同错误连续出现时只提示一次，避免每秒重复输出。
                if (previousError != error.what()) {
                    std::fprintf(stderr, "VILog: configuration reload failed: %s\n", error.what());
                    previousError = error.what();
                }
            }
        }
    }

    VILogSettings snapshot() const {
        const std::lock_guard lock(configMutex);
        return toPublic(current, configFile.parent_path());
    }

    VILogSettings reloadFromDisk() {
        auto contents = readConfig(configFile);
        const auto next = parseConfig(contents, configFile.parent_path());
        const std::lock_guard lock(configMutex);
        const auto latest = readConfig(configFile);
        if (latest != contents) {
            return toPublic(current, configFile.parent_path());
        }
        if (contents != applied) {
            apply(next);
            current = next;
            applied = std::move(contents);
        }
        return toPublic(current, configFile.parent_path());
    }

    VILogSettings update(const VILogUpdate& changes) {
        const std::lock_guard lock(configMutex);
        Settings next = current;
        if (changes.level) {
            next.level = parseLevel(*changes.level);
        }
        if (changes.console) {
            next.console = *changes.console;
        }
        if (changes.file) {
            if (changes.file->empty() || changes.file->find('\0') != std::string::npos) {
                throw std::invalid_argument("invalid log file path");
            }
            next.file = (configFile.parent_path() / std::filesystem::u8path(changes.file->begin(), changes.file->end())).lexically_normal();
            std::filesystem::create_directories(configFile.parent_path() / "logs");
            const auto root = std::filesystem::weakly_canonical(configFile.parent_path() / "logs");
            const auto resolved = std::filesystem::exists(next.file)
                ? std::filesystem::weakly_canonical(next.file)
                : std::filesystem::weakly_canonical(next.file.parent_path()) / next.file.filename();
            const auto rootText = root.generic_string();
            const auto pathText = resolved.generic_string();
            if (next.file.extension() != ".log" ||
                (pathText != rootText && pathText.rfind(rootText + "/", 0) != 0)) {
                throw std::invalid_argument("invalid log file path");
            }
            next.file = resolved;
        }
        if (changes.directoryRoll) {
            next.directoryRoll = parseDirectoryRoll(*changes.directoryRoll);
        }
        if (changes.maxBytes) {
            next.maxBytes = parseFileSize(*changes.maxBytes);
        }
        if (changes.maxFiles) {
            if (*changes.maxFiles == 0 || *changes.maxFiles > 200000) {
                throw std::invalid_argument("max_files exceeds 200000");
            }
            next.maxFiles = *changes.maxFiles;
        }
        const auto text = formatConfig(next, configFile.parent_path());
        const auto temporary = configFile.string() + ".tmp";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) {
                throw std::runtime_error("cannot write VILog configuration");
            }
            output << text;
            output.flush();
            if (!output) {
                std::filesystem::remove(temporary);
                throw std::runtime_error("cannot write VILog configuration");
            }
        }
        std::error_code error;
        std::filesystem::rename(temporary, configFile, error);
        if (error) {
            std::filesystem::remove(configFile, error);
            error.clear();
            std::filesystem::rename(temporary, configFile, error);
        }
        std::filesystem::remove(temporary);
        if (error) {
            throw std::runtime_error("cannot replace VILog configuration");
        }
        try {
            apply(next);
        } catch (...) {
            throw;
        }
        current = next;
        applied = text;
        return toPublic(current, configFile.parent_path());
    }

    const std::filesystem::path configFile;
    mutable std::mutex mutex;
    mutable std::mutex configMutex;
    std::condition_variable wakeup;
    bool stopping = false;
    Settings current;
    std::string applied;
    // Interned source paths must outlive every async pool, even after a plugin unloads.
    std::unordered_set<std::string> sourceFiles;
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
    // 持锁完成入队，避免热更新中途切换队列。spdlog 复制消息内容，
    // 源文件名指针可能来自即将卸载的插件，由日志器保存稳定副本。
    const std::lock_guard lock(impl_->mutex);
    if (file) file = impl_->sourceFiles.emplace(file).first->c_str();
    impl_->logger->log(spdlog::source_loc{file, line, ""},
                       spdlogLevels[index],
                       spdlog::string_view_t{message.empty() ? "" : message.data(), message.size()});
}

VILogSettings VILogger::settings() const {
    return impl_->snapshot();
}

VILogSettings VILogger::update(const VILogUpdate& changes) {
    return impl_->update(changes);
}

VILogSettings VILogger::reload() {
    return impl_->reloadFromDisk();
}

void VILogger::flush() const {
    const std::lock_guard lock(impl_->mutex);
    impl_->logger->flush();
}
}
