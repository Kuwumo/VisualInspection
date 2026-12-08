add_library(VICore SHARED VICore.cpp VICore.h)
target_compile_features(VICore PUBLIC cxx_std_17)
target_compile_definitions(VICore PRIVATE VISUALINSPECTION_CORE_VERSION="${PROJECT_VERSION}")
set_target_properties(VICore PROPERTIES CXX_VISIBILITY_PRESET hidden)

include(GenerateExportHeader)
generate_export_header(VICore)
target_include_directories(VICore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${CMAKE_CURRENT_BINARY_DIR}"
)
