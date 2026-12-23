#include "VITcpTestSupport.h"
#include "VIBase/VIJson.h"
#include "VIBase/VIPluginAPI.h"
#include <sqlite3.h>
#include <fstream>
#include <iostream>
#include <future>
#define NOMINMAX
#include <windows.h>

using namespace vi::core;
using vi::json::Json;
namespace fs = std::filesystem;

std::string read(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    check(stream.good(), "expected output file");
    return {std::istreambuf_iterator<char>(stream), {}};
}

void run(VICore& core, std::uint64_t id, bool success = true) {
    const auto token = core.runTask(id, core.listTasks(id).at(0).taskId, false);
    for (int i = 0; i < 3000; ++i) {
        auto result = core.runStatus(token);
        if (result.state == "running") {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        if (result.state == (success ? "succeeded" : "failed")) return;
        if (result.error) for (const auto& pair : result.error->details) std::cerr << pair.second << '\n';
        throw std::runtime_error("unexpected run state: " + result.state);
    }
    throw std::runtime_error("run timeout");
}

template<class F> void reject(const char* code, F f) {
    try { f(); }
    catch (const VIFault& e) { check(e.error().code == code, e.what()); return; }
    throw std::runtime_error(code);
}

void exercise(const fs::path& work) {
    VICore core;
    core.loadSoftwareConfig(DEFAULT_SOFTWARE_CONFIG);
    vi::protocol::VIProtocol protocol(core, nullptr, work);
    auto types = call(protocol, R"({"v":1,"id":"types","cmd":"node.types","params":{}})");
    check(contains(types, "System.Text") && contains(types, "acceptedTypes") && !GetModuleHandleW(L"VIText.dll"), "text catalog");
    const auto inputs = vi::json::parse(types).at("result").at("groups").at(0).at("types").at(0).at("inputs");
    check(inputs.size()==256 && inputs[1]["role"]=="data" && inputs[249]["role"]=="data" &&
          inputs[250]["role"]=="option" && inputs[251]["defaultValue"]==true, "catalog roles and defaults");
    auto id = core.createProject("demo");
    auto taskId = core.createTask(id, "t");
    core.createNode(id, taskId, "n", "System.Text", "文本工具");
    auto project = work / "sample.vipro";
    core.saveProjectAs(id, project, false);
    const VIVariableScope task{false, taskId};
    VIValue v;
    v.text = "A001";
    auto product = core.createVariable(id, {}, "product", VITypeId::String, v, false);
    v.real = 12.346;
    auto width = core.createVariable(id, task, "width", VITypeId::Double, v, false);
    v.boolean = true;
    auto ok = core.createVariable(id, {}, "ok", VITypeId::Bool, v, false);
    core.bindNode(id,taskId,"n","input",1,{},product);
    core.bindNode(id,taskId,"n","input",2,task,width);
    core.bindNode(id,taskId,"n","input",3,{},ok);
    reject("INVALID_BINDING", [&] { core.bindNode(id,taskId,"n","input",0,{},ok); });
    std::vector<std::uint64_t> outputs;
    for (auto type : {VITypeId::Bool,VITypeId::String,VITypeId::String,VITypeId::UInt64,VITypeId::Int32,VITypeId::String}) {
        auto slot = outputs.size();
        outputs.push_back(core.createVariable(id, {}, "out"+std::to_string(slot), type, {}, false));
        core.bindNode(id,taskId,"n","output",slot,{},outputs.back());
    }
    auto value = [&](int slot) { return core.variable(id, {}, outputs.at(slot), {}).value; };
    auto config = vi::json::parse(R"({"filePath":"数据/结果.txt","items":[
        {"source":"variable","inputIndex":1,"defaultValue":"Unknown"},
        {"source":"variable","inputIndex":2,"format":"F2","suffix":"mm","defaultValue":"0.00"},
        {"source":"variable","inputIndex":3,"trueText":"OK","falseText":"NG"},
        {"source":"constant","value":"工位1"}]})");
    Json params{{"projectId","1"},{"taskId",taskId},{"nodeId","n"},{"config",config}};
    Json request{{"v",1},{"id","set"},{"cmd","node.config.set"},{"params",params}};
    check(contains(call(protocol, request.dump()), "\"ok\":true"), "config.set");
    request["params"].erase("config");
    request["cmd"]="node.config.get";
    request["id"]="get";
    check(vi::json::parse(call(protocol, request.dump())).at("result").at("config") == config, "config.get");
    reject("INVALID_PARAMS", [&] { core.setNodeConfig(id,taskId,"n",R"({"writeMode":"wrong"})"); });
    check(core.nodeConfig(id,taskId,"n") == config.dump(), "config rollback");
    run(core,id);
    const auto file = work / fs::u8path("数据/结果.txt");
    std::string first = "A001,12.35mm,OK,工位1";
    check(read(file)==first+"\r\n" && value(0).boolean && value(1).text==first &&
          fs::equivalent(fs::u8path(value(2).text),file) && value(3).unsignedInteger==first.size()+2 &&
          value(4).integer==0 && value(5).text.empty(), "formatted output and byte count");
    for (const auto& item : core.listVariables(id,{false,taskId,"n"}))
        if (item.slot == 1)
            check(core.variable(id,{false,taskId,"n"},item.variableId,{}).value.text == first,
                  "Explicitly bound result stays visible to downstream readers");
    core.saveProject(id);
    core.closeProject(id,false);
    id = core.openProject(project);
    check(core.bindings(id,taskId,"n").size()==9 && core.nodeConfig(id,taskId,"n")==config.dump(), "restore bindings");
    v.text = "";
    core.setVariableValue(id,{},product,v);
    v.boolean = false;
    core.setVariableValue(id,{},ok,v);
    v.real = 0;
    core.setVariableValue(id,task,width,v);
    run(core,id);
    check(value(1).text==",0.00mm,NG,工位1", "empty false and zero");
    core.unbindNode(id,taskId,"n","input",2);
    config["items"][1]["defaultValue"]="missing";
    config["lineEnding"]="LF";
    config["items"][3]["enabled"]=false;
    core.setNodeConfig(id,taskId,"n",config.dump());
    run(core,id);
    check(read(file)==first+"\r\n,0.00mm,NG,工位1\r\n,missingmm,NG\n", "append with fallback");
    const auto before = read(file);
    config["writeMode"]="overwrite";
    config["items"][1]["missingPolicy"]="error";
    core.setNodeConfig(id,taskId,"n",config.dump());
    run(core,id,false);
    check(read(file)==before && !value(0).boolean && value(4).integer==1006 && !value(5).text.empty(), "failure preserves target");
    config["items"][1]["missingPolicy"]="empty";
    config["appendNewLine"]=false;
    core.setNodeConfig(id,taskId,"n",config.dump());
    run(core,id);
    check(read(file)==",mm,NG" && value(3).unsignedInteger==6, "overwrite");
    auto locked = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(locked != INVALID_HANDLE_VALUE, "exclusive fixture");
    run(core,id,false);
    CloseHandle(locked);
    check(value(4).integer==1005 && read(file)==",mm,NG", "locked destination retained");
    const auto loop = core.runTask(id,taskId,true);
    reject("BUSY", [&] { core.setNodeConfig(id,taskId,"n","{}"); });
    reject("BUSY", [&] { core.setInputDefault(id,taskId,"n",2,std::nullopt); });
    core.stopRun(loop);
    while (core.runStatus(loop).state == "stopping")
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    reject("INVALID_PARAMS", [&] {
        core.setNodeConfig(id,taskId,"n",R"({"items":[{"source":"variable","inputIndex":256}]})");
    });
    reject("INVALID_PARAMS", [&] {
        core.setNodeConfig(id,taskId,"n",R"({"items":[{"source":"variable","inputIndex":1,"format":"F99"}]})");
    });
    v.text="another.txt";
    core.setVariableValue(id,{},product,v);
    core.bindNode(id,taskId,"n","input",0,{},product);
    config["autoCreateFile"]=false;
    core.setNodeConfig(id,taskId,"n",config.dump());
    run(core,id,false);
    check(!fs::exists(work/"another.txt") && value(4).integer==1004, "no creation");
    config["autoCreateFile"]=true;
    core.setNodeConfig(id,taskId,"n",config.dump());
    run(core,id);
    check(read(work/"another.txt")=="another.txt,mm,NG", "path binding");
    core.removeVariable(id,{},product);
    core.saveProject(id);
    core.closeProject(id,false);
    id = core.openProject(project);
    check(core.bindings(id,taskId,"n").size()==7, "removed variables not rebound");
    run(core,id);
    check(read(file)=="Unknown,mm,NG", "removed variable fallback");
    auto dll = GetModuleHandleW(L"VIText.dll");
    auto create = reinterpret_cast<vi::plugin::CreateNode>(GetProcAddress(dll,"createNode"));
    auto destroy = reinterpret_cast<vi::plugin::DestroyNode>(GetProcAddress(dll,"destroyNode"));
    VINodeArgs args;
    args.projectDirectory = work.u8string();
    config["items"] = Json::array({{{"source","constant"},{"value","cancelled"}}});
    args.config = config.dump();
    std::unique_ptr<VINode,vi::plugin::DestroyNode> node(create(),destroy);
    node->setNodeArg(&args);
    node->initialize();
    node->preProcess();
    node->stop();
    node->run();
    node->postProcess();
    node->release();
    check(read(file)=="Unknown,mm,NG", "cancel before write");
    core.closeProject(id,true);
    sqlite3* db = nullptr;
    check(sqlite3_open(project.u8string().c_str(), &db)==SQLITE_OK, "open migration fixture");
    check(sqlite3_exec(db, "ALTER TABLE task_nodes DROP COLUMN input_defaults; ALTER TABLE task_nodes DROP COLUMN legacy_inputs;"
                           "ALTER TABLE task_nodes DROP COLUMN config; ALTER TABLE task_nodes DROP COLUMN bindings;"
                           "CREATE TABLE legacy_vars AS SELECT is_project,is_task,task_id,id,name,category,type_id,is_temporary,value FROM variables WHERE is_node=0; DROP TABLE variables; ALTER TABLE legacy_vars RENAME TO variables; ALTER TABLE tasks DROP COLUMN name; INSERT INTO project_metadata SELECT 'name',name FROM project; DROP TABLE project; ALTER TABLE project_metadata RENAME TO project;PRAGMA user_version=4;",nullptr,nullptr,nullptr)==SQLITE_OK, "simulate v4");
    sqlite3_close(db);
    id=core.openProject(project);
    taskId = core.listTasks(id).at(0).taskId;
    check(core.nodeConfig(id,taskId,"n")=="{}" && core.bindings(id,taskId,"n").empty(), "read v4");
    core.setNodeConfig(id,taskId,"n",config.dump());
    core.saveProject(id);
    core.closeProject(id,false);
    id=core.openProject(project);
    check(core.nodeConfig(id,taskId,"n")==config.dump(), "v4 to v10");
}

