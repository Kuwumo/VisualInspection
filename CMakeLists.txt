cmake_minimum_required(VERSION 3.20)
project(VisualInspection VERSION 0.1.0 LANGUAGES CXX)

list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(Dependencies)

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/dist/$<LOWER_CASE:$<CONFIG>>")

add_executable(VisualInspection src/main.cpp)
target_compile_features(VisualInspection PRIVATE cxx_std_17)
target_link_libraries(VisualInspection PRIVATE spdlog::spdlog)

option(VISUALINSPECTION_INCLUDE_SOURCE "Bundle third-party dependency source archives in dist" OFF)
add_custom_target(inspection_package_files
    COMMAND "${CMAKE_COMMAND}"
            "-DPROJECT_ROOT=${PROJECT_SOURCE_DIR}"
            "-DOUTPUT_DIR=${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
            "-DINCLUDE_SOURCE=${VISUALINSPECTION_INCLUDE_SOURCE}"
            -P "${PROJECT_SOURCE_DIR}/cmake/PackageFiles.cmake"
    VERBATIM)
add_dependencies(VisualInspection inspection_package_files)
if(WIN32)
    add_custom_command(TARGET VisualInspection POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:spdlog::spdlog>" "$<TARGET_FILE_DIR:VisualInspection>"
        VERBATIM)
endif()
