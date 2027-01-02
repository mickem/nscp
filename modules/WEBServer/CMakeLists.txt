cmake_minimum_required(VERSION 3.10)

set(TARGET WEBServer)

project(${TARGET})

# WEBServer links against nscp_mongoose, which is only built when the selected
# web backend's dependencies are satisfied (see NSCP_MONGOOSE_AVAILABLE in
# build/cmake/dependencies.cmake). Fail with a clear message here instead of a
# cryptic "target nscp_mongoose not found" later. Disable this module with
# -DBUILD_MODULE_WEBServer=OFF if you cannot provide the backend.
if(NOT TARGET nscp_mongoose)
    message(
        FATAL_ERROR
        "WEBServer requires the nscp_mongoose library, which was not built "
        "because the NSCP_WEB_BACKEND='${NSCP_WEB_BACKEND}' web backend's "
        "dependencies are not satisfied. Provide the backend dependencies "
        "(mongoose source, or OpenSSL for beast), switch NSCP_WEB_BACKEND, "
        "or disable this module with -DBUILD_MODULE_WEBServer=OFF."
    )
endif()

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

set(SRCS
    ${SRCS}
    "${TARGET}.cpp"
    static_controller.cpp
    token_store.cpp
    user_manager.cpp
    ${NSCP_INCLUDEDIR}/nscp/password_hash.cpp
    grant_store.cpp
    session_manager_interface.cpp
    metrics_handler.cpp
    error_handler.cpp
    event_store.cpp
    result_store.cpp
    modules_controller.cpp
    query_controller.cpp
    results_controller.cpp
    alias_controller.cpp
    scripts_controller.cpp
    upload_staging.cpp
    legacy_controller.cpp
    legacy_command_controller.cpp
    api_controller.cpp
    log_controller.cpp
    info_controller.cpp
    tags_controller.cpp
    facts_controller.cpp
    discovery_controller.cpp
    failures_controller.cpp
    diagnostics_controller.cpp
    settings_controller.cpp
    login_controller.cpp
    metrics_controller.cpp
    openmetrics_controller.cpp
    openmetrics_renderer.cpp
    exporters_controller.cpp
    metadata_controller.cpp
    events_controller.cpp
    web_installer.cpp
    ${NSCP_INCLUDEDIR}/bytes/base64.c
    ${NSCP_INCLUDEDIR}/bytes/unzip.cpp
    ${NSCP_INCLUDEDIR}/client/simple_client.cpp
    ${NSCP_DEF_PLUGIN_CPP}
)

add_definitions(-DMG_ENABLE_HTTP_WEBSOCKET=0)
add_definitions(-DMG_ENABLE_BROADCAST=1)
add_definitions(-DMG_ENABLE_THREADS)
add_definitions(${NSCP_GLOBAL_DEFINES})
if(OPENSSL_FOUND)
    include_directories(${OPENSSL_INCLUDE_DIR})
    add_definitions(-DMG_ENABLE_OPENSSL=1)
    add_definitions(-DMG_DISABLE_PFS=1)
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
include_directories(../../libs/mongoose-cpp)

if(WIN32)
    set(SRCS
        ${SRCS}
        "${TARGET}.h"
        ${NSCP_INCLUDEDIR}/client/simple_client.hpp
        ${NSCP_INCLUDEDIR}/metrics/metrics_store_map.hpp
        ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.hpp
        info_controller.hpp
        tags_controller.hpp
        facts_controller.hpp
        discovery_controller.hpp
        failures_controller.hpp
        diagnostics_controller.hpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/perf_json.hpp
        etag.hpp
        settings_controller.hpp
        metrics_controller.hpp
        openmetrics_controller.hpp
        openmetrics_renderer.hpp
        exporters_controller.hpp
        metadata_controller.hpp
        results_controller.hpp
        result_store.hpp
        ${NSCP_DEF_PLUGIN_HPP}
    )
endif(WIN32)

add_library(${TARGET} MODULE ${SRCS})
NSCP_DEBUG_SYMBOLS(${TARGET})
OPENSSL_LINK_FIX(${TARGET})

target_link_libraries(
    ${TARGET}
    nscp_client
    ${Boost_JSON_LIBRARY}
    nscp_net
    ${Boost_FILESYSTEM_LIBRARY}
    ${Boost_DATE_TIME_LIBRARY}
    ${Boost_REGEX_LIBRARY}
    ${NSCP_DEF_PLUGIN_LIB}
    ${EXTRA_LIBS}
    nscp_mongoose
    nscp_miniz
    expression_parser
    # What /api/v2/discovery answers, shared with `nscp discovery`.
    nscp_discovery
)
include(${BUILD_CMAKE_FOLDER}/module.cmake)

