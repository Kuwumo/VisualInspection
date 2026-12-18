// 作者：YJ
// 修改时间：2026-12-18

#pragma once

#include "vipprotocol_export.h"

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
class VIPPROTOCOL_EXPORT VIProtocol {
public:
    VIProtocol(vi::core::VICore& core, vi::log::VILogger* logger, std::filesystem::path workDirectory);
    ~VIProtocol();
    VIProtocol(const VIProtocol&) = delete;
    VIProtocol& operator=(const VIProtocol&) = delete;

    std::vector<std::string> feed(std::string_view bytes);
    std::vector<std::string> poll();
    std::string busyReply() const;
    void disconnect();
    bool closeRequested() const noexcept;

private:
    struct Impl;
    Impl* impl_;
};
}
