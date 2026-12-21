// 作者：YJ
// 修改时间：2026-12-18

#include "ToolboxFixture.h"

#ifdef VISUALINSPECTION_HAS_VILOG
#include "VILog/VILogger.h"
#endif

#include <fstream>
#include <iostream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif

namespace {
#ifdef _WIN32
std::string tcpExchange(const std::string& request) {
    SOCKET socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    check(socketHandle != INVALID_SOCKET, "socket");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(7777);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    check(connect(socketHandle, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "connect 7777");
    const auto payload = request.back() == '\n' ? request : request + "\n";
    send(socketHandle, payload.data(), static_cast<int>(payload.size()), 0);
    std::string reply;
    char buffer[1024];
    for (int i = 0; i < 100 && reply.find('\n') == std::string::npos; ++i) {
        const int received = recv(socketHandle, buffer, sizeof(buffer), 0);
        if (received > 0) {
            reply.append(buffer, static_cast<std::size_t>(received));
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    closesocket(socketHandle);
    return reply;
}

bool portOpen() {
    SOCKET socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(7777);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    const bool open = connect(socketHandle, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
    closesocket(socketHandle);
    return open;
}

PROCESS_INFORMATION startServer(const std::filesystem::path& work,
                                const std::filesystem::path& executable = VISUALINSPECTION_EXE) {
    std::filesystem::create_directories(work / "projects");
    std::filesystem::create_directories(work / "logs");
#ifdef VISUALINSPECTION_VILOG_CONF
    std::filesystem::copy_file(VISUALINSPECTION_VILOG_CONF, work / "vilog.conf",
                               std::filesystem::copy_options::overwrite_existing);
#endif
    STARTUPINFOW info{};
    info.cb = sizeof(info);
    PROCESS_INFORMATION process{};
    std::wstring exe = executable.wstring();
    std::wstring cmd = L"\"" + exe + L"\"";
    std::wstring directory = work.wstring();
    check(CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                         directory.c_str(), &info, &process) != 0,
          "start server");
    for (int i = 0; i < 100 && !portOpen(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    check(portOpen(), "server listen");
    return process;
}

void stopServer(PROCESS_INFORMATION& process) {
    TerminateProcess(process.hProcess, 0);
    WaitForSingleObject(process.hProcess, 5000);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    for (int i = 0; i < 50 && portOpen(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}
#endif

void startup() {
#ifdef _WIN32
    check(!portOpen(), "V1 port must be free");
    const auto work = makeWork("vi-service-startup");
    // Use an isolated deployment so the installed toolbox stays untouched.
    const std::filesystem::path original = VISUALINSPECTION_EXE;
    const auto executable = work / original.filename();
    std::filesystem::copy_file(original, executable);
    for (const auto& file : std::filesystem::directory_iterator(original.parent_path()))
        if (file.path().extension() == ".dll")
            std::filesystem::copy_file(file.path(), work / file.path().filename());
    const auto catalog = work / "toolbox.viconf";
    std::filesystem::copy_file(DEFAULT_TOOLBOX, catalog);
    const auto textDll = std::filesystem::path("Tools/System/VIText.dll");
    std::filesystem::create_directories((work / textDll).parent_path());
    std::filesystem::copy_file(original.parent_path() / textDll, work / textDll);
    auto process = startServer(work, executable);
    check(contains(tcpExchange("{\"v\":1,\"id\":\"s1\",\"cmd\":\"system.ping\",\"params\":{}}"), "\"pong\":true"), "V1 ping");
    try {
        for (const auto* request : {
            R"({"v":1,"id":"a","cmd":"project.create","params":{"name":"text"}})",
            R"({"v":1,"id":"b","cmd":"task.create","params":{"projectId":"1","taskId":"t"}})",
            R"({"v":1,"id":"c","cmd":"node.create","params":{"projectId":"1","taskId":"t","nodeId":"n","typeKey":"System.Text"}})",
            R"({"v":1,"id":"d","cmd":"node.default.set","params":{"projectId":"1","taskId":"t","nodeId":"n","slot":1,"type":"String","value":"default"}})",
            R"({"v":1,"id":"e","cmd":"variable.create","params":{"projectId":"1","scope":"project","name":"width","type":"Int32","value":42}})",
            R"({"v":1,"id":"f","cmd":"node.bind","params":{"projectId":"1","taskId":"t","nodeId":"n","direction":"input","slot":1,"variable":{"scope":"project","variableId":"1"}}})",
            R"({"v":1,"id":"g","cmd":"project.saveAs","params":{"projectId":"1","path":"text.vipro"}})",
            R"({"v":1,"id":"h","cmd":"task.run","params":{"projectId":"1","taskId":"t","mode":"once"}})"}) {
            auto reply = tcpExchange(request);
            check(contains(reply, "\"ok\":true"), reply.c_str());
        }
        check(contains(tcpExchange(R"({"v":1,"id":"i","cmd":"run.wait","params":{"runId":"1","timeoutMs":3000}})"),
                       "succeeded"), "text TCP run");
        std::ifstream result(work / "projects/Output/result.txt", std::ios::binary);
        check(std::string(std::istreambuf_iterator<char>(result), {}) == "42\r\n", "text TCP output");
    } catch (...) {
        stopServer(process);
        throw;
    }

    SOCKET first = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(7777);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    check(connect(first, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "V1 first");
    const auto busy = tcpExchange("{\"v\":1,\"id\":\"s2\",\"cmd\":\"system.ping\",\"params\":{}}");
    check(contains(busy, "SERVER_BUSY"), "V1 second connection");
    closesocket(first);

    STARTUPINFOW info{};
    info.cb = sizeof(info);
    PROCESS_INFORMATION second{};
    std::wstring exe = std::filesystem::path(VISUALINSPECTION_EXE).wstring();
    std::wstring cmd = L"\"" + exe + L"\"";
    std::wstring directory = work.wstring();
    check(CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                         directory.c_str(), &info, &second) != 0,
          "V1 second process");
    check(WaitForSingleObject(second.hProcess, 5000) == WAIT_OBJECT_0, "V1 port conflict exits");
    DWORD code = 0;
    GetExitCodeProcess(second.hProcess, &code);
    check(code != 0, "V1 port conflict status");
    CloseHandle(second.hThread);
    CloseHandle(second.hProcess);

    stopServer(process);
    check(!portOpen(), "V1 port released");
    const auto plugin = std::filesystem::path("Tools/Tests/VIPluginProbe.dll");
    std::filesystem::create_directories((work / plugin).parent_path());
    std::filesystem::copy_file(original.parent_path() / plugin, work / plugin);
    std::filesystem::copy_file(fixture(work, "UPDATE nodes SET library='Tests/VIPluginProbe.dll' WHERE type_key='probe'"),
                               catalog, std::filesystem::copy_options::overwrite_existing);
    auto again = startServer(work, executable);
    try {
        check(contains(tcpExchange(R"({"v":1,"id":"s3","cmd":"system.ping","params":{}})"), "\"pong\":true"), "V1 port reuse");
        check(contains(tcpExchange(R"({"v":1,"id":"p0","cmd":"node.types","params":{}})"), "probe"), "plugin catalog");
        check(contains(tcpExchange(R"({"v":1,"id":"p1","cmd":"project.create","params":{"name":"demo"}})"), "\"ok\":true"), "plugin project");
        check(contains(tcpExchange(R"({"v":1,"id":"p2","cmd":"task.create","params":{"projectId":"1","taskId":"t"}})"), "\"ok\":true"), "plugin task");
        check(contains(tcpExchange(R"({"v":1,"id":"p3","cmd":"node.create","params":{"projectId":"1","taskId":"t","nodeId":"n","typeKey":"probe","name":"test"}})"), "\"ok\":true"), "plugin node");
        check(contains(tcpExchange(R"({"v":1,"id":"p4","cmd":"task.run","params":{"projectId":"1","taskId":"t","mode":"once"}})"), "runId"), "plugin run");
        check(contains(tcpExchange(R"({"v":1,"id":"p5","cmd":"run.wait","params":{"runId":"1","timeoutMs":3000}})"), "\"state\":\"succeeded\""), "plugin completion");
    } catch (...) {
        stopServer(again);
        throw;
    }
    stopServer(again);
    std::filesystem::remove_all(work);
#endif
}

void runtime() {
    const auto work = makeWork("vi-service-runtime");
    {
    vi::core::VICore core;
    core.loadToolbox(fixture(work));
    core.registerNodeType("probe", &createProbe, &destroyProbe);
#ifdef VISUALINSPECTION_HAS_VILOG
    std::filesystem::copy_file(VISUALINSPECTION_VILOG_CONF, work / "vilog.conf",
                               std::filesystem::copy_options::overwrite_existing);
    vi::log::VILogger logger(work / "vilog.conf");
    vi::protocol::VIProtocol protocol(core, &logger, work);
#else
    vi::protocol::VIProtocol protocol(core, nullptr, work);
#endif

    check(contains(call(protocol, R"({"v":1,"id":"p1","cmd":"project.create","params":{"name":"cap"}})"), "\"projectId\":\"1\""),
          "V4 create");
    check(contains(call(protocol, R"({"v":1,"id":"p2","cmd":"project.create","params":{"name":"line"}})"), "\"projectId\":\"2\""),
          "V4 second");
    check(contains(call(protocol, R"({"v":1,"id":"p3","cmd":"project.switch","params":{"projectId":"1"}})"), "\"projectId\":\"1\""),
          "V4 switch");
    check(contains(call(protocol, R"({"v":1,"id":"p4","cmd":"project.list","params":{}})"), "\"name\":\"cap\""), "V4 list");
    check(contains(call(protocol, R"({"v":1,"id":"m1","cmd":"project.metadata.set","params":{"projectId":"1","key":"author","value":{"text":"qa"}}})"),
                   "\"ok\":true"),
          "V4 metadata text");
    check(contains(call(protocol, R"({"v":1,"id":"m2","cmd":"project.metadata.set","params":{"projectId":"1","key":"preview","value":{"base64":"AQI="}}})"),
                   "\"ok\":true"),
          "V4 metadata binary");
    check(contains(call(protocol, R"({"v":1,"id":"m3","cmd":"project.metadata.get","params":{"projectId":"1","key":"preview"}})"), "AQI="),
          "V4 metadata get");
    check(contains(call(protocol, R"({"v":1,"id":"badpath","cmd":"project.open","params":{"path":"../secret.vipro"}})"), "PATH_DENIED"),
          "V4 path");
    check(contains(call(protocol, R"({"v":1,"id":"p5","cmd":"project.saveAs","params":{"projectId":"1","path":"cap.vipro"}})"), "cap.vipro"),
          "V4 save");
    check(contains(call(protocol, R"({"v":1,"id":"p6","cmd":"project.open","params":{"path":"cap.vipro"}})"), "\"projectId\":\"1\""),
          "V4 reopen same");
    check(contains(call(protocol, R"({"v":1,"id":"p6b","cmd":"project.switch","params":{"projectId":"2"}})"), "\"projectId\":\"2\""),
          "V4 switch before close");
    check(contains(call(protocol, R"({"v":1,"id":"p7","cmd":"project.close","params":{"projectId":"2","discardUnsavedChanges":true}})"),
                   "\"ok\":true"),
          "V4 close unsaved");

    check(contains(call(protocol, R"({"v":1,"id":"t1","cmd":"task.create","params":{"projectId":"1","taskId":"inspect"}})"), "\"ok\":true"),
          "V5 task");
    check(contains(call(protocol, R"({"v":1,"id":"t2","cmd":"task.create","params":{"projectId":"1","taskId":"other"}})"), "\"ok\":true"),
          "V5 second task");
    check(contains(call(protocol, R"({"v":1,"id":"t3","cmd":"task.move","params":{"projectId":"1","taskId":"other","index":0}})"), "\"ok\":true"),
          "V5 move");
    check(contains(call(protocol, R"({"v":1,"id":"t4","cmd":"task.setSelected","params":{"projectId":"1","taskId":"other","selected":false}})"),
                   "\"ok\":true"),
          "V5 select");
    check(contains(call(protocol, R"({"v":1,"id":"n0","cmd":"node.types","params":{}})"), "probe"), "V5 types");
    check(contains(call(protocol, R"({"v":1,"id":"n1","cmd":"node.create","params":{"projectId":"1","taskId":"inspect","nodeId":"check","typeKey":"probe","name":"阈值检测"}})"),
                   "\"state\":"),
          "V5 create node");
    check(contains(call(protocol, R"({"v":1,"id":"n2","cmd":"node.rename","params":{"projectId":"1","taskId":"inspect","nodeId":"check","name":"灰度检查"}})"),
                   "\"ok\":true"),
          "V5 rename");
    check(contains(call(protocol, R"({"v":1,"id":"nmiss","cmd":"node.create","params":{"projectId":"1","taskId":"inspect","nodeId":"ghost","typeKey":"missing.type"}})"),
                   "MISSING_FACTORY"),
          "V5 missing factory");

    const char* types[][2] = {{"Unknown", "null"},
                              {"Int8", "-128"},
                              {"UInt8", "255"},
                              {"Int16", "-32768"},
                              {"UInt16", "65535"},
                              {"Int32", "-2147483648"},
                              {"UInt32", "4294967295"},
                              {"Int64", "\"-9223372036854775808\""},
                              {"UInt64", "\"18446744073709551615\""},
                              {"Float", "0.5"},
                              {"Double", "0.875"},
                              {"Bool", "true"},
                              {"String", "\"检测完成\""},
                              {"Char", "65"},
                              {"Array", "[{\"id\":\"0\",\"name\":\"x\",\"type\":\"Int32\",\"value\":10}]"},
                              {"Struct", "{\"base64\":\"AQACAA==\"}"},
                              {"Enum", "{\"aliases\":[\"通过\",\"失败\"],\"values\":[\"0\",\"1\"],\"selected\":0}"}};
    int variableIndex = 0;
    for (const auto& item : types) {
        const auto created = call(protocol, std::string("{\"v\":1,\"id\":\"vt") + std::to_string(variableIndex) +
                                                "\",\"cmd\":\"variable.create\",\"params\":{\"projectId\":\"1\",\"scope\":\"project\",\"name\":\"v" +
                                                std::to_string(variableIndex) + "\",\"type\":\"" + item[0] + "\",\"value\":" + item[1] + "}}");
        check(contains(created, "variableId"), item[0]);
        const auto got = call(protocol, std::string("{\"v\":1,\"id\":\"vg") + std::to_string(variableIndex) +
                                            "\",\"cmd\":\"variable.get\",\"params\":{\"projectId\":\"1\",\"scope\":\"project\",\"name\":\"v" +
                                            std::to_string(variableIndex) + "\"}}");
        check(contains(got, "\"ok\":true") && contains(got, item[0]), item[0]);
        ++variableIndex;
    }
    check(contains(call(protocol, R"({"v":1,"id":"bad64","cmd":"variable.create","params":{"projectId":"1","scope":"project","name":"bad","type":"Int64","value":"+1"}})"),
                   "INVALID_PARAMS"),
          "V6 bad int64");
    check(contains(call(protocol, R"({"v":1,"id":"badb64","cmd":"variable.create","params":{"projectId":"1","scope":"project","name":"badb","type":"Struct","value":{"base64":"***"}}})"),
                   "INVALID_PARAMS"),
          "V6 bad base64");
    check(contains(call(protocol, R"({"v":1,"id":"tmp","cmd":"variable.create","params":{"projectId":"1","scope":"task","taskId":"inspect","name":"threshold","type":"Int32","temporary":true,"value":128}})"),
                   "variableId"),
          "V6 temporary");
    check(contains(call(protocol, R"({"v":1,"id":"tmpget","cmd":"variable.get","params":{"projectId":"1","scope":"task","taskId":"inspect","name":"threshold"}})"),
                   "\"initialValue\":128"),
          "V6 initial");

    check(contains(call(protocol, R"({"v":1,"id":"out","cmd":"variable.create","params":{"projectId":"1","scope":"project","name":"matched","type":"Bool","value":false}})"),
                   "variableId"),
          "V7 output var");
    check(contains(call(protocol, R"({"v":1,"id":"b1","cmd":"node.bind","params":{"projectId":"1","taskId":"inspect","nodeId":"check","direction":"input","slot":0,"variable":{"scope":"task","taskId":"inspect","variableId":"1"}}})"),
                   "\"ok\":true"),
          "V7 bind in");
    check(contains(call(protocol, R"({"v":1,"id":"b2","cmd":"node.bind","params":{"projectId":"1","taskId":"inspect","nodeId":"check","direction":"output","slot":0,"variable":{"scope":"project","variableId":"18"}}})"),
                   "\"ok\":true"),
          "V7 bind out");
    for (auto slot : {0u, 1u}) {
        try {
            core.bindNode(1, "inspect", "check", "input", slot, {}, 18);
            check(false, "wrong type or undefined slot accepted");
        } catch (const vi::core::VIFault& fault) {
            check(fault.error().code == "INVALID_BINDING", "binding error code");
        }
        auto bindings = core.bindings(1, "inspect", "check");
        check(bindings.size() == 2 && bindings.front().direction == "input" &&
              bindings.front().variableId == 1, "failed rebind retained input");
    }
    check(contains(call(protocol, R"({"v":1,"id":"b3","cmd":"node.bind","params":{"projectId":"1","taskId":"inspect","nodeId":"check","direction":"input","slot":256,"variable":{"scope":"task","taskId":"inspect","variableId":"1"}}})"),
                   "INVALID_PARAMS"),
          "V7 slot 256");
    check(contains(call(protocol, R"({"v":1,"id":"b4","cmd":"node.unbind","params":{"projectId":"1","taskId":"inspect","nodeId":"check","direction":"output","slot":0}})"),
                   "\"ok\":true"),
          "V7 unbind");

    check(contains(call(protocol, R"({"v":1,"id":"empty","cmd":"task.run","params":{"projectId":"1","taskId":"other","mode":"once"}})"), "EMPTY_PLAN"),
          "V8 empty");
    const auto started = call(protocol, R"({"v":1,"id":"r1","cmd":"node.run","params":{"projectId":"1","taskId":"inspect","nodeId":"check","mode":"once"}})");
    check(contains(started, "runId"), "V8 node run");
    const auto waited = waitReply(protocol, R"({"v":1,"id":"r2","cmd":"run.wait","params":{"runId":"1","timeoutMs":3000}})");
    check(contains(waited, "succeeded") || contains(waited, "failed"), "V8 wait");
    check(contains(call(protocol, R"({"v":1,"id":"st","cmd":"run.status","params":{"runId":"1"}})"), "succeeded") ||
              contains(call(protocol, R"({"v":1,"id":"stf","cmd":"run.status","params":{"runId":"1"}})"), "failed"),
          "V8 finished");

    const auto looped = call(protocol, R"({"v":1,"id":"r3","cmd":"task.run","params":{"projectId":"1","taskId":"inspect","mode":"loop"}})");
    check(contains(looped, "runId"), "V9 loop");
    check(contains(call(protocol, R"({"v":1,"id":"r4","cmd":"run.wait","params":{"runId":"2","timeoutMs":0}})"), "\"timedOut\":true"),
          "V9 timeout");
    check(contains(call(protocol, R"({"v":1,"id":"groups","cmd":"node.types","params":{}})"), "\"groupId\":\"test\""), "busy groups");
    check(contains(call(protocol, R"({"v":1,"id":"vars","cmd":"variable.types","params":{}})"), "\"typeId\":102"), "busy types");
    check(contains(call(protocol, R"({"v":1,"id":"settings","cmd":"system.settings","params":{}})"), "\"listenPort\":7777"), "busy settings");
    check(contains(call(protocol, R"({"v":1,"id":"busyedit","cmd":"project.rename","params":{"projectId":"1","name":"busy"}})"), "BUSY"),
          "V8 busy");
    const auto stop = call(protocol, R"({"v":1,"id":"r5","cmd":"run.stop","params":{"runId":"2"}})");
    check(contains(stop, "stopping") || contains(stop, "stopped"), "V9 stop");
    const auto stopped = waitReply(protocol, R"({"v":1,"id":"r6","cmd":"run.wait","params":{"runId":"2","timeoutMs":3000}})");
    check(contains(stopped, "stopped") || contains(stopped, "succeeded") || contains(stopped, "failed"), "V9 wait stop");
    protocol.disconnect();
    check(contains(call(protocol, R"({"v":1,"id":"st2","cmd":"system.status","params":{}})"), "currentProjectId"), "V9 reconnect status");

#ifdef VISUALINSPECTION_HAS_VILOG
    check(contains(call(protocol, R"({"v":1,"id":"l1","cmd":"log.get","params":{}})"), "\"level\":\"info\""), "V10 get");
    const auto updated = call(protocol, R"({"v":1,"id":"l2","cmd":"log.update","params":{"changes":{"level":"debug","console":false}}})");
    check(contains(updated, "\"level\":\"debug\"") && contains(updated, "\"console\":false"), "V10 update");
    check(contains(call(protocol, R"({"v":1,"id":"l3","cmd":"log.reload","params":{}})"), "\"ok\":true"), "V10 reload");
    check(contains(call(protocol, R"({"v":1,"id":"l4","cmd":"log.write","params":{"level":"warn","message":"相机未就绪"}})"), "\"ok\":true"),
          "V10 write");
    check(contains(call(protocol, R"({"v":1,"id":"l5","cmd":"log.update","params":{"changes":{"file":"../x.log"}}})"), "PATH_DENIED"),
          "V10 bad path");
#else
    check(contains(call(protocol, R"({"v":1,"id":"l1","cmd":"log.get","params":{}})"), "NOT_SUPPORTED"), "V10 no log");
#endif

    check(contains(call(protocol, R"({"v":1,"id":"v11bind","cmd":"node.bind","params":{"projectId":"1","taskId":"inspect","nodeId":"check","direction":"output","slot":0,"variable":{"scope":"project","variableId":"18"}}})"),
                   "\"ok\":true"),
          "V11 rebind");
    check(contains(call(protocol, R"({"v":1,"id":"v11set","cmd":"variable.setValue","params":{"projectId":"1","scope":"task","taskId":"inspect","variableId":"1","value":128}})"),
                   "\"ok\":true"),
          "V11 threshold");
    const auto inspect = call(protocol, R"({"v":1,"id":"v11run","cmd":"node.run","params":{"projectId":"1","taskId":"inspect","nodeId":"check","mode":"once"}})");
    check(contains(inspect, "runId"), "V11 run");
    const auto inspectWait = waitReply(protocol, R"({"v":1,"id":"v11wait","cmd":"run.wait","params":{"runId":"3","timeoutMs":3000}})");
    check(contains(inspectWait, "succeeded") || contains(inspectWait, "failed"), "V11 wait");
    check(contains(call(protocol, R"({"v":1,"id":"save2","cmd":"project.save","params":{"projectId":"1"}})"), "cap.vipro"), "V11 save");
    }
    std::error_code ignored;
    std::filesystem::remove_all(work, ignored);
}
}

int main() {
    try {
#ifdef _WIN32
        WSADATA data{};
        check(WSAStartup(MAKEWORD(2, 2), &data) == 0, "wsa");
#endif
        startup();
        runtime();
#ifdef _WIN32
        WSACleanup();
#endif
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
