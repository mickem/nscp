if(WIN32)
    NSCP_CREATE_TEST(
        shellapi_test
        SOURCES
            ${NSCP_INCLUDEDIR}/win/shellapi_test.cpp
            ${NSCP_INCLUDEDIR}/str/utf8.cpp
            ${NSCP_INCLUDEDIR}/win/shellapi.cpp
        LIBRARIES
            GTest::gtest_main
            ${Boost_FILESYSTEM_LIBRARY}
            Userenv
            ole32
            Shell32
        INCLUDES
            ${NSCP_INCLUDEDIR}
    )
    NSCP_CREATE_TEST(
        argv_quote_test
        SOURCES
            ${NSCP_INCLUDEDIR}/process/argv_quote_test.cpp
            ${NSCP_INCLUDEDIR}/process/argv_quote.cpp
            ${NSCP_INCLUDEDIR}/str/utf8.cpp
        LIBRARIES
            GTest::gtest_main
            ${Boost_FILESYSTEM_LIBRARY}
            Shell32
        INCLUDES
            ${NSCP_INCLUDEDIR}
    )
    NSCP_CREATE_TEST(
        wmi_query_test
        SOURCES
            ${NSCP_INCLUDEDIR}/win/wmi/wmi_query_test.cpp
            ${NSCP_INCLUDEDIR}/win/wmi/wmi_query.cpp
            ${NSCP_INCLUDEDIR}/error/error_w32.cpp
            ${NSCP_INCLUDEDIR}/str/utf8.cpp
        LIBRARIES
            GTest::gtest_main
            ${Boost_FILESYSTEM_LIBRARY}
            ole32
            wbemuuid
        INCLUDES
            ${NSCP_INCLUDEDIR}
    )
endif()

add_definitions(
    ${NSCP_GLOBAL_DEFINES}
    -D${PLUGIN_API_TARGET}_NOLIB
)

NSCP_CREATE_TEST(
    nscapi_protobuf_test
    SOURCES
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_convert_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_copy_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_exec_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_perfdata_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_query_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_response_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_status_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_submit_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/settings_functions_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/failures_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/settings_functions.hpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_convert.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_copy.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_exec.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_perfdata.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_query.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_response.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_status.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_submit.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/settings_functions.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
    INCLUDES
        ${NSCP_INCLUDEDIR}
)
NSCP_CREATE_TEST(
    nscapi_program_options_test
    SOURCES
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_response.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)
NSCP_CREATE_TEST(
    str_test
    SOURCES
        ${NSCP_INCLUDEDIR}/str/format_test.cpp
        ${NSCP_INCLUDEDIR}/str/number_format_test.cpp
        ${NSCP_INCLUDEDIR}/str/no_locale_test.cpp
        ${NSCP_INCLUDEDIR}/str/xtos_test.cpp
        ${NSCP_INCLUDEDIR}/str/nscp_string_test.cpp
        ${NSCP_INCLUDEDIR}/str/utils_test.cpp
        ${NSCP_INCLUDEDIR}/str/wstring_test.cpp
        ${NSCP_INCLUDEDIR}/str/utf8_test.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
        ${NSCP_INCLUDEDIR}/str/constant_time_test.cpp
        ${NSCP_INCLUDEDIR}/str/saturate_test.cpp
        ${NSCP_INCLUDEDIR}/str/ascii_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)
