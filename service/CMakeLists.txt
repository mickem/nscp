cmake_minimum_required(VERSION 3.10)

set(TARGET nscp)

project(service)
include_directories(${BOOST_INCLUDE_DIRS})
# command_module_map.hpp, written by the top-level CMakeLists.txt.
include_directories(${NSCP_GENERATED_INCLUDEDIR})
# Include path for the zip backend: vendored miniz on Windows, system libzip
# elsewhere. The nscp_miniz target propagates the right path either way, but
# legacy direct includes need this fallback while the source still uses
# unqualified <miniz.h>.
link_directories(${BOOST_LIB_DIRS})

if(MINIZ_FOUND)
    include_directories(${MINIZ_INCLUDE_DIR})
    add_definitions(-DMINIZ)
endif()
set(service_SRCS
    NSClient++.cpp
    core_api.cpp
    fatal_handler.cpp
    path_manager.cpp
    plugins/plugin_manager.cpp
    plugins/command_hints.cpp
    plugins/master_plugin_list.cpp
    plugins/dll_plugin.cpp
    plugins/plugin_cache.cpp
    plugins/zip_plugin.cpp
    ${NSCP_INCLUDEDIR}/bytes/unzip.cpp
    ${NSCP_INCLUDEDIR}/str/utf8.cpp
    # logger
    logger/nsclient_logger.cpp
    logger/simple_file_logger.cpp
    settings_query_handler.cpp
    registry_query_handler.cpp
    storage_query_handler.cpp
    storage_manager.cpp
    storage_file_backend.cpp
    storage_files.cpp
    # Empty unless NSCP_HAVE_SQLITE (linking nscp_sqlite defines it).
    storage_sqlite_backend.cpp
    # `nscp storage`: the store from the command line.
    storage_admin.cpp
    storage_export.cpp
    storage_cli.cpp
    ${NSCP_INCLUDEDIR}/bytes/base64.c
    cli_parser.cpp
    settings_client.cpp
    discovery_client.cpp
    ${NSCP_INCLUDEDIR}/scheduler/simple_scheduler.cpp
    scheduler_handler.cpp
    ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_convert.cpp
    ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_copy.cpp
    ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_exec.cpp
    ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_perfdata.cpp
    ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_query.cpp
    ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_response.cpp
    ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_status.cpp
    ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_submit.cpp
    ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
    # Logger
    ${NSCP_INCLUDEDIR}/nsclient/logger/log_level.cpp
    ${NSCP_INCLUDEDIR}/nsclient/logger/logger_helper.cpp
    ${NSCP_INCLUDEDIR}/nsclient/logger/log_message_factory.cpp
    ${NSCP_INCLUDEDIR}/pid_file.cpp
    ${NSCP_INCLUDEDIR}/nscp/layout_migration.cpp
    ../resources/nsclient.ico
)