NSCP_CREATE_TEST(
    ${TARGET}_test
    SOURCES
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
        token_store_test.cpp
        token_store.cpp
        grant_store_test.cpp
        grant_store.cpp
        session_manager_interface_test.cpp
        session_manager_interface.cpp
        user_manager.cpp
        user_manager_test.cpp
        ${NSCP_INCLUDEDIR}/nscp/password_hash.cpp
        ${NSCP_INCLUDEDIR}/nscp/password_hash_test.cpp
        # Header-only and shared with the plugin loader, which applies the same
        # rule to a [/modules] entry: ${NSCP_INCLUDEDIR}/nscp/name_safety.hpp.
        ${NSCP_INCLUDEDIR}/nscp/name_safety_test.cpp
        auth_rate_limiter_test.cpp
        etag_test.cpp
        error_handler.cpp
        error_handler_test.cpp
        metrics_handler.cpp
        metrics_handler_test.cpp
        openmetrics_renderer.cpp
        openmetrics_renderer_test.cpp
        # The renderer's output read back through the scraper's parser.
        openmetrics_roundtrip_test.cpp
        # The flat JSON renderer shared with the core (failed-check context).
        ${NSCP_INCLUDEDIR}/metrics/metrics_json_test.cpp
        ${NSCP_INCLUDEDIR}/metrics/openmetrics_parser.cpp
        event_store.cpp
        event_store_test.cpp
        result_store.cpp
        result_store_test.cpp
        web_installer.cpp
        web_installer_test.cpp
        static_controller.cpp
        static_controller_test.cpp
        # The REST controllers against real stores and a fake core.
        rest_controllers_test.cpp
        rest_controllers_test_support.hpp
        events_controller.cpp
        failures_controller.cpp
        log_controller.cpp
        login_controller.cpp
        metrics_controller.cpp
        openmetrics_controller.cpp
        exporters_controller.cpp
        results_controller.cpp
        tags_controller.cpp
        # The ones that change or run something. simple_client.cpp, behind the
        # legacy /console/exec, is replaced by a stand-in in the test.
        rest_admin_controllers_test.cpp
        legacy_command_controller.cpp
        legacy_controller.cpp
        modules_controller.cpp
        query_controller.cpp
        scripts_controller.cpp
        settings_controller.cpp
        upload_staging.cpp
        upload_staging_test.cpp
        ${NSCP_INCLUDEDIR}/bytes/base64.c
        ${NSCP_INCLUDEDIR}/bytes/unzip.cpp
        ${NSCP_INCLUDEDIR}/net/socket/allowed_hosts.cpp
        # web_installer.cpp pulls in net/http/client.hpp which references
        # socket_helpers::tls_method_parser / verify_mode_parser at link
        # time, even though our tests never go through the HTTP path
        # (from_path code path skips it).
        ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.cpp
        # NSC_LOG_ERROR / NSC_DEBUG_MSG in session_manager_interface.cpp
        # resolve through nscapi::plugin_singleton -> core_wrapper::log /
        # should_log. The wrapper itself is defined in nscapi_core_wrapper.cpp;
        # nscapi_helper.cpp provides logging::matches() that should_log()
        # delegates to; the helper_singleton instance is declared by the
        # test entry point.
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper_singleton.cpp
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_core_wrapper.cpp
        # What the query and scripts controllers build and read messages with.
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_exec.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_perfdata.cpp
        ${NSCP_INCLUDEDIR}/nscapi/protobuf/functions_status.cpp
    LIBRARIES
        ${Boost_JSON_LIBRARY}
        GTest::gtest
        GTest::gtest_main
        # openmetrics_renderer.cpp walks PB::Metrics messages, so the test
        # needs the generated protobuf code (and the dependency that puts
        # protobuf/metrics.pb.h in the build tree before we compile).
        nscp_protobuf
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_REGEX_LIBRARY}
        ${EXTRA_LIBS}
        nscp_mongoose
        nscp_miniz
        expression_parser
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/mongoose-cpp
)
# The nscapi headers above declare their public API with NSCAPI_EXPORT, which
# expands to __declspec(dllimport) when consumers include them. We compile
# the matching cpp files directly into this test binary (so the symbols are
# locally defined, not imported), which produces C4273 / LNK4217 dll-linkage
# mismatch noise on MSVC. plugin_api_NOLIB neuters the macro to "" so both
# sides agree: no dllexport, no dllimport, just a plain symbol. See
# include/nscapi/dll_defines.hpp for the macro definition.
#
# Guarded because NSCP_CREATE_TEST is a no-op when NSCP_BUILD_TESTS=OFF, so the
# ${TARGET}_test target does not exist in that configuration.
if(NSCP_BUILD_TESTS)
    target_compile_definitions(${TARGET}_test PRIVATE plugin_api_NOLIB)
endif()

# The mongoose wrapper tests link against nscp_mongoose. They live here (rather
# than in tests/CMakeLists.txt) so they are only configured/built when the
# WEBServer module is built - the same condition under which nscp_mongoose
# (EXCLUDE_FROM_ALL) is built at all.
set(MONGOOSE_CPP_DIR ${CMAKE_SOURCE_DIR}/libs/mongoose-cpp)

