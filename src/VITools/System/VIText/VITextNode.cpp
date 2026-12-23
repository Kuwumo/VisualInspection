#include "VITextConfig.h"
#include "VIBase/VIPluginAPI.h"
#include <atomic>
#include <array>
#include <filesystem>
#include <mutex>
#define NOMINMAX
#include <windows.h>

namespace vi::text {
namespace fs = std::filesystem;
using namespace vi::core;
namespace {
[[noreturn]] void ioError(int code, const char* stage, DWORD error = GetLastError()) {
    throw Failure(code, std::string(stage) + " (Win32 " + std::to_string(error) + ")");
}

void validateUtf8(const std::string& text, int code) {
    if (text.size() > INT_MAX || (!text.empty() && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        text.data(), static_cast<int>(text.size()), nullptr, 0))) throw Failure(code, "Invalid UTF-8");
}

// 相对路径以工程目录为基准。这里仅做词法规范化，不解析符号链接，绝对路径可直接指定。
fs::path resolve(const std::string& name, const std::string& directory) {
    validateUtf8(name, 1002);
    if (name.empty() || name.find('\0') != name.npos) throw Failure(1002, "Empty or invalid file path");
    auto path = fs::u8path(name);
    if (!path.has_filename() || path.filename() == "." || path.filename() == "..")
        throw Failure(1002, "Expected a file name");
    if (!path.is_absolute()) {
        if (directory.empty()) throw Failure(1002, "请先保存工程或提供绝对文件路径");
        if (path.has_root_path() || *path.lexically_normal().begin() == "..")
            throw Failure(1002, "Invalid relative file path");
        path = fs::u8path(directory) / path;
    }
    path = path.lexically_normal();
    if (!_wcsicmp(path.extension().c_str(), L".vipro") || !_wcsicmp(path.extension().c_str(), L".viconf"))
        throw Failure(1002, "Cannot write text into a project or software configuration database");
    return path;
}

void checkStop(const std::atomic<bool>& stop) {
    if (stop.load()) throw Failure(1010, "Write cancelled");
}

// 持有写入句柄和待提交的临时文件。异常或取消时先关闭句柄，再尝试清理临时文件。
struct File {
    HANDLE handle = INVALID_HANDLE_VALUE;
    fs::path temporary;
    ~File() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        if (!temporary.empty()) DeleteFileW(temporary.c_str());
    }
};

void writeRecord(const fs::path& path, const Config& config, const std::string& data,
                 const std::atomic<bool>& stop, std::uint64_t& written) {
    // 同一 DLL 的实例共用固定数量的锁。路径散列冲突只会使不同文件的写入串行执行。
    static std::array<std::mutex, 128> locks;
    auto key = path.wstring();
    CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
    std::lock_guard<std::mutex> lock(locks[std::hash<std::wstring>{}(key) % locks.size()]);
    // 等锁期间也可能收到停止请求，获得锁后再次检查，尽量避免取消后仍创建目录或文件。
    checkStop(stop);
    std::error_code ec;
    if (!fs::is_directory(path.parent_path(), ec)) {
        if (!config.createDirectory || !config.createFile)
            throw Failure(1003, "Parent directory does not exist");
        fs::create_directories(path.parent_path(), ec);
        if (ec) ioError(1003, "Create directory", ec.value());
    }
    File file;
    if (config.append) {
        file.handle = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                                  config.createFile ? OPEN_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    } else {
        if (!config.createFile && !fs::is_regular_file(path, ec)) throw Failure(1004, "Target file missing");
        // 覆盖模式先在目标目录独占创建临时文件。名称冲突时换用下一个序号，不截断已有文件。
        static std::atomic<unsigned long long> sequence{0};
        for (int i = 0; i < 32; ++i) {
            auto tmp = path;
            tmp += L".vi-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++sequence) + L".tmp";
            file.handle = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file.handle != INVALID_HANDLE_VALUE) {
                file.temporary = std::move(tmp);
                break;
            }
            if (GetLastError() != ERROR_FILE_EXISTS) break;
        }
    }
    if (file.handle == INVALID_HANDLE_VALUE) ioError(1004, "Open file");
    checkStop(stop);
    DWORD count = 0;
    if (!WriteFile(file.handle, data.data(), static_cast<DWORD>(data.size()), &count, nullptr))
        ioError(1005, "Write file");
    // 追加直接修改目标，短写或刷新失败时仍可能已有字节落入文件，保留实际写入量供诊断。
    if (config.append) written = count;
    if (count != data.size()) throw Failure(1005, "Incomplete record");
    if (!FlushFileBuffers(file.handle)) ioError(1005, "Flush file");
    const auto closed = CloseHandle(file.handle);
    file.handle = INVALID_HANDLE_VALUE;
    if (!closed) ioError(1005, "Close file");
    if (!config.append) {
        // 覆盖模式直到替换成功才计入写入量。
        // 禁止创建时用 ReplaceFileW 要求目标仍然存在。
        checkStop(stop);
        const BOOL replaced = config.createFile
            ? MoveFileExW(file.temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)
            : ReplaceFileW(path.c_str(), file.temporary.c_str(), nullptr, 0, nullptr, nullptr);
        if (!replaced) ioError(1005, "Replace file");
        file.temporary.clear();
        written = count;
    }
}
}

