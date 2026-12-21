# VIBase 动态库提供变量类型和运行时节点接口。
add_library(VIBase SHARED
    VIBaseLog.cpp
    VIBaseLog.h
    VIJson.h
    VINode.cpp
    VINode.h
    VINodeArgs.h
    VIPluginAPI.h
    VIType.h
    VIVariant.cpp
    VIVariant.h
)

target_compile_features(VIBase PUBLIC cxx_std_17)
target_link_libraries(VIBase PUBLIC "$<BUILD_INTERFACE:nlohmann_json::nlohmann_json>")
target_compile_options(VIBase PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
set_target_properties(VIBase PROPERTIES CXX_VISIBILITY_PRESET hidden)

include(GenerateExportHeader)
generate_export_header(VIBase)

add_library(VIBase::VIBase ALIAS VIBase)

include(GNUInstallDirs)
target_include_directories(VIBase PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

install(TARGETS VIBase EXPORT VIBaseTargets
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT VIBase
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT VIBase
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT VIBase
)
install(FILES
    VIBaseLog.h VIJson.h VINode.h VINodeArgs.h VIPluginAPI.h VIType.h VIVariant.h
    "${CMAKE_CURRENT_BINARY_DIR}/vibase_export.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/VIBase"
    COMPONENT VIBase
)
install(FILES "${PROJECT_SOURCE_DIR}/deps/nlohmann/include/nlohmann/json.hpp"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/nlohmann"
    COMPONENT VIBase
)
install(FILES "${PROJECT_SOURCE_DIR}/deps/nlohmann/LICENSE.MIT"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/VIBase"
    RENAME nlohmann-json-LICENSE.txt
    COMPONENT VIBase
)
install(EXPORT VIBaseTargets
    FILE VIBaseConfig.cmake
    NAMESPACE VIBase::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/VIBase"
    COMPONENT VIBase
)
