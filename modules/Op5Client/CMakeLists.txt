cmake_minimum_required(VERSION 3.10)

set(TARGET Op5Client)

project(${TARGET})

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

set(SRCS
    ${SRCS}
    "${TARGET}.cpp"
    op5_client.cpp
    ${NSCP_DEF_PLUGIN_CPP}
    ${NSCP_INCLUDEDIR}/bytes/base64.c
)

if(WIN32)
    set(SRCS
        ${SRCS}
        "${TARGET}.h"
        op5_client.hpp
        ${NSCP_DEF_PLUGIN_HPP}
        ${NSCP_CLIENT_HPP}
    )
endif(WIN32)

add_definitions(${NSCP_GLOBAL_DEFINES})
if(OPENSSL_FOUND)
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
    include_directories(${OPENSSL_INCLUDE_DIR})
endif(OPENSSL_FOUND)

add_library(${TARGET} MODULE ${SRCS})
NSCP_DEBUG_SYMBOLS(${TARGET})
OPENSSL_LINK_FIX(${TARGET})

target_link_libraries(
    ${TARGET}
    nscp_client
    ${Boost_JSON_LIBRARY}
    nscp_net
    ${Boost_FILESYSTEM_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${Boost_THREAD_LIBRARY}
    # op5_client's timed locks wait with try_lock_for, which Boost implements
    # on boost::chrono::steady_clock.
    ${Boost_CHRONO_LIBRARY}
    ${NSCP_DEF_PLUGIN_LIB}
    ${EXTRA_LIBS}
)
include(${BUILD_CMAKE_FOLDER}/module.cmake)

# Unit tests for the module class itself: the settings it registers/reads and
# the `nscp op5 install|add` subcommands, which read and write settings through
# the core and never touch the network. The stub core
# (include/nscapi/test_helpers.hpp) stands in for the daemon; loading with
# dontStart keeps the submitting client from being constructed.
NSCP_CREATE_TEST(
    op5_module_test
    SOURCES
        op5_module_test.cpp
        # The submitting client, against a scripted monitor on 127.0.0.1.
        op5_client_test.cpp
        "${TARGET}.cpp"
        op5_client.cpp
        ${NSCP_DEF_PLUGIN_CPP}
        ${NSCP_CLIENT_CPP}
        ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
    LIBRARIES
        ${Boost_JSON_LIBRARY}
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        # op5_client.cpp's timed locks wait with try_lock_for (Boost chrono).
        ${Boost_CHRONO_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${EXTRA_LIBS}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)
