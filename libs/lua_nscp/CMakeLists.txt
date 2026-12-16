cmake_minimum_required(VERSION 3.10)

if(LUA_FOUND OR LUA_SOURCE_FOUND)
    set(TARGET lua_nscp)

    set(SRCS
        lua_core.cpp
        lua_cpp.cpp
        lua_script.cpp
        ${NSCP_INCLUDEDIR}/scripts/script_nscp.cpp
        # script_nscp.cpp checks what a script stores is UTF-8. The Windows
        # plugin_api DLL does not export utf8, and not every binary linking
        # this library compiles its own copy; one that does simply never pulls
        # this member out of the archive.
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    )

    if(WIN32)
        set(SRCS
            ${SRCS}
            ${NSCP_INCLUDEDIR}/lua/lua_core.hpp
            ${NSCP_INCLUDEDIR}/lua/lua_cpp.hpp
            ${NSCP_INCLUDEDIR}/lua/lua_script.hpp
            ${NSCP_INCLUDEDIR}/scripts/script_interface.hpp
            ${NSCP_INCLUDEDIR}/scripts/script_nscp.hpp
        )
    endif(WIN32)
    include_directories(${LUA_INCLUDE_DIR})

    if(PROTOC_GEN_LUA_FOUND)
        add_definitions(-DHAVE_LUA_PB)
        include_directories(${NSCP_PROJECT_BINARY_DIR}/libs/lua_pb)
        include_directories(${NSCP_PROJECT_BINARY_DIR}/libs/protobuf)
    endif()

    add_definitions(${NSCP_GLOBAL_DEFINES})

    add_library(${TARGET} STATIC ${SRCS})
    NSCP_DEBUG_SYMBOLS(${TARGET})

    if(PROTOC_GEN_LUA_FOUND)
        target_link_libraries(
            ${TARGET}
            nscp_lua_pb
            ${Boost_THREAD_LIBRARY}
            ${LUA_LIBRARIES}
        )
        add_dependencies(${TARGET} nscp_lua_pb)
    else()
        target_link_libraries(${TARGET} ${LUA_LIBRARIES})
    endif(PROTOC_GEN_LUA_FOUND)
    add_dependencies(${TARGET} nscp_protobuf)

    set_target_properties(
        ${TARGET}
        PROPERTIES
            FOLDER
                "libraries"
    )

    if(CMAKE_COMPILER_IS_GNUCXX)
        nscp_apply_pic(${TARGET})
    endif(CMAKE_COMPILER_IS_GNUCXX)

    # The lua_wrapper accessors run between lua_pcall's setjmp and the C
    # binding it dispatched to, so they may neither throw nor leave an object
    # alive across a raised error. Testable wherever Lua was found.
    set(LUA_TEST_PB)
    if(PROTOC_GEN_LUA_FOUND)
        set(LUA_TEST_PB nscp_lua_pb)
    endif()
    NSCP_CREATE_TEST(
        lua_cpp_test
        SOURCES
            lua_cpp_test.cpp
            # lua_nscp's core_wrapper::log() calls nscapi::logging::parse, which
            # the Windows plugin_api DLL does not export.
            ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        LIBRARIES
            GTest::gtest_main
            ${NSCP_DEF_PLUGIN_LIB}
            lua_nscp
            ${LUA_TEST_PB}
            ${LUA_LIBRARIES}
            ${Boost_THREAD_LIBRARY}
            ${Boost_DATE_TIME_LIBRARY}
            ${EXTRA_LIBS}
        INCLUDES
            ${NSCP_INCLUDEDIR}
            ${LUA_INCLUDE_DIR}
    )
endif()
