add_library(VILog SHARED VILogger.cpp VILogger.h vilog.conf)
target_compile_features(VILog PUBLIC cxx_std_17)
target_compile_options(VILog PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
target_compile_definitions(VILog PRIVATE VISUALINSPECTION_LOG_VERSION="0.0.1.0")
target_link_libraries(VILog PRIVATE spdlog::spdlog)
set_target_properties(VILog PROPERTIES CXX_VISIBILITY_PRESET hidden)

include(GenerateExportHeader)
generate_export_header(VILog)
target_include_directories(VILog PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${CMAKE_CURRENT_BINARY_DIR}"
)

if(WIN32)
    add_custom_command(TARGET VILog POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:spdlog::spdlog>" "$<TARGET_FILE_DIR:VILog>"
        VERBATIM)
endif()