class VITextNode final : public VINode {
    Config config;
    bool slots = false;
    std::atomic<bool> stopped{false};
    std::string path, text;
    std::uint64_t written = 0;

    // 成功和失败共用六个输出槽，依次为成功标志、正文、目标路径、字节数、错误码和诊断信息。
    void publish(int code, const std::string& message) {
        if (auto* v = dynamic_cast<VIBasicVariant<bool>*>(getOutput(0))) v->value = code == 0;
        if (auto* v = dynamic_cast<VIStringVariant*>(getOutput(1))) v->setValue(text);
        if (auto* v = dynamic_cast<VIStringVariant*>(getOutput(2))) v->setValue(path);
        if (auto* v = dynamic_cast<VIBasicVariant<std::uint64_t>*>(getOutput(3))) v->value = written;
        if (auto* v = dynamic_cast<VIBasicVariant<std::int32_t>*>(getOutput(4))) v->value = code;
        if (auto* v = dynamic_cast<VIStringVariant*>(getOutput(5))) v->setValue(message);
    }

    template<typename T>
    T option(unsigned index, T fallback) const {
        auto* input = getInput(index);
        if (!input || input->type() == VITypeId::Unknown) return fallback;
        auto* typed = dynamic_cast<const VIBasicVariant<T>*>(input);
        if (!typed) throw Failure(1008, "Invalid type at input " + std::to_string(index));
        if constexpr (std::is_same_v<T, std::string>) return std::string(typed->value());
        else return typed->value;
    }

    // 每轮重新读取选项，允许绑定的变量在两次执行之间改变。
    // 250～255 号槽不参与此模式的数据拼接。
    Config options() const {
        Config current;
        current.path = config.path;
        current.separator = option<std::string>(250, config.separator);
        current.append = option(251, true);
        current.createDirectory = option(253, true);
        current.createFile = option(254, true);
        const auto line = option<std::string>(255, "CRLF");
        if (line != "LF" && line != "CRLF") throw Failure(1001, "Input 255: expected CRLF or LF");
        if (option(252, true)) current.newline = line == "LF" ? "\n" : "\r\n";
        return current;
    }

public:
    void initialize() override {
        if (!getNodeArg()) throw Failure(1001, "Missing node arguments");
        config = parseConfig(getNodeArg()->config);
        // 仅非旧版输入且配置原文恰为 "{}" 时使用选项槽。
        // 有空白的 JSON 空对象也会走配置模式。
        slots = !getNodeArg()->legacyInputs && getNodeArg()->config == "{}";
    }
    void preProcess() override {
        stopped = false;
        path.clear();
        text.clear();
        written = 0;
    }
    void run() override try {
        checkStop(stopped);
        Config settings;
        if (slots) settings = options();
        const auto& current = slots ? settings : config;
        std::string result;
        bool first = true;
        // 按是否已经输出过字段决定分隔符。
        // 空字符串同样占一列，不能用 result.empty() 判断。
        auto append = [&](const Item& item, const VIVariant* value) {
            checkStop(stopped);
            if (!first) result += current.separator;
            first = false;
            result += item.prefix + format(item, value) + item.suffix;
        };
        if (!config.explicitItems) {
            Item item;
            item.trueText = "true";
            item.falseText = "false";
            // 自动模式跳过未绑定且没有有效默认值的槽位。配置模式可将 250～255 号槽也作为数据。
            for (unsigned i = 1; i <= (slots ? 249u : 255u); ++i) {
                auto* value = getInput(i);
                if (!value || value->type() == VITypeId::Unknown) continue;
                item.input = i;
                item.name = "Input " + std::to_string(i);
                append(item, value);
            }
        } else {
            // 按配置顺序输出，允许多次引用同一输入，并为每次引用指定不同格式。
            for (const auto& item : config.items) append(item, item.input ? getInput(item.input) : nullptr);
        }
        if (first) throw Failure(1001, "请绑定至少一个数据槽位或填写默认值");
        validateUtf8(result, 1007);
        text = std::move(result);
        // 0 号槽优先于配置路径。输出正文不含自动补的行尾，实际写入字节数包含行尾。
        const auto target = resolve(option<std::string>(0, current.path), getNodeArg()->projectDirectory);
        path = target.u8string();
        writeRecord(target, current, text + current.newline, stopped, written);
        publish(0, {});
    } catch (const Failure& e) {
        publish(e.code, e.what());
        // 取消通过输出码 1010 告知调用方，其他错误继续抛出，让任务层记录执行失败。
        if (e.code != 1010) throw;
    } catch (const std::exception& e) {
        publish(1005, e.what());
        throw;
    }
    void stop() override { stopped = true; }
    void postProcess() override {}
    void release() override { config = {}; }
};
}

VI_EXPORT_NODE(vi::text::VITextNode)
