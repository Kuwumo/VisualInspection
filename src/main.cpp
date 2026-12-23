// 作者：YJ
// 修改时间：2026-12-18

#include <atomic>
#include <memory>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include <chrono>
#include <csignal>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

#ifdef VISUALINSPECTION_BUILD_VICORE
#include "VICore/VICore.h"
#include "VIProtocol/VIProtocol.h"
#endif

#ifdef VISUALINSPECTION_BUILD_VILOG
#include "VILog/VILogger.h"
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using Socket = SOCKET;
constexpr Socket invalidSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using Socket = int;
constexpr Socket invalidSocket = -1;
#endif

namespace {
std::atomic<bool> running{true};

void requestStop(int) {
    running = false;
}

#ifdef _WIN32
BOOL WINAPI onConsoleCtrl(DWORD) {
    running = false;
    return TRUE;
}
#endif

void closeSocket(Socket socket) {
#ifdef _WIN32
    closesocket(socket);
#else
    close(socket);
#endif
}

// send 可能只接受部分字节。部分发送成功后仍需继续发送余下内容，直到整条回复写完。
bool sendAll(Socket socket, const std::string& text) {
    std::size_t sent = 0;
    while (sent < text.size()) {
        const int wrote = send(socket, text.data() + sent, static_cast<int>(text.size() - sent), 0);
        if (wrote <= 0) {
            return false;
        }
        sent += static_cast<std::size_t>(wrote);
    }
    return true;
}
}

int main() {
#ifndef VISUALINSPECTION_BUILD_VICORE
    return 0;
#else
    try {
#ifdef _WIN32
        // 标准错误流里的中文按 UTF-8 写出。控制台默认代码页常见为 936，不切换会显示成乱码。
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleCP(CP_UTF8);
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
            std::cerr << "无法初始化网络\n";
            return 1;
        }
#endif
        std::signal(SIGINT, requestStop);
        std::signal(SIGTERM, requestStop);
#ifndef _WIN32
        std::signal(SIGPIPE, SIG_IGN);
#endif
#ifdef _WIN32
        SetConsoleCtrlHandler(onConsoleCtrl, TRUE);
#endif
        const auto work = std::filesystem::current_path();
#ifdef _WIN32
        std::wstring executable(32768, L'\0');
        const auto length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (!length || length >= executable.size()) throw std::runtime_error("无法定位程序目录");
        executable.resize(length);
#elif defined(__APPLE__)
        uint32_t length = 0;
        _NSGetExecutablePath(nullptr, &length);
        std::string executable(length, '\0');
        if (_NSGetExecutablePath(executable.data(), &length)) throw std::runtime_error("无法定位程序目录");
        executable = std::filesystem::canonical(executable.c_str()).string();
#else
        const auto executable = std::filesystem::read_symlink("/proc/self/exe");
#endif
        vi::log::VILogger* logger = nullptr;
#ifdef VISUALINSPECTION_BUILD_VILOG
        std::unique_ptr<vi::log::VILogger> ownedLogger;
#endif
        vi::core::VICore core;
        const auto directory = std::filesystem::path(executable).parent_path();
        auto config = directory / "software.viconf";
        // Only a missing file permits fallback. Broken links and invalid databases are errors.
        if (std::filesystem::symlink_status(config).type() == std::filesystem::file_type::not_found) {
            const auto legacy = directory / "toolbox.viconf";
            if (!std::filesystem::exists(legacy))
                throw std::runtime_error("Missing software.viconf and toolbox.viconf in " + directory.u8string());
            config = legacy;
        }
        core.loadSoftwareConfig(config);
        std::clog << "Software configuration: " << config.u8string() << std::endl;
        const auto settings = core.settings();
        std::filesystem::create_directories(work / std::filesystem::u8path(settings.projectDirectory));
#ifdef VISUALINSPECTION_BUILD_VILOG
        if (settings.logEnabled) {
            std::filesystem::create_directories(work / "logs");
            ownedLogger = std::make_unique<vi::log::VILogger>(work / std::filesystem::u8path(settings.logConfig));
            logger = ownedLogger.get();
            core.setLogger(logger);
            VI_LOG_INFO(*logger, "检测服务开始启动");
        }
#endif
        const auto endpoint = settings.listenHost + ":" + std::to_string(settings.listenPort);
        vi::protocol::VIProtocol protocol(core, logger, work);

        Socket listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == invalidSocket) {
            throw std::runtime_error("无法创建监听套接字");
        }
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(settings.listenPort);
        inet_pton(AF_INET, settings.listenHost.c_str(), &address.sin_addr);
