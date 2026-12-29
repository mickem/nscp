cmake_minimum_required(VERSION 3.10)

set(TARGET CommandClient)

project(${TARGET})

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

set(SRCS
    ${SRCS}
    "${TARGET}.cpp"
    console_editor.cpp
    console_syntax.cpp
    ${NSCP_INCLUDEDIR}/client/simple_client.cpp
    ${NSCP_DEF_PLUGIN_CPP}
)

add_definitions(${NSCP_GLOBAL_DEFINES})

if(WIN32)
    set(SRCS
        ${SRCS}
        "${TARGET}.h"
        console_editor.hpp
        console_syntax.hpp
        ${NSCP_INCLUDEDIR}/client/simple_client.hpp
        ${NSCP_INCLUDEDIR}/metrics/metrics_store_map.hpp
        ${NSCP_DEF_PLUGIN_HPP}
    )
endif(WIN32)

add_library(${TARGET} MODULE ${SRCS})
NSCP_DEBUG_SYMBOLS(${TARGET})

target_link_libraries(
    ${TARGET}
    nscp_client
    ${Boost_FILESYSTEM_LIBRARY}
    ${Boost_THREAD_LIBRARY}
    ${Boost_DATE_TIME_LIBRARY}
    ${NSCP_DEF_PLUGIN_LIB}
    ${EXTRA_LIBS}
    # The interactive prompt (line editing, history, completion, colours).
    # Carries its own PUBLIC include dir and REPLXX_STATIC define.
    replxx
)
include(${BUILD_CMAKE_FOLDER}/module.cmake)

# The syntax layer is a pure function of the typed line plus a vocabulary
# snapshot, so it tests with no terminal, no core and no replxx.
NSCP_CREATE_TEST(
    command_client_test
    SOURCES
        console_syntax_test.cpp
        console_syntax.cpp
        # The facts renderer is a pure function from the core's answer to the
        # text on screen, so it tests with no core and no terminal either.
        ${NSCP_INCLUDEDIR}/client/facts_renderer.hpp
        ${NSCP_INCLUDEDIR}/client/facts_renderer_test.cpp
        # So is the diagnostics renderer.
        ${NSCP_INCLUDEDIR}/client/diagnostics_renderer.hpp
        ${NSCP_INCLUDEDIR}/client/diagnostics_renderer_test.cpp
        # And the discovery renderer, which reuses the facts one for records.
        ${NSCP_INCLUDEDIR}/client/discovery_renderer.hpp
        ${NSCP_INCLUDEDIR}/client/discovery_renderer_test.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
        ${PROTOBUF_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# Unit tests for the module class: the settings it registers and the requests
# commandLineExec declines. The stub core (include/nscapi/test_helpers.hpp)
# stands in for the daemon; no test starts the console, which reads stdin.
NSCP_CREATE_TEST(
    command_client_module_test
    SOURCES
        command_client_module_test.cpp
        # The prompt's verbs, against a core that answers from memory.
        simple_client_test.cpp
        "${TARGET}.cpp"
        console_editor.cpp
        console_syntax.cpp
        ${NSCP_INCLUDEDIR}/client/simple_client.cpp
        ${NSCP_DEF_PLUGIN_CPP}
    LIBRARIES
        GTest::gtest_main
        nscp_client
        ${NSCP_DEF_PLUGIN_LIB}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${EXTRA_LIBS}
        replxx
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)
