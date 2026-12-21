# 主工程使用 C++。只有启用 VICore 时，才为 SQLite3 源码启用 C 编译器。
cmake_minimum_required(VERSION 3.20)
project(VisualInspection VERSION 0.1.0 LANGUAGES CXX)

# VICore 使用 VIBase 的节点和变量接口，默认三个模块都参与构建。
# 例如传入 -DVISUALINSPECTION_BUILD_VILOG=OFF 可跳过日志模块。
option(VISUALINSPECTION_BUILD_VIBASE "Build the VIBase shared library" ON)
option(VISUALINSPECTION_BUILD_VICORE "Build the VICore shared library" ON)
option(VISUALINSPECTION_BUILD_VILOG "Build the VILog shared library" ON)

# cmake/ 存放本工程的 CMake 模块。Dependencies 此处负责提供 VILog 所需的 spdlog 目标。
list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
if(VISUALINSPECTION_BUILD_VILOG)
    include(Dependencies)
endif()

# 使用标准 C++ 模式。按配置把可执行文件和动态库放到 dist/debug、dist/release 等目录。
# $<CONFIG> 在生成构建规则时取对应的配置名，再转换为小写。
set(CMAKE_CXX_EXTENSIONS OFF)
set(VISUALINSPECTION_DIST_DIR "${PROJECT_SOURCE_DIR}/dist" CACHE PATH "Runtime output root")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${VISUALINSPECTION_DIST_DIR}/$<LOWER_CASE:$<CONFIG>>")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")

# 主程序从 src/main.cpp 构建，各模块通过各自的 CMake 目标接入。
add_executable(VisualInspection src/main.cpp)
target_compile_features(VisualInspection PRIVATE cxx_std_17)
target_compile_options(VisualInspection PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
if(VISUALINSPECTION_BUILD_VICORE)
    target_compile_definitions(VisualInspection PRIVATE VISUALINSPECTION_BUILD_VICORE=1)
endif()
if(VISUALINSPECTION_BUILD_VILOG)
    target_compile_definitions(VisualInspection PRIVATE VISUALINSPECTION_BUILD_VILOG=1)
endif()
if(WIN32)
    target_link_libraries(VisualInspection PRIVATE ws2_32)
endif()

if(VISUALINSPECTION_BUILD_VIBASE OR VISUALINSPECTION_BUILD_VICORE)
    add_subdirectory(deps/nlohmann)
    add_subdirectory(src/VIBase)
endif()

if(VISUALINSPECTION_BUILD_VIBASE)
    target_link_libraries(VisualInspection PRIVATE VIBase)
endif()

if(VISUALINSPECTION_BUILD_VICORE)
    # 先定义仓库内的 SQLite3 静态库，再定义链接它的 VICore 动态库。
    enable_language(C)
    find_package(Threads REQUIRED)
    include(CTest)
    add_subdirectory(deps/sqlite3)
    add_subdirectory(src/VICore)
    if(WIN32)
        add_subdirectory(src/VITools)
        add_dependencies(VisualInspection VIText)
    endif()
    target_link_libraries(VisualInspection PRIVATE VICore)
endif()

if(VISUALINSPECTION_BUILD_VILOG)
    # VILog 子目录管理日志实现、spdlog 链接及 Windows DLL 复制。
    add_subdirectory(src/VILog)
    target_link_libraries(VisualInspection PRIVATE VILog)
    if(TARGET VICore)
        target_link_libraries(VICore PRIVATE VILog)
        target_compile_definitions(VICore PRIVATE VISUALINSPECTION_HAS_VILOG=1)
    endif()
endif()

if(VISUALINSPECTION_BUILD_VICORE)
    add_subdirectory(src/VIProtocol)
    target_link_libraries(VisualInspection PRIVATE VIProtocol)
    add_custom_command(TARGET VisualInspection POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:VisualInspection>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/src/VILog/vilog.conf"
                "$<TARGET_FILE_DIR:VisualInspection>/vilog.conf"
        VERBATIM)
    if(BUILD_TESTING)
        add_subdirectory(tests)
    endif()
endif()

# 构建主程序时同步准备许可证文件。打开源码打包选项后，脚本还会归档 spdlog 源码。
# 将当前配置的输出目录传给脚本，让打包文件随对应的可执行文件发布。
option(VISUALINSPECTION_INCLUDE_SOURCE "Bundle third-party dependency source archives in dist" OFF)
add_custom_target(inspection_package_files
    COMMAND "${CMAKE_COMMAND}"
            "-DPROJECT_ROOT=${PROJECT_SOURCE_DIR}"
            "-DOUTPUT_DIR=${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
            "-DINCLUDE_SOURCE=${VISUALINSPECTION_INCLUDE_SOURCE}"
            -P "${PROJECT_SOURCE_DIR}/cmake/PackageFiles.cmake"
    VERBATIM)
add_dependencies(VisualInspection inspection_package_files)
