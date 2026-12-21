#include <sqlite3.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ifstream file(argv[1]);
    if (!file) return 1;
    std::string sql(std::istreambuf_iterator<char>{file}, {});
    if (sql.empty()) return 1;
    std::filesystem::path output(argv[2]);
    std::filesystem::create_directories(output.parent_path());
    auto temp = output;
    temp += ".tmp";
    std::filesystem::remove(temp);
    sqlite3* db = nullptr;
    int rc = sqlite3_open(temp.u8string().c_str(), &db);
    if (rc == SQLITE_OK) rc = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr);
    if (rc != SQLITE_OK) std::cerr << sqlite3_errmsg(db) << '\n';
    sqlite3_close(db);
    if (rc != SQLITE_OK) return 1;
    std::filesystem::rename(temp, output);
}
