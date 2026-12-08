# 使用仓库内的 sqlite3.c 合并源码生成静态库。shell.c 是独立的命令行工具入口。
add_library(vi_sqlite3 STATIC sqlite3.c sqlite3.h sqlite3ext.h)

# 通过目标提供本目录中的 SQLite3 头文件，并将它们标记为第三方系统头文件。
target_include_directories(vi_sqlite3 SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# 生成可链接进 VICore 动态库的位置无关代码，并默认隐藏 SQLite3 的 C 符号。
set_target_properties(vi_sqlite3 PROPERTIES
    C_VISIBILITY_PRESET hidden
    POSITION_INDEPENDENT_CODE ON
)

if(NOT WIN32)
    # 由 CMake 提供当前平台所需的线程和动态加载库。
    find_package(Threads REQUIRED)
    target_link_libraries(vi_sqlite3 PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endif()
