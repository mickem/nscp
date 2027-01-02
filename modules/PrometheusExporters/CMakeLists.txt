cmake_minimum_required(VERSION 3.10)

set(TARGET PrometheusExporters)

project(${TARGET})

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

set(MODULE_SRCS
    "${TARGET}.cpp"
    check_exporter.cpp
    exporter_scrape.cpp
    # The HTTP client encodes proxy credentials with it.
    ${NSCP_INCLUDEDIR}/bytes/base64.c
)

set(SRCS
    ${SRCS}
    ${MODULE_SRCS}
    ${NSCP_DEF_PLUGIN_CPP}
    ${NSCP_FILTER_CPP}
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
        check_exporter.hpp
        exporter_config.hpp
        exporter_scrape.hpp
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
    ${Boost_CHRONO_LIBRARY}
    nscp_net
    ${NSCP_DEF_PLUGIN_LIB}
    ${NSCP_FILTER_LIB}
    expression_parser
    ${EXTRA_LIBS}
)

# The settings readers - URL parsing, the names, the presets - are
# header-only and need nothing of the agent.
NSCP_CREATE_TEST(
    exporter_config_test
    SOURCES
        exporter_config_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

include(${BUILD_CMAKE_FOLDER}/module.cmake)

# Unit tests for the module class: the settings it registers, which exporters
# it takes from them, the check and the three command-line verbs. Scrapes go
# through an injected function, so nothing leaves the process. The stub core
# (include/nscapi/test_helpers.hpp) stands in for the daemon.
NSCP_CREATE_TEST(
    prometheus_exporters_module_test
    SOURCES
        prometheus_exporters_module_test.cpp
        ${MODULE_SRCS}
        ${NSCP_DEF_PLUGIN_CPP}
        ${NSCP_FILTER_CPP}
    LIBRARIES
        GTest::gtest_main
        ${Boost_JSON_LIBRARY}
        ${Boost_CHRONO_LIBRARY}
        nscp_net
        ${NSCP_DEF_PLUGIN_LIB}
        ${NSCP_FILTER_LIB}
        expression_parser
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${EXTRA_LIBS}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)
