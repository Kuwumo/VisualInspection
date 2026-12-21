add_library(VIText MODULE VITextNode.cpp VITextConfig.cpp VITextConfig.h VITextFormatter.cpp)
target_link_libraries(VIText PRIVATE VIBase::VIBase)
target_compile_options(VIText PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
set_target_properties(VIText PROPERTIES PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Tools/System"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Tools/System")
install(TARGETS VIText DESTINATION bin/Tools/System)
