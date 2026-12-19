# Locate SQLite 3 - either as the amalgamation source pointed at by
# SQLITE_SOURCE_DIR (Windows, where the .github/actions/sqlite download step
# populates it) or as an installed library (Debian: libsqlite3-dev, RPM:
# sqlite-devel, macOS: part of the SDK).
#
# Sets:
#   SQLITE_FOUND        - whether a usable SQLite was located
#   SQLITE_VENDORED     - TRUE when it is the amalgamation, to be compiled by
#                         libs/sqlite; FALSE for a system library
#   SQLITE_INCLUDE_DIR  - directory holding sqlite3.h (and sqlite3.c when
#                         vendored)
#   SQLITE_LIBRARIES    - what to link for a system library (empty when
#                         vendored)
#   SQLITE_VERSION      - the version sqlite3.h declares
#
# Nothing links these directly: libs/sqlite wraps either flavour in the
# nscp_sqlite target, which is the only thing consumers name.
#
# The module is FindSQLite, not FindSQLite3, so it does not shadow the module
# of that name CMake ships from 3.14 on (the project still configures with
# 3.10, which has none).

# The oldest SQLite the storage layer can use: 3.24.0 introduced the upsert
# (INSERT ... ON CONFLICT DO UPDATE) a write-through key/value store is built
# on. Every distribution the packages are built for is far past it; the check
# is there so a stray old copy fails at configure rather than at the first
# statement.
set(SQLITE_MINIMUM_VERSION "3.24.0")

set(SQLITE_FOUND FALSE)
set(SQLITE_VENDORED FALSE)
set(SQLITE_LIBRARIES "")
# A plain variable, set afresh on every configure, never a cache entry: the
# answer depends on SQLITE_SOURCE_DIR, and a cached one would outlive a change
# to it - a new amalgamation folder would be ignored, and dropping the folder
# would pair the amalgamation's header with the system library. A tree
# configured before this was so may still hold the cache entry.
unset(SQLITE_INCLUDE_DIR CACHE)
set(SQLITE_INCLUDE_DIR "")

# 1) The amalgamation, when a source directory was named. Asked for
#    explicitly, so it wins over whatever the system happens to have.
if(SQLITE_SOURCE_DIR)
    if(
        EXISTS "${SQLITE_SOURCE_DIR}/sqlite3.c"
        AND EXISTS "${SQLITE_SOURCE_DIR}/sqlite3.h"
    )
        set(SQLITE_FOUND TRUE)
        set(SQLITE_VENDORED TRUE)
        set(SQLITE_INCLUDE_DIR "${SQLITE_SOURCE_DIR}")
    else()
        message(
            WARNING
            "SQLITE_SOURCE_DIR=${SQLITE_SOURCE_DIR} holds no sqlite3.c/sqlite3.h "
            "(expected the unpacked amalgamation); looking for a system SQLite instead."
        )
    endif()
endif()

# 2) pkg-config, which every Linux distribution's -dev package provides.
if(NOT SQLITE_FOUND)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(PC_SQLITE QUIET sqlite3)
    endif()
endif()

# 3) The header and the library themselves. Covers macOS, whose SDK ships
#    both without a .pc file, and takes pkg-config's answer as a hint. These
#    two are cached, under names of their own: where the system keeps SQLite
#    does not depend on SQLITE_SOURCE_DIR.
if(NOT SQLITE_FOUND)
    find_path(
        SQLITE_SYSTEM_INCLUDE_DIR
        NAMES
            sqlite3.h
        HINTS
            ${PC_SQLITE_INCLUDE_DIRS}
    )
    find_library(
        SQLITE_SYSTEM_LIBRARY
        NAMES
            sqlite3
        HINTS
            ${PC_SQLITE_LIBRARY_DIRS}
    )
    if(SQLITE_SYSTEM_INCLUDE_DIR AND SQLITE_SYSTEM_LIBRARY)
        set(SQLITE_FOUND TRUE)
        set(SQLITE_INCLUDE_DIR "${SQLITE_SYSTEM_INCLUDE_DIR}")
        set(SQLITE_LIBRARIES ${SQLITE_SYSTEM_LIBRARY})
    endif()
endif()

# The version, from the header that will actually be compiled against.
set(SQLITE_VERSION "")
if(SQLITE_FOUND)
    file(
        STRINGS
        "${SQLITE_INCLUDE_DIR}/sqlite3.h"
        _sqlite_version_line
        REGEX "^#define[ \t]+SQLITE_VERSION[ \t]+\"[0-9.]+\""
    )
    string(
        REGEX
        REPLACE
            ".*\"([0-9.]+)\".*"
            "\\1"
            SQLITE_VERSION
            "${_sqlite_version_line}"
    )
    if(NOT SQLITE_VERSION)
        message(
            WARNING
            "Could not read SQLITE_VERSION from ${SQLITE_INCLUDE_DIR}/sqlite3.h; ignoring this SQLite."
        )
        set(SQLITE_FOUND FALSE)
    elseif(SQLITE_VERSION VERSION_LESS SQLITE_MINIMUM_VERSION)
        message(
            WARNING
            "SQLite ${SQLITE_VERSION} in ${SQLITE_INCLUDE_DIR} is older than the "
            "${SQLITE_MINIMUM_VERSION} the storage layer needs; ignoring it."
        )
        set(SQLITE_FOUND FALSE)
    endif()
endif()

mark_as_advanced(SQLITE_SYSTEM_INCLUDE_DIR SQLITE_SYSTEM_LIBRARY)
