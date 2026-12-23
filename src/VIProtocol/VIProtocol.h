// 作者：YJ
// 修改时间：2026-12-18

#pragma once

#include "viprotocol_export.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace vi::core {
class VICore;
}
namespace vi::log {
class VILogger;
}

namespace vi::protocol {
// 解析 TCP 字节流并调用 VICore。不监听端口，回复由调用方写回连接。
class VIPROTOCOL_EXPORT VIProtocol {
public:
    // core 和可选的 logger 由宿主管理，使用协议对象期间需保持有效。
    // 工作目录用于解析工程和日志路径。
    VIProtocol(vi::core::VICore& core, vi::log::VILogger* logger, std::filesystem::path workDirectory);
    ~VIProtocol();
    VIProtocol(const VIProtocol&) = delete;
    VIProtocol& operator=(const VIProtocol&) = delete;

    // 按连接顺序传入任意长度的 TCP 数据。
    // 返回零到多条已带换行符的即时回复，半帧留待下次拼接。
    std::vector<std::string> feed(std::string_view bytes);
    // 即使没有新数据也要定期调用，才能在运行结束或等待超时时发出 run.wait 的延迟回复。
    std::vector<std::string> poll();
    // 为额外连接生成不带请求编号的拒绝回复，不改变当前控制连接的状态。
    std::string busyReply() const;
    // 清除本次会话的残帧、编号和等待请求，保留核心中的工程和运行状态。
    void disconnect();
    // 为真时宿主应在发送本批回复后关闭连接，并调用 disconnect 重置会话。
    bool closeRequested() const noexcept;

private:
    struct Impl;
    Impl* impl_;
};
}
