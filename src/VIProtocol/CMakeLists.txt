add_library(VIProtocol SHARED VIProtocol.cpp VIProtocol.h)
target_compile_features(VIProtocol PUBLIC cxx_std_17)
target_compile_options(VIProtocol PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
target_link_libraries(VIProtocol PUBLIC VICore VIBase)
set_target_properties(VIProtocol PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    WINDOWS_EXPORT_ALL_SYMBOLS OFF
)

include(GenerateExportHeader)
generate_export_header(VIProtocol)
target_include_directories(VIProtocol PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${CMAKE_CURRENT_BINARY_DIR}"
)

if(VISUALINSPECTION_BUILD_VILOG)
    target_link_libraries(VIProtocol PRIVATE VILog)
    target_compile_definitions(VIProtocol PRIVATE VISUALINSPECTION_HAS_VILOG=1)
endif()
