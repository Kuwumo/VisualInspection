#pragma once
#include "VITcpTestSupport.h"
#include <sqlite3.h>

inline auto fixture(const std::filesystem::path& work, const std::string& changes = {}) {
    auto path = work / "probe.viconf";
    std::filesystem::copy_file(DEFAULT_SOFTWARE_CONFIG, path, std::filesystem::copy_options::overwrite_existing);
    sqlite3* db = nullptr;
    check(sqlite3_open(path.u8string().c_str(), &db) == SQLITE_OK, "open fixture");
    std::string sql = R"(
        DELETE FROM nodes;
        DELETE FROM node_groups;
        INSERT INTO node_groups VALUES ('empty','Empty',1),('test','Test',2);
        INSERT INTO nodes(type_key,group_id,name,position,inputs,outputs) VALUES ('other','empty','Other',1,'[]','[]'),
            ('probe','test','Probe',1,
             '[{"slot":255,"name":"extra","type":"Bool","required":false},{"slot":0,"name":"in","type":"Int32","required":true}]',
             '[{"slot":0,"name":"out","type":"Bool","required":true}]');
    )";
    int rc = sqlite3_exec(db, (sql + changes).c_str(), nullptr, nullptr, nullptr);
    sqlite3_close(db);
    check(rc == SQLITE_OK, "prepare fixture");
    return path;
}
