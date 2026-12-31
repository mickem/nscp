cmake_minimum_required(VERSION 3.10)

set(TARGET SMTPClient)

project(${TARGET})

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

set(SRCS
    ${SRCS}
    "${TARGET}.cpp"
    smtp.cpp
    ${NSCP_INCLUDEDIR}/bytes/base64.c
    ${NSCP_DEF_PLUGIN_CPP}
)

add_definitions(${NSCP_GLOBAL_DEFINES})

# SMTP submission to Gmail / Microsoft 365 / any modern relay requires
# STARTTLS (port 587) or implicit TLS (port 465). OpenSSL is mandatory.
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
else(OPENSSL_FOUND)
    message(
        FATAL_ERROR
        "SMTPClient requires OpenSSL for STARTTLS / SMTPS support"
    )
endif(OPENSSL_FOUND)

if(WIN32)
    set(SRCS
        ${SRCS}
        "${TARGET}.h"
        smtp_client.hpp
        smtp_handler.hpp
        default_templates.hpp
        failure_context.hpp
        html_to_text.hpp
        smtp.hpp
        ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.hpp
        ${NSCP_DEF_PLUGIN_HPP}
        ${NSCP_CLIENT_HPP}
    )
endif(WIN32)

add_library(${TARGET} MODULE ${SRCS})
NSCP_DEBUG_SYMBOLS(${TARGET})
OPENSSL_LINK_FIX(${TARGET})

target_link_libraries(
    ${TARGET}
    nscp_client
    nscp_net
    # The notification state is saved as JSON (client/notification_tracker.hpp).
    ${Boost_JSON_LIBRARY}
    ${Boost_FILESYSTEM_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${NSCP_DEF_PLUGIN_LIB}
    ${EXTRA_LIBS}
)
include(${BUILD_CMAKE_FOLDER}/module.cmake)
source_group("Server" REGULAR_EXPRESSION .*include/smtp/.*)

NSCP_CREATE_TEST(
    ${TARGET}_test
    SOURCES
        smtp_test.cpp
        smtp.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest
        GTest::gtest_main
        ${Boost_DATE_TIME_LIBRARY}
        # The STARTTLS tests run a scripted server on a loopback socket.
        ${Boost_THREAD_LIBRARY}
        ${CMAKE_THREAD_LIBS_INIT}
        ${EXTRA_LIBS}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# The connection settings, separately from smtp.cpp's protocol suite.
NSCP_CREATE_TEST(
    smtp_client_test
    SOURCES
        smtp_client_test.cpp
        # build_message() splits the recipient list with smtp.cpp's helper.
        smtp.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        # smtp_handler.hpp defines smtp_target_object::read(), which calls the
        # settings helper. Those symbols are in the plugin-api library but are
        # not exported from it on Windows, so linking the library alone leaves
        # them unresolved there while ELF's default visibility hides the
        # problem on unix. Compile them in, as every other test that touches
        # the settings helper does.
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
        ${NSCP_CLIENT_CPP}
    LIBRARIES
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
        # keep_for_removal() writes JSON.
        ${Boost_JSON_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${EXTRA_LIBS}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# Unit tests for the module class itself: the settings it registers/reads and
# the target/handler sections it turns into client targets and commands. The
# stub core (include/nscapi/test_helpers.hpp) stands in for the daemon.
NSCP_CREATE_TEST(
    smtp_module_test
    SOURCES
        smtp_module_test.cpp
        "${TARGET}.cpp"
        smtp.cpp
        ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        ${NSCP_DEF_PLUGIN_CPP}
        ${NSCP_CLIENT_CPP}
    LIBRARIES
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
        ${Boost_JSON_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${EXTRA_LIBS}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)
