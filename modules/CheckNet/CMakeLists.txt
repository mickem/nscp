cmake_minimum_required(VERSION 3.10)

set(TARGET CheckNet)

project(${TARGET})

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

# check_connections reads the socket tables through one reader per platform;
# the check itself (check_connections.cpp) is the same everywhere.
if(WIN32)
    set(CHECK_CONNECTIONS_SOURCE check_connections_win.cpp)
elseif(APPLE)
    set(CHECK_CONNECTIONS_SOURCE check_connections_darwin.cpp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CHECK_CONNECTIONS_SOURCE check_connections_linux.cpp)
else()
    set(CHECK_CONNECTIONS_SOURCE check_connections_unsupported.cpp)
endif()

set(SRCS
    ${SRCS}
    "${TARGET}.cpp"
    filter.cpp
    check_tcp.cpp
    check_starttls.cpp
    check_net_cert.cpp
    check_dns.cpp
    check_domain.cpp
    check_domain_parse.cpp
    check_domain_fetch.cpp
    check_http.cpp
    check_http_fetch.cpp
    check_http_json.cpp
    check_webserver.cpp
    check_webserver_parse.cpp
    check_jvm.cpp
    check_jvm_parse.cpp
    check_nsclient_web_online.cpp
    check_nsclient_web_online_parse.cpp
    check_connections.cpp
    ${CHECK_CONNECTIONS_SOURCE}
    check_ntp_offset.cpp
    check_radius.cpp
    ${NSCP_INCLUDEDIR}/bytes/base64.c
    ${NSCP_DEF_PLUGIN_CPP}
    ${NSCP_FILTER_CPP}
)

add_definitions(${NSCP_GLOBAL_DEFINES})

if(WIN32)
    set(SRCS
        ${SRCS}
        "${TARGET}.h"
        filter.hpp
        check_tcp.h
        check_starttls.hpp
        check_net_cert.hpp
        check_dns.h
        check_http.h
        check_http_fetch.hpp
        check_http_internal.hpp
        check_webserver.h
        check_webserver_internal.hpp
        check_webserver_common.hpp
        check_jvm_internal.hpp
        check_nsclient_web_online.h
        check_connections.h
        check_connections_internal.hpp
        check_ntp_offset.h
        check_radius.hpp
        check_radius_protocol.hpp
        ${NSCP_DEF_PLUGIN_HPP}
        ${NSCP_FILTER_HPP}
    )
endif(WIN32)

add_library(${TARGET} MODULE ${SRCS})
NSCP_DEBUG_SYMBOLS(${TARGET})

