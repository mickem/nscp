cmake_minimum_required(VERSION 3.10)

set(TARGET CheckTaskSched)

project(${TARGET})

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

# The command, its filter and the facts publisher are shared; the records come
# from Task Scheduler on Windows and from systemd timers on Linux.
set(SRCS
    ${SRCS}
    "${TARGET}.cpp"
    task_facts.cpp
    filter.cpp
    ${NSCP_DEF_PLUGIN_CPP}
    ${NSCP_FILTER_CPP}
    ${NSCP_ERROR_CPP}
)

if(WIN32)
    set(SRCS
        ${SRCS}
        task_source_win.cpp
        filter_win.cpp
        "${TARGET}.h"
        task_source.hpp
        filter.hpp
        filter_win.hpp
        task_duration.hpp
        ${NSCP_DEF_PLUGIN_HPP}
        ${NSCP_FILTER_HPP}
        ${NSCP_ERROR_HPP}
    )
else()
    set(SRCS
        ${SRCS}
        task_source_linux.cpp
        systemd_timers.cpp
        ${NSCP_INCLUDEDIR}/process/exec_command.cpp
    )
endif()

add_definitions(${NSCP_GLOBAL_DEFINES})

add_library(${TARGET} MODULE ${SRCS})
NSCP_DEBUG_SYMBOLS(${TARGET})

target_link_libraries(
    ${TARGET}
    ${Boost_FILESYSTEM_LIBRARY}
    ${Boost_DATE_TIME_LIBRARY}
    ${Boost_REGEX_LIBRARY}
    ${Boost_THREAD_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${NSCP_DEF_PLUGIN_LIB}
    ${NSCP_FILTER_LIB}
    expression_parser
)
if(WIN32)
    target_link_libraries(${TARGET} Mstask.lib)
endif()
include(${BUILD_CMAKE_FOLDER}/module.cmake)

if(WIN32)
    NSCP_CREATE_TEST(
        check_tasksched_test
        SOURCES
            task_facts_win_test.cpp
            task_duration_test.cpp
            task_source_win.cpp
            filter.cpp
            filter_win.cpp
            task_facts.cpp
            ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
            ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
            ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
            ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.cpp
            ${NSCP_ERROR_CPP}
            ${NSCP_INCLUDEDIR}/str/utf8.cpp
        LIBRARIES
            GTest::gtest_main
            nscp_protobuf
            ${PLUGIN_API_TARGET}
            ${NSCP_FILTER_LIB}
            expression_parser
            ${Boost_FILESYSTEM_LIBRARY}
            ${Boost_THREAD_LIBRARY}
            ${Boost_DATE_TIME_LIBRARY}
            ${Boost_PROGRAM_OPTIONS_LIBRARY}
            ${Boost_REGEX_LIBRARY}
            Mstask.lib
            ole32
            OleAut32
        INCLUDES
            ${NSCP_INCLUDEDIR}
            ${CMAKE_CURRENT_SOURCE_DIR}
    )
endif()

# The systemd timer parsers are platform-neutral: tested everywhere.
NSCP_CREATE_TEST(
    systemd_timers_test
    SOURCES
        systemd_timers_test.cpp
        systemd_timers.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# The module over a task source of the test's own, on every platform: the real
# sources only have something to say on a host that runs scheduled tasks.
NSCP_CREATE_TEST(
    check_tasksched_module_test
    SOURCES
        check_tasksched_module_test.cpp
        "${TARGET}.cpp"
        filter.cpp
        task_facts.cpp
        ${NSCP_DEF_PLUGIN_CPP}
        ${NSCP_FILTER_CPP}
        ${NSCP_ERROR_CPP}
    LIBRARIES
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
        ${NSCP_FILTER_LIB}
        expression_parser
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_REGEX_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)
