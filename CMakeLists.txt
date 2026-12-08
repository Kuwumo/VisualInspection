cmake_minimum_required(VERSION 3.20)
project(VisualInspection VERSION 0.1.0 LANGUAGES CXX)

option(VISUALINSPECTION_BUILD_VICORE "Build the VICore shared library" ON)
option(VISUALINSPECTION_BUILD_VILOG "Build the VILog shared library" ON)

list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
if(VISUALINSPECTION_BUILD_VILOG)
    include(Dependencies)
endif()

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/dist/$<LOWER_CASE:$<CONFIG>>")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")

add_executable(VisualInspection src/main.cpp)
target_compile_features(VisualInspection PRIVATE cxx_std_17)

if(VISUALINSPECTION_BUILD_VICORE)
    add_subdirectory(src/VICore)
    target_link_libraries(VisualInspection PRIVATE VICore)
endif()

if(VISUALINSPECTION_BUILD_VILOG)
    add_subdirectory(src/VILog)
    target_link_libraries(VisualInspection PRIVATE VILog)
endif()

option(VISUALINSPECTION_INCLUDE_SOURCE "Bundle third-party dependency source archives in dist" OFF)
add_custom_target(inspection_package_files
    COMMAND "${CMAKE_COMMAND}"
            "-DPROJECT_ROOT=${PROJECT_SOURCE_DIR}"
            "-DOUTPUT_DIR=${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
            "-DINCLUDE_SOURCE=${VISUALINSPECTION_INCLUDE_SOURCE}"
            -P "${PROJECT_SOURCE_DIR}/cmake/PackageFiles.cmake"
    VERBATIM)
add_dependencies(VisualInspection inspection_package_files)