void slotMode(const fs::path& work) {
    VICore core;
    core.loadSoftwareConfig(DEFAULT_SOFTWARE_CONFIG);
    vi::protocol::VIProtocol protocol(core, nullptr, work);
    auto id = core.createProject("slots");
    auto taskId = core.createTask(id,"t");
    core.createNode(id,taskId,"n","System.Text","n");
    auto set = [&](unsigned slot, const char* type, Json value) {
        core.setInputDefault(id,taskId,"n",slot,Json{{"type",type},{"value",value}}.dump());
    };
    auto get = [&](unsigned slot) { return core.inputDefault(id,taskId,"n",slot); };
    check(get(0).source=="toolbox" && get(0).effective.text=="Output/result.txt", "path default");
    check(get(1).source=="unset" && core.bindings(id,taskId,"n").empty(),"defaults are not bindings");
    auto file = work / "Output/result.txt";
    auto project = work / "slot.vipro";
    const VIVariableScope scope{false,taskId};
    VIValue v;
    v.boolean=true;
    v.integer=1;
    v.real=1.2;
    auto a=core.createVariable(id,scope,"a",VITypeId::Bool,v,false);
    auto b=core.createVariable(id,scope,"b",VITypeId::Int32,v,false);
    auto c=core.createVariable(id,scope,"c",VITypeId::Double,v,false);
    core.bindNode(id,taskId,"n","input",3,scope,c);
    core.bindNode(id,taskId,"n","input",1,scope,a);
    core.bindNode(id,taskId,"n","input",2,scope,b);
    run(core,id,false);
    check(contains(core.latestRun()->error->details.at("reason"),"保存工程"), "relative path requires save");
    core.saveProjectAs(id,project,false);
    run(core,id);
    check(read(file)=="true,1,1.2\r\n", "direct bindings without items");
    set(251,"Bool",false);
    set(252,"Bool",false);
    set(2,"String","");
    set(250,"String","|");
    check(get(2).source=="variable" && get(2).effective.integer==1,"binding priority");
    reject("INVALID_PARAMS",[&]{set(250,"Bool",false);});
    reject("INVALID_PARAMS",[&]{set(2,"Int8",128);});
    reject("INVALID_BINDING",[&]{core.bindNode(id,taskId,"n","input",251,scope,b);});
    check(contains(call(protocol,R"({"v":1,"id":"def","cmd":"node.default.get","params":{"projectId":"1","taskId":")" + taskId + R"(","nodeId":"n","slot":250}})"),"instance"),"default get");
    v.text=":";
    auto separator=core.createVariable(id,scope,"sep",VITypeId::String,v,false);
    core.bindNode(id,taskId,"n","input",250,scope,separator);
    run(core,id);
    check(read(file)=="true:1:1.2","dynamic option");
    core.saveProject(id);
    core.closeProject(id,false);
    id=core.openProject(project);
    check(core.listVariables(id,scope).size()==4, "Task scope must exclude node variables");
    const VIVariableScope producer{false,taskId,"n"};
    const auto savedVars = core.listVariables(id, producer);
    check(savedVars.size()==6, "Only outputs are public");
    std::uint64_t textOutput = 0;
    unsigned outputs = 0;
    for (const auto& item : savedVars) {
        if (item.nodeId != "n" || item.direction != "output") continue;
        ++outputs;
        if (item.slot == 1) textOutput = item.variableId;
        auto result = core.variable(id, producer, item.variableId, std::nullopt);
        check(result.temporary && result.initialValue.has_value(), "Output is a persisted temporary");
        if (item.slot == 0) check(result.value.boolean && !result.initialValue->boolean, "Saved success");
        if (item.slot == 1) check(result.value.text == "true:1:1.2" && result.initialValue->text.empty(), "Saved text");
    }
    check(outputs == 6 && read(file) == "true:1:1.2", "Restore six outputs without running");
    check(get(250).source=="variable" && get(251).source=="instance","restore defaults and bindings");
    core.unbindNode(id,taskId,"n","input",250);
    core.unbindNode(id,taskId,"n","input",2);
    run(core,id);
    check(read(file)=="true||1.2","explicit empty field and separator fallback");
    core.setInputDefault(id,taskId,"n",2,std::nullopt);
    check(contains(call(protocol,R"({"v":1,"id":"clear","cmd":"node.default.clear","params":{"projectId":"2","taskId":")" + taskId + R"(","nodeId":"n","slot":250}})"),"\"ok\":true"),"default clear");
    core.bindNode(id,taskId,"n","input",249,scope,a);
    run(core,id);
    check(read(file)=="true,1.2,true","sparse repeated bindings");
    for (unsigned slot : {1u,3u,249u}) core.unbindNode(id,taskId,"n","input",slot);
    run(core,id,false);
    check(read(file)=="true,1.2,true","options alone must not overwrite");
    set(2,"String","工位1");
    run(core,id);
    check(read(file)=="工位1","instance only");
    set(1,"Bool",false);
    set(3,"UInt64","18446744073709551615");
    set(4,"Int8",0);
    run(core,id);
    check(read(file)=="false,工位1,18446744073709551615,0","typed defaults");
    set(255,"String","bad");
    run(core,id,false);
    check(read(file)=="false,工位1,18446744073709551615,0","invalid option does not truncate");
    core.setInputDefault(id,taskId,"n",255,std::nullopt);
    core.createNode(id,taskId,"consumer","System.Text","consumer");
    core.bindNode(id,taskId,"consumer","input",1,producer,textOutput);
    reject("READ_ONLY",[&]{core.setVariableValue(id,producer,textOutput,v);});
    reject("INVALID_BINDING",[&]{core.bindNode(id,taskId,"n","input",1,producer,textOutput);});
    reject("INVALID_BINDING",[&]{core.bindNode(id,taskId,"consumer","output",1,producer,textOutput);});
    reject("INVALID_BINDING",[&]{core.moveNode(id,taskId,"consumer",0);});
    reject("NODE_IN_USE",[&]{core.removeNode(id,taskId,"n");});
    core.unbindNode(id,taskId,"consumer","input",1);
    core.removeNode(id,taskId,"consumer");
    core.removeNode(id,taskId,"n");
    check(core.listVariables(id,scope).size()==4, "Only user variables survive node removal");
    core.closeProject(id,true);

    // Simulate an old toolbox where 250 was data, using an integer instead of a separator.
    sqlite3* db=nullptr;
    check(sqlite3_open(project.u8string().c_str(),&db)==SQLITE_OK,"open v5 fixture");
    check(sqlite3_exec(db,R"(ALTER TABLE task_nodes DROP COLUMN input_defaults;
        ALTER TABLE task_nodes DROP COLUMN legacy_inputs;
        UPDATE task_nodes SET bindings='[{"input":true,"project":false,"slot":250,"id":'||(SELECT id FROM variables WHERE name='b')||'}]';
        CREATE TABLE legacy_vars AS SELECT is_project,is_task,task_id,id,name,category,type_id,is_temporary,value FROM variables WHERE is_node=0; DROP TABLE variables; ALTER TABLE legacy_vars RENAME TO variables; ALTER TABLE tasks DROP COLUMN name; INSERT INTO project_metadata SELECT 'name',name FROM project; DROP TABLE project; ALTER TABLE project_metadata RENAME TO project;PRAGMA user_version=5;)",nullptr,nullptr,nullptr)==SQLITE_OK,"v5 fixture");
    sqlite3_close(db);
    id=core.openProject(project);
    taskId = core.listTasks(id).at(0).taskId;
    check(core.node(id,taskId,"n").legacyInputs,"legacy layout warning");
    run(core,id);
    check(read(file)=="false,工位1,18446744073709551615,01\r\n","legacy high input is data");
    core.saveProject(id);
    core.closeProject(id,false);
    id=core.openProject(project);
    check(core.node(id,taskId,"n").legacyInputs && get(250).effective.integer==1,"v5 to v10 retains layout");
}

void nodeScopes(const fs::path& work) {
    VICore core;
    core.loadSoftwareConfig(DEFAULT_SOFTWARE_CONFIG);
    vi::protocol::VIProtocol protocol(core, nullptr, work);
    auto id = core.createProject("scopes");
    const auto task = core.createTask(id,"pipeline");
    const auto other = core.createTask(id,"other");
    const auto path = work / "pipeline.vipro";
    const VIVariableScope producer{false,task,"source"};
    const VIVariableScope consumer{false,task,"sink"};
    core.createNode(id,task,"source","System.Text","source");
    core.createNode(id,task,"sink","System.Text","sink");
    core.createNode(id,other,"sink","System.Text","sink");
    auto set = [&](const char* node, unsigned slot, const std::string& value) {
        core.setInputDefault(id,task,node,slot,Json{{"type","String"},{"value",value}}.dump());
    };
    set("source",0,"source.txt");
    set("source",1,"abc");
    set("sink",0,"sink.txt");
    check(core.listVariables(id,{false,task}).empty(), "Node creation must not allocate task variables");
    int request = 0;
    auto send = [&](const char* cmd, Json params) {
        params["projectId"] = std::to_string(id);
        Json message{{"v",1},{"cmd",cmd},{"id",std::to_string(++request)},{"params",params}};
        return vi::json::parse(call(protocol,message.dump()));
    };
    Json scope{{"scope","node"},{"taskId",task},{"nodeId","source"}};
    const auto outputs = send("variable.list",scope).at("result").at("variables");
    check(outputs.size()==6, "TCP only exposes the six output slots");
    std::uint64_t text = 0;
    for (const auto& output : outputs) {
        check(output["direction"]=="output","Input variables must remain private");
        if (output["slot"]==1) text = std::stoull(output.at("variableId").get<std::string>());
    }
    check(text!=0, "Missing text output");
    scope["variableId"]=std::to_string(text);
    Json target{{"taskId",task},{"nodeId","sink"}};
    Json binding = target;
    binding["direction"]="input";
    binding["slot"]=1;
    binding["variable"]=scope;
    check(send("node.bind",binding).at("ok")==true, "Bind public output via TCP");
    auto tamper = scope;
    tamper["value"]="overwrite";
    check(send("variable.setValue",tamper).at("error").at("code")=="READ_ONLY", "TCP rejects output edits");
    reject("INVALID_BINDING",[&]{core.bindNode(id,other,"sink","input",1,producer,text);});
    reject("INVALID_BINDING",[&]{core.bindNode(id,task,"source","input",2,consumer,text);});
    reject("INVALID_BINDING",[&]{core.bindNode(id,task,"sink","input",1,producer,1);});
    reject("NOT_FOUND",[&]{core.variable(id,producer,1,{});});
    reject("INVALID_BINDING",[&]{core.moveNode(id,task,"source",1);});
    core.saveProjectAs(id,path,false);
    run(core,id);
    check(read(work/"sink.txt")=="abc\r\n","Downstream sees current upstream output");
    core.saveProject(id);
    core.closeProject(id,false);
    id = core.openProject(path);
    check(send("node.bindings",target).at("result").at("bindings").at(0).at("variable")==scope,
          "Restore fully qualified output reference");
    check(send("variable.get",scope).at("result").at("value")=="abc","Restore node output");
    set("source",1,"new");
    run(core,id);
    check(read(work/"sink.txt")=="abc\r\nnew\r\n","Live reference after reload");
    core.closeProject(id,true);

    // Simulate a v9 file: all automatic IDs were unique within each task.
    sqlite3* db=nullptr;
    check(sqlite3_open(path.u8string().c_str(),&db)==SQLITE_OK,"Open v9 fixture");
    check(sqlite3_exec(db,R"(
        CREATE TABLE legacy AS SELECT is_project,1 AS is_task,task_id,
            CAST(CAST(id AS INTEGER)+CASE WHEN node_id='sink' THEN 100 ELSE 0 END AS TEXT) AS id,
            name,category,type_id,is_temporary,value,initial_value,is_auto,node_id,direction,slot FROM variables;
        DROP TABLE variables;
        ALTER TABLE legacy RENAME TO variables;
        UPDATE task_nodes SET bindings=json_remove(bindings,'$[0].nodeId') WHERE bindings<>'[]';
        PRAGMA user_version=9;)",nullptr,nullptr,nullptr)==SQLITE_OK,"Prepare v9");
    sqlite3_close(db);
    id=core.openProject(path);
    check(core.bindings(id,task,"sink").at(0).scope.nodeId=="source","Recover v9 source node");
    check(core.listVariables(id,{false,task}).empty(),"Migrated automatic outputs are node-local");
    core.saveProject(id);
    core.closeProject(id,false);
    id=core.openProject(path);
    check(core.bindings(id,task,"sink").at(0).scope.nodeId=="source","Persist migrated binding");
}

void stress(const fs::path& work) {
    auto write = [&](const char* text) {
        VICore core;
        core.loadSoftwareConfig(DEFAULT_SOFTWARE_CONFIG);
        auto id = core.createProject(text);
        auto taskId = core.createTask(id,"t");
        Json config{{"filePath",(work/"multi.txt").u8string()},{"items",Json::array({{{"source","constant"},{"value",text}}})}};
        for (int i=0; i<500; ++i) {
            auto node = std::to_string(i);
            core.createNode(id,taskId,node,"System.Text",node);
            core.setNodeConfig(id,taskId,node,config.dump());
        }
        run(core,id);
    };
    auto thread = std::async(std::launch::async,write,"AAA");
    write("BBB");
    thread.get();
    auto data = read(work/"multi.txt");
    check(data.size()==5000, "1000 records");
    int a=0, b=0;
    for (size_t i=0;i<data.size();i+=5) {
        a += data.substr(i,5)=="AAA\r\n";
        b += data.substr(i,5)=="BBB\r\n";
    }
    check(a==500 && b==500, "concurrent complete records");
}

int main() try {
    const auto work = makeWork("vi-text-test");
    exercise(work);
    slotMode(work);
    nodeScopes(work);
    stress(work);
    fs::remove_all(work);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
