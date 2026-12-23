// 作者：YJ
// 修改时间：2026-12-18

#pragma once

#include "VIBase/VINode.h"
#include "VIBase/VIVariant.h"
#include "VICore/VICore.h"
#include "VIProtocol/VIProtocol.h"

#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>

inline void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

inline std::string call(vi::protocol::VIProtocol& protocol, const std::string& request) {
    const auto payload = !request.empty() && request.back() == '\n' ? request : request + "\n";
    auto replies = protocol.feed(payload);
    check(replies.size() == 1, "expected one reply");
    return replies.front();
}

inline std::string waitReply(vi::protocol::VIProtocol& protocol, const std::string& request) {
    const auto payload = !request.empty() && request.back() == '\n' ? request : request + "\n";
    auto replies = protocol.feed(payload);
    for (int i = 0; i < 200 && replies.empty(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        replies = protocol.poll();
    }
    check(replies.size() == 1, "expected delayed reply");
    return replies.front();
}

inline bool contains(const std::string& text, const char* part) {
    return text.find(part) != std::string::npos;
}

class ProbeNode : public vi::core::VINode {
public:
    void initialize() override {}
    void preProcess() override {}
    void run() override {
        auto* input = getInput(0);
        auto* output = getOutput(0);
        if (input && output && input->type() == vi::core::VITypeId::Int32 &&
            output->type() == vi::core::VITypeId::Bool) {
            static_cast<vi::core::VIBasicVariant<bool>*>(output)->value =
                static_cast<const vi::core::VIBasicVariant<std::int32_t>*>(input)->value > 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    void stop() override {}
    void postProcess() override {}
    void release() override {}
};

inline vi::core::VINode* createProbe() { return new ProbeNode; }
inline void destroyProbe(vi::core::VINode* node) { delete node; }

inline std::filesystem::path makeWork(const char* name) {
    const auto work = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work / "projects");
    std::filesystem::create_directories(work / "logs");
    return work;
}