if(WIN32)
    set(service_SRCS
        ${service_SRCS}
        ${NSCP_INCLUDEDIR}/win/service_control.cpp
        windows_ca_store.cpp
        windows_ca_store.hpp
        ${NSCP_INCLUDEDIR}/win/acl.cpp
        ${NSCP_INCLUDEDIR}/win/acl.hpp
    )
    set(EXTRA_LIBS
        ${EXTRA_LIBS}
        CRYPT32
        ADVAPI32
    )
    set(service_SRCS
        ${service_SRCS}
        NSClient++.h
        NSClient++.rc
        ${NSCP_INCLUDEDIR}/str/utf8.hpp
        core_api.h
        fatal_handler.hpp
        settings_client.hpp
        discovery_client.hpp
        cli_parser.hpp
        ${NSCP_INCLUDEDIR}/scheduler/simple_scheduler.hpp
        scheduler_handler.hpp
        path_manager.hpp
        storage_manager.hpp
        storage_backend.hpp
        storage_file_backend.hpp
        storage_files.hpp
        storage_sqlite_backend.hpp
        storage_admin.hpp
        storage_export.hpp
        storage_cli.hpp
        commands.hpp
        exec_registry.hpp
        channels.hpp
        routers.hpp
        ${NSCP_ERROR_CPP}
        ${NSCP_ERROR_HPP}
        # logger
        logger/nsclient_logger.hpp
        logger/simple_file_logger.hpp
        settings_query_handler.hpp
        registry_query_handler.hpp
        storage_query_handler.hpp
        plugins/plugin_manager.hpp
        plugins/command_hints.hpp
        plugins/dll_plugin.h
        plugins/plugin_interface.hpp
        plugins/plugin_list.hpp
        plugins/plugin_cache.hpp
        plugins/zip_plugin.h
        plugins/master_plugin_list.hpp
        service_manager.hpp
        # ${NSCP_INCLUDEDIR}/config.h
        ${NSCP_INCLUDEDIR}/win/com_helpers.hpp
        ${NSCP_INCLUDEDIR}/dll/dll.hpp
        ${NSCP_INCLUDEDIR}/dll/impl_unix.hpp
        ${NSCP_INCLUDEDIR}/dll/impl_w32.hpp
        ${NSCP_INCLUDEDIR}/service/system_service.hpp
        ${NSCP_INCLUDEDIR}/service/win32_service.hpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.hpp
        # Logger
        ${NSCP_INCLUDEDIR}/nsclient/logger/logger_impl.hpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/log_level.hpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/logger.hpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/logger_helper.hpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/log_message_factory.hpp
        ${NSCP_INCLUDEDIR}/pid_file.hpp
        ${NSCP_INCLUDEDIR}/threads/guarded_thread.hpp
        ${NSCP_INCLUDEDIR}/threads/guarded_io_context.hpp
        ${NSCP_INCLUDEDIR}/threads/scoped_thread_group.hpp
        ${NSCP_INCLUDEDIR}/threads/stop_requested.hpp
        ${NSCP_INCLUDEDIR}/win/shellapi.cpp
        ${NSCP_INCLUDEDIR}/win/shellapi.hpp
        # Protobuf
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_convert.hpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_copy.hpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_exec.hpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_perfdata.hpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_query.hpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_response.hpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_status.hpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_submit.hpp
    )
    # SET(service_SRCS ${service_SRCS}
    # ${CMAKE_CURRENT_SOURCE_DIR}/NSClient++.manifest )

    add_definitions(-D_WIN32_DCOM)
endif(WIN32)

add_definitions(
    ${NSCP_GLOBAL_DEFINES}
    -D${PLUGIN_API_TARGET}_NOLIB
)

# Add python
if(WIN32)
    set(service_SRCS
        ${service_SRCS}
        ${NSCP_INCLUDEDIR}/breakpad/exception_handler_win32.cpp
        ${NSCP_INCLUDEDIR}/breakpad/exception_handler_win32.hpp
    )
    set(EXTRA_LIBS
        ${EXTRA_LIBS}
        psapi
    )
endif(WIN32)

