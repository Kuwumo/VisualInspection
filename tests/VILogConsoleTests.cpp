// 作者：YJ
// 修改时间：2026-12-18

#include "VILog/VILogger.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {
int failures = 0;

void check(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        ++failures;
    }
}

#ifdef _WIN32
bool stdoutIsConsole()
{
    DWORD mode = 0;
    const HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    return handle != nullptr && handle != INVALID_HANDLE_VALUE && GetConsoleMode(handle, &mode) != 0;
}

// CTest 会重定向标准输出。另起一个不继承管道的控制台进程，日志才会真正写到窗口。
int runOnNewConsole()
{
    wchar_t path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, path, MAX_PATH) == 0) {
        std::cerr << "cannot locate console test executable\n";
        return 1;
    }
    std::wstring command = L"\"" + std::wstring(path) + L"\" --console-child";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE,
                        nullptr, nullptr, &startup, &process)) {
        std::cerr << "cannot start console child process\n";
        return 1;
    }
    const DWORD wait = WaitForSingleObject(process.hProcess, 15000);
    DWORD code = 1;
    if (wait == WAIT_OBJECT_0) {
        GetExitCodeProcess(process.hProcess, &code);
    } else {
        TerminateProcess(process.hProcess, 1);
        std::cerr << "console child process timed out\n";
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(code);
}

std::wstring readConsoleText()
{
    HANDLE handle = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return {};
    }
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(handle, &info) || info.dwSize.X <= 0 || info.dwSize.X > 512) {
        CloseHandle(handle);
        return {};
    }
    short rows = static_cast<short>(info.dwCursorPosition.Y + 1);
    if (rows < 1) {
        rows = 1;
    }
    if (rows > 64) {
        rows = 64;
    }
    std::wstring text;
    for (short y = 0; y < rows; ++y) {
        std::wstring line(static_cast<std::size_t>(info.dwSize.X), L'\0');
        DWORD read = 0;
        COORD origin{0, y};
        ReadConsoleOutputCharacterW(handle, line.data(), static_cast<DWORD>(line.size()), origin, &read);
        line.resize(read);
        while (!line.empty() && line.back() == L' ') {
            line.pop_back();
        }
        text += line;
        text += L'\n';
    }
    CloseHandle(handle);
    return text;
}
#endif
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    const bool consoleChild = argc >= 2 && std::string_view(argv[1]) == "--console-child";
    if (!consoleChild && !stdoutIsConsole()) {
        return runOnNewConsole();
    }
    check(stdoutIsConsole(), "stdout should be a Windows console");
    const UINT previousCp = GetConsoleOutputCP();
    // 用 936 模拟中文 Windows 默认控制台，确认输出不依赖事先切到 UTF-8 代码页。
    SetConsoleOutputCP(936);
#else
    (void)argc;
    (void)argv;
#endif

    const auto root = std::filesystem::temp_directory_path() / "vilog-console-tests";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root / "logs");
    {
        std::ofstream config(root / "vilog.conf", std::ios::binary);
        config << "level=info\nconsole=true\nfile=logs/visualinspection.log\n"
                  "directory_roll=off\nmax_bytes=5M\nmax_files=3\n";
    }

    {
        vi::log::VILogger logger(root / "vilog.conf");
        VI_LOG_INFO(logger, "检测服务开始启动");
        {
            std::string source = "plugin/TransientNode.cpp";
            logger.write(vi::log::Level::info, "plugin trace", source.c_str(), 73);
        }
        logger.flush();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

#ifdef _WIN32
    const std::wstring console = readConsoleText();
    check(console.find(L"检测服务开始启动") != std::wstring::npos,
          "console log should keep Chinese under code page 936");
    SetConsoleOutputCP(previousCp);
#endif

    std::string fileText;
    {
        // 先关掉文件再删临时目录。Windows 上仍打开的日志文件会让 remove_all 失败。
        std::ifstream log(root / "logs" / "visualinspection.log", std::ios::binary);
        fileText.assign(std::istreambuf_iterator<char>(log), std::istreambuf_iterator<char>());
    }
    check(fileText.find("检测服务开始启动") != std::string::npos, "file log should keep UTF-8 Chinese");
    check(fileText.find("TransientNode.cpp:73") != std::string::npos, "Keep temporary source name");

    std::filesystem::remove_all(root, error);
    return failures == 0 ? 0 : 1;
}
