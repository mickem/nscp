cmake_minimum_required(VERSION 3.10)

set(TARGET CheckProxmox)

project(${TARGET})

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

set(SRCS
    ${SRCS}
    "${TARGET}.cpp"
    check_proxmox.cpp
    check_proxmox_nodes.cpp
    check_proxmox_storage.cpp
    check_proxmox_vms.cpp
    pve_discovery.cpp
    pve_facts.cpp
    pve_metrics.cpp
    pve_metrics_refresher.cpp
    ${NSCP_DEF_PLUGIN_CPP}
    ${NSCP_FILTER_CPP}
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
        check_proxmox.hpp
        check_proxmox_nodes.hpp
        check_proxmox_storage.hpp
        check_proxmox_vms.hpp
        pve_client.hpp
        pve_discovery.hpp
        pve_facts.hpp
        pve_metrics.hpp
        pve_metrics_refresher.hpp
        pve_model.hpp
        pve_query.hpp
        pve_scope.hpp
        pve_settings.hpp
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

# The payload parsing and the node-scope resolution are header-only and need
# nothing beyond boost::json.
NSCP_CREATE_TEST(
    pve_model_test
    SOURCES
        pve_model_test.cpp
    LIBRARIES
        ${Boost_JSON_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# The check logic, the settings resolver and the failover client are tested
# through an injected fetcher serving canned API payloads, so this target
# needs no HTTP client.
NSCP_CREATE_TEST(
    check_proxmox_test
    SOURCES
        check_proxmox_test.cpp
        pve_discovery_test.cpp
        pve_facts_test.cpp
        pve_metrics_test.cpp
        check_proxmox.cpp
        check_proxmox_nodes.cpp
        check_proxmox_storage.cpp
        check_proxmox_vms.cpp
        pve_discovery.cpp
        pve_facts.cpp
        pve_metrics.cpp
        pve_metrics_refresher.cpp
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
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_REGEX_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# Unit tests for the module class: the settings it registers (and which one
# is redacted), and that every dispatch method resolves the target from them,
# shown with configurations refused before any connection is made. The stub
# core (include/nscapi/test_helpers.hpp) stands in for the daemon.
NSCP_CREATE_TEST(
    check_proxmox_module_test
    SOURCES
        check_proxmox_module_test.cpp
        "${TARGET}.cpp"
        check_proxmox.cpp
        check_proxmox_nodes.cpp
        check_proxmox_storage.cpp
        check_proxmox_vms.cpp
        pve_discovery.cpp
        pve_facts.cpp
        pve_metrics.cpp
        pve_metrics_refresher.cpp
        ${NSCP_DEF_PLUGIN_CPP}
        ${NSCP_FILTER_CPP}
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
        ${Boost_DATE_TIME_LIBRARY}
        ${EXTRA_LIBS}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

include(${BUILD_CMAKE_FOLDER}/module.cmake)

# nscp-proxmox-setup: the on-node helper that creates the PVE user and API
# token and writes [/settings/proxmox] (see docs/docs/scenarios/proxmox.md).
# Proxmox VE is Debian-based, so the helper ships with the Linux packages only
# - next to nscp in sbin, a root-only administration tool, not under
# ${shared-path}/scripts, where `script path` could expose it as a check
# command. It is installed only where this module is built, so a package
# without CheckProxmox (Boost < 1.77) does not carry it. Not in the Windows
# MSI or the macOS package.
if(NOT WIN32 AND NOT APPLE)
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/nscp-proxmox-setup.in
        ${CMAKE_CURRENT_BINARY_DIR}/nscp-proxmox-setup
        @ONLY
    )
    install(
        PROGRAMS
            ${CMAKE_CURRENT_BINARY_DIR}/nscp-proxmox-setup
        DESTINATION ${NSCP_SBINDIR}
    )
endif()