if(OPENSSL_FOUND)
    # Fleet onboarding (`nscp enroll`) and the fleet configuration sync loop
    # (fleet_sync, started at boot when the enrollment manifest exists) - see
    # libs/onboarding. Only available when OpenSSL is present.
    add_definitions(-DHAVE_ONBOARDING)
    # The facts document's hash is an OpenSSL digest (service/fact_repository.hpp);
    # without OpenSSL the inventory is still collected and served, it just has
    # no hash. Directory scoped, so the unit tests below see it too - and they
    # need the library itself, which they do not get through onboarding.
    add_definitions(-DHAVE_OPENSSL)
    set(FACTS_HASH_LIBS ${OPENSSL_LIBRARIES})
    include_directories(${OPENSSL_INCLUDE_DIR})
    set(service_SRCS
        ${service_SRCS}
        fleet_sync.cpp
        fleet_sync.hpp
    )
    # fleet_sync talks HTTPS/mTLS through net/http/client.hpp, which only
    # compiles its TLS transport under USE_SSL. Scoped to this file to keep
    # the rest of the service target unchanged.
    set_source_files_properties(
        fleet_sync.cpp
        PROPERTIES
            COMPILE_DEFINITIONS
                USE_SSL
    )
    set(EXTRA_LIBS
        ${EXTRA_LIBS}
        onboarding
    )
    if(NSCP_SELF_UPDATE)
        # cli_parser.cpp has the `update` context only with this defined.
        add_definitions(-DHAVE_SELF_UPDATE)
        # `nscp update` (update_cli): the transport, download and installer half
        # of self-update; what it decides on is libs/update. HTTPS for the same
        # reason as fleet_sync. The legacy (Windows XP) build has its own
        # package, and the static runtime is the only thing that tells it apart.
        set(service_SRCS
            ${service_SRCS}
            update_cli.cpp
            update_cli.hpp
        )
        if(USE_STATIC_RUNTIME)
            set(UPDATE_CLI_DEFINITIONS "USE_SSL;NSCP_UPDATE_LEGACY_WINDOWS")
        else()
            set(UPDATE_CLI_DEFINITIONS "USE_SSL")
        endif()
        set_source_files_properties(
            update_cli.cpp
            PROPERTIES
                COMPILE_DEFINITIONS
                    "${UPDATE_CLI_DEFINITIONS}"
        )
        if(APPLE)
            # Runs the macOS installer (system_exec::run).
            set(service_SRCS
                ${service_SRCS}
                ${NSCP_INCLUDEDIR}/process/exec_command.cpp
            )
        endif()
        set(EXTRA_LIBS
            ${EXTRA_LIBS}
            nscp_update
        )
        if(WIN32)
            # update_cli: MsiLocateComponent (is this the installed agent?) and
            # WinHTTP (has Windows fetched the release server's root certificate?).
            set(EXTRA_LIBS
                ${EXTRA_LIBS}
                msi
                winhttp
            )
        endif()
    endif()
    # The sync itself, stepped by hand against a scripted fleet server (see
    # fleet_seams). It needs what the service links for it: the http client's
    # library, and boost::chrono for the interruptible sleep.
    set(FLEET_SYNC_TEST_SRCS
        fleet_sync.cpp
        fleet_sync.hpp
        fleet_sync_test.cpp
        fleet_settings.hpp
        fleet_settings_test.cpp
        ${NSCP_INCLUDEDIR}/bytes/unzip.cpp
    )
    set(FLEET_SYNC_TEST_LIBS
        nscp_net
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_CHRONO_LIBRARY}
    )
endif(OPENSSL_FOUND)

NSCP_MAKE_EXE_SBIN(${TARGET} "${service_SRCS}")
set_target_properties(
    ${TARGET}
    PROPERTIES
        FOLDER
            "core"
)

