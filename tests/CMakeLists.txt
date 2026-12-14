add_executable(VITaskTests VITaskTests.cpp)
target_link_libraries(VITaskTests PRIVATE VICore Threads::Threads)
add_test(NAME VITaskTests COMMAND VITaskTests)
set_tests_properties(VITaskTests PROPERTIES TIMEOUT 20)
