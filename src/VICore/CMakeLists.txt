# 动态库和单元测试复用内部实现，内部类无需导出。
add_library(VICoreInternal OBJECT
    VIPluginManager.cpp
    VIPluginManager.h
    VIToolbox.cpp
    VIToolbox.h
    VIVariableManager.cpp
    VIVariableManager.h
    VIVariableCodec.cpp
    VIVariableCodec.h
    VITask.cpp
    VITask.h
    VIProject.h
    VIProjectRuntime.cpp
    VIProjectRuntime.h
    VIProjectManager.cpp
    VIProjectManager.h
    VIProjectStorage.cpp
    VIProjectStorage.h
)
target_compile_features(VICoreInternal PUBLIC cxx_std_17)
target_compile_options(VICoreInternal PUBLIC "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
target_link_libraries(VICoreInternal PUBLIC VIBase::VIBase vi_sqlite3 Threads::Threads)
set_target_properties(VICoreInternal PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
)

add_library(VICore SHARED VICore.cpp VICore.h VICoreTypes.h)
target_compile_options(VICore PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
target_link_libraries(VICore PRIVATE VICoreInternal)
target_link_libraries(VICore PUBLIC VIBase::VIBase)

# 对使用公开头文件的目标传递 C++17 要求。版本宏仅用于编译 VICore。
target_compile_features(VICore PUBLIC cxx_std_17)
set(CORE_VERSION "0.0.3.0")
target_compile_definitions(VICore PRIVATE VISUALINSPECTION_CORE_VERSION="${CORE_VERSION}")
target_include_directories(VICoreInternal PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

configure_file(toolbox.sql.in toolbox.sql @ONLY)
add_executable(VIToolboxBuilder ToolboxBuilder.cpp)
target_link_libraries(VIToolboxBuilder PRIVATE vi_sqlite3)
target_compile_features(VIToolboxBuilder PRIVATE cxx_std_17)
set_target_properties(VIToolboxBuilder PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
set(toolbox_file "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/toolbox.viconf")
add_custom_command(OUTPUT "${toolbox_file}"
    COMMAND VIToolboxBuilder "${CMAKE_CURRENT_BINARY_DIR}/toolbox.sql" "${toolbox_file}"
    DEPENDS VIToolboxBuilder "${CMAKE_CURRENT_BINARY_DIR}/toolbox.sql"
    VERBATIM)
add_custom_target(default_toolbox DEPENDS "${toolbox_file}")
add_dependencies(VisualInspection default_toolbox)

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
