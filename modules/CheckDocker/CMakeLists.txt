cmake_minimum_required(VERSION 3.10)

set(TARGET CheckDocker)

project(${TARGET})

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

set(SRCS
    ${SRCS}
    "${TARGET}.cpp"
    check_docker.cpp
    check_docker_stats.cpp
    check_docker_restarts.cpp
    check_docker_df.cpp
    docker_facts.cpp
    docker_diagnostics.cpp
    ${NSCP_DEF_PLUGIN_CPP}
    ${NSCP_FILTER_CPP}
    # The diagnostics reader's stop signal renders Win32 errors.
    ${NSCP_ERROR_CPP}
    ${NSCP_INCLUDEDIR}/bytes/base64.c
)

add_definitions(${NSCP_GLOBAL_DEFINES})
if(OPENSSL_FOUND)
    include_directories(${OPENSSL_INCLUDE_DIR})
    add_definitions(-DUSE_SSL)
    set(EXTRA_LIBS
        ${EXTRA_LIBS}
        ${OPENSSL_LIBRARIES}
    )
    if(WIN32)
        set(EXTRA_LIBS
            ${EXTRA_LIBS}
            CRYPT32
        )
    endif(WIN32)
endif(OPENSSL_FOUND)

if(WIN32)
    set(SRCS
        ${SRCS}
        "${TARGET}.h"
        check_docker.hpp
        check_docker_stats.hpp
        check_docker_restarts.hpp
        check_docker_df.hpp
        docker_client.hpp
        docker_endpoint.hpp
        docker_facts.hpp
        docker_diagnostics.hpp
        ${NSCP_DEF_PLUGIN_HPP}
        ${NSCP_FILTER_HPP}
    )
endif(WIN32)

add_library(${TARGET} MODULE ${SRCS})
NSCP_DEBUG_SYMBOLS(${TARGET})
OPENSSL_LINK_FIX(${TARGET})

target_link_libraries(
    ${TARGET}
    ${Boost_JSON_LIBRARY}
    nscp_net
    ${NSCP_DEF_PLUGIN_LIB}
    ${NSCP_FILTER_LIB}
    expression_parser
    ${EXTRA_LIBS}
)
NSCP_CREATE_TEST(
    docker_endpoint_test
    SOURCES
        docker_endpoint_test.cpp
    LIBRARIES
        GTest::gtest_main
)

# The check logic, the facts producer and the diagnostics table are tested
# through an injected fetcher serving canned daemon payloads, so this target
# needs no HTTP/socket sources.
NSCP_CREATE_TEST(
    check_docker_test
    SOURCES
        check_docker_test.cpp
        docker_facts_test.cpp
        docker_diagnostics_test.cpp
        check_docker.cpp
        check_docker_stats.cpp
        check_docker_restarts.cpp
        check_docker_df.cpp
        docker_facts.cpp
        docker_diagnostics.cpp
        ${NSCP_ERROR_CPP}
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_metrics_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        ${Boost_JSON_LIBRARY}
        GTest::gtest_main
        nscp_protobuf
        ${NSCP_FILTER_LIB}
        expression_parser
        ${PLUGIN_API_TARGET}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_CHRONO_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_REGEX_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

include(${BUILD_CMAKE_FOLDER}/module.cmake)

# Unit tests for the module class: the settings it registers, the endpoint
# every check and the facts round is held to, and the facts selection. The
# stub core (include/nscapi/test_helpers.hpp) stands in for the daemon; the
# only docker endpoint any test reaches for is a socket path that does not
# exist.
NSCP_CREATE_TEST(
    check_docker_module_test
    SOURCES
        check_docker_module_test.cpp
        "${TARGET}.cpp"
        check_docker.cpp
        check_docker_stats.cpp
        check_docker_restarts.cpp
        check_docker_df.cpp
        docker_facts.cpp
        docker_diagnostics.cpp
        ${NSCP_DEF_PLUGIN_CPP}
        ${NSCP_FILTER_CPP}
        ${NSCP_ERROR_CPP}
        ${NSCP_INCLUDEDIR}/bytes/base64.c
    LIBRARIES
        GTest::gtest_main
        ${Boost_JSON_LIBRARY}
        nscp_net
        ${NSCP_DEF_PLUGIN_LIB}
        ${NSCP_FILTER_LIB}
        expression_parser
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_CHRONO_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${EXTRA_LIBS}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)
