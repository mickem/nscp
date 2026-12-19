cmake_minimum_required(VERSION 3.10)

set(TARGET nscp_sqlite)

project(${TARGET})

# Three flavours present the same nscp_sqlite target to the rest of the build
# (see build/cmake/FindSQLite.cmake):
# - Windows: the SQLite amalgamation, compiled here as a STATIC library from
#   SQLITE_SOURCE_DIR/sqlite3.c. There is no system SQLite to link, and a
#   static copy keeps the agent a set of files the installer already lists.
# - Linux/macOS: a thin INTERFACE over the system library, so the package
#   depends on the distribution's libsqlite3 and takes its security fixes.
#
# - NSCP_WITH_SQLITE=OFF: an empty INTERFACE, so a consumer links the same
#   name whatever the build was asked for.
#
# The first two define NSCP_HAVE_SQLITE for whoever links the target, and
# that is the only thing code may switch on: <sqlite3.h> is includable
# exactly when it is defined.
if(NOT SQLITE_FOUND)
    add_library(${TARGET} INTERFACE)
    return()
endif()

if(SQLITE_VENDORED)
    add_library(
        ${TARGET}
        STATIC
        ${SQLITE_INCLUDE_DIR}/sqlite3.c
        ${SQLITE_INCLUDE_DIR}/sqlite3.h
    )
    target_include_directories(${TARGET} PUBLIC ${SQLITE_INCLUDE_DIR})
    target_compile_definitions(${TARGET} PUBLIC NSCP_HAVE_SQLITE)
    # Only options that make the library smaller or stricter than a
    # distribution's build, never ones the calling code could come to rely on:
    # the same sources also run against a system SQLite built without them.
    #
    # SQLITE_THREADSAFE=1         serialized, the default, stated because the
    #                             store is reached from every plugin's threads.
    # SQLITE_OMIT_LOAD_EXTENSION  the agent never loads an extension, and a
    #                             database file must not be able to ask for one.
    # SQLITE_DQS=0                "text" is an identifier, never a string
    #                             literal: a misquoted value is an error
    #                             instead of a silent match on nothing.
    # SQLITE_OMIT_SHARED_CACHE    unused, and deprecated upstream.
    target_compile_definitions(
        ${TARGET}
        PRIVATE
            SQLITE_THREADSAFE=1
            SQLITE_OMIT_LOAD_EXTENSION
            SQLITE_DQS=0
            SQLITE_OMIT_SHARED_CACHE
    )
    if(MSVC)
        # Third-party C compiled under the project's /W4: its warnings are
        # not ours to fix, and they bury the ones that are.
        target_compile_options(${TARGET} PRIVATE /W0)
    endif()
    set_target_properties(
        ${TARGET}
        PROPERTIES
            FOLDER
                "core"
    )
else()
    add_library(${TARGET} INTERFACE)
    target_include_directories(${TARGET} INTERFACE ${SQLITE_INCLUDE_DIR})
    target_link_libraries(${TARGET} INTERFACE ${SQLITE_LIBRARIES})
    target_compile_definitions(${TARGET} INTERFACE NSCP_HAVE_SQLITE)
endif()

# Proves the library the build resolved is one the storage layer can use: it
# links, it is thread-safe, it is new enough, and a transaction on a real file
# in WAL mode commits and rolls back. That last part is what exercises the
# platform's file locking, which is where a build for an old Windows goes
# wrong first.
NSCP_CREATE_TEST(
    sqlite_test
    SOURCES
        sqlite_test.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_sqlite
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_SYSTEM_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
)
