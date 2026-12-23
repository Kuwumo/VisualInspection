// 作者：YJ
// 修改时间：2026-12-18

#include "VITcpTestSupport.h"

#include "VIBase/VIJson.h"
#include <iostream>
#include <string>
#include <vector>

namespace {
const char* commands[] = {
    "system.ping", "system.version", "system.status",
    "project.create", "project.open", "project.list", "project.current", "project.switch",
    "project.rename", "project.save", "project.saveAs", "project.close",
    "project.metadata.list", "project.metadata.get", "project.metadata.set", "project.metadata.remove",
    "task.create", "task.list", "task.get", "task.move", "task.setSelected", "task.remove",
    "task.initialize", "task.release", "task.missingNodes",
    "system.settings", "variable.types", "node.types", "node.create", "node.list", "node.get", "node.rename", "node.move", "node.remove",
    "node.initialize", "node.release", "node.bind", "node.unbind", "node.bindings", "node.config.get", "node.config.set",
    "node.default.get", "node.default.set", "node.default.clear",
    "variable.create", "variable.list", "variable.get", "variable.rename", "variable.setValue",
    "variable.setInitialValue", "variable.reset", "variable.remove",
    "project.run", "task.run", "node.run", "run.status", "run.stop", "run.wait", "run.latest",
    "log.get", "log.update", "log.reload", "log.write"};

void frames() {
    const auto work = makeWork("vi-protocol-frames");
    vi::core::VICore core;
    vi::protocol::VIProtocol protocol(core, nullptr, work);

    const std::string ping = "{\"v\":1,\"id\":\"cn\",\"cmd\":\"system.ping\",\"params\":{}}\n";
    std::string assembled;
    for (char ch : ping) {
        auto replies = protocol.feed(std::string(1, ch));
        if (!replies.empty()) {
            check(replies.size() == 1, "V2 split count");
            assembled = replies.front();
        }
    }
    check(contains(assembled, "\"pong\":true"), "V2 split chinese-safe ping");

    using vi::json::Json;
    check(vi::json::parse(assembled).at("result").at("pong") == true, "pong is boolean");
    for (const auto& invalid : {std::string("\xef\xbb\xbf") + ping, std::string("{}\0{}", 5),
             std::string(R"({"v":1,"id":"esc","cmd":"system.ping","params":{"x":1,"\u0078":2}})")}) {
        auto response = vi::json::parse(call(protocol, invalid));
        check(response.at("error").at("code") == "INVALID_JSON" && response.at("id").is_null(),
              "strict framing and duplicate keys");
    }
    const std::string key = "参数\"\\";
    Json request = {{"v", 1}, {"id", "quote"}, {"cmd", "system.ping"}, {"params", {{key, true}}}};
    auto response = vi::json::parse(call(protocol, request.dump()));
    check(response.at("error").at("details").at("field") == key, "escaped UTF-8 response");

    auto both = protocol.feed(
        "{\"v\":1,\"id\":\"a1\",\"cmd\":\"system.ping\",\"params\":{}}\n"
        "{\"v\":1,\"id\":\"a2\",\"cmd\":\"system.ping\",\"params\":{}}\r\n");
    check(both.size() == 2 && contains(both[0], "\"id\":\"a1\"") && contains(both[1], "\"id\":\"a2\""), "V2 sticky crlf");

    auto badUtf = protocol.feed(std::string("{\"v\":1,\"id\":\"u1\",\"cmd\":\"system.ping\",\"params\":{}}\n")
                                    .replace(10, 1, "\xFF"));
    check(!badUtf.empty() && contains(badUtf.front(), "INVALID_JSON"), "V2 bad utf8");

    check(contains(call(protocol, "{\"v\":1,\"id\":\"dupk\",\"cmd\":\"system.ping\",\"cmd\":\"system.ping\",\"params\":{}}"),
                   "INVALID_JSON"),
          "V2 duplicate key");
    check(contains(call(protocol, "{\"v\":1,\"id\":\"a1\",\"cmd\":\"system.ping\",\"params\":{}}"), "DUPLICATE_ID"),
          "V2 duplicate id");
    check(contains(call(protocol, "{\"v\":2,\"id\":\"ver\",\"cmd\":\"system.ping\",\"params\":{}}"), "UNSUPPORTED_VERSION"),
          "V2 version");
    check(contains(call(protocol, "{\"v\":1,\"id\":\"unk\",\"cmd\":\"no.such\",\"params\":{}}"), "UNKNOWN_COMMAND"),
          "V2 unknown");

    protocol.disconnect();
    auto leftover = protocol.feed("{\"v\":1,\"id\":\"half\",\"cmd\":\"system.");
    check(leftover.empty(), "V2 residual kept");
    protocol.disconnect();
    auto after = protocol.feed("ping\",\"params\":{}}\n");
    check(after.size() == 1 && contains(after.front(), "INVALID_JSON"), "V2 residual dropped");

    std::string deep = "{\"v\":1,\"id\":\"d128\",\"cmd\":\"no.such\",\"params\":";
    for (int i = 0; i < 127; ++i) deep += "{\"n\":";
    deep += "0";
    for (int i = 0; i < 127; ++i) deep += "}";
    deep += "}";
    check(!contains(call(protocol, deep), "INVALID_JSON"), "V2 depth 128 parse");

    std::string tooDeep = "{\"v\":1,\"id\":\"d129\",\"cmd\":\"no.such\",\"params\":";
    for (int i = 0; i < 128; ++i) tooDeep += "{\"n\":";
    tooDeep += "0";
    for (int i = 0; i < 128; ++i) tooDeep += "}";
    tooDeep += "}";
    check(contains(call(protocol, tooDeep), "INVALID_JSON"), "V2 depth 129");

    std::string exact(1048576, 'x');
    auto exactReply = protocol.feed(exact + "\n");
    check(!exactReply.empty() && contains(exactReply.front(), "INVALID_JSON"), "V2 exact 1MiB");
    std::string over(1048577, 'y');
    auto overReply = protocol.feed(over + "\n");
    check(!overReply.empty() && contains(overReply.front(), "FRAME_TOO_LARGE") && protocol.closeRequested(),
          "V2 over 1MiB");

    protocol.disconnect();
    for (int i = 0; i < 65536; ++i) {
        const auto reply = call(protocol, "{\"v\":1,\"id\":\"n" + std::to_string(i) + "\",\"cmd\":\"system.ping\",\"params\":{}}");
        check(contains(reply, "\"pong\":true"), "V2 id accepted");
    }
    const auto exhausted = call(protocol, "{\"v\":1,\"id\":\"n65536\",\"cmd\":\"system.ping\",\"params\":{}}");
    check(contains(exhausted, "RECONNECT_REQUIRED") && protocol.closeRequested(), "V2 id exhausted");

    std::filesystem::remove_all(work);
}

void catalog() {
    const auto work = makeWork("vi-protocol-catalog");
    vi::core::VICore core;
    vi::protocol::VIProtocol protocol(core, nullptr, work);
    check(sizeof(commands) / sizeof(commands[0]) == 63, "V3 command count");
    int index = 0;
    for (const char* cmd : commands) {
        const auto reply = call(protocol, std::string("{\"v\":1,\"id\":\"c") + std::to_string(index++) +
                                             "\",\"cmd\":\"" + cmd + "\",\"params\":{}}");
        check(!contains(reply, "UNKNOWN_COMMAND"), cmd);
        check(contains(reply, "\"ok\":true") || contains(reply, "\"ok\":false"), "V3 envelope");
    }
    check(contains(call(protocol, "{\"v\":1,\"id\":\"extra\",\"cmd\":\"system.ping\",\"params\":{},\"more\":1}"),
                   "INVALID_REQUEST"),
          "V3 extra field");
    check(contains(call(protocol, "{\"v\":1,\"id\":\"miss\",\"cmd\":\"system.ping\"}"), "INVALID_REQUEST"), "V3 missing params");
    check(contains(call(protocol, "[]"), "INVALID_REQUEST"), "V3 array");
    check(contains(call(protocol, "{\"v\":1,\"id\":\"s1\",\"cmd\":\"system.ping\",\"params\":{}}"), "\"pong\":true"),
          "V3 ping example");
    std::filesystem::remove_all(work);
}
}

int main() {
    try {
        frames();
        catalog();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
