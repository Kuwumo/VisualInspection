# VICore 动态库包含运行时任务、工程管理和 SQLite 工程文件读写。
# 将头文件列入目标，便于在 Visual Studio 等 IDE 中查看模块结构。
add_library(VICore SHARED
    VICore.cpp
    VICore.h
    VITask.cpp
    VITask.h
    VIProject.h
    VIProjectManager.cpp
    VIProjectManager.h
    VIProjectStorage.cpp
    VIProjectStorage.h
)
# 对使用公开头文件的目标传递 C++17 要求。版本宏仅用于编译 VICore。
target_compile_features(VICore PUBLIC cxx_std_17)
target_compile_definitions(VICore PRIVATE VISUALINSPECTION_CORE_VERSION="0.0.1.0")

# SQLite3 作为 VICore 的私有实现依赖，以静态库形式链接到 VICore。
target_link_libraries(VICore PUBLIC VIBase::VIBase PRIVATE vi_sqlite3 Threads::Threads)

# 仅导出 VICore 类，隐藏内部实现及内联符号。
set_target_properties(VICore PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    WINDOWS_EXPORT_ALL_SYMBOLS OFF
)

# 配置时在当前构建目录生成 vicore_export.h，由 CMake 处理导出宏的平台差异。
include(GenerateExportHeader)
generate_export_header(VICore)

# 源码路径供调用方以 VICore/VICore.h 的形式包含头文件。
# 构建目录提供公开头文件所需的 vicore_export.h。
target_include_directories(VICore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${CMAKE_CURRENT_BINARY_DIR}"
)