target_link_libraries(
    ${TARGET}
    nscp_net
    ${Boost_JSON_LIBRARY}
    ${Boost_FILESYSTEM_LIBRARY}
    ${Boost_REGEX_LIBRARY}
    ${Boost_CHRONO_LIBRARY}
    ${Boost_DATE_TIME_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${NSCP_DEF_PLUGIN_LIB}
    ${NSCP_FILTER_LIB}
    expression_parser
)

if(OPENSSL_FOUND)
    include_directories(${OPENSSL_INCLUDE_DIR})
    add_definitions(-DUSE_SSL)
    target_link_libraries(${TARGET} ${OPENSSL_LIBRARIES})
    if(WIN32)
        target_link_libraries(${TARGET} CRYPT32)
    endif(WIN32)
    # The unit test compiles with -DUSE_SSL too (add_definitions is directory
    # wide) and includes <net/socket/socket_helpers.hpp> directly, to build the
    # peer_certificate it hands to cert::populate(). That pulls in
    # boost::asio::ssl, so it needs the same libraries or it fails to link on
    # ERR_reason_error_string. Only this one test file does: check_net_cert.hpp
    # forward declares the struct, so the module's other sources - and anything
    # else including check_tcp.h or check_http.h - do not.
    set(CHECK_NET_TEST_SSL_LIBRARIES ${OPENSSL_LIBRARIES})
    if(WIN32)
        list(APPEND CHECK_NET_TEST_SSL_LIBRARIES CRYPT32)
    endif(WIN32)
endif(OPENSSL_FOUND)

if(WIN32)
    target_link_libraries(
        ${TARGET}
        iphlpapi
        ws2_32
    )
endif(WIN32)

include(${BUILD_CMAKE_FOLDER}/module.cmake)

NSCP_CREATE_TEST(
    check_net_test
    SOURCES
        check_net_test.cpp
        check_radius_test.cpp
        check_radius.cpp
        check_udp_loopback_test.cpp
        check_ntp_offset.cpp
        check_domain_test.cpp
        check_domain_parse.cpp
        check_domain.cpp
        check_domain_fetch.cpp
        check_http_json_test.cpp
        check_http_json.cpp
        check_webserver_test.cpp
        check_jvm_test.cpp
        check_tcp_test.cpp
        check_tcp.cpp
        check_http_test.cpp
        check_http.cpp
        check_http_fetch.cpp
        check_webserver.cpp
        check_jvm.cpp
        check_nsclient_web_online.cpp
        check_dns_test.cpp
        check_dns.cpp
        check_connections_test.cpp
        check_connections.cpp
        ${CHECK_CONNECTIONS_SOURCE}
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        check_starttls.cpp
        check_net_cert.cpp
        check_webserver_parse.cpp
        check_jvm_parse.cpp
        filter.cpp
        check_nsclient_web_online_parse.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
        # check_tcp.cpp: the TLS method/verify parsers and certificate readers.
        nscp_net
        ${Boost_CHRONO_LIBRARY}
        ${Boost_JSON_LIBRARY}
        ${NSCP_FILTER_LIB}
        expression_parser
        ${PLUGIN_API_TARGET}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_REGEX_LIBRARY}
        ${CHECK_NET_TEST_SSL_LIBRARIES}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# check_nsclient_web_online driven against a listener on 127.0.0.1. Its own
# target because it links the HTTP client (nscp_net), which the pure parser
# tests in check_net_test do not need.
NSCP_CREATE_TEST(
    check_nsclient_web_online_test
    SOURCES
        check_nsclient_web_online_test.cpp
        check_nsclient_web_online.cpp
        check_nsclient_web_online_parse.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
        nscp_net
        ${Boost_JSON_LIBRARY}
        ${PLUGIN_API_TARGET}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_CHRONO_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${CHECK_NET_TEST_SSL_LIBRARIES}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# Unit tests for the module class: loadModuleEx, check_ping's own argument
# validation, and that every dispatch method reaches its check. Every request
# is refused before anything is sent, so the test never touches the network.
NSCP_CREATE_TEST(
    check_net_module_test
    SOURCES
        check_net_module_test.cpp
        "${TARGET}.cpp"
        filter.cpp
        check_tcp.cpp
        check_starttls.cpp
        check_net_cert.cpp
        check_dns.cpp
        check_domain.cpp
        check_domain_parse.cpp
        check_domain_fetch.cpp
        check_http.cpp
        check_http_json.cpp
        check_http_fetch.cpp
        check_webserver.cpp
        check_webserver_parse.cpp
        check_jvm.cpp
        check_jvm_parse.cpp
        check_nsclient_web_online.cpp
        check_nsclient_web_online_parse.cpp
        check_connections.cpp
        ${CHECK_CONNECTIONS_SOURCE}
        check_ntp_offset.cpp
        check_radius.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        ${NSCP_DEF_PLUGIN_CPP}
        ${NSCP_FILTER_CPP}
    LIBRARIES
        GTest::gtest_main
        nscp_net
        ${Boost_JSON_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_REGEX_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_CHRONO_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${NSCP_DEF_PLUGIN_LIB}
        ${NSCP_FILTER_LIB}
        expression_parser
        ${CHECK_NET_TEST_SSL_LIBRARIES}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)
if(WIN32 AND TARGET check_net_module_test)
    target_link_libraries(check_net_module_test iphlpapi ws2_32)
endif()
