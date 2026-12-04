cmake_minimum_required(VERSION 3.10)

set(TARGET CheckScreen)

project(${TARGET})

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

set(SRCS
    ${SRCS}
    "${TARGET}.cpp"
    helper_protocol.cpp
    screen_checks.cpp
    screen_region.cpp
    screen_signature.cpp
    screen_source_win.cpp
    screen_state.cpp
    ${NSCP_INCLUDEDIR}/process/execute_process_w32.cpp
    ${NSCP_INCLUDEDIR}/process/argv_quote.cpp
    ${NSCP_INCLUDEDIR}/win/sysinfo/win_sysinfo.cpp
    ${NSCP_DEF_PLUGIN_CPP}
    ${NSCP_FILTER_CPP}
    ${NSCP_ERROR_CPP}
)

add_definitions(${NSCP_GLOBAL_DEFINES})

if(WIN32)
    set(SRCS
        ${SRCS}
        "${TARGET}.h"
        helper_protocol.hpp
        screen_checks.hpp
        screen_region.hpp
        screen_signature.hpp
        screen_source.hpp
        screen_state.hpp
        ${NSCP_INCLUDEDIR}/process/execute_process.hpp
        ${NSCP_INCLUDEDIR}/win/sysinfo/win_sysinfo.hpp
        ${NSCP_DEF_PLUGIN_HPP}
        ${NSCP_FILTER_HPP}
        ${NSCP_ERROR_HPP}
    )
endif(WIN32)

add_library(${TARGET} MODULE ${SRCS})
NSCP_DEBUG_SYMBOLS(${TARGET})

target_link_libraries(
    ${TARGET}
    ${Boost_FILESYSTEM_LIBRARY}
    ${Boost_REGEX_LIBRARY}
    ${Boost_THREAD_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${NSCP_DEF_PLUGIN_LIB}
    ${NSCP_FILTER_LIB}
    expression_parser
    userenv
)

include(${BUILD_CMAKE_FOLDER}/module.cmake)

# nscp-screen-helper.exe: the capture helper the module starts inside the
# console session. Deliberately small - the shared signature and protocol
# code and the Win32 API, none of the agent's libraries - so the code that
# runs in the user's session has no settings, network or plugin code in it.
# A GUI-subsystem executable (WIN32), so it never flashes a console window
# on the screen it is looking at. Installed next to nscp.exe, where the
# module looks for it (${exe-path}).
set(HELPER_TARGET nscp-screen-helper)
add_executable(
    ${HELPER_TARGET}
    WIN32
    helper/screen_helper_win.cpp
    helper_protocol.cpp
    screen_region.cpp
    screen_signature.cpp
)
target_include_directories(${HELPER_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(${HELPER_TARGET} PRIVATE UNICODE _UNICODE)
target_link_libraries(${HELPER_TARGET} user32 gdi32 shell32)
set_target_properties(
    ${HELPER_TARGET}
    PROPERTIES
        FOLDER
            ${MODULE_SUBFOLDER}
        RUNTIME_OUTPUT_DIRECTORY
            "${BUILD_TARGET_EXE_PATH}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG
            "${BUILD_TARGET_EXE_PATH}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE
            "${BUILD_TARGET_EXE_PATH}"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO
            "${BUILD_TARGET_EXE_PATH}"
)
NSCP_DEBUG_SYMBOLS(${HELPER_TARGET})
install(TARGETS ${HELPER_TARGET} RUNTIME DESTINATION .)
add_dependencies(${TARGET} ${HELPER_TARGET})

include(${CMAKE_CURRENT_SOURCE_DIR}/unit_tests.cmake)
