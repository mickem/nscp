cmake_minimum_required(VERSION 3.10)

WRAP_PROTO(PROTO_PLUGIN_SRC plugin.proto)
WRAP_PROTO(COMMON_PLUGIN_SRC common.proto)
WRAP_PROTO(METRICS_PLUGIN_SRC metrics.proto)
WRAP_PROTO(FACTS_PLUGIN_SRC facts.proto)
WRAP_PROTO(DIAGNOSTICS_PLUGIN_SRC diagnostics.proto)
WRAP_PROTO(DISCOVERY_PLUGIN_SRC discovery.proto)
WRAP_PROTO(FAILURES_PLUGIN_SRC failures.proto)
WRAP_PROTO(HEALTH_PLUGIN_SRC health.proto)
WRAP_PROTO(LOG_PLUGIN_SRC log.proto)
WRAP_PROTO(REGISTRY_PLUGIN_SRC registry.proto)
WRAP_PROTO(SETTINGS_PLUGIN_SRC settings.proto)
WRAP_PROTO(STORAGE_PLUGIN_SRC storage.proto)

set(TARGET nscp_protobuf)

set(SRCS
    ${COMMON_PLUGIN_SRC_C}
    ${PROTO_PLUGIN_SRC_C}
    ${METRICS_PLUGIN_SRC_C}
    ${FACTS_PLUGIN_SRC_C}
    ${DIAGNOSTICS_PLUGIN_SRC_C}
        ${DISCOVERY_PLUGIN_SRC_C}
    ${FAILURES_PLUGIN_SRC_C}
    ${HEALTH_PLUGIN_SRC_C}
    ${LOG_PLUGIN_SRC_C}
    ${REGISTRY_PLUGIN_SRC_C}
    ${SETTINGS_PLUGIN_SRC_C}
    ${STORAGE_PLUGIN_SRC_C}
)
if(WIN32)
    set(SRCS
        ${SRCS}
        plugin.proto
        metrics.proto
        facts.proto
        diagnostics.proto
        discovery.proto
        failures.proto
        health.proto
        log.proto
        registry.proto
        settings.proto
        storage.proto
        common.proto
        ${COMMON_PLUGIN_SRC_H}
        ${PROTO_PLUGIN_SRC_H}
        ${METRICS_PLUGIN_SRC_H}
        ${FACTS_PLUGIN_SRC_H}
        ${DIAGNOSTICS_PLUGIN_SRC_H}
        ${DISCOVERY_PLUGIN_SRC_H}
        ${FAILURES_PLUGIN_SRC_H}
        ${HEALTH_PLUGIN_SRC_H}
        ${LOG_PLUGIN_SRC_H}
        ${REGISTRY_PLUGIN_SRC_H}
        ${SETTINGS_PLUGIN_SRC_H}
        ${STORAGE_PLUGIN_SRC_H}
    )
    if(NOT USE_STATIC_RUNTIME)
        set(SRCS
            ${SRCS}
            ${CMAKE_CURRENT_SOURCE_DIR}/nscp_protobuf.rc
        )
    endif()
endif(WIN32)
NSCP_MAKE_LIBRARY(${TARGET} "${SRCS}")
NSCP_FORCE_INCLUDE(
    ${TARGET}
    ${BUILD_ROOT_FOLDER}/include/nscapi/dll_defines_protobuf.hpp
)

target_link_libraries(${TARGET} ${PROTOBUF_LIBRARY})
if(MSVC)
    target_compile_options(${TARGET} PRIVATE /wd4251)
endif(MSVC)

if(PROTOC_GEN_LUA_FOUND AND (LUA_FOUND OR LUA_SOURCE_FOUND))
    set(TARGET nscp_lua_pb)

    set(SRCS
        ${COMMON_PLUGIN_SRC_LUA_C}
        ${PROTO_PLUGIN_SRC_LUA_C}
        ${METRICS_PLUGIN_SRC_LUA_C}
        ${FACTS_PLUGIN_SRC_LUA_C}
        ${DIAGNOSTICS_PLUGIN_SRC_LUA_C}
        ${DISCOVERY_PLUGIN_SRC_LUA_C}
        ${FAILURES_PLUGIN_SRC_LUA_C}
        ${HEALTH_PLUGIN_SRC_LUA_C}
        ${LOG_PLUGIN_SRC_LUA_C}
        ${REGISTRY_PLUGIN_SRC_LUA_C}
        ${SETTINGS_PLUGIN_SRC_LUA_C}
        ${STORAGE_PLUGIN_SRC_LUA_C}
    )
    if(WIN32)
        set(SRCS
            ${SRCS}
            plugin.proto
            metrics.proto
            facts.proto
            diagnostics.proto
            discovery.proto
            failures.proto
            health.proto
            log.proto
            registry.proto
            settings.proto
            storage.proto
            common.proto
            ${COMMON_PLUGIN_SRC_LUA_H}
            ${PROTO_PLUGIN_SRC_LUA_H}
            ${METRICS_PLUGIN_SRC_LUA_H}
            ${FACTS_PLUGIN_SRC_LUA_H}
            ${DIAGNOSTICS_PLUGIN_SRC_LUA_H}
        ${DISCOVERY_PLUGIN_SRC_LUA_H}
            ${FAILURES_PLUGIN_SRC_LUA_H}
            ${HEALTH_PLUGIN_SRC_LUA_H}
            ${LOG_PLUGIN_SRC_LUA_H}
            ${REGISTRY_PLUGIN_SRC_LUA_H}
            ${SETTINGS_PLUGIN_SRC_LUA_H}
            ${STORAGE_PLUGIN_SRC_LUA_H}
        )
        if(NOT USE_STATIC_RUNTIME)
            set(SRCS
                ${SRCS}
                ${CMAKE_CURRENT_SOURCE_DIR}/nscp_lua_pb.rc
            )
        endif()
    endif(WIN32)
    include_directories(${LUA_INCLUE_DIR})
    include_directories(${LUA_SOURCE_DIR})
    include_directories(${PROJECT_BINARY_DIR}/libs/protobuf)
    add_definitions(${NSCP_GLOBAL_DEFINES})
    add_definitions(-DLUA_COMPAT_MODULE)

    if(MSVC)
        set(CMAKE_CXX_FLAGS
            "${CMAKE_CXX_FLAGS} /wd4267 /wd4244 /wd4702 /wd4800 /wd4275 /wd4251 /wd4100 /wd4125"
        )
    endif(MSVC)

    if(USE_STATIC_RUNTIME)
        add_definitions(-Dlua_protobuf_NOLIB)
    else(USE_STATIC_RUNTIME)
        add_definitions(-Dlua_protobuf_EXPORTS)
    endif(USE_STATIC_RUNTIME)
    NSCP_MAKE_LIBRARY(${TARGET} "${SRCS}")
    NSCP_FORCE_INCLUDE(
        ${TARGET}
        ${BUILD_ROOT_FOLDER}/include/nscapi/dll_defines_protobuf.hpp
    )

    target_link_libraries(
        ${TARGET}
        ${PROTOBUF_LIBRARY}
        nscp_protobuf
        ${LUA_LIBRARIES}
    )
    if(WIN32)
        target_compile_options(${TARGET} PRIVATE /wd4251)
    endif(WIN32)
endif()