#ifdef _WIN32
        const int exclusive = 1;
        setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
#else
        const int reuse = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
#endif
        if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(listener, 1) != 0) {
            closeSocket(listener);
            throw std::runtime_error("无法监听 " + endpoint);
        }
#ifdef VISUALINSPECTION_BUILD_VILOG
        if (logger) VI_LOG_INFO(*logger, "已监听 " + endpoint);
        if (logger) logger->flush();
#endif

        Socket client = invalidSocket;
        const auto disconnectClient = [&] {
            closeSocket(client);
            client = invalidSocket;
            protocol.disconnect();
        };
        while (running) {
            fd_set reads;
            FD_ZERO(&reads);
            FD_SET(listener, &reads);
            Socket maxSocket = listener;
            if (client != invalidSocket) {
                FD_SET(client, &reads);
                if (client > maxSocket) {
                    maxSocket = client;
                }
            }
            timeval timeout{0, 20000};
            const int ready = select(static_cast<int>(maxSocket + 1), &reads, nullptr, nullptr, &timeout);
            if (ready < 0) {
                continue;
            }
            if (FD_ISSET(listener, &reads)) {
                Socket incoming = accept(listener, nullptr, nullptr);
                if (incoming != invalidSocket) {
                    if (client != invalidSocket) {
                        // 额外连接只收到忙碌提示，不向当前会话的解析缓冲区写入任何数据。
                        sendAll(incoming, protocol.busyReply());
                        closeSocket(incoming);
#ifdef VISUALINSPECTION_BUILD_VILOG
                        if (logger) VI_LOG_WARN(*logger, "拒绝第二个控制连接");
#endif
                    } else {
                        client = incoming;
                        protocol.disconnect();
#ifdef VISUALINSPECTION_BUILD_VILOG
                        if (logger) VI_LOG_INFO(*logger, "控制连接已建立");
#endif
                    }
                }
            }
            if (client != invalidSocket && FD_ISSET(client, &reads)) {
                char chunk[4096];
                const int received = recv(client, chunk, sizeof(chunk), 0);
                if (received <= 0) {
                    disconnectClient();
#ifdef VISUALINSPECTION_BUILD_VILOG
                    if (logger) VI_LOG_INFO(*logger, "控制连接已断开");
#endif
                } else {
                    // 按 recv 返回的实际字节数交给协议层，半帧可能没有回复，多帧可能一次产生多条回复。
                    for (const auto& reply : protocol.feed(std::string_view(chunk, static_cast<std::size_t>(received)))) {
                        if (!sendAll(client, reply)) {
                            disconnectClient();
                            break;
                        }
                    }
                    if (client != invalidSocket && protocol.closeRequested()) {
                        disconnectClient();
                    }
                }
            }
            if (client != invalidSocket) {
                // 等待中的请求可能在客户端不再发送数据时完成，因此轮询放在接收分支之外。
                for (const auto& reply : protocol.poll()) {
                    if (!sendAll(client, reply)) {
                        disconnectClient();
                        break;
                    }
                }
            }
        }

        if (client != invalidSocket) {
            closeSocket(client);
        }
        closeSocket(listener);
        core.shutdown();
        for (const auto& project : core.listProjects()) {
            core.switchProject(project.projectId);
            const auto view = core.currentProject();
            if (view && view->dirty && *view->dirty) {
                std::cerr << "工程有未保存修改: " << view->name << '\n';
#ifdef VISUALINSPECTION_BUILD_VILOG
                if (logger) VI_LOG_WARN(*logger, "关闭时仍有未保存修改");
#endif
            }
        }
#ifdef VISUALINSPECTION_BUILD_VILOG
        if (logger) VI_LOG_INFO(*logger, "检测服务已退出");
        if (logger) logger->flush();
#endif
#ifdef _WIN32
        WSACleanup();
#endif
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
#endif
}
