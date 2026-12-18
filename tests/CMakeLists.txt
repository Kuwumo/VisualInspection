add_executable(VICoreVersionTests VICoreVersionTests.cpp)
target_link_libraries(VICoreVersionTests PRIVATE VICore)
add_test(NAME VICoreVersionTests COMMAND VICoreVersionTests)

add_executable(VIVariableManagerTests VIVariableManagerTests.cpp)
target_link_libraries(VIVariableManagerTests PRIVATE VICoreInternal)
add_test(NAME VIVariableManagerTests COMMAND VIVariableManagerTests)

add_executable(VITaskTests VITaskTests.cpp)
target_link_libraries(VITaskTests PRIVATE VICoreInternal)
add_test(NAME VITaskTests COMMAND VITaskTests)
set_tests_properties(VITaskTests PROPERTIES TIMEOUT 20)

add_executable(VIProjectStorageTests VIProjectStorageTests.cpp)
target_link_libraries(VIProjectStorageTests PRIVATE VICoreInternal)
add_test(NAME VIProjectStorageTests COMMAND VIProjectStorageTests)
set_tests_properties(VIProjectStorageTests PROPERTIES TIMEOUT 30)

add_executable(VIVariableCodecTests VIVariableCodecTests.cpp)
target_link_libraries(VIVariableCodecTests PRIVATE VICoreInternal)
add_test(NAME VIVariableCodecTests COMMAND VIVariableCodecTests)

add_executable(VINodeStorageTests VINodeStorageTests.cpp)
target_link_libraries(VINodeStorageTests PRIVATE VICoreInternal)
add_test(NAME VINodeStorageTests COMMAND VINodeStorageTests)

add_executable(VITcpProtocolTests VITcpProtocolTests.cpp)
target_compile_options(VITcpProtocolTests PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
target_link_libraries(VITcpProtocolTests PRIVATE VIProtocol)
add_test(NAME VITcpProtocolTests COMMAND VITcpProtocolTests)
set_tests_properties(VITcpProtocolTests PROPERTIES TIMEOUT 60)

add_executable(VITcpServiceTests VITcpServiceTests.cpp)
target_compile_options(VITcpServiceTests PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
target_link_libraries(VITcpServiceTests PRIVATE VIProtocol VIBase)
target_compile_definitions(VITcpServiceTests PRIVATE
    "VISUALINSPECTION_EXE=\"$<TARGET_FILE:VisualInspection>\""
    "VISUALINSPECTION_VILOG_CONF=\"${CMAKE_SOURCE_DIR}/src/VILog/vilog.conf\"")
add_dependencies(VITcpServiceTests VisualInspection)
if(VISUALINSPECTION_BUILD_VILOG)
    target_link_libraries(VITcpServiceTests PRIVATE VILog)
    target_compile_definitions(VITcpServiceTests PRIVATE VISUALINSPECTION_HAS_VILOG=1)
endif()
if(WIN32)
    target_link_libraries(VITcpServiceTests PRIVATE ws2_32)
endif()
add_test(NAME VITcpServiceTests COMMAND VITcpServiceTests)
set_tests_properties(VITcpServiceTests PROPERTIES TIMEOUT 60)