# Shared (backend-independent) test sources.
set(MONGOOSE_WRAPPER_TEST_SOURCES
    ${MONGOOSE_CPP_DIR}/Request_test.cpp
    ${MONGOOSE_CPP_DIR}/Response_test.cpp
    ${MONGOOSE_CPP_DIR}/StreamResponse_test.cpp
    ${MONGOOSE_CPP_DIR}/string_response_test.cpp
    ${MONGOOSE_CPP_DIR}/Helpers_test.cpp
    ${MONGOOSE_CPP_DIR}/Controller_test.cpp
    ${MONGOOSE_CPP_DIR}/MatchController_test.cpp
    ${MONGOOSE_CPP_DIR}/RegexController_test.cpp
)

# Per-backend additions. Beast tests depend on the symbols that
# ServerBeastImpl.cpp compiles into nscp_mongoose, plus Boost.Coroutine
# / Boost.Context for the spawn-based test client. Mongoose tests
# compile mongoose.c into the test exe to get a private copy of the
# C-API symbols (which nscp_mongoose doesn't export).
set(_nscp_wrapper_test_backend_libs)
if(NSCP_WEB_BACKEND STREQUAL "beast")
    list(
        APPEND MONGOOSE_WRAPPER_TEST_SOURCES
        ${MONGOOSE_CPP_DIR}/ServerBeastImpl_test.cpp
    )
    list(
        APPEND _nscp_wrapper_test_backend_libs
        ${Boost_COROUTINE_LIBRARY}
        ${Boost_CONTEXT_LIBRARY}
    )
else()
    list(
        APPEND MONGOOSE_WRAPPER_TEST_SOURCES
        ${MONGOOSE_CPP_DIR}/Server_test.cpp
        ${MONGOOSE_INCLUDE_DIR}/mongoose.c
    )
    # Source properties are directory-scoped, so this directory's copy of
    # the vendored C source needs its own call.
    nscp_quiet_vendored_mongoose(${MONGOOSE_INCLUDE_DIR}/mongoose.c)
endif()

NSCP_CREATE_TEST(
    mongoose_wrapper_test
    SOURCES
        ${MONGOOSE_WRAPPER_TEST_SOURCES}
    LIBRARIES
        GTest::gtest_main
        nscp_mongoose
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_REGEX_LIBRARY}
        ${_nscp_wrapper_test_backend_libs}
    INCLUDES
        ${MONGOOSE_CPP_DIR}
        ${NSCP_INCLUDEDIR}
)
# NSCP_CREATE_TEST is a no-op when NSCP_BUILD_TESTS is off, so everything that
# decorates the target has to be guarded too (same pattern as CheckDisk /
# CheckSecurity) - an unguarded call aborts the configure of a test-less build.
if(TARGET mongoose_wrapper_test)
    if(NSCP_WEB_BACKEND STREQUAL "mongoose")
        target_include_directories(
            mongoose_wrapper_test
            PRIVATE
                ${MONGOOSE_INCLUDE_DIR}
        )
    endif()
    if(OPENSSL_FOUND)
        if(NSCP_WEB_BACKEND STREQUAL "mongoose")
            target_compile_definitions(
                mongoose_wrapper_test
                PRIVATE
                    MG_ENABLE_OPENSSL=1
                    MG_DISABLE_PFS=1
            )
        endif()
        target_include_directories(
            mongoose_wrapper_test
            PRIVATE
                ${OPENSSL_INCLUDE_DIR}
        )
        target_link_libraries(mongoose_wrapper_test ${OPENSSL_LIBRARIES})
        if(WIN32)
            target_link_libraries(mongoose_wrapper_test CRYPT32)
        endif()
    endif()
    target_compile_definitions(
        mongoose_wrapper_test
        PRIVATE
            MG_ENABLE_HTTP_WEBSOCKET=0
            MG_ENABLE_BROADCAST=1
            MG_ENABLE_THREADS
    )
endif()

# Make sure the test process can locate runtime DLLs (gtest_main, nscp_mongoose,
# boost, openssl, ...) regardless of how it is launched (ctest, IDE runner,
# debugger). We copy every DLL the test depends on next to the exe at build
# time using $<TARGET_RUNTIME_DLLS> (CMake >= 3.21).
#
# Note: in fully-static configurations (e.g. the legacy v141_xp / static-CRT
# build) $<TARGET_RUNTIME_DLLS:...> evaluates to an empty list, which would
# leave the post-build command as `cmake -E copy_if_different <destdir>` -
# i.e. a destination with no source files. cmake then prints its `-E` usage
# banner and exits 1, breaking the build with MSB3073. Guard the command
# with $<BOOL:...> so it degenerates into `cmake -E true` (a no-op exit 0)
# whenever there is nothing to copy.
if(WIN32 AND NSCP_BUILD_TESTS)
    set(_runtime_dlls "$<TARGET_RUNTIME_DLLS:mongoose_wrapper_test>")
    set(_have_dlls "$<BOOL:${_runtime_dlls}>")
    add_custom_command(
        TARGET mongoose_wrapper_test
        POST_BUILD
        COMMAND
            ${CMAKE_COMMAND} -E $<IF:${_have_dlls},copy_if_different,true>
            ${_runtime_dlls}
            $<${_have_dlls}:$<TARGET_FILE_DIR:mongoose_wrapper_test>>
        COMMAND_EXPAND_LISTS
    )
endif()
