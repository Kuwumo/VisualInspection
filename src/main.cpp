// 作者：YJ
// 修改时间：2026-12-18

#include <atomic>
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
#ifdef _WIN32
        SetConsoleCtrlHandler(onConsoleCtrl, TRUE);
#endif
        const auto work = std::filesystem::current_path();
        std::filesystem::create_directories(work / "projects");
        std::filesystem::create_directories(work / "logs");

        vi::log::VILogger* logger = nullptr;
#ifdef VISUALINSPECTION_BUILD_VILOG
        vi::log::VILogger ownedLogger(work / "vilog.conf");
        logger = &ownedLogger;
        VI_LOG_INFO(*logger, "检测服务开始启动");
#endif
        vi::core::VICore core(logger);
        vi::protocol::VIProtocol protocol(core, logger, work);

        Socket listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == invalidSocket) {
            throw std::runtime_error("无法创建监听套接字");
        }
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(7777);
        inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
#ifdef _WIN32
        const int exclusive = 1;
        setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
#else
        const int reuse = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
#endif
        if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(listener, 1) != 0) {
            closeSocket(listener);
            throw std::runtime_error("无法监听 127.0.0.1:7777");
        }
#ifdef VISUALINSPECTION_BUILD_VILOG
        VI_LOG_INFO(*logger, "已监听 127.0.0.1:7777");
        logger->flush();
#endif

        Socket client = invalidSocket;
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
                        sendAll(incoming, protocol.busyReply());
                        closeSocket(incoming);
#ifdef VISUALINSPECTION_BUILD_VILOG
                        VI_LOG_WARN(*logger, "拒绝第二个控制连接");
#endif
                    } else {
                        client = incoming;
                        protocol.disconnect();
#ifdef VISUALINSPECTION_BUILD_VILOG
                        VI_LOG_INFO(*logger, "控制连接已建立");
#endif
                    }
                }
            }
            if (client != invalidSocket && FD_ISSET(client, &reads)) {
                char chunk[4096];
                const int received = recv(client, chunk, sizeof(chunk), 0);
                if (received <= 0) {
                    closeSocket(client);
                    client = invalidSocket;
                    protocol.disconnect();
#ifdef VISUALINSPECTION_BUILD_VILOG
                    VI_LOG_INFO(*logger, "控制连接已断开");
#endif
                } else {
                    for (const auto& reply : protocol.feed(std::string_view(chunk, static_cast<std::size_t>(received)))) {
                        if (!sendAll(client, reply)) {
                            break;
                        }
                    }
                    if (protocol.closeRequested()) {
                        closeSocket(client);
                        client = invalidSocket;
                        protocol.disconnect();
                    }
                }
            }
            if (client != invalidSocket) {
                for (const auto& reply : protocol.poll()) {
                    sendAll(client, reply);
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
                VI_LOG_WARN(*logger, "关闭时仍有未保存修改");
#endif
            }
        }
#ifdef VISUALINSPECTION_BUILD_VILOG
        VI_LOG_INFO(*logger, "检测服务已退出");
        logger->flush();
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