NSCP_CREATE_TEST(
    nscp_time_test
    SOURCES
        ${NSCP_INCLUDEDIR}/nscp_time_test.cpp
        ${NSCP_INCLUDEDIR}/str/rfc3339_test.cpp
    LIBRARIES
        GTest::gtest
        GTest::gtest_main
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)
NSCP_CREATE_TEST(
    logger_test
    SOURCES
        ${NSCP_INCLUDEDIR}/nsclient/logger/log_level_test.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/log_level.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/log_message_factory_test.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/log_message_factory.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/logger_helper_test.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/logger_helper.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/logger_impl_test.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest
        GTest::gtest_main
        nscp_protobuf
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    settings_helper_test
    SOURCES
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.hpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    settings_object_test
    SOURCES
        ${NSCP_INCLUDEDIR}/nscapi/settings/object_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.hpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# The return-code, report-mode and log-level helpers every plugin links
# (include/nscapi/nscapi_helper.cpp).
NSCP_CREATE_TEST(
    nscapi_helper_test
    SOURCES
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# nscapi::settings_proxy and the alias definitions (nscapi/command_alias.hpp),
# driven through the stub core in nscapi/test_helpers.hpp.
NSCP_CREATE_TEST(
    nscapi_settings_core_test
    SOURCES
        ${NSCP_INCLUDEDIR}/nscapi/settings/proxy_core_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/command_alias_test.cpp
        # The Windows plugin_api DLL does not export the settings_helper
        # symbols command_object::read() needs, so compile them in (see
        # graphite_module_test). Nor the utf8 helpers command_alias.hpp logs
        # through.
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    settings_filter_test
    SOURCES
        ${NSCP_INCLUDEDIR}/nscapi/settings/filter_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/settings/filter.cpp
        ${NSCP_INCLUDEDIR}/nscapi/settings/filter.hpp
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.hpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    settings_proxy_test
    SOURCES
        ${NSCP_INCLUDEDIR}/nscapi/settings/proxy_test.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

if(OPENSSL_FOUND)
    NSCP_CREATE_TEST(
        net_test
        SOURCES
            ${NSCP_INCLUDEDIR}/net/net_test.cpp
            ${NSCP_INCLUDEDIR}/net/payload_limits_test.cpp
            ${NSCP_INCLUDEDIR}/net/web_server_limits_test.cpp
            ${NSCP_INCLUDEDIR}/net/connection_log_throttle_test.cpp
            ${NSCP_INCLUDEDIR}/net/pinger_test.cpp
            ${NSCP_INCLUDEDIR}/net/http/client_test.cpp
            ${NSCP_INCLUDEDIR}/net/http/proxy_config_test.cpp
            ${NSCP_INCLUDEDIR}/net/http/http_client_protocol_test.cpp
            ${NSCP_INCLUDEDIR}/net/socket/allowed_hosts_test.cpp
            ${NSCP_INCLUDEDIR}/net/socket/allowed_hosts.cpp
            ${NSCP_INCLUDEDIR}/net/socket/socket_helpers_test.cpp
            ${NSCP_INCLUDEDIR}/net/socket/connection_test.cpp
            ${NSCP_INCLUDEDIR}/net/nrpe/packet_test.cpp
            ${NSCP_INCLUDEDIR}/net/nrpe/server/parser_test.cpp
            ${NSCP_INCLUDEDIR}/net/nrpe/server/protocol_test.cpp
            ${NSCP_INCLUDEDIR}/net/nrpe/client/nrpe_client_protocol_test.cpp
            ${NSCP_INCLUDEDIR}/net/nsca/nsca_packet_test.cpp
            ${NSCP_INCLUDEDIR}/net/nsca/server/parser_test.cpp
            ${NSCP_INCLUDEDIR}/net/nsca/server/protocol_test.cpp
            ${NSCP_INCLUDEDIR}/net/check_nt/server/parser_test.cpp
            ${NSCP_INCLUDEDIR}/net/check_nt/server/protocol_test.cpp
            ${NSCP_INCLUDEDIR}/net/nsca/client/nsca_client_protocol_test.cpp
            ${NSCP_INCLUDEDIR}/net/check_mk/data_test.cpp
            ${NSCP_INCLUDEDIR}/net/check_mk/client/client_protocol_test.cpp
            ${NSCP_INCLUDEDIR}/net/check_mk/server/server_protocol_test.cpp
            ${NSCP_INCLUDEDIR}/nscpcrypt/nscpcrypt.hpp
            ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.cpp
            ${NSCP_INCLUDEDIR}/net/nrpe/packet.cpp
            ${NSCP_INCLUDEDIR}/net/nsca/nsca_packet.cpp
            ${NSCP_INCLUDEDIR}/bytes/base64.c
            ${NSCP_INCLUDEDIR}/bytes/crc32.cpp
            ${NSCP_INCLUDEDIR}/str/utf8.cpp
        LIBRARIES
            GTest::gtest_main
            nscpcrypt
            ${Boost_FILESYSTEM_LIBRARY}
            ${Boost_DATE_TIME_LIBRARY}
            ${OPENSSL_LIBRARIES}
            $<$<PLATFORM_ID:Windows>:CRYPT32>
        INCLUDES
            ${NSCP_INCLUDEDIR}
            ${OPENSSL_INCLUDE_DIR}
    )
    target_compile_definitions(net_test PRIVATE USE_SSL)
endif()

# Deliberately outside the OpenSSL gate: the NSCA/NRPE legacy crypto helper
# depends only on crypto++ (optional, at nscpcrypt compile time), and the
# strict encryption-name parsing must be exercised in every build flavour.
NSCP_CREATE_TEST(
    nscpcrypt_test
    SOURCES
        ${CMAKE_SOURCE_DIR}/libs/nscpcrypt/nscpcrypt_test.cpp
    LIBRARIES
        GTest::gtest_main
        nscpcrypt
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    metrics_store_map_test
    SOURCES
        ${NSCP_INCLUDEDIR}/metrics/metrics_store_map_test.cpp
        ${NSCP_INCLUDEDIR}/metrics/metrics_store_map.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_THREAD_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# The exposition parser CheckOpenMetrics scrapes exporters with. It is
# standard-library only on purpose: the body comes off the network and the
# parser is the first thing to touch it, so it is tested on its own here. The
# round trip against the agent's own renderer is in the WEBServer test.
NSCP_CREATE_TEST(
    openmetrics_parser_test
    SOURCES
        ${NSCP_INCLUDEDIR}/metrics/openmetrics_parser_test.cpp
        ${NSCP_INCLUDEDIR}/metrics/openmetrics_parser_detail_test.cpp
        ${NSCP_INCLUDEDIR}/metrics/openmetrics_parser_errors_test.cpp
        ${NSCP_INCLUDEDIR}/metrics/openmetrics_parser.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    cron_parser_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/cron/cron_parser_test.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    csv_parser_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/csv/csv_parser_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/csv/csv_parser.hpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    simple_scheduler_test
    SOURCES
        ${NSCP_INCLUDEDIR}/scheduler/simple_scheduler_test.cpp
        ${NSCP_INCLUDEDIR}/scheduler/simple_scheduler.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_CHRONO_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# The Mustache engine (include/mustache/mustache.hpp): the specification's own
# cases, vendored beside it, and the engine's own tests.
NSCP_CREATE_TEST(
    mustache_test
    SOURCES
        ${NSCP_INCLUDEDIR}/mustache/mustache_test.cpp
        ${NSCP_INCLUDEDIR}/mustache/mustache_spec_test.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_JSON_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)
if(TARGET mustache_test)
    target_compile_definitions(
        mustache_test
        PRIVATE MUSTACHE_SPEC_DIR="${NSCP_INCLUDEDIR}/mustache/spec"
    )
endif()

# The document a notification template is rendered against, and the one-line
# templates over it.
NSCP_CREATE_TEST(
    notification_test
    SOURCES
        ${NSCP_INCLUDEDIR}/notification/notification_test.cpp
    LIBRARIES
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    simple_expression_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/expression/expression_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/expression/expression.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_THREAD_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    perf_config_parser_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/perfconfig/perfconfig_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/perfdata_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/perfconfig/perfconfig.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    host_facts_test
    SOURCES
        ${NSCP_INCLUDEDIR}/facts/host_facts_test.cpp
        ${NSCP_INCLUDEDIR}/facts/host_facts.cpp
    LIBRARIES
        GTest::gtest_main
        ${PLUGIN_API_TARGET}
        nscp_protobuf
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    smbios_uuid_test
    SOURCES
        ${NSCP_INCLUDEDIR}/facts/smbios_uuid_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    network_facts_test
    SOURCES
        ${NSCP_INCLUDEDIR}/facts/network_facts_test.cpp
        ${NSCP_INCLUDEDIR}/facts/network_facts.cpp
    LIBRARIES
        GTest::gtest_main
        ${PLUGIN_API_TARGET}
        nscp_protobuf
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    software_facts_test
    SOURCES
        ${NSCP_INCLUDEDIR}/facts/software_facts_test.cpp
        ${NSCP_INCLUDEDIR}/facts/software_facts.cpp
        ${NSCP_INCLUDEDIR}/facts/host_facts.cpp
    LIBRARIES
        GTest::gtest_main
        ${PLUGIN_API_TARGET}
        nscp_protobuf
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    service_task_facts_test
    SOURCES
        ${NSCP_INCLUDEDIR}/facts/service_facts_test.cpp
        ${NSCP_INCLUDEDIR}/facts/service_facts.cpp
        ${PROJECT_SOURCE_DIR}/modules/CheckTaskSched/task_facts_test.cpp
        ${PROJECT_SOURCE_DIR}/modules/CheckTaskSched/task_facts.cpp
    LIBRARIES
        GTest::gtest_main
        ${PLUGIN_API_TARGET}
        nscp_protobuf
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    realtime_helper_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/filter/realtime_helper_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        ${PLUGIN_API_TARGET}
        nscp_protobuf
        nscp_where_filter
        perfconfig_parser
        expression_parser
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_REGEX_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    modern_filter_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper_singleton.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_core_wrapper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        # The core wrapper builds a PB::Facts::FactsRequestMessage in
        # get_facts()/refresh_facts(), so every target that compiles it needs
        # the generated messages to link against - even one that never asks
        # the core for a fact.
        nscp_protobuf
        nscp_where_filter
        perfconfig_parser
        expression_parser
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_REGEX_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    cli_helper_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/threshold_shorthand_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/total_row_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        # plugin_api provides nscapi::protobuf::functions (set_response_bad):
        # build_filter()'s error branches reference it, and only optimized
        # builds fold them away (the test filter's stubs are constant-true), so
        # without this the -O0/Debug link fails.
        ${PLUGIN_API_TARGET}
        nscp_protobuf
        nscp_where_filter
        perfconfig_parser
        expression_parser
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_REGEX_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    filter_matrix_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/filter/filter_matrix_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        ${PLUGIN_API_TARGET}
        nscp_protobuf
        nscp_where_filter
        perfconfig_parser
        expression_parser
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_REGEX_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# The duration converters: units on keywords that count seconds or milliseconds.
NSCP_CREATE_TEST(
    duration_keyword_test
    SOURCES
        ${NSCP_INCLUDEDIR}/check/duration_keyword_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        ${PLUGIN_API_TARGET}
        nscp_protobuf
        nscp_where_filter
        perfconfig_parser
        expression_parser
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_REGEX_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# Errors raised while the records are evaluated end the check UNKNOWN.
NSCP_CREATE_TEST(
    evaluation_errors_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/filter/evaluation_errors_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        ${PLUGIN_API_TARGET}
        nscp_protobuf
        nscp_where_filter
        perfconfig_parser
        expression_parser
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_REGEX_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    filter_rendering_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/filter/filter_rendering_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
        ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        ${PLUGIN_API_TARGET}
        nscp_protobuf
        nscp_where_filter
        perfconfig_parser
        expression_parser
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_REGEX_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    parsers_where_test
    SOURCES
        ${NSCP_INCLUDEDIR}/parsers/where/binary_op_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/helpers_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/list_node_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/node_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/unary_fun_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/unary_op_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/value_node_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/variable_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/perf_generator_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/engine_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/operators_test.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/list_node.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/unary_fun.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/value_node.cpp
        ${NSCP_INCLUDEDIR}/parsers/operators.cpp
        ${NSCP_INCLUDEDIR}/parsers/where.cpp
        ${NSCP_INCLUDEDIR}/parsers/where/grammar/grammar.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_where_filter
        ${Boost_REGEX_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    trend_buffer_test
    SOURCES
        ${NSCP_INCLUDEDIR}/trend/trend_buffer_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    bytes_test
    SOURCES
        ${NSCP_INCLUDEDIR}/bytes/base64_test.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        ${NSCP_INCLUDEDIR}/bytes/crc32_test.cpp
        ${NSCP_INCLUDEDIR}/bytes/crc32.cpp
        ${NSCP_INCLUDEDIR}/bytes/buffer_test.cpp
        ${NSCP_INCLUDEDIR}/bytes/char_buffer_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}/bytes
        ${NSCP_INCLUDEDIR}
)

# unzip_test exercises real archive extraction, so it only makes sense when an
# actual ZIP backend (miniz or libzip) is compiled in. With NSCP_ZIP_BACKEND
# "none" the stub reports every archive as unreadable, so the test is skipped.
if(NOT NSCP_ZIP_BACKEND STREQUAL "none")
    NSCP_CREATE_TEST(
        unzip_test
        SOURCES
            ${NSCP_INCLUDEDIR}/bytes/unzip_test.cpp
            ${NSCP_INCLUDEDIR}/bytes/unzip.cpp
        LIBRARIES
            GTest::gtest_main
            nscp_miniz
            ${Boost_FILESYSTEM_LIBRARY}
        INCLUDES
            ${NSCP_INCLUDEDIR}
    )
endif()

# boost::asio pulls in the platform socket library from its headers alone, so
# a test that merely posts to an io_context still has to link it.
if(WIN32)
    set(NSCP_SOCKET_LIBS ws2_32)
else()
    set(NSCP_SOCKET_LIBS "")
endif()

# On Windows stop_signal::create() formats a failed CreateEvent through
# error::lookup, which lives in error_w32.cpp (and uses utf8.cpp).
set(THREADS_TEST_PLATFORM_SOURCES)
if(WIN32)
    set(THREADS_TEST_PLATFORM_SOURCES
        ${NSCP_INCLUDEDIR}/error/error_w32.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    )
endif()

NSCP_CREATE_TEST(
    threads_test
    SOURCES
        ${NSCP_INCLUDEDIR}/threads/queue_test.cpp
        ${NSCP_INCLUDEDIR}/threads/concurrent_queue_test.cpp
        ${NSCP_INCLUDEDIR}/threads/scoped_thread_group_test.cpp
        ${NSCP_INCLUDEDIR}/threads/guarded_thread_test.cpp
        ${NSCP_INCLUDEDIR}/threads/in_flight_test.cpp
        ${NSCP_INCLUDEDIR}/threads/stop_signal_test.cpp
        ${THREADS_TEST_PLATFORM_SOURCES}
    LIBRARIES
        GTest::gtest_main
        ${Boost_THREAD_LIBRARY}
        ${Boost_CHRONO_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        # guarded_io_context_test posts to a real io_context, and boost::asio
        # pulls in the platform socket library even when nothing opens a socket.
        ${NSCP_SOCKET_LIBS}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# The cache behind the Windows process owners. It makes no Windows calls, so it
# is tested on every platform.
NSCP_CREATE_TEST(
    account_name_cache_test
    SOURCES
        ${NSCP_INCLUDEDIR}/win/account_name_cache_test.cpp
        ${NSCP_INCLUDEDIR}/win/account_name_cache.hpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    scripts_test
    SOURCES
        ${NSCP_INCLUDEDIR}/scripts/script_interface_test.cpp
        ${NSCP_INCLUDEDIR}/scripts/storage_scope_test.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_THREAD_LIBRARY}
        ${Boost_CHRONO_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    check_logfile_test
    SOURCES
        ${CMAKE_SOURCE_DIR}/modules/CheckLogFile/file_reader_test.cpp
        ${CMAKE_SOURCE_DIR}/modules/CheckLogFile/file_reader.hpp
        ${CMAKE_SOURCE_DIR}/modules/CheckLogFile/bookmark_state_test.cpp
        ${CMAKE_SOURCE_DIR}/modules/CheckLogFile/bookmark_state.hpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_SOURCE_DIR}/modules/CheckLogFile
)

NSCP_CREATE_TEST(
    icinga_client_test
    SOURCES
        ${CMAKE_SOURCE_DIR}/modules/IcingaClient/icinga_test.cpp
        # icinga_client.hpp is the other half: the connection settings and the
        # API call itself, which needs the client machinery and a TLS-capable
        # http transport even when the test drives it over plain http.
        ${CMAKE_SOURCE_DIR}/modules/IcingaClient/icinga_client_test.cpp
        ${CMAKE_SOURCE_DIR}/modules/IcingaClient/icinga.cpp
        ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        # The Windows plugin_api DLL does not export the settings_helper
        # symbols icinga_target_object.hpp's read() needs, so compile them in
        # (see client_command_line_parser_test below).
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
        ${NSCP_CLIENT_CPP}
    LIBRARIES
        ${Boost_JSON_LIBRARY}
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${EXTRA_LIBS}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_SOURCE_DIR}/modules/IcingaClient
)


# graphite_client.hpp renders the carbon plaintext lines; the test drives a
# whole submission against a loopback TCP server so the sanitization that
# stops metric-line injection is asserted on the actual byte stream.
NSCP_CREATE_TEST(
    graphite_client_test
    SOURCES
        ${CMAKE_SOURCE_DIR}/modules/GraphiteClient/graphite_client_test.cpp
        ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        ${NSCP_CLIENT_CPP}
    LIBRARIES
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${EXTRA_LIBS}
        # The static (XP) Windows build links OpenSSL statically, and
        # libcrypto's CAPI engine / winstore STORE loader call into the
        # Windows certificate store, so Crypt32 has to be on the link line.
        # The shared build links the OpenSSL import libraries, where the DLL
        # brings its own Crypt32 and the extra entry is harmless. Module
        # targets get it from their own EXTRA_LIBS; a test target has to
        # spell it out (same as net_test / settings_http_test above).
        $<$<PLATFORM_ID:Windows>:CRYPT32>
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_SOURCE_DIR}/modules/GraphiteClient
)
if(OPENSSL_FOUND AND TARGET graphite_client_test)
    # The TLS submission path (deadline-bounded handshake included) only
    # compiles under USE_SSL; build the test with it whenever OpenSSL is
    # available so the handshake-stall timeout case runs.
    target_compile_definitions(graphite_client_test PRIVATE USE_SSL)
    target_include_directories(graphite_client_test PRIVATE ${OPENSSL_INCLUDE_DIR})
    target_link_libraries(graphite_client_test ${OPENSSL_LIBRARIES})
endif()

set(SETTINGS_INI_TEST_SOURCES
    ${NSCP_INCLUDEDIR}/settings/impl/settings_ini_test.cpp
    ${NSCP_INCLUDEDIR}/str/utf8.cpp
)
if(WIN32)
    list(
        APPEND SETTINGS_INI_TEST_SOURCES
        ${NSCP_INCLUDEDIR}/win/credentials.cpp
    )
    list(
        APPEND SETTINGS_INI_TEST_SOURCES
        ${NSCP_INCLUDEDIR}/error/error_w32.cpp
    )
endif()

NSCP_CREATE_TEST(
    settings_test
    SOURCES
        ${NSCP_INCLUDEDIR}/settings/settings_value_test.cpp
        ${NSCP_INCLUDEDIR}/settings/settings_interface_impl_test.cpp
        ${NSCP_INCLUDEDIR}/settings/pending_config_test.cpp
        ${NSCP_INCLUDEDIR}/settings/impl/settings_dummy_test.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
        ${SETTINGS_INI_TEST_SOURCES}
    LIBRARIES
        GTest::gtest_main
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

if(OPENSSL_FOUND)
    # The include/attachment refresh tests build a real INISettings under the
    # http store (that is what an [/includes] entry inside a fetched file
    # produces), so this target needs what settings_ini.hpp pulls in on
    # Windows: the credential store and the win32 error formatter.
    set(SETTINGS_HTTP_TEST_SOURCES
        ${NSCP_INCLUDEDIR}/settings/impl/settings_http_test.cpp
        ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    )
    if(WIN32)
        list(
            APPEND SETTINGS_HTTP_TEST_SOURCES
            ${NSCP_INCLUDEDIR}/win/credentials.cpp
            ${NSCP_INCLUDEDIR}/error/error_w32.cpp
        )
    endif()
    NSCP_CREATE_TEST(
        settings_http_test
        SOURCES
            ${SETTINGS_HTTP_TEST_SOURCES}
        LIBRARIES
            GTest::gtest_main
            ${Boost_FILESYSTEM_LIBRARY}
            ${Boost_THREAD_LIBRARY}
            ${Boost_DATE_TIME_LIBRARY}
            ${OPENSSL_LIBRARIES}
            $<$<PLATFORM_ID:Windows>:CRYPT32>
        INCLUDES
            ${NSCP_INCLUDEDIR}
            ${OPENSSL_INCLUDE_DIR}
    )
    target_compile_definitions(settings_http_test PRIVATE USE_SSL)
endif()

NSCP_CREATE_TEST(
    file_helpers_test
    SOURCES
        ${NSCP_INCLUDEDIR}/file_helpers_test.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# The Checkmk agent line formats the native checks' `fetch-only` modes share
# (include/check/check_mk_format.hpp): header-only, pinned once here.
NSCP_CREATE_TEST(
    check_mk_format_test
    SOURCES
        ${NSCP_INCLUDEDIR}/check/check_mk_format_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    access_policy_test
    SOURCES
        ${NSCP_INCLUDEDIR}/check/access_policy_test.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_REGEX_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# The `script root` resolver shared by every script-carrying module
# (include/scripts/script_root.hpp): header-only, so it is pinned here rather
# than once per module.
NSCP_CREATE_TEST(
    script_root_test
    SOURCES
        ${NSCP_INCLUDEDIR}/scripts/script_root_test.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# The script-file sandbox behind `nscp lua|py list/show/delete` and the
# /api/v2/scripts endpoints (include/scripts/script_files.hpp): header-only and
# shared by LUAScript and PythonScript, so pinned once here.
NSCP_CREATE_TEST(
    script_files_test
    SOURCES
        ${NSCP_INCLUDEDIR}/scripts/script_files_test.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    pid_file_test
    SOURCES
        ${NSCP_INCLUDEDIR}/pid_file_test.cpp
        ${NSCP_INCLUDEDIR}/pid_file.cpp
    LIBRARIES
        GTest::gtest_main
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

if(NOT WIN32)
    NSCP_CREATE_TEST(
        execute_process_test
        SOURCES
            ${NSCP_INCLUDEDIR}/process/execute_process_unix_test.cpp
            ${NSCP_INCLUDEDIR}/process/execute_process_unix.cpp
        LIBRARIES
            GTest::gtest_main
            ${Boost_THREAD_LIBRARY}
        INCLUDES
            ${NSCP_INCLUDEDIR}
    )
endif()

NSCP_CREATE_TEST(
    compat_test
    SOURCES
        ${NSCP_INCLUDEDIR}/compat_test.cpp
        ${NSCP_INCLUDEDIR}/compat.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper_singleton.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_core_wrapper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    pair_hash_test
    SOURCES
        ${NSCP_INCLUDEDIR}/algorithms/pair_hash_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    handle_test
    SOURCES
        ${NSCP_INCLUDEDIR}/handle_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    rrd_buffer_test
    SOURCES
        ${NSCP_INCLUDEDIR}/rrd_buffer_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    sampling_state_test
    SOURCES
        ${NSCP_INCLUDEDIR}/sampling_state_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    time_windows_test
    SOURCES
        ${NSCP_INCLUDEDIR}/time_windows_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# Lua acceptance tests (protobuf-free) - drive the built `nscp` over the Lua
# scripting API. Registered as ctest `*_test` targets so they run under the
# sanitizer environment via tools/sanitizers/run.sh (ctest -R '_test$').
# Each is guarded by the targets of the modules it exercises, not by their
# BUILD_MODULE_ options: those stay ON for a module skipped because a dependency
# is missing.
if(TARGET LUAScript)
    NSCP_ADD_LUA_TEST(lua_selfcheck_test test_selfcheck)
    if(TARGET CheckHelpers)
        NSCP_ADD_LUA_TEST(lua_checks_test test_checks)
        NSCP_ADD_LUA_TEST(lua_check_helpers_test test_check_helpers)
    endif()
    # check_uptime: CheckSystem and CheckSystemUnix both build a CheckSystem target.
    if(TARGET CheckSystem)
        NSCP_ADD_LUA_TEST(lua_uptime_test test_uptime)
    endif()
    if(TARGET NSCAServer AND TARGET NSCAClient)
        NSCP_ADD_LUA_TEST(lua_nsca_test test_nsca)
    endif()
    if(TARGET CheckHelpers AND TARGET NRPEServer AND TARGET NRPEClient)
        NSCP_ADD_LUA_TEST(lua_nrpe_relay_test test_nrpe_relay)
    endif()
    # test_nrpe registers its own check_echo handler, so it only needs the NRPE
    # transport modules (no CheckHelpers).
    if(TARGET NRPEServer AND TARGET NRPEClient)
        NSCP_ADD_LUA_TEST(lua_nrpe_test test_nrpe)
    endif()
    if(TARGET CheckExternalScripts)
        NSCP_ADD_LUA_TEST(lua_ext_script_test test_ext_script)
    endif()
    if(TARGET CheckLogFile)
        NSCP_ADD_LUA_TEST(lua_log_file_test test_log_file)
    endif()
    if(TARGET Scheduler)
        NSCP_ADD_LUA_TEST(lua_scheduler_test test_scheduler)
    endif()
endif()

# client::configuration is what every outbound client module (NRPEClient,
# NSCAClient, ...) shares, so it is built from the same ${NSCP_CLIENT_CPP}
# list those modules use rather than a copy of it.
NSCP_CREATE_TEST(
    client_command_line_parser_test
    SOURCES
        ${NSCP_INCLUDEDIR}/client/command_line_parser_test.cpp
        # How a target takes its keys from its parent (nscapi_targets.cpp is
        # in plugin_api, linked below).
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_targets_test.cpp
        ${NSCP_CLIENT_CPP}
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
        # Compiled in rather than taken from plugin_api: the Windows plugin_api
        # DLL does not export the settings_helper symbols (modules compile this
        # file into themselves via NSCP_DEF_PLUGIN_CPP for the same reason).
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
    LIBRARIES
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
        ${Boost_THREAD_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# Which results a client sends with notify = changes, and the queue that
# sends them (include/client/notification_tracker.hpp, notification_queue.hpp).
NSCP_CREATE_TEST(
    client_notification_tracker_test
    SOURCES
        ${NSCP_INCLUDEDIR}/client/notification_tracker_test.cpp
    LIBRARIES
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
        ${Boost_JSON_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

# The Windows installer's NRPE transport-security preset. installer_lib itself
# is a separate, Windows-only CMake project (it links Msi.lib and is built by
# its own cmake invocation in the build-windows workflow), so only the decision
# header is compiled here - it is free of MSI and of the settings core exactly
# so this test can run everywhere.
NSCP_CREATE_TEST(
    installer_nrpe_mode_test
    SOURCES
        ${CMAKE_SOURCE_DIR}/installer_lib/nrpe_mode_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${CMAKE_SOURCE_DIR}/installer_lib
)

# Whether the registered Visual C++ Redistributable lets the installer's
# VCRuntime feature be deselected. Same arrangement as above: the decision
# lives in a header free of MSI and the registry.
NSCP_CREATE_TEST(
    installer_vcredist_test
    SOURCES
        ${CMAKE_SOURCE_DIR}/installer_lib/vcredist_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${CMAKE_SOURCE_DIR}/installer_lib
)

# What counts as "on" for a CONF_* installer property (CONF_NRPE=enabled,
# CONF_CHECKS=1, ...). Same arrangement again: a header free of MSI.
NSCP_CREATE_TEST(
    installer_conf_flag_test
    SOURCES
        ${CMAKE_SOURCE_DIR}/installer_lib/conf_flag_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${CMAKE_SOURCE_DIR}/installer_lib
)

# Whether a configuration named on the installer's command line counts as
# loaded, loaded with errors the host already lived with, or failed.
NSCP_CREATE_TEST(
    installer_named_config_test
    SOURCES
        ${CMAKE_SOURCE_DIR}/installer_lib/named_config_test.cpp
    LIBRARIES
        GTest::gtest_main
    INCLUDES
        ${CMAKE_SOURCE_DIR}/installer_lib
)