# if(WIN32) SET_TARGET_PROPERTIES(${TARGET} PROPERTIES LINK_FLAGS
# "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\"
# /SUBSYSTEM:CONSOLE") endif()
target_link_libraries(
    ${TARGET}
    ${CMAKE_THREAD_LIBS_INIT}
    ${Boost_FILESYSTEM_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${Boost_THREAD_LIBRARY}
    # boost::this_thread::sleep_for (fleet_sync's interruptible poll wait) pulls
    # in boost::chrono::steady_clock, which is not header-only.
    ${Boost_CHRONO_LIBRARY}
    ${PROTOBUF_LIBRARY}
    ${ICONV_LIBRARIES}
    ${EXTRA_LIBS}
    nscp_protobuf
    settings_manager
    expression_parser
    nscp_miniz
    # The store (storage_manager): SQLite when the build has it, and an empty
    # target that selects the file store when it was configured without.
    nscp_sqlite
    ${Boost_JSON_LIBRARY}
    nscp_net
    # `nscp discovery`: what /api/v2/discovery answers, shared with WEBServer.
    nscp_discovery
)

source_group("NSCP API" REGULAR_EXPRESSION .*include/nscapi/.*)
source_group("Settings" REGULAR_EXPRESSION .*include/settings/.*)
# SOURCE_GROUP("Common Files" REGULAR_EXPRESSION .*include/.*)
source_group("Log" REGULAR_EXPRESSION .*/logger/.*)

NSCP_CREATE_TEST(
    service_test
    SOURCES
        cron_test.cpp
        # cron_test constructs a scheduler, whose destructor now stops it.
        ${NSCP_INCLUDEDIR}/scheduler/simple_scheduler.cpp
        path_manager.cpp
        path_manager_test.cpp
        # Path handling driven through the real settings registry rather than a
        # stub, so the join between the two is covered and not just each half.
        path_settings_integration_test.cpp
        # The rooting rule on its own. Header-only and dependency-free, so it
        # rides along here rather than carrying a target of its own.
        ${NSCP_INCLUDEDIR}/nscp/path_rooting_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
        acl_test.cpp
        ${NSCP_INCLUDEDIR}/win/acl.cpp
        # Which account that is about, and the warnings: rules without Windows.
        service_account_test.cpp
        ${NSCP_INCLUDEDIR}/nscp/service_account.hpp
        # What is done with those ACL calls when the shared folder is prepared.
        # Windows only, like acl_test: both compile to nothing elsewhere.
        shared_folder_test.cpp
        shared_folder.hpp
        ${NSCP_INCLUDEDIR}/nscp/layout_migration.cpp
        # Looking at the migration's destination before restricting it.
        layout_destination_test.cpp
        permissions_test.cpp
        permissions.hpp
        tag_repository_test.cpp
        tag_repository.hpp
        fact_repository_test.cpp
        fact_repository.hpp
        failed_check_store_test.cpp
        failed_check_store.hpp
        metrics_snapshot.hpp
        diagnostics_snapshot.hpp
        diagnostics_round.hpp
        diagnostics_round_test.cpp
        failure_report_test.cpp
        failure_report.hpp
        ${FLEET_SYNC_TEST_SRCS}
        metrics_prune_test.cpp
        metrics_prune.hpp
        reload_request_test.cpp
        reload_request.hpp
        reload_status_test.cpp
        reload_status.hpp
        core_settings_test.cpp
        core_settings.hpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/diagnostics_json_test.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/diagnostics_json.hpp
        ../include/parsers/cron/cron_parser.hpp
        ${NSCP_INCLUDEDIR}/win/shellapi.cpp
    LIBRARIES
        ${Boost_JSON_LIBRARY}
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
        ${EXTRA_LIBS}
        ${FACTS_HASH_LIBS}
        ${FLEET_SYNC_TEST_LIBS}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        settings_manager
        nscp_miniz
        expression_parser
    INCLUDES
        ${NSCP_INCLUDEDIR}
)
if(WIN32)
    set(service_test_SRCS ${NSCP_INCLUDEDIR}/error/error_w32.cpp)
else()
    set(service_test_SRCS)
endif()

if(WIN32)
    NSCP_CREATE_TEST(
        error_w32_test
        SOURCES
            ${NSCP_INCLUDEDIR}/error/error_w32.cpp
            ${NSCP_INCLUDEDIR}/error/error_w32_test.cpp
            ${NSCP_INCLUDEDIR}/str/utf8.cpp
        LIBRARIES
            GTest::gtest_main
        INCLUDES
            ${NSCP_INCLUDEDIR}
    )

    NSCP_CREATE_TEST(
        windows_ca_store_test
        SOURCES
            windows_ca_store.cpp
            windows_ca_store_test.cpp
            ${NSCP_INCLUDEDIR}/bytes/base64.c
        LIBRARIES
            GTest::gtest_main
            ${Boost_FILESYSTEM_LIBRARY}
            CRYPT32
        INCLUDES
            ${NSCP_INCLUDEDIR}
            ${CMAKE_CURRENT_SOURCE_DIR}
    )
endif()

NSCP_CREATE_TEST(
    fatal_handler_test
    SOURCES
        fatal_handler.cpp
        fatal_handler_test.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/logger_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# settings_query_handler drives the process-wide settings manager, so the test
# needs the same pieces the service links for it: the settings manager itself,
# the plugin cache (plugin id -> name), boost::json for template registration
# and the protobuf helpers.
NSCP_CREATE_TEST(
    settings_query_handler_test
    SOURCES
        settings_query_handler.cpp
        settings_query_handler_test.cpp
        plugins/plugin_cache.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_query.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_response.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/log_level.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/logger_helper.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/log_message_factory.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        ${Boost_JSON_LIBRARY}
        GTest::gtest_main
        ${NSCP_DEF_PLUGIN_LIB}
        ${EXTRA_LIBS}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_FILESYSTEM_LIBRARY}
        settings_manager
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)

NSCP_CREATE_TEST(
    plugins_test
    SOURCES
        plugins/master_plugin_list.cpp
        plugins/master_plugin_list_test.cpp
        plugins/plugin_cache.cpp
        plugins/plugin_cache_test.cpp
        plugins/plugin_manager.cpp
        plugins/plugin_manager_test.cpp
        plugins/command_hints.cpp
        plugins/command_hints_test.cpp
        plugins/plugin_interface_test.cpp
        plugins/dll_plugin.cpp
        plugins/dll_plugin_test.cpp
        plugins/plugin_list_test.cpp
        plugins/zip_plugin.cpp
        plugins/zip_plugin_test.cpp
        plugins/zip_bundle_test.cpp
        plugins/plugin_manager_dispatch_test.cpp
        plugins/plugin_manager_discovery_test.cpp
        plugins/plugin_manager_exec_test.cpp
        plugins/zip_test_writer.hpp
        commands_test.cpp
        commands.hpp
        registry_query_handler.cpp
        registry_query_handler_test.cpp
        # The core's key/value store and the handler plugins reach it through.
        # Here rather than in a target of its own because the handler needs a
        # plugin_manager, which this target already builds.
        # The file store is built and tested in every build; the SQLite store
        # and its tests only when nscp_sqlite brings SQLite (NSCP_HAVE_SQLITE).
        storage_manager.cpp
        storage_file_backend.cpp
        storage_files.cpp
        storage_sqlite_backend.cpp
        storage_query_handler.cpp
        storage_test.cpp
        storage_backend_test.cpp
        storage_test_helpers.hpp
        # `nscp storage`, driven without a process.
        storage_admin.cpp
        storage_export.cpp
        storage_cli.cpp
        storage_cli_test.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        ${NSCP_INCLUDEDIR}/bytes/unzip.cpp
        path_manager.cpp
        ${service_test_SRCS}
        ${NSCP_INCLUDEDIR}/win/shellapi.cpp
        # Restricts the store's folder (storage_files.cpp); empty elsewhere.
        ${NSCP_INCLUDEDIR}/win/acl.cpp
    LIBRARIES
        ${Boost_JSON_LIBRARY}
        # gmock_main, not gtest_main: dll_plugin_test.cpp uses EXPECT_THAT with
        # a gmock matcher. See NSCP_GMOCK_MAIN in the top-level CMakeLists.
        ${NSCP_GMOCK_MAIN}
        ${NSCP_DEF_PLUGIN_LIB}
        ${EXTRA_LIBS}
        ${FACTS_HASH_LIBS}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        settings_manager
        nscp_miniz
        nscp_sqlite
        # socket_helpers::adopt_file_owner, for the SQLite store.
        nscp_net
        expression_parser
    INCLUDES
        ${NSCP_INCLUDEDIR}
)

NSCP_CREATE_TEST(
    service_logger_test
    SOURCES
        logger/simple_file_logger.cpp
        logger/simple_file_logger_test.cpp
        logger/nsclient_logger.cpp
        logger/nsclient_logger_test.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/log_level.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/logger_helper.cpp
        ${NSCP_INCLUDEDIR}/nsclient/logger/log_message_factory.cpp
        ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
        ${service_test_SRCS}
        ${NSCP_INCLUDEDIR}/win/shellapi.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
        settings_manager
        ${EXTRA_LIBS}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_REGEX_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)
