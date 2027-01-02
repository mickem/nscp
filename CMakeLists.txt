cmake_minimum_required(VERSION 3.10)

project(
    NSCP
    CXX
    C
)

# Build against a known language level instead of whatever the compiler happens
# to default to: that default moves (GCC 16 switched to C++20).
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(CTest)
if(COMMAND CMAKE_POLICY)
    cmake_policy(SET CMP0011 NEW)
endif(COMMAND CMAKE_POLICY)

set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT
    "$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>"
)
if(WIN32)
    set(PLUGIN_API_TARGET plugin_api)
else()
    set(PLUGIN_API_TARGET nscp_plugin_api)
endif()

# ##############################################################################
#
# Setup cmake environment and include custom config overrides
#
# ##############################################################################
if(NSCP_CMAKE_CONFIG)
    if(EXISTS ${CMAKE_SOURCE_DIR}/${NSCP_CMAKE_CONFIG})
        message(
            STATUS
            "Reading custom variables from: ${CMAKE_SOURCE_DIR}/${NSCP_CMAKE_CONFIG}"
        )
        include(${CMAKE_SOURCE_DIR}/${NSCP_CMAKE_CONFIG})
    elseif(EXISTS ${CMAKE_BINARY_DIR}/${NSCP_CMAKE_CONFIG})
        message(
            STATUS
            "Reading custom variables from: ${CMAKE_BINARY_DIR}/${NSCP_CMAKE_CONFIG}"
        )
        include(${CMAKE_BINARY_DIR}/${NSCP_CMAKE_CONFIG})
    else()
        message(
            FATAL_ERROR
            "Could not find custom config file: ${NSCP_CMAKE_CONFIG}"
        )
    endif(EXISTS ${CMAKE_SOURCE_DIR}/${NSCP_CMAKE_CONFIG})
elseif(EXISTS ${CMAKE_SOURCE_DIR}/build.cmake)
    message(
        STATUS
        "Reading custom variables from: ${CMAKE_SOURCE_DIR}/build.cmake"
    )
    include(${CMAKE_SOURCE_DIR}/build.cmake)
elseif(EXISTS ${PROJECT_BINARY_DIR}/build.cmake)
    message(
        STATUS
        "Reading custom variables from: ${PROJECT_BINARY_DIR}/build.cmake"
    )
    include(${PROJECT_BINARY_DIR}/build.cmake)
elseif(EXISTS ${PROJECT_BINARY_DIR}/../build.cmake)
    message(
        STATUS
        "Reading custom variables from: ${PROJECT_BINARY_DIR}/../build.cmake"
    )
    include(${PROJECT_BINARY_DIR}/../build.cmake)
else(NSCP_CMAKE_CONFIG)
    message(
        STATUS
        "NO build configuration found, see NSCP_CMAKE_CONFIG=${NSCP_CMAKE_CONFIG}"
    )
endif(NSCP_CMAKE_CONFIG)
set_property(
    GLOBAL
    PROPERTY
        USE_FOLDERS
            ON
)
set(CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/build/cmake;${CMAKE_MODULE_PATH}")
set(MODULE_SUBFOLDER "modules")

if(WIN32)
    set(CMAKE_INSTALL_PREFIX ${PROJECT_BINARY_DIR})
    include(CheckIncludeFileCXX)
    check_include_file_cxx(
        atlbase.h
        FOUND_ATL
    )
    if(FOUND_ATL)
        set(VSTUDIO_EXPRESS OFF)
    else(FOUND_ATL)
        message(
            WARNING
            "Visual studio express seem to be used, some modules will be missing"
        )
        set(VSTUDIO_EXPRESS ON)
    endif(FOUND_ATL)
endif()
# On Linux/macOS CMAKE_INSTALL_PREFIX is honoured (GNU default /usr/local).
# Distribution package builds pass -DCMAKE_INSTALL_PREFIX=/usr explicitly;

set(BUILD_PYTHON_FOLDER "${CMAKE_SOURCE_DIR}/build/python")
set(BUILD_CMAKE_FOLDER "${CMAKE_SOURCE_DIR}/build/cmake")
set(BUILD_BATCH_FOLDER "${CMAKE_SOURCE_DIR}/build/batch")
set(BUILD_ROOT_FOLDER "${CMAKE_SOURCE_DIR}")
set(BUILD_TARGET_EXE_PATH "${PROJECT_BINARY_DIR}")
set(BUILD_TARGET_ROOT_PATH "${PROJECT_BINARY_DIR}")
set(BUILD_TARGET_LIB_PATH "${BUILD_TARGET_EXE_PATH}/${MODULE_SUBFOLDER}")
# Managed .NET plugin API + plugins: built by the dotnet SDK into the modules
# folder (modules/dotnet) so the DotnetPlugins module finds them next to the
# native modules; the protobuf C# sources are generated here first.
set(NSCP_DOTNET_OUTPUT_DIR "${BUILD_TARGET_LIB_PATH}/dotnet")
set(NSCP_DOTNET_PROTO_DIR
    "${PROJECT_BINARY_DIR}/libs/dotnet-plugin-api/generated"
)
set(BUILD_TARGET_INSTLIB_PATH "${BUILD_TARGET_EXE_PATH}/installer-dlls")
set(NSCP_PROJECT_BINARY_DIR ${PROJECT_BINARY_DIR})
set(NSCP_PROJECT_BINARY_DIR_NATIVE ${PROJECT_BINARY_DIR})
if(WIN32)
    string(
        REPLACE "/"
        "\\"
        NSCP_PROJECT_BINARY_DIR_NATIVE
        ${NSCP_PROJECT_BINARY_DIR_NATIVE}
    )
endif()
set(MODULE_TARGET_FOLDER lib/nsclient/modules)
set(LIB_TARGET_FOLDER lib)
set(SYSTEMD_TARGET_FOLDER /lib/systemd/system)
set(SBIN_TARGET_FOLDER usr/sbin)
set(BIN_TARGET_FOLDER usr/bin)
set(LOG_TARGET_FOLDER var/log)
set(ETC_TARGET_FOLDER etc)

# ##############################################################################
#
# Linux install layout (GNUInstallDirs)
#
# These NSCP_* variables are the single source of truth for where the daemon,
# its private libraries, modules, data, config, state and logs are installed
# AND for the runtime defaults baked into config.h, so the same value drives
# both the install(...) rules and the path_manager runtime defaults.
#
# Everything derives from CMAKE_INSTALL_PREFIX via GNUInstallDirs, so the same
# source tree honours --prefix=/usr, /usr/local, /opt/nsclient, ... without a
# recompile. GNUInstallDirs handles the FHS quirk where --prefix=/usr redirects
# SYSCONFDIR to /etc and LOCALSTATEDIR to /var.
#
# Windows keeps the existing exe-relative model and never sees these.
#
# ##############################################################################
if(NOT WIN32)
    include(GNUInstallDirs)

    set(NSCP_SBINDIR "${CMAKE_INSTALL_FULL_SBINDIR}")
    set(NSCP_BINDIR "${CMAKE_INSTALL_FULL_BINDIR}")

    # NSCP_LIBDIR is the base for NSCP_PKGLIBDIR only - nothing installs into it
    # directly. It deliberately uses a plain "<prefix>/lib" rather than
    # CMAKE_INSTALL_FULL_LIBDIR: on Debian/Ubuntu the latter expands to the
    # multiarch path (/usr/lib/<triplet>), and putting our private libraries +
    # modules there is exactly what makes dpkg/lintian treat them as public
    # (SONAME deps, shlibs/symbols, -dev split, ldconfig triggers). The project
    # ships no public ABI, so the libraries live in a package-private
    # "<prefix>/lib/nsclient" off the default loader path. See the RPATH set in
    # NSCP_MAKE_LIBRARY / NSCP_INSTALL_MODULE.
    set(NSCP_LIBDIR "${CMAKE_INSTALL_PREFIX}/lib")
    set(NSCP_PKGLIBDIR "${NSCP_LIBDIR}/nsclient")

    set(NSCP_PKGDATADIR "${CMAKE_INSTALL_FULL_DATAROOTDIR}/nsclient")
    set(NSCP_SYSCONFDIR "${CMAKE_INSTALL_FULL_SYSCONFDIR}")
    set(NSCP_PKGSYSCONFDIR "${NSCP_SYSCONFDIR}/nsclient")
    set(NSCP_PKGSTATEDIR "${CMAKE_INSTALL_FULL_LOCALSTATEDIR}/lib/nsclient")
    set(NSCP_LOGDIR "${CMAKE_INSTALL_FULL_LOCALSTATEDIR}/log/nsclient")

    # systemd system unit directory. Defaults to the historical
    # /lib/systemd/system; a packager who wants the pkg-config-reported
    # location passes
    #   -DNSCP_SYSTEMD_UNITDIR=$(pkg-config systemd --variable=systemdsystemunitdir)
    if(NOT NSCP_SYSTEMD_UNITDIR)
        set(NSCP_SYSTEMD_UNITDIR "/lib/systemd/system")
    endif()

    # macOS has no systemd. launchd runs the daemon from a property list, and
    # only ever looks in /Library/LaunchDaemons and /System/Library/LaunchDaemons
    # for one - so unlike the systemd unit directory this is fixed by the OS
    # rather than derived from the install prefix, and relocating it would mean
    # the job is simply never loaded.
    if(NOT NSCP_LAUNCHD_DAEMONDIR)
        set(NSCP_LAUNCHD_DAEMONDIR "/Library/LaunchDaemons")
    endif()

    # The launchd job label, in reverse-DNS form. This is one value and not
    # three spellings on purpose: it names the plist file, it is the <key>Label</key>
    # inside it, and it is the handle every launchctl subcommand takes
    # (`sudo launchctl kickstart -k system/com.nsclient.nscp`).
    if(NOT NSCP_LAUNCHD_LABEL)
        set(NSCP_LAUNCHD_LABEL "com.nsclient.nscp")
    endif()

    # The installer package identifier. This is the key the macOS receipt
    # database files the installation under, so it is what `pkgutil --pkgs`
    # lists, what `pkgutil --forget` takes, and what makes a later .pkg an
    # upgrade of this one rather than a second, parallel installation. It must
    # never change between releases.
    if(NOT NSCP_PKG_IDENTIFIER)
        set(NSCP_PKG_IDENTIFIER "com.nsclient.nscp")
    endif()

    # The service account. Darwin convention prefixes system accounts with an
    # underscore (_www, _spotlight), and Directory Service hides those from the
    # login window; the Linux packages use the unprefixed "nsclient".
    if(APPLE)
        set(NSCP_SERVICE_USER "_nsclient")
    else()
        set(NSCP_SERVICE_USER "nsclient")
    endif()

    # Map the historical *_TARGET_FOLDER install-destination variables (defined
    # above as Windows/fallback defaults) onto the prefix-derived NSCP_* values.
    # These are absolute now, so they ignore CMAKE_INSTALL_PREFIX at install
    # time - which is correct, the prefix is already baked into NSCP_*.
    set(MODULE_TARGET_FOLDER "${NSCP_PKGLIBDIR}/modules")
    set(LIB_TARGET_FOLDER "${NSCP_PKGLIBDIR}") # Phase 2b: private libs next to modules
    set(SYSTEMD_TARGET_FOLDER "${NSCP_SYSTEMD_UNITDIR}")
    set(LAUNCHD_TARGET_FOLDER "${NSCP_LAUNCHD_DAEMONDIR}")
    set(SBIN_TARGET_FOLDER "${NSCP_SBINDIR}")
    set(BIN_TARGET_FOLDER "${NSCP_BINDIR}")
    set(LOG_TARGET_FOLDER "${NSCP_LOGDIR}")
    set(ETC_TARGET_FOLDER "${NSCP_SYSCONFDIR}")

    # Loader-relative RPATHs so the private libraries resolve regardless of
    # prefix. Executables derive theirs per-target in NSCP_MAKE_EXE (sbin and
    # bin are both one level under the prefix). Modules live in
    # NSCP_PKGLIBDIR/modules, so the libraries sit one dir up.
    #
    # The two linkers spell "the directory of the object doing the loading"
    # differently - ELF says $ORIGIN, Mach-O says @loader_path - so it is a
    # variable and everything else composes from it. Getting this wrong on
    # macOS is not a warning: dyld treats $ORIGIN as a literal directory name,
    # finds nothing, and every module fails to load.
    if(APPLE)
        set(NSCP_RPATH_ORIGIN "@loader_path")
    else()
        set(NSCP_RPATH_ORIGIN "$ORIGIN")
    endif()
    set(NSCP_RPATH_MODULE "${NSCP_RPATH_ORIGIN}/..")
    # The private libraries are co-located in NSCP_PKGLIBDIR; their inter-deps
    # resolve via the loader-relative RPATH. This is required because modern
    # toolchains emit DT_RUNPATH (not the deprecated, transitive DT_RPATH), so
    # each object must carry an RPATH covering its own direct dependencies.
    set(NSCP_RPATH_LIB "${NSCP_RPATH_ORIGIN}")
endif()

# Where the managed .NET files (libs/dotnet-plugin-api, the C# sample) are
# installed: modules/dotnet next to the native modules, the folder the
# DotnetPlugins module searches by default. Set after MODULE_TARGET_FOLDER has
# taken its final value above.
if(WIN32)
    set(NSCP_DOTNET_INSTALL_DIR "${MODULE_SUBFOLDER}/dotnet")
else()
    set(NSCP_DOTNET_INSTALL_DIR "${MODULE_TARGET_FOLDER}/dotnet")
endif()

set(NSCP_GLOBAL_DEFINES
    ${NSCP_GLOBAL_DEFINES}
    -DBOOST_PHOENIX_STL_TUPLE_H_
)
if(WIN32)
    # On Windows we build boost with layout=system
    add_definitions(
        -DBOOST_AUTO_LINK_SYSTEM
        -DBOOST_ALL_NO_LIB
    )
endif()
if(WIN32)
    # Target windows version
    if(USE_STATIC_RUNTIME)
        add_definitions(
            -DWINVER=0x0501
            -D_WIN32_WINNT=0x0501
            -DBOOST_USE_WINAPI_VERSION=0x501
        )
    else()
        add_definitions(
            -DWINVER=0x0601
            -D_WIN32_WINNT=0x0601
            -DBOOST_USE_WINAPI_VERSION=0x601
        )
    endif()
endif()
if(NOT DEFINED USE_STATIC_RUNTIME)
    set(USE_STATIC_RUNTIME FALSE)
endif(NOT DEFINED USE_STATIC_RUNTIME)
if(USE_STATIC_RUNTIME)
    message(STATUS "Using static runtime")
    set(BUILD_SHARED_LIBS OFF)
    add_definitions(
        -Dnscp_protobuf_NOLIB
        -D${PLUGIN_API_TARGET}_NOLIB
        -Dnscp_where_filter_NOLIB
        -Dnscp_client_NOLIB
        -Dnscp_net_NOLIB
        -Djson_protobuf_NOLIB
        -Dlua_protobuf_NOLIB
        -Dlib_mongoose_NOLIB
    )
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    if(WIN32)
        # Workaround for building with XP support
        add_definitions(
            -DNTDDI_VERSION=0x05010000
            -DBOOST_NO_CXX17_HDR_SHARED_MUTEX
            -D_USING_V110_SDK71_
            -DSTRSAFE_NO_DEPRECATE
        )
        set(Boost_USE_STATIC_LIBS ON)
        set(Boost_USE_STATIC_RUNTIME ON)
        set(BOOST_USE_MULTITHREADED ON)
    endif(WIN32)
    set(CRYPTOPP_RUNTIME_TYPE "STATIC")
    set(BUILD_STATIC_LIBS ON)
else(USE_STATIC_RUNTIME)
    message(STATUS "Using dynamic runtime")
    set(NSCP_GLOBAL_DEFINES
        ${NSCP_GLOBAL_DEFINES}
        -DBOOST_THREAD_DYN_LINK
        -DBOOST_PROGRAM_OPTIONS_DYN_LINK
        # Boost.JSON is linked rather than compiled into each consumer, so its
        # declarations must be dllimport: without this BOOST_JSON_DECL stays
        # empty and every consumer fails to link against the import library.
        # The static (XP) build leaves it undefined on purpose, exactly as it
        # does for thread and program_options above.
        -DBOOST_JSON_DYN_LINK
    )
    set(BUILD_SHARED_LIBS ON)
    if(WIN32)
        set(Boost_USE_STATIC_LIBS OFF)
        set(Boost_USE_STATIC_RUNTIME OFF)
        set(BOOST_USE_MULTITHREADED ON)
    endif(WIN32)
    set(CRYPTOPP_RUNTIME_TYPE "SHARED")
    set(BUILD_STATIC_LIBS OFF)
endif(USE_STATIC_RUNTIME)

include(${BUILD_CMAKE_FOLDER}/SetMultiThread.cmake)
include(${BUILD_CMAKE_FOLDER}/GoogleProtoBuf.cmake)

# When OFF the whole Google Test apparatus is skipped: the googletest download
# (FetchContent), enable_testing(), the tests/ subdirectory and every
# NSCP_CREATE_TEST() call become no-ops. This lets the daemon build on hosts
# without GTest (and without network access to fetch it). Defined before
# functions.cmake so NSCP_CREATE_TEST can honour it.
option(NSCP_BUILD_TESTS "Build the unit tests (requires Google Test)" ON)

# Embedding CPython needs development libraries built for the *target*
# architecture. A cross-compiled Windows ARM64 build has none: neither
# setup-python nor python.org ships an ARM64 interpreter that runs on the x64
# build host, and pointing the build at the host's x64 libpython links an x64
# import library into an ARM64 DLL. Turning this off asks for the interpreter
# alone - the build still needs it for code generation - and PythonScript, the
# Boost.Python component and the bundled runtime drop out exactly as they do on
# a host without libpython.
option(NSCP_WITH_PYTHON "Embed CPython (builds the PythonScript module)" ON)

# Where the core keeps what modules store through the storage API (bookmarks,
# trends, web sessions). ON, the default, is a SQLite database and needs the
# library: a build that asked for it and cannot find it stops at configure
# rather than quietly producing the other kind of agent. OFF builds without
# SQLite, for a platform that has none or a packager who will not take the
# dependency: the store is then the file it has always been, read at start
# and written at shutdown, and the features that need a database (see
# build.md) are not there. Code tells the two apart by NSCP_HAVE_SQLITE, which
# linking nscp_sqlite defines.
option(NSCP_WITH_SQLITE "Keep the core's stored state in SQLite (OFF: the file store)" ON)

include(${BUILD_CMAKE_FOLDER}/functions.cmake)

# ##############################################################################
#
# Find all dependencies and report anything missing.
#
# ##############################################################################
include(${BUILD_CMAKE_FOLDER}/dependencies.cmake)

# ##############################################################################
#
# Validate all required dependencies and terminate on failures.
#
# ##############################################################################
message(STATUS "Validating required dependencies:")
set(HAVE_REQUIRED_DEPENDENCIES TRUE)
if(NOT Python3_Interpreter_FOUND)
    set(HAVE_REQUIRED_DEPENDENCIES FALSE)
    message(WARNING " - python(exe) not found! (Required by the build process)")
endif()
if(NOT PROTOBUF_FOUND)
    set(HAVE_REQUIRED_DEPENDENCIES FALSE)
    message(
        WARNING
        " - protocol buffers not found! XXX=${PROTOBUF_LIBRARYDIR}! (Required by nsclient++)"
    )
endif(NOT PROTOBUF_FOUND)
if(NOT Boost_FOUND)
    set(HAVE_REQUIRED_DEPENDENCIES FALSE)
    message(
        WARNING
        " - boost libraries was not found: ${Boost_ERROR_REASON} (Required by nsclient++)"
    )
endif(NOT Boost_FOUND)
if(NSCP_WITH_SQLITE AND NOT SQLITE_FOUND)
    set(HAVE_REQUIRED_DEPENDENCIES FALSE)
    message(
        WARNING
        " - sqlite ${SQLITE_MINIMUM_VERSION} or newer not found! SQLITE_SOURCE_DIR=${SQLITE_SOURCE_DIR} (Required by nsclient++; pass -DNSCP_WITH_SQLITE=OFF to build with the file store instead)"
    )
endif()
if(NOT WIN32)
    # IF(NOT CMAKE_USE_PTHREADS_INIT) SET(HAVE_REQUIRED_DEPENDENCIES FALSE)
    # MESSAGE(WARNING " - Could not find POSIX threads") ENDIF(NOT
    # CMAKE_USE_PTHREADS_INIT)
endif(NOT WIN32)

if(NOT HAVE_REQUIRED_DEPENDENCIES)
    message(FATAL_ERROR " - missing required dependencies found!")
else(NOT HAVE_REQUIRED_DEPENDENCIES)
    message(
        STATUS
        " - All required dependencies found! (some modules and features might still be missing though)"
    )
endif(NOT HAVE_REQUIRED_DEPENDENCIES)

# Bundling the embedded-Python runtime into the Windows installer only makes
# sense when the Python development libraries were found (i.e. PythonScript is
# being built). Without them Python3_LIBRARIES is empty and there is no runtime
# to ship.
if(WIN32 AND Python3_Development_FOUND)
    install(
        FILES
            ${PROJECT_BINARY_DIR}/python${Python3_VERSION_MAJOR}${Python3_VERSION_MINOR}.zip
        DESTINATION .
    )
    # The extension modules the bundled runtime cannot do without. They are
    # produced by the same "make python dist" step as the zip above, so they
    # belong under the same condition - installing them unconditionally made
    # CPack fail with "file INSTALL cannot find .../_ctypes.pyd" on any build
    # without the Python development libraries, the ARM64 cross build being
    # the first one to have them missing.
    install(FILES "${PROJECT_BINARY_DIR}/_ctypes.pyd" DESTINATION .)
    install(FILES "${PROJECT_BINARY_DIR}/_socket.pyd" DESTINATION .)
    install(FILES "${PROJECT_BINARY_DIR}/unicodedata.pyd" DESTINATION .)
    # Copy python binaries
    string(
        REPLACE ".lib"
        ".dll"
        PY_LIB_RELEASE_DLL
        ${Python3_LIBRARIES}
    )
    get_filename_component(_NAME "${PY_LIB_RELEASE_DLL}" NAME)
    message(
        STATUS
        "Assuming python lib is in: ${Python3_RUNTIME_LIBRARY_DIRS}/${_NAME}"
    )

    message(STATUS "Copying redist libraries to target")
    message(STATUS " + ${_NAME}")

    COPY_FILE(${Python3_RUNTIME_LIBRARY_DIRS}/${_NAME} ${PROJECT_BINARY_DIR})
    install(FILES "${PROJECT_BINARY_DIR}/${_NAME}" DESTINATION .)
endif()

if(NOT CHECK_NSCLIENT_MISSING)
    if(WIN32)
        set(CHECK_NSCLIENT_FILENAME "check_nsclient.exe")
    else()
        set(CHECK_NSCLIENT_FILENAME "check_nsclient")
    endif()
    COPY_FILE(
        ${CHECK_NSCLIENT_LOCATION}/${CHECK_NSCLIENT_FILENAME}
        ${PROJECT_BINARY_DIR}
    )
    # PROGRAMS, not FILES: install(FILES) writes 0644 whatever the mode of the
    # source, which left /usr/bin/check_nsclient non-executable in the Linux
    # packages.
    install(
        PROGRAMS
            "${CHECK_NSCLIENT_LOCATION}/${CHECK_NSCLIENT_FILENAME}"
        DESTINATION ${BIN_TARGET_FOLDER}
    )
endif()

if(USE_STATIC_RUNTIME)
else(USE_STATIC_RUNTIME)
    if(WIN32)
        find_redist(REDIST_LIST)
        foreach(LIB ${REDIST_LIST})
            get_filename_component(_NAME ${LIB} NAME)
            message(STATUS " +  ${_NAME}")
            COPY_FILE(${LIB} ${PROJECT_BINARY_DIR})
            install(FILES "${LIB}" DESTINATION .)
        endforeach()
        string(TOUPPER ${NSCP_BOOST_PYTHON_VERSION} BOOST_PYTHON_VERSION_UPPER)
        set(LIBS
            DATE_TIME
            FILESYSTEM
            JSON
            PROGRAM_OPTIONS
            "${BOOST_PYTHON_VERSION_UPPER}"
            "REGEX"
            SYSTEM
            THREAD
            CHRONO
        )
        foreach(LIB ${LIBS})
            if(Boost_${LIB}_LIBRARY_RELEASE)
                string(
                    REPLACE ".lib"
                    ".dll"
                    Boost_${LIB}_LIBRARY_RELEASE_DLL
                    ${Boost_${LIB}_LIBRARY_RELEASE}
                )
                get_filename_component(
                    _NAME
                    "${Boost_${LIB}_LIBRARY_RELEASE_DLL}"
                    NAME
                )
                message(STATUS " + ${_NAME} - ${LIB}")
                COPY_FILE(
                    ${Boost_${LIB}_LIBRARY_RELEASE_DLL}
                    ${PROJECT_BINARY_DIR}
                )
                string(
                    REPLACE ".lib"
                    ".dll"
                    Boost_${LIB}_LIBRARY_DEBUG_DLL
                    ${Boost_${LIB}_LIBRARY_DEBUG}
                )
                # COPY_FILE(${Boost_${LIB}_LIBRARY_DEBUG_DLL} ${PROJECT_BINARY_DIR})
                install(FILES ${Boost_${LIB}_LIBRARY_RELEASE_DLL} DESTINATION .)
            else()
                message(
                    WARNING
                    " + Boost_${LIB}_LIBRARY_RELEASE - is missing (${Boost_${LIB}_LIBRARY_RELEASE})"
                )
            endif()
        endforeach()
        # Third-party libraries linked through an import library ship the DLL
        # it stands for. Protobuf names the two alike (libprotobuf.lib ->
        # libprotobuf.dll); OpenSSL puts its version and architecture in the
        # DLL name only (libcrypto.lib -> libcrypto-3-x64.dll, or
        # libcrypto-3.dll on x86), hence the glob. A static library has no DLL
        # beside it - libcrypto_static.lib from a shared OpenSSL build, or
        # libcrypto.lib from a no-shared one - and copies nothing, which is
        # what makes OPENSSL_USE_STATIC_LIBS still work: the modules then
        # carry OpenSSL themselves, as they did before it became a DLL.
        set(LIBS
            LIB_EAY
            SSL_EAY
            PROTOBUF_LIBRARY
        )
        foreach(LIB ${LIBS})
            set(${LIB}_RUNTIME_DLL "")
            string(
                REPLACE ".lib"
                ".dll"
                ${LIB}_RELEASE_DLL
                "${${LIB}_RELEASE}"
            )
            if(EXISTS "${${LIB}_RELEASE_DLL}")
                set(FILES "${${LIB}_RELEASE_DLL}")
            else()
                string(
                    REPLACE ".lib"
                    "*.dll"
                    LIB_PATTERN
                    "${${LIB}_RELEASE}"
                )
                file(GLOB FILES ${LIB_PATTERN})
            endif()
            list(LENGTH FILES _COUNT)
            if(_COUNT GREATER 1)
                # Two DLLs matching one import library (say a libcrypto-3-x64
                # next to a libcrypto-1_1-x64) cannot both be the right one, and
                # the installer needs exactly one name.
                message(
                    FATAL_ERROR
                    "More than one DLL matches ${${LIB}_RELEASE}: ${FILES}"
                )
            endif()
            foreach(FILE ${FILES})
                get_filename_component(_NAME "${FILE}" NAME)
                message(STATUS " + ${_NAME}")
                COPY_FILE("${FILE}" ${PROJECT_BINARY_DIR})
                install(FILES "${FILE}" DESTINATION .)
                set(${LIB}_RUNTIME_DLL "${FILE}")
            endforeach()
        endforeach()
        # The MSI lists its files by name, and the OpenSSL names vary with the
        # version and the architecture, so hand them over (see
        # installers/installer-NSCP/RUNTIME_DLL.wxs). Both or neither: an
        # OpenSSL tree with one DLL of the pair is broken, not static.
        if(LIB_EAY_RUNTIME_DLL AND SSL_EAY_RUNTIME_DLL)
            get_filename_component(
                NSCP_OPENSSL_CRYPTO_DLL
                "${LIB_EAY_RUNTIME_DLL}"
                NAME
            )
            get_filename_component(
                NSCP_OPENSSL_SSL_DLL
                "${SSL_EAY_RUNTIME_DLL}"
                NAME
            )
            message(
                STATUS
                "OpenSSL is shipped as ${NSCP_OPENSSL_CRYPTO_DLL} + ${NSCP_OPENSSL_SSL_DLL}"
            )
        elseif(LIB_EAY_RUNTIME_DLL OR SSL_EAY_RUNTIME_DLL)
            message(
                FATAL_ERROR
                "Found only one of the OpenSSL DLLs (crypto: '${LIB_EAY_RUNTIME_DLL}', ssl: '${SSL_EAY_RUNTIME_DLL}')"
            )
        elseif(OPENSSL_FOUND)
            message(
                STATUS
                "OpenSSL is linked statically (no DLL next to ${LIB_EAY_RELEASE})"
            )
        endif()
    endif()
endif(USE_STATIC_RUNTIME)

# ##############################################################################
#
# Parse version
#
# ##############################################################################
set(BUILD_VERSION "0.4.0" CACHE STRING "The version of NSClient++")
message(STATUS "BUILD_VERSION: ${BUILD_VERSION}")
if("${BUILD_VERSION}" STREQUAL "0.4.0")
    message(
        WARNING
        "Version not specified using incorrect version ${BUILD_VERSION}"
    )
endif()

set(NSCP_LIB_VERSION "${BUILD_VERSION}")
set(NSCP_FULL_VERSION "${BUILD_VERSION}")

if("${BUILD_VERSION}" STREQUAL "")
    message(FATAL_ERROR "No version specified")
endif()
if(BUILD_VERSION MATCHES ".*-.*")
    # Parse 0.6.4-addedautomaticversionst2.8.70491e2f
    # 0.9.5-buildonlinux.16.sha.117faa57
    if(BUILD_VERSION MATCHES ".*\.sha\..*")
        string(
            REGEX REPLACE
                "^([0-9]+)\\.([0-9]+)\\.([0-9]+)-([^\.]*)\.([0-9*]*)\.sha\.([^\.]*)$"
            "\\1.\\2.\\3"
            NSCP_VERSION_NUMBER
            "${BUILD_VERSION}"
        )
        string(
            REGEX REPLACE
                "^([0-9]+)\\.([0-9]+)\\.([0-9]+)-([^\.]*)\.([0-9*]*)\.sha\.([^\.]*)$"
            "\\5"
            VERSION_BUILD
            "${BUILD_VERSION}"
        )
    else()
        string(
            REGEX REPLACE
                "^([0-9]+)\\.([0-9]+)\\.([0-9]+)-([^\.]*)\.([0-9*]*)\.([^\.]*)$"
            "\\1.\\2.\\3"
            NSCP_VERSION_NUMBER
            "${BUILD_VERSION}"
        )
        string(
            REGEX REPLACE
                "^([0-9]+)\\.([0-9]+)\\.([0-9]+)-([^\.]*)\.([0-9*]*)\.([^\.]*)$"
            "\\5"
            VERSION_BUILD
            "${BUILD_VERSION}"
        )
    endif()

    message(
        STATUS
        "Parsing branch version: ${BUILD_VERSION} into ${NSCP_VERSION_NUMBER} and ${VERSION_BUILD}"
    )
    if(NSCP_VERSION_NUMBER MATCHES ".*[a-z].*")
        message(FATAL_ERROR "Could not parse version from: ${BUILD_VERSION}")
    endif()
else()
    # Parse 1.2.3
    set(NSCP_VERSION_NUMBER ${BUILD_VERSION})
    set(VERSION_BUILD 0)
endif()
message(
    STATUS
    "Version: ${BUILD_VERSION} decoded as ${NSCP_VERSION_NUMBER}.${VERSION_BUILD}"
)
string(
    REGEX REPLACE ".*([0-9]+)\\.([0-9]+)\\.([0-9]+)"
    "\\1"
    VERSION_SERIES
    ${NSCP_VERSION_NUMBER}
)
string(
    REGEX REPLACE ".*([0-9]+)\\.([0-9]+)\\.([0-9]+)"
    "\\2"
    VERSION_MAJOR
    ${NSCP_VERSION_NUMBER}
)
string(
    REGEX REPLACE ".*([0-9]+)\\.([0-9]+)\\.([0-9]+)"
    "\\3"
    VERSION_MINOR
    ${NSCP_VERSION_NUMBER}
)
message(
    STATUS
    "Version: ${NSCP_VERSION_NUMBER} decoded as ${VERSION_SERIES}.${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_BUILD}"
)

string(
    REPLACE "."
    ","
    NSCP_VERSION_COMMA
    ${NSCP_VERSION_NUMBER}
)
string(TIMESTAMP NSCP_VERSION_DATE "%Y-%m-%d" UTC)
if(WIN32)
    # This string names the MSI, the ZIP and the docs zip, and the release
    # pipeline uploads those by their exact names (NSCP-<version>-ARM64.msi
    # and friends), failing the job when they are missing - so it has to
    # distinguish x64 from ARM64, which "64-bit pointers" does not.
    nscp_target_arch(_NSCP_ARCH)
    if(_NSCP_ARCH STREQUAL "arm64")
        set(VERSION_ARCH ARM64)
    elseif(_NSCP_ARCH STREQUAL "x64")
        set(VERSION_ARCH x64)
    else()
        set(VERSION_ARCH Win32)
    endif()
    if(USE_STATIC_RUNTIME)
        set(RELEASE_SUFFIX "-legacy-xp")
    else(USE_STATIC_RUNTIME)
        set(RELEASE_SUFFIX "")
    endif(USE_STATIC_RUNTIME)
else(WIN32)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "amd64|x86_64")
        set(VERSION_ARCH "amd64")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
        set(VERSION_ARCH "arm64")
    else()
        set(VERSION_ARCH ${CMAKE_SYSTEM_PROCESSOR})
    endif()
endif(WIN32)

# ##############################################################################
#
# Setup c/C++ build environment and flags
#
# ##############################################################################
set(NSCP_INCLUDEDIR ${CMAKE_SOURCE_DIR}/include)
include_directories(
    ${NSCP_INCLUDEDIR}
    ${CMAKE_CURRENT_BINARY_DIR}/libs
)
set(CMAKE_LIBRARY_PATH
    "${CMAKE_LIBRARY_PATH};${OPENSSL_LIBRARY_DIR};${NSCP_LIBRARYDIR};${BOOST_LIBRARYDIR}"
)

SET_MULTITHREAD()

if(MSVC)
    # Force to always compile with W4
    if(CMAKE_CXX_FLAGS MATCHES "/W[0-4]")
        string(
            REGEX REPLACE "/W[0-4]"
            "/W4"
            CMAKE_CXX_FLAGS
            "${CMAKE_CXX_FLAGS}"
        )
    else()
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /W4")
    endif()
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /wd4373 /wd4100")
    # Boost.Asio defaults its associated allocator to std::allocator<void>,
    # which MSVC's STL flags as deprecated in C++17 mode. C++20 made that type
    # ordinary again, so the define only hides a C++17-only diagnostic and is
    # scoped to match: raising CMAKE_CXX_STANDARD drops it without anyone
    # having to remember it. Other deprecated-API diagnostics stay enabled.
    if(CMAKE_CXX_STANDARD LESS 20)
        add_definitions(-D_SILENCE_CXX17_ALLOCATOR_VOID_DEPRECATION_WARNING)
    endif()
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /ignore:4099")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} /ignore:4099")
    set(CMAKE_STATIC_LINKER_FLAGS "${CMAKE_STATIC_LINKER_FLAGS} /ignore:4099")
    set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} /ignore:4099")
    # C4100
elseif(CMAKE_COMPILER_IS_GNUCC OR CMAKE_COMPILER_IS_GNUCXX)
    # Update if necessary
    # -Wcast-function-type flags a function pointer cast to an incompatible
    # signature - the shape of a dlsym/GetProcAddress typedef that has drifted
    # from the real export. -Wextra already implies it on gcc 8+; naming it
    # keeps it on if -Wextra is ever trimmed.
    set(CMAKE_CXX_FLAGS
        "${CMAKE_CXX_FLAGS} -Wall -Wextra -Wcast-function-type -Wno-long-long -pedantic -Wno-unused-parameter"
    )
endif()

# ##############################################################################
# Sanitizers (gcc/clang on Linux). NSCP_SANITIZE is a comma-separated list
# passed to -fsanitize=, e.g.
#   off                — disabled (default)
#   address            — ASan (heap/stack/global OOB, UAF, leaks)
#   undefined          — UBSan (signed overflow, null deref, vptr, etc.)
#   address,undefined  — both (typical CI choice)
#   thread             — TSan (data races; incompatible with address)
# Frame pointers are kept for readable backtraces, and -fno-sanitize-recover
# makes the first violation fail the test process so CI gates on it.
# ##############################################################################
set(NSCP_SANITIZE
    "off"
    CACHE STRING
    "Sanitizers to enable (off|address|undefined|address,undefined|thread)"
)
if(
    NOT NSCP_SANITIZE
        STREQUAL
        "off"
    AND (
        CMAKE_COMPILER_IS_GNUCXX
        OR CMAKE_CXX_COMPILER_ID
            MATCHES
            "Clang"
    )
)
    message(STATUS "Enabling sanitizers: ${NSCP_SANITIZE}")
    set(_nscp_san_cflags
        "-fsanitize=${NSCP_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=all"
    )
    set(_nscp_san_lflags "-fsanitize=${NSCP_SANITIZE}")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${_nscp_san_cflags}")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${_nscp_san_cflags}")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${_nscp_san_lflags}")
    set(CMAKE_SHARED_LINKER_FLAGS
        "${CMAKE_SHARED_LINKER_FLAGS} ${_nscp_san_lflags}"
    )
    set(CMAKE_MODULE_LINKER_FLAGS
        "${CMAKE_MODULE_LINKER_FLAGS} ${_nscp_san_lflags}"
    )
    # Default sanitizer runtime options applied to every test via
    # nscp_add_test → set_tests_properties(... ENVIRONMENT ...). Keeps
    # `ctest --test-dir build-asan` working with no env-var incantations.
    # detect_odr_violation=0: silences ODR noise from .cpp files compiled
    #   into both the shared library and the test target (grammar.cpp,
    #   mongoose.c). The duplicates are byte-identical builds; the proper
    #   fix is restructuring those test targets.
    set(NSCP_SANITIZER_TEST_ENV
        "ASAN_OPTIONS=halt_on_error=1:abort_on_error=1:detect_leaks=1:detect_odr_violation=0:check_initialization_order=1:detect_stack_use_after_return=1:print_stacktrace=1"
        "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1:suppressions=${CMAKE_SOURCE_DIR}/tools/sanitizers/ubsan-suppressions.txt"
        "LSAN_OPTIONS=suppressions=${CMAKE_SOURCE_DIR}/tools/sanitizers/lsan-suppressions.txt"
    )
endif()

# ##############################################################################
# Coverage (gcc/clang on Linux). NSCP_COVERAGE instruments every target with
# gcov counters so `ctest` and the tests/ integration suite can be turned into
# an lcov/gcovr report. Off by default; the instrumentation slows the build and
# every binary down and must never leak into a package build.
#
# -fprofile-update=atomic is mandatory rather than nice-to-have: nscp is
# heavily threaded (asio io_contexts, the 1 Hz metrics collectors), and
# non-atomic counter updates race, producing both wrong numbers and the
# occasional corrupt .gcda.
#
# -O0 keeps line/branch mapping honest - with optimisation on, inlining
# attributes coverage to whatever function the inlinee landed in.
#
# See tools/coverage/run.sh for the full configure -> run -> report cycle.
# ##############################################################################
option(NSCP_COVERAGE "Instrument the build for gcov/gcovr coverage" OFF)
if(
    NSCP_COVERAGE
    AND (
        CMAKE_COMPILER_IS_GNUCXX
        OR CMAKE_CXX_COMPILER_ID
            MATCHES
            "Clang"
    )
)
    message(STATUS "Enabling coverage instrumentation (gcov)")
    set(_nscp_cov_cflags "--coverage -fprofile-update=atomic -O0 -g")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${_nscp_cov_cflags}")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${_nscp_cov_cflags}")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} --coverage")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} --coverage")
    set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} --coverage")
elseif(NSCP_COVERAGE)
    message(
        WARNING
        "NSCP_COVERAGE requires gcc or clang; ignoring it for this compiler"
    )
endif()

# Not with a compiler cache (below): the compiler is then started once per
# source, which leaves /MP nothing to parallelise. Build with msbuild /m, or nothing
# runs in parallel: the v141 toolset's compile task predates UseMultiToolTask.
if(MSVC AND NOT NSCP_COMPILER_CACHE_DIR)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /MP")
    message(STATUS "Added parallel build arguments")
endif()

# A compiler cache for the Visual Studio generators, which ignore
# CMAKE_<LANG>_COMPILER_LAUNCHER. NSCP_COMPILER_CACHE_DIR names a directory
# holding ccache.exe under the name cl.exe; MSBuild is pointed at it and
# ccache finds the real compiler on the PATH MSBuild hands it.
#
#  - ccache cannot cache an invocation that names several sources, which is
#    what MSBuild hands the compiler. build/cmake/compiler-cache.props makes
#    it one invocation per source; /MP has nothing left to do and is left off
#    above. UseMultiToolTask runs those invocations in parallel on v142 and
#    later and is ignored by v141, hence msbuild /m.
#  - TrackFileAccess is MSBuild's own incremental-build tracker; it cannot
#    follow the compiler through the wrapper, and a CI build starts from a
#    clean tree anyway.
#  - /Z7 instead of /Zi (build/cmake/SetMultiThread.cmake): with /Zi every
#    file of a target writes into one shared .pdb, which no cache can restore
#    a single object's share of. The linker still writes the .pdb files that
#    are shipped as symbols.
#
# Off unless the directory is given: a release build compiles from source.
set(NSCP_COMPILER_CACHE_DIR
    ""
    CACHE PATH
    "Directory holding ccache.exe as cl.exe (Visual Studio generators only)"
)
if(MSVC AND NSCP_COMPILER_CACHE_DIR)
    if(NOT EXISTS "${NSCP_COMPILER_CACHE_DIR}/cl.exe")
        message(
            FATAL_ERROR
            "NSCP_COMPILER_CACHE_DIR=${NSCP_COMPILER_CACHE_DIR} has no cl.exe"
        )
    endif()
    file(TO_NATIVE_PATH "${NSCP_COMPILER_CACHE_DIR}" _nscp_cache_dir)
    file(TO_NATIVE_PATH
         "${CMAKE_SOURCE_DIR}/build/cmake/compiler-cache.props"
         _nscp_cache_props
    )
    set(CMAKE_VS_GLOBALS
        "CLToolExe=cl.exe"
        "CLToolPath=${_nscp_cache_dir}"
        "TrackFileAccess=false"
        "UseMultiToolTask=true"
        "ForceImportBeforeCppTargets=${_nscp_cache_props}"
    )
    message(STATUS "Compiling through the compiler cache in ${_nscp_cache_dir}")
endif()

if(NOT SHARED_LIBS)
    if(WIN32)
        option(SHARED_LIBS "Compile shared libraries" OFF)
    else(WIN32)
        option(SHARED_LIBS "Compile shared libraries" ON)
    endif(WIN32)
endif(NOT SHARED_LIBS)

include_directories(${Boost_INCLUDE_DIRS})
include_directories("${PROTOBUF_INCLUDE_DIR}")
include_directories("${PROJECT_BINARY_DIR}")
add_definitions(
    -DUNICODE
    -D_UNICODE
)

if(WIN32)
    set(RUNDIR "c:/nscp" CACHE PATH "Not really used in WIN32")
else(WIN32)
    set(USERLIB_ROOT
        /usr
        CACHE PATH
        "Other installation prefix for dependent libraries"
    )
    set(LIB_INSTALL_DIR
        "lib"
        CACHE STRING
        "Default path for libraries within ${CMAKE_INSTALL_PREFIX}"
    )
    set(CONFIGURATION
        /etc/nscp/boot.ini
        CACHE PATH
        "Path to the boot configuration file"
    )
    set(MAIN_CONFIGURATION
        /etc/nscp/nscp.xml
        CACHE PATH
        "Path for the client configuration file"
    )
    set(DEPLOYROOT /usr/bin CACHE PATH "Path to deploy examples into)")
endif(WIN32)

if(CMAKE_COMPILER_IS_GNUCXX)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|aarch64|arm64" AND NOT APPLE)
        set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -fPIC")
        set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -fPIC")
    endif()
endif(CMAKE_COMPILER_IS_GNUCXX)

set(NSCP_GLOBAL_DEFINES
    ${NSCP_GLOBAL_DEFINES}
    -DUNICODE
    -D_UNICODE
)
if(WIN32)
    set(NSCP_GLOBAL_DEFINES "${NSCP_GLOBAL_DEFINES} -D_CRT_SECURE_NO_WARNINGS")
endif(WIN32)

if(WIN32)
    set(EXTRA_LIBS
        ${EXTRA_LIBS}
        Userenv
        ole32
    )
endif(WIN32)

if(CMAKE_HOST_UNIX)
    # Darwin is a unix host but it is not Linux, and -DLINUX on a macOS build
    # would be a claim the /proc-reading code would be entitled to believe.
    if(APPLE)
        set(_NSCP_DEFAULT_UNIX_FLAVOUR MACOSX)
    else()
        set(_NSCP_DEFAULT_UNIX_FLAVOUR LINUX)
    endif()
    set(UNIX_FLAVOUR
        ${_NSCP_DEFAULT_UNIX_FLAVOUR}
        CACHE STRING
        "Choose your unix flavour UNIX, MACOSX, AIX, HPUX"
        FORCE
    )
    if(UNIX_FLAVOUR STREQUAL LINUX)
        set(NSCP_GLOBAL_DEFINES
            ${NSCP_GLOBAL_DEFINES}
            -DLINUX
        )
    endif(UNIX_FLAVOUR STREQUAL LINUX)

    set(EXTRA_LIBS
        ${EXTRA_LIBS}
        ${CMAKE_DL_LIBS}
    )

    # libiconv is a platform library on macOS, so link it like one.
    #
    # glibc provides iconv_open/iconv/iconv_close, so on Linux nothing has to be
    # linked and no target says anything about it. Darwin ships them in a
    # separate libiconv (the SDK's libiconv.tbd), and every object that calls
    # them needs it on the link line - which here means every object compiled
    # from str/utf8.cpp, and that is compiled into some sixty targets: every
    # private library, every module, both clients, the service and each test
    # binary. Naming it in sixty target_link_libraries calls would be sixty
    # places for the sixty-first to be forgotten.
    #
    # link_libraries() is the blunt instrument, and the right one for a library
    # the platform itself provides - it reaches every target created after this
    # point, which is all of them (the first add_subdirectory is far below).
    # ICONV_LIBRARIES comes from find_package(IConv) in dependencies.cmake,
    # included well above here.
    #
    # Two library directories used to carry this themselves, in an
    # `if(APPLE) set(EXTRA_LIBS ${ICONV_LIBRARIES})` predating the rest of the
    # macOS support. They were removed with this: they covered two of the sixty,
    # which is why libnscp_net.dylib was the first thing to fail to link.
    if(APPLE)
        link_libraries(${ICONV_LIBRARIES})
    endif()
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE
        RelWithDebInfo
        CACHE STRING
        "Choose the type of build, options are: None Debug Release RelWithDebInfo MinSizeRel."
        FORCE
    )
endif(NOT CMAKE_BUILD_TYPE)

link_directories(
    ${CMAKE_LIBRARY_PATH}
    ${OPENSSL_LIBRARY_DIR}
    ${NSCP_LIBRARYDIR}
    ${BOOST_LIBRARYDIR}
)

# Compile time constants & make sure our build finds it

set(CONFIG_DEFAULT_SERVICE_NAME "NSCP" CACHE STRING "The name of the service")
set(CONFIG_DEFAULT_SERVICE_DESC
    "Monitoring Agent (Provides performance data for monitoring solutions like Nagios)"
    CACHE STRING
    "The description used for the service"
)
set(CONFIG_DEFAULT_SERVICE_DEPS
    ""
    CACHE STRING
    "Any service dependencies to use for the default service"
)

set(CONFIG_CRASH_SUBMIT_URL
    "https://crash.nsclient.org/post"
    CACHE STRING
    "Where to submit crash dump files"
)
set(CONFIG_CRASH_ARCHIVE_FOLDER
    "\${shared-path}/crash-dumps"
    CACHE STRING
    "Where to archive chras dump files on the local filesystem"
)

set(CONFIG_DEFAULT_CONF_REG_LOCATION
    "registry://HKEY_LOCAL_MACHINE/software/NSClient++"
    CACHE STRING
    "Default location for registry based settings"
)
set(CONFIG_DEFAULT_CONF_OLD_LOCATION
    "old://\${exe-path}/nsc.ini"
    CACHE STRING
    "Default location for old config file"
)
if(WIN32)
    set(INSTALL_FILES_BASE "")

    # ${boot-conf}, not the literal ${exe-path}/boot.ini it used to be: the
    # token's default (include/nscp/path_defaults.hpp) is that same path, so
    # nothing moves - but going through the token is what lets
    # `--path-override boot-conf=...` relocate it, which the CLI already
    # documents and which unix has always had.
    set(CONFIG_BOOT_CONF_LOCATION
        "\${boot-conf}"
        CACHE STRING
        "Location of boot ini (the file which specified where to load the config)"
    )
    set(CONFIG_DEFAULT_CONF_LOCATION
        "old"
        CACHE STRING
        "Default configuration store"
    )
    set(CONFIG_DEFAULT_CONF_INI_BASE
        "ini://\${shared-path}/"
        CACHE STRING
        "Base location for ini files"
    )
    set(CONFIG_MODULE_FOLDER
        "\${exe-path}/modules"
        CACHE STRING
        "modules folder"
    )
    # ${exe-path}, not ${shared-path}: the web UI is program content, shipped by
    # the installer and never downloaded on Windows, so it does not follow the
    # writable state. Keeping it in Program Files is the point - a folder the
    # service could write to is a folder an attacker who reaches the service can
    # inject browser-executed code into.
    set(CONFIG_WEB_FOLDER "\${exe-path}/web" CACHE STRING "web folder")
    set(CONFIG_SCRIPTS_FOLDER
        "\${exe-path}/scripts"
        CACHE STRING
        "script folder"
    )
    set(CONFIG_CERT_FOLDER
        "\${shared-path}/security"
        CACHE STRING
        "security (certificates) folder"
    )

    # The shipped NRPE DH parameters are package content, not machine state:
    # the MSI writes them to security\ under the install folder and the layout
    # migration deliberately leaves them there. ${certificate-path} follows
    # ${shared-path} into %ProgramData% on the modern layout, so one token
    # cannot name both the installed copy and a copy placed beside the rest of
    # the writable state. Hence two, plus the ${nrpe-dh} alias that resolves to
    # whichever actually holds the files (see path_manager::get_path_for_key).
    set(CONFIG_MODERN_NRPE_DH_FOLDER
        "\${certificate-path}"
        CACHE STRING
        "DH parameter folder that follows the writable state"
    )
    set(CONFIG_LEGACY_NRPE_DH_FOLDER
        "\${exe-path}/security"
        CACHE STRING
        "DH parameter folder as shipped by the installer, beside the executable"
    )

    # Windows keeps both next to the rest of the writable state: the service
    # runs as LocalSystem, so there is no unprivileged account to hand them to.
    set(CONFIG_FLEET_STATE_LOCATION
        "\${certificate-path}/agent-state.json"
        CACHE STRING
        "fleet enrollment manifest"
    )
    set(CONFIG_FLEET_FOLDER
        "\${shared-path}/fleet"
        CACHE STRING
        "fleet managed configuration folder"
    )
    # The service exports the Windows ROOT store here at boot (windows_ca_store),
    # so unlike unix this is a path we own rather than one the platform ships.
    set(CONFIG_CA_PATH
        "\${certificate-path}/windows-ca.pem"
        CACHE STRING
        "Trusted CA bundle used when a check does not name its own"
    )
    set(CONFIG_DEFAULT_CACHE_PATH
        "\${shared-path}/cache"
        CACHE STRING
        "Path for caching stuff"
    )
    set(CONFIG_LOG_FOLDER
        "\${shared-path}/log"
        CACHE STRING
        "Path for log files"
    )
    # ${log-path}, not ${exe-path}: the log belongs in the log folder, which on
    # the modern layout moves out of the install directory with everything else
    # writable. Pointing it at the executable's own folder meant the folder
    # moved and the file the agent actually writes stayed behind.
    set(CONFIG_DEFAULT_LOG_LOCATION
        "\${log-path}/nsclient.log"
        CACHE STRING
        "PAth for log file"
    )
else()
    # Files installed via copy_single_file() land under the package-private
    # shared dir (NSCP_PKGLIBDIR, e.g. /usr/lib/nsclient). This is also what
    # ${shared-path} resolves to at runtime, so scripts/web/security stay where
    # the daemon looks for them.
    set(INSTALL_FILES_BASE "${NSCP_PKGLIBDIR}/")

    # Absolute, prefix-dependent values. These are intentionally NOT CACHE
    # variables: GNUInstallDirs already gives packagers the override knobs
    # (CMAKE_INSTALL_SYSCONFDIR, ...), and caching would pin a value from a
    # previous configure so it could no longer track CMAKE_INSTALL_PREFIX.
    set(CONFIG_DEFAULT_CONFIG_FOLDER "${NSCP_PKGSYSCONFDIR}")

    # boot.ini's location is now a path_manager token (${boot-conf}) so an
    # operator can relocate it with --path-override boot-conf=... . The token's
    # default (NSCP_PKGSYSCONFDIR/boot.ini) is registered in path_manager.
    # Escaped so configure_file(@ONLY) emits the literal token, not an empty
    # CMake expansion.
    set(CONFIG_BOOT_CONF_LOCATION "\${boot-conf}")
    set(CONFIG_DEFAULT_CONF_LOCATION
        "ini"
        CACHE STRING
        "Default configuration store"
    )
    set(CONFIG_DEFAULT_CONF_INI_BASE "ini://${CONFIG_DEFAULT_CONFIG_FOLDER}")
    set(CONFIG_MODULE_FOLDER
        "\${shared-path}/modules"
        CACHE STRING
        "modules folder"
    )
    set(UNIX_SHARED_PATH_FOLDER "${NSCP_PKGLIBDIR}")
    set(UNIX_DATA_PATH_FOLDER "${NSCP_PKGSTATEDIR}")
    set(CONFIG_ETC_FOLDER "${NSCP_SYSCONFDIR}")
    # ${shared-path} is the package directory, which is root-owned while the
    # service runs unprivileged - so this is deliberately NOT under
    # ${data-path} with the writable state. `nscp web install` downloads the UI
    # and is run with sudo; the running service must not be able to rewrite the
    # pages it serves.
    set(CONFIG_WEB_FOLDER "\${shared-path}/web" CACHE STRING "web folder")
    set(CONFIG_SCRIPTS_FOLDER
        "\${shared-path}/scripts"
        CACHE STRING
        "script folder"
    )
    # Certificates and keys are operator material, like the ssh host keys: root
    # puts them there (the package scripts, `nscp nrpe install`, an admin with
    # their own) and the service only reads them. That is configuration, so the
    # folder sits beside nsclient.ini rather than in the package directory -
    # which the package manager owns, a purge does not clean and a read-only
    # /usr cannot take a generated key at all (#1645) - and rather than in
    # ${data-path}, which the service account can write.
    #
    # Two different CAs are in play and only one of them lives here.
    # ${certificate-path}/ca.pem is the CA a listener verifies *incoming* client
    # certificates against (mutual TLS, `verify mode = peer-cert`). The trust
    # bundle *outgoing* connections verify a server against is ${ca-path},
    # below: the distribution's own file, which does not move.
    set(CONFIG_CERT_FOLDER
        "\${etc}/nsclient/security"
        CACHE STRING
        "security (certificates) folder"
    )

    # The shipped DH parameters are package content and stay in the package
    # directory, so the two candidates differ here as they do on Windows:
    # ${certificate-path} first, for an operator who keeps their own parameters
    # with the rest of their TLS material, then the folder the package installs
    # them into. ${nrpe-dh} resolves to whichever holds them (see
    # path_manager::resolve_nrpe_dh).
    set(CONFIG_MODERN_NRPE_DH_FOLDER
        "\${certificate-path}"
        CACHE STRING
        "DH parameter folder that follows the certificates"
    )
    set(CONFIG_LEGACY_NRPE_DH_FOLDER
        "\${shared-path}/security"
        CACHE STRING
        "DH parameter folder as shipped by the package"
    )

    # The fleet identity and the synced configuration are written after install
    # and rewritten at runtime by a service that does not run as root, so they
    # belong under the state directory (${data-path}, i.e. NSCP_PKGSTATEDIR) -
    # which packaging already creates and chowns - and not under the read-only
    # package directory that ${shared-path} points at, nor under
    # ${certificate-path}, which the service can read but not write.
    set(CONFIG_FLEET_STATE_LOCATION
        "\${data-path}/security/agent-state.json"
        CACHE STRING
        "fleet enrollment manifest"
    )
    set(CONFIG_FLEET_FOLDER
        "\${data-path}/fleet"
        CACHE STRING
        "fleet managed configuration folder"
    )

    # The trusted CA bundle belongs to the distribution, so this is an absolute
    # path that must NOT track CMAKE_INSTALL_PREFIX: a --prefix=/usr/local build
    # still reads the system bundle, not /usr/local/etc/ssl/...
    #
    # Where that bundle lives differs per family, and picking wrong is silent -
    # every TLS check that does not name its own CA then fails with "Failed to
    # load CA <path>: No such file or directory", including checks against a
    # local self-signed server with verification disabled, since the file is
    # loaded before the verify mode is considered. Detecting it here works
    # because a package is built in a container of the distribution it targets;
    # a packager who knows better can override with -DCONFIG_CA_PATH=...
    if(NOT CONFIG_CA_PATH)
        foreach(
            _ca_candidate
            "/etc/ssl/certs/ca-certificates.crt" # Debian, Ubuntu, Gentoo
            "/etc/pki/tls/certs/ca-bundle.crt" # RHEL, Rocky, Alma, Fedora
            "/etc/ssl/ca-bundle.pem" # SUSE
            "/etc/ssl/cert.pem" # Alpine, FreeBSD, macOS
        )
            if(EXISTS "${_ca_candidate}")
                set(_ca_detected "${_ca_candidate}")
                break()
            endif()
        endforeach()
        if(NOT _ca_detected)
            # Nothing found: keep the historical value so the define is never
            # empty, and say so - a build host without a CA bundle is unusual
            # enough to be worth a line in the configure output.
            set(_ca_detected "/etc/ssl/certs/ca-certificates.crt")
            message(
                WARNING
                "No system CA bundle found; defaulting ca-path to ${_ca_detected}. "
                "TLS checks that do not name their own CA will fail unless that file exists at runtime "
                "(override with -DCONFIG_CA_PATH=/path/to/bundle)."
            )
        endif()
        set(CONFIG_CA_PATH
            "${_ca_detected}"
            CACHE STRING
            "Trusted CA bundle used when a check does not name its own"
        )
    endif()
    message(STATUS "System CA bundle (ca-path): ${CONFIG_CA_PATH}")

    set(CONFIG_DEFAULT_CACHE_PATH
        "\${shared-path}/cache"
        CACHE STRING
        "Path for caching stuff"
    )
    # NSCP_LOGDIR (/var/log/nsclient), not ${shared-path}/log: the service runs
    # unprivileged and cannot create a directory inside the package directory,
    # so the default log location was unwritable and every log line was dropped.
    # This is what docs/design/linux-prefix-builds.md already documents
    # NSCP_LOGDIR as backing.
    set(CONFIG_LOG_FOLDER
        "${NSCP_LOGDIR}"
        CACHE STRING
        "Path for log files"
    )
    set(CONFIG_DEFAULT_LOG_LOCATION
        "\${log-path}/nsclient.log"
        CACHE STRING
        "PAth for log file"
    )
endif()
set(CONFIG_DEFAULT_CONF_INI_LOCATION
    "${CONFIG_DEFAULT_CONF_INI_BASE}/nsclient.ini"
    CACHE STRING
    "Default location for ini files"
)

configure_file(
    ${NSCP_INCLUDEDIR}/config.h.in
    ${PROJECT_BINARY_DIR}/include/config.h
    @ONLY
)
configure_file(
    ${BUILD_PYTHON_FOLDER}/config.py
    ${BUILD_TARGET_EXE_PATH}/config.py
)
configure_file(
    ${BUILD_PYTHON_FOLDER}/postbuild.py
    ${BUILD_TARGET_EXE_PATH}/postbuild.py
)
configure_file(
    ${NSCP_INCLUDEDIR}/version.hpp.in
    ${PROJECT_BINARY_DIR}/include/version.hpp
    @ONLY
)

# INCLUDE_DIRECTORIES(${CMAKE_CURRENT_BINARY_DIR})
include_directories(${CMAKE_CURRENT_BINARY_DIR}/include)
include_directories(${NSCP_LOCAL_INCLUDE_PATH})
# WHat does this do? INSTALL_FILES(/include FILES ${WCONFIG_H_PATH})

if(WIN32)
    set(NSCP_ERROR_CPP ${NSCP_INCLUDEDIR}/error/error_w32.cpp)
    set(NSCP_ERROR_HPP
        ${NSCP_INCLUDEDIR}/error/error_w32.hpp
        ${NSCP_INCLUDEDIR}/error/error.hpp
    )
else()
    set(NSCP_ERROR_CPP)
    set(NSCP_ERROR_HPP ${NSCP_INCLUDEDIR}/error/error.hpp)
endif()

# ##############################################################################
#
# Build all included and required libraries
#
# ##############################################################################

message(STATUS "Building support libraries")

if(CRYPTOPP_CMAKE)
    message(STATUS " - Crypto++")
    set(CRYPTOPP_BUILD_TESTS FALSE)
    set(CRYPTOPP_LIBRARY_TYPE "STATIC")
    add_subdirectory(${CRYPTOPP_CMAKE})
    set_target_properties(
        cryptlib
        PROPERTIES
            FOLDER
                "libraries"
    )
endif(CRYPTOPP_CMAKE)

if(NSCP_BUILD_TESTS)
    if(NOT GTest_FOUND)
        # No system Google Test was found by find_package(GTest) in
        # dependencies.cmake; fetch a known version. Skipping this when a system
        # copy exists (libgtest-dev / libgmock-dev) lets distro and offline
        # builds use it and avoids any network access at configure time.
        include(FetchContent)
        FetchContent_Declare(
            googletest
            URL
                https://github.com/google/googletest/archive/refs/tags/release-1.12.1.zip
        )
        # For Windows: Prevent overriding the parent project's compiler/linker settings
        set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        set(INSTALL_GTEST OFF)
        FetchContent_MakeAvailable(googletest)
    endif()
    # GTEST_INCLUDE_DIR is only set when a *system* Google Test was found
    # (find_package(GTest) in dependencies.cmake). The unit tests link the
    # FetchContent-provided gtest_main target, which carries its own include
    # dirs, so this global include is just a convenience. Guard it: without a
    # system gtest the variable is "GTEST_INCLUDE_DIR-NOTFOUND", and adding that
    # to include_directories() poisons every test target's include path.
    if(GTEST_INCLUDE_DIR)
        include_directories(${GTEST_INCLUDE_DIR})
    endif()
    # The one target that needs gmock rather than just gtest.
    #
    # service/plugins/dll_plugin_test.cpp uses EXPECT_THAT/MatchesRegex, but no
    # target ever linked a gmock target: on Linux libgmock-dev/gmock-devel puts
    # gmock/gmock.h on a default include path, so it compiled anyway, and the
    # matchers it uses are templates so nothing was needed at link time either.
    # macOS has no system Google Test, so the build falls back to the
    # FetchContent copy, whose headers are reachable only through its targets -
    # and the compile failed with "'gmock/gmock.h' file not found".
    #
    # gmock_main is a drop-in for gtest_main (it provides main() and links gmock,
    # which links gtest) and carries the include directory with it. Both
    # providers spell it GTest::gmock_main: the system GTestConfig package, and
    # googletest's own cxx_library, which aliases every library it defines under
    # the GTest:: namespace.
    #
    # The fallback is deliberate rather than paranoid. If some distribution's
    # GTest package ships gtest without the gmock targets, this keeps that build
    # exactly as it is today - working, via the default include path - instead of
    # trading the macOS failure for a Linux one.
    if(TARGET GTest::gmock_main)
        set(NSCP_GMOCK_MAIN GTest::gmock_main)
    else()
        message(
            STATUS
            " ! GTest::gmock_main not available; gmock-using tests fall back to gtest_main"
        )
        set(NSCP_GMOCK_MAIN GTest::gtest_main)
    endif()

    enable_testing()
    include(GoogleTest)
endif(NSCP_BUILD_TESTS)

if(NETLIB_FOUND)
    if(NOT (Boost_VERSION LESS 105400))
        message(STATUS " - c++-netlib")
        set(CPP-NETLIB_BUILD_SHARED_LIBS ON CACHE BOOL "Override")
        set(CPP-NETLIB_BUILD_SINGLE_LIB ON CACHE BOOL "Override")
        set(CPP-NETLIB_BUILD_TESTS OFF CACHE BOOL "Override")
        set(CPP-NETLIB_BUILD_EXAMPLES OFF CACHE BOOL "Override")
        set(CPP-NETLIB_BUILD_FOLDER "../../" CACHE STRING "Override")
        set(OLD_BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS})
        set(BUILD_SHARED_LIBS OFF)
        add_subdirectory(ext/cpp-netlib)
        set(BUILD_SHARED_LIBS ${OLD_BUILD_SHARED_LIBS})
        set_target_properties(
            cppnetlib-client-connections
            PROPERTIES
                FOLDER
                    "libraries"
        )
        set_target_properties(
            cppnetlib-server-parsers
            PROPERTIES
                FOLDER
                    "libraries"
        )
        set_target_properties(
            cppnetlib-uri
            PROPERTIES
                FOLDER
                    "libraries"
        )
        set_target_properties(
            cppnetlib-client-connections
            PROPERTIES
                COMPILE_DEFINITIONS
                    "BOOST_ALL_NO_LIB"
        )
    endif()
endif()

# Must be set BEFORE the libs subdirectories are added below, because
# libs/plugin_api/CMakeLists.txt references ${NSCP_DEF_PLUGIN_LIB} when
# defining its test target. If empty at that point, the test fails to
# link against protobuf / nscp_plugin_api.
set(NSCP_DEF_PLUGIN_LIB
    ${CMAKE_THREAD_LIBS_INIT}
    ${Boost_FILESYSTEM_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${EXTRA_LIBS}
    ${PROTOBUF_LIBRARY}
    ${ICONV_LIBRARIES}
    nscp_protobuf
    ${PLUGIN_API_TARGET}
)

message(STATUS "Adding libraries")
file(
    GLOB ALL_LIB_PROJECTS
    RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    "libs/*/CMakeLists.txt"
)
foreach(CURRENT_LIB ${ALL_LIB_PROJECTS})
    get_filename_component(CURRENT_LIB_PATH ${CURRENT_LIB} PATH)
    get_filename_component(CURRENT_LIB_NAME ${CURRENT_LIB_PATH} NAME)
    message(STATUS " + Library: ${CURRENT_LIB_PATH} (${CURRENT_LIB_NAME})")
    add_subdirectory("${CURRENT_LIB_PATH}")
endforeach(
    CURRENT_LIB
    ${ALL_LIB_PROJECTS}
)

set(ALL_ZIP_MODULES)
message(STATUS "Adding zip-modules")
file(
    GLOB ALL_ZIP_PROJECTS
    RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    "scripts/modules/*/CMakeLists.txt"
)
foreach(CURRENT ${ALL_ZIP_PROJECTS})
    get_filename_component(CURRENT_PATH ${CURRENT} PATH)
    get_filename_component(CURRENT_NAME ${CURRENT_PATH} NAME)
    message(STATUS " + Zip-module: ${CURRENT_PATH} (${CURRENT_NAME})")
    add_subdirectory("${CURRENT_PATH}")
    set(ALL_ZIP_MODULES
        ${ALL_ZIP_MODULES}
        ${CURRENT_NAME}
    )
endforeach(
    CURRENT
    ${ALL_ZIP_PROJECTS}
)

# ##############################################################################
#
# Construct the bases for plugins
#
# ##############################################################################

# Sources every plugin must compile *itself*.
#
# This list used to carry settings/helper.cpp and nscapi_program_options.cpp as
# well. Those were already in the plugin_api library that every one of these
# targets links, so each of the 40-odd modules shipped a second, private copy of
# the same object code for no benefit - 103 KB per module for settings/helper.cpp
# and 61 KB for nscapi_program_options.cpp. They are shared now; see
# libs/plugin_api.
#
# utf8.cpp and nscapi_helper.cpp stay here, deliberately, even though plugin_api
# also builds them. Sharing a source across the DLL boundary means annotating its
# header, and these two are not worth what that costs. Linked on their own they
# are about 8 KB and 33 KB, against 103 KB and 61 KB for the two that moved, so
# the whole saving across the module set is a few hundred kilobytes. utf8.hpp in
# particular is included almost everywhere in the tree, so putting an export
# macro in it drags nscapi/dll_defines.hpp - and the NSCAPI_EXPORT name that
# parsers/where/ and libs/mongoose-cpp/ also define - into translation units
# that have nothing to do with the plugin API, including every source of
# nscp_where_filter. Duplicating a few kilobytes is the cheaper trade.
#
# nscapi_plugin_impl.cpp stays here for a different reason: it reads
# nscapi::plugin_singleton, which is defined *per module* by the generated
# module.cpp (NSC_WRAP_DLL). Moving it into the shared library would bind every
# module to the library's singleton instead of its own.
set(NSCP_DEF_PLUGIN_CPP
    ${NSCP_INCLUDEDIR}/str/utf8.cpp
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_plugin_impl.cpp
)
set(NSCP_DEF_PLUGIN_HPP
    ${NSCP_INCLUDEDIR}/str/utf8.hpp
    ${NSCP_INCLUDEDIR}/str/format.hpp
    ${NSCP_INCLUDEDIR}/str/utils.hpp
    # ${NSCP_INCLUDEDIR}/config.h
    ${NSCP_INCLUDEDIR}/NSCAPI.h
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.hpp
    ${NSCP_INCLUDEDIR}/nscapi/settings/helper.hpp
    ${NSCP_INCLUDEDIR}/nscapi/settings/object.hpp
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_common_options.hpp
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_metrics_helper.hpp
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_metrics_level.hpp
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_plugin_impl.hpp
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_plugin_wrapper.hpp
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.hpp
)

set(NSCP_FILTER_CPP
    ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
    ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.cpp
)
set(NSCP_FILTER_HPP
    ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.hpp
    ${NSCP_INCLUDEDIR}/parsers/filter/realtime_helper.hpp
    ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.hpp
    ${NSCP_INCLUDEDIR}/parsers/where.hpp
)
set(NSCP_FILTER_LIB
    nscp_where_filter
    perfconfig_parser
)

# Only unit tests still compile the client parser directly (they exercise it
# without a core); the modules and the check_* executables link nscp_client.
# utf8.cpp comes along because the parser calls it and it is not exported.
set(NSCP_CLIENT_CPP
    ${NSCP_INCLUDEDIR}/str/utf8.cpp
    ${NSCP_INCLUDEDIR}/client/command_line_parser.cpp
)
set(NSCP_CLIENT_HPP
    ${NSCP_INCLUDEDIR}/str/utf8.hpp
    ${NSCP_INCLUDEDIR}/client/command_line_parser.hpp
    ${NSCP_INCLUDEDIR}/nscapi/settings/object.hpp
)

# ##############################################################################
#
# Build everything (not already built like libraries)!
#
# ##############################################################################

set(MAIN_NSCP_TARGET "nscp")

# Where the core finds headers generated at configure time (the command ->
# module map below). Set before the service is added so it can be on its
# include path; the files themselves are written once the modules are known.
set(NSCP_GENERATED_INCLUDEDIR "${PROJECT_BINARY_DIR}/generated")

add_subdirectory("service")
add_subdirectory("scripts")
add_subdirectory("op5/config")
add_subdirectory("op5/scripts")
add_subdirectory("web")
add_subdirectory("files")

LOAD_SECTIONS(ALL_MODULE_NAMES "modules/*/module.cmake" "Modules")

# After the modules: the Lua acceptance tests are only registered for modules
# this build produces, which is not known until their targets exist.
if(NSCP_BUILD_TESTS)
    add_subdirectory("tests")
endif(NSCP_BUILD_TESTS)

# Which module provides which command, from the module.json of every module
# this build produces: when a query names a command no loaded module has, the
# core uses it to say which module to enable. Written at configure time (the
# set of modules is only known here) and re-run when any of those files change.
set(_COMMAND_MODULE_MAP_INPUTS
    "${BUILD_PYTHON_FOLDER}/create_command_module_map.py"
    "${BUILD_PYTHON_FOLDER}/module_json.py"
)
foreach(_MODULE_DIR ${ALL_MODULE_NAMES_DIRS})
    if(EXISTS "${_MODULE_DIR}/module.json")
        list(APPEND _COMMAND_MODULE_MAP_INPUTS "${_MODULE_DIR}/module.json")
    endif()
endforeach()
execute_process(
    COMMAND
        ${Python3_EXECUTABLE}
        "${BUILD_PYTHON_FOLDER}/create_command_module_map.py" --target
        "${NSCP_GENERATED_INCLUDEDIR}/command_module_map.hpp"
        ${ALL_MODULE_NAMES_DIRS}
    RESULT_VARIABLE _COMMAND_MODULE_MAP_RESULT
)
if(NOT _COMMAND_MODULE_MAP_RESULT EQUAL 0)
    message(
        FATAL_ERROR
        "Failed to generate command_module_map.hpp: ${_COMMAND_MODULE_MAP_RESULT}"
    )
endif()
set_property(
    DIRECTORY
    APPEND
    PROPERTY
        CMAKE_CONFIGURE_DEPENDS
            ${_COMMAND_MODULE_MAP_INPUTS}
)
LOAD_SECTIONS(ALL_CLIENT_NAMES "clients/*/module.cmake" "Clients")
if(WIN32)
    LOAD_SECTIONS(ALL_TOOL_NAMES "tools/*/module.cmake" "Tools")
endif(WIN32)
set_target_properties(
    nscp
    ${ALL_CLIENT_NAMES}
    ${ALL_MODULE_NAMES}
    ${ALL_TOOL_NAMES}
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${BUILD_TARGET_EXE_PATH}"
        LIBRARY_OUTPUT_DIRECTORY
            "${BUILD_TARGET_LIB_PATH}"
        MODULE_OUTPUT_DIRECTORY
            "${BUILD_TARGET_LIB_PATH}"
)

add_subdirectory("docs")

if(WIN32)
    LOAD_SECTIONS(
        ALL_INSTALLERS_NAMES
        "installers/*/CMakeLists.txt"
        "Installers"
    )
endif(WIN32)

# ##############################################################################
#
# CPacke setup
#
# ##############################################################################

set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY 0)
set(CPACK_PACKAGE_VERSION ${NSCP_FULL_VERSION})
if(WIN32)
    set(CPACK_GENERATOR ZIP)
    set(CPACK_PACKAGE_FILE_NAME
        "NSCP-${CPACK_PACKAGE_VERSION}-${VERSION_ARCH}${RELEASE_SUFFIX}"
    )
elseif(APPLE)
    # No DEB/RPM here: dpkg-deb and rpmbuild are not on a macOS runner, and the
    # native installer is not a CPack generator we drive. The .pkg is built from
    # a DESTDIR staging tree by pkgbuild/productbuild in
    # .github/workflows/build-macos.yml, because the dylib bundling pass
    # (packaging/macos/bundle_dylibs.sh) has to run between `make install` and
    # the package being sealed. What CPack still produces is the relocatable
    # tarball, for anyone who would rather unpack than install.
    set(CPACK_GENERATOR "TGZ")
    set(CPACK_PACKAGE_FILE_NAME
        "NSCP-${CPACK_PACKAGE_VERSION}-macos-${CMAKE_SYSTEM_PROCESSOR}"
    )
    set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY TRUE)
    set(CPACK_PACKAGING_INSTALL_PREFIX "/")

    # Every install destination in this project is absolute (the prefix-derived
    # NSCP_* values, and /Library/LaunchDaemons, which the OS fixes). An archive
    # generator stages by pointing CMAKE_INSTALL_PREFIX at a temporary
    # directory, and an absolute DESTINATION ignores that entirely - so `cpack
    # -G TGZ` tried to write to the real /usr/local/sbin and failed on a runner
    # that is not root:
    #
    #     file cannot create directory: /usr/local/sbin.
    #     Maybe need administrative privileges.
    #
    # DESTDIR is the mechanism that does capture absolute destinations, which is
    # how the DEB and RPM generators get this right. The same latent bug exists
    # in the Linux branch's ZIP generator; it is left alone here because nothing
    # invokes it (CI runs `cpack -G DEB` and `cpack -G RPM` explicitly) and
    # changing DESTDIR handling for the two generators that do ship would be a
    # gratuitous risk to a working build.
    set(CPACK_SET_DESTDIR ON)

    # Values the product archive needs and CMake is the only thing that knows.
    #
    # Deployment target: whatever the build was configured with. The workflow
    # passes one explicitly; a developer running plain `cmake` gets the host's
    # own version, which is right for a local build and wrong to ship, so the
    # fallback only exists to keep the template renderable.
    if(CMAKE_OSX_DEPLOYMENT_TARGET)
        set(NSCP_MACOS_DEPLOYMENT_TARGET "${CMAKE_OSX_DEPLOYMENT_TARGET}")
    else()
        set(NSCP_MACOS_DEPLOYMENT_TARGET "13.0")
    endif()
    # The architectures the installer will accept. CMAKE_OSX_ARCHITECTURES is a
    # CMake list (semicolon-separated) and the distribution wants a comma list,
    # which is also how a universal binary would be spelled here.
    if(CMAKE_OSX_ARCHITECTURES)
        string(
            REPLACE ";"
            ","
            NSCP_PKG_HOST_ARCHS
            "${CMAKE_OSX_ARCHITECTURES}"
        )
    else()
        set(NSCP_PKG_HOST_ARCHS "${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    # The component package productbuild wraps. Named, not globbed, so a stale
    # .pkg left in the build directory cannot end up in the product archive.
    set(NSCP_PKG_COMPONENT_FILE
        "NSCP-${NSCP_FULL_VERSION}-macos-${CMAKE_SYSTEM_PROCESSOR}-component.pkg"
    )
    # What ships. Named here rather than in the workflow so the distribution's
    # pkg-ref and the file productbuild is told to read cannot disagree.
    set(NSCP_PKG_PRODUCT_FILE
        "NSCP-${NSCP_FULL_VERSION}-macos-${CMAKE_SYSTEM_PROCESSOR}.pkg"
    )

    # The launchd job description and the installer scripts all name install
    # paths, so they are templated with the same NSCP_* values the install()
    # rules use rather than baked to a prefix. They are not consumed by CPack -
    # pkgbuild takes them from the build tree - but they are generated here so
    # a plain `cmake && make` produces a complete, consistent set.
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/macos/preinstall.sh.in
        ${PROJECT_BINARY_DIR}/files/macos/scripts/preinstall
        @ONLY
    )
    # The certificate migration is one fragment pasted into every install
    # script. Two passes, because configure_file() substitutes once: the
    # fragment's own @paths@ first, then the result into the script.
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/unix/migrate-certificates.sh.in
        ${PROJECT_BINARY_DIR}/files/unix/migrate-certificates.sh
        @ONLY
    )
    file(READ ${PROJECT_BINARY_DIR}/files/unix/migrate-certificates.sh
         NSCP_MIGRATE_CERTIFICATES
    )
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/macos/postinstall.sh.in
        ${PROJECT_BINARY_DIR}/files/macos/scripts/postinstall
        @ONLY
    )
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/macos/uninstall.sh.in
        ${PROJECT_BINARY_DIR}/files/macos/uninstall-nsclient
        @ONLY
    )
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/macos/distribution.xml.in
        ${PROJECT_BINARY_DIR}/files/macos/distribution.xml
        @ONLY
    )
    # The same values the templates above were rendered with, in a form the
    # packaging step can read. build-macos.yml sources this rather than
    # repeating the identifier and the install prefix in YAML, where they would
    # drift from CMake the first time either is changed.
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/macos/pkg.env.in
        ${PROJECT_BINARY_DIR}/files/macos/pkg.env
        @ONLY
    )
    # pkgbuild refuses a scripts directory whose entries are not executable, and
    # configure_file copies the source file's mode - which git does not track
    # for a .in template the same way. Set it explicitly.
    file(
        CHMOD
        ${PROJECT_BINARY_DIR}/files/macos/scripts/preinstall
        ${PROJECT_BINARY_DIR}/files/macos/scripts/postinstall
        ${PROJECT_BINARY_DIR}/files/macos/uninstall-nsclient
        PERMISSIONS
            OWNER_READ
            OWNER_WRITE
            OWNER_EXECUTE
            GROUP_READ
            GROUP_EXECUTE
            WORLD_READ
            WORLD_EXECUTE
    )

    # The uninstaller is part of the payload: a .pkg has no uninstall verb, so
    # without a shipped script the only way off the machine is for the operator
    # to reconstruct the file list by hand.
    install(
        PROGRAMS
            ${PROJECT_BINARY_DIR}/files/macos/uninstall-nsclient
        DESTINATION ${NSCP_SBINDIR}
        COMPONENT runtime
    )
else()
    set(CPACK_GENERATOR "ZIP;DEB;RPM")
    set(CPACK_PACKAGE_FILE_NAME
        "NSCP-${CPACK_PACKAGE_VERSION}-${VERSION_ARCH}${RELEASE_SUFFIX}"
    )
    set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY TRUE)

    # Debian-specific (Dependencies, etc.)
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    # No `sudo`: the agent itself never calls it. It was pulled in because the
    # documentation suggests `sudo nscp web install-ui`, which is a one-off
    # administrative step on a machine whose administrator already has whatever
    # they use to become root. An external script that escalates with sudo
    # still works - the binary is simply no longer this package's business to
    # install.
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "adduser")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Michael Medin <michael@medin.name>")
    set(CPACK_DEBIAN_PACKAGE_LICENSE "Apache-2.0 OR GPL-2.0-only")

    # RPM-specific
    set(CPACK_RPM_PACKAGE_LICENSE "Apache-2.0 OR GPL-2.0-only")
    set(CPACK_RPM_PACKAGE_REQUIRES "libstdc++, glibc >= 2.17")

    # The managed .NET plugin API (modules/dotnet) needs an installed .NET
    # runtime, which the module locates at run time and which is optional for
    # everything else the agent does. It is not in the distributions' own
    # repositories, so it is a suggestion rather than a dependency.
    if(NSCP_DOTNET_MANAGED STREQUAL "true")
        set(CPACK_DEBIAN_PACKAGE_SUGGESTS "dotnet-runtime-8.0")
        set(CPACK_RPM_PACKAGE_SUGGESTS "dotnet-runtime-8.0")
    endif()

    if(NOT CPACK_SYSTEM_NAME)
        set(CPACK_SYSTEM_NAME ${CMAKE_SYSTEM_PROCESSOR})
    endif()

    # Map the system processor to Debian/RPM standards
    if(${CPACK_SYSTEM_NAME} STREQUAL "x86_64")
        set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "amd64")
        set(CPACK_RPM_PACKAGE_ARCHITECTURE "x86_64")
    elseif(${CPACK_SYSTEM_NAME} STREQUAL "aarch64")
        set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "arm64")
        set(CPACK_RPM_PACKAGE_ARCHITECTURE "aarch64")
    endif()

    option(USE_SYSTEMD "Install systemd service files" ON)
    option(USE_INITD "Install legacy init.d scripts" OFF)

    # Install destinations are absolute (prefix-derived NSCP_* values), so the
    # CPack staging prefix must be the filesystem root - it is only consulted
    # for relative destinations, of which we now have none.
    set(CPACK_PACKAGING_INSTALL_PREFIX "/")

    # The maintainer scripts and conffiles reference install paths, so they are
    # templated through configure_file with the NSCP_* values rather than baked
    # to /usr. (prerm touches no paths, so it ships verbatim.)
    # The certificate migration is one fragment pasted into every install
    # script. Two passes, because configure_file() substitutes once: the
    # fragment's own @paths@ first, then the result into the script.
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/unix/migrate-certificates.sh.in
        ${PROJECT_BINARY_DIR}/files/unix/migrate-certificates.sh
        @ONLY
    )
    file(READ ${PROJECT_BINARY_DIR}/files/unix/migrate-certificates.sh
         NSCP_MIGRATE_CERTIFICATES
    )
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/deb/postinst.in
        ${PROJECT_BINARY_DIR}/files/deb/postinst
        @ONLY
    )
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/deb/postrm.in
        ${PROJECT_BINARY_DIR}/files/deb/postrm
        @ONLY
    )
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/deb/conffiles.in
        ${PROJECT_BINARY_DIR}/files/deb/conffiles
        @ONLY
    )
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/rpm/postinstall.sh.in
        ${PROJECT_BINARY_DIR}/files/rpm/postinstall.sh
        @ONLY
    )
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/files/rpm/preuninstall.sh.in
        ${PROJECT_BINARY_DIR}/files/rpm/preuninstall.sh
        @ONLY
    )

    set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
        "${PROJECT_BINARY_DIR}/files/deb/postinst;${CMAKE_CURRENT_SOURCE_DIR}/files/deb/prerm;${PROJECT_BINARY_DIR}/files/deb/postrm;${PROJECT_BINARY_DIR}/files/deb/conffiles"
    )
    set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE
        "${PROJECT_BINARY_DIR}/files/rpm/postinstall.sh"
    )
    set(CPACK_RPM_PRE_UNINSTALL_SCRIPT_FILE
        "${PROJECT_BINARY_DIR}/files/rpm/preuninstall.sh"
    )

    set(CPACK_RPM_PACKAGE_CONFIG_FILES
        "${NSCP_PKGSYSCONFDIR}/boot.ini"
        "${NSCP_PKGSYSCONFDIR}/nsclient.ini"
    )

    # Ensure empty directories are included in the RPM
    set(CPACK_RPM_USER_FILELIST "%dir ${NSCP_LOGDIR}")

    set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
        "/bin"
        "/lib"
        "/lib/systemd"
        "/lib/systemd/system"
        "/sbin"
        "/usr"
        "/usr/bin"
        "/usr/sbin"
        "/usr/lib"
        "/usr/lib/nsclient"
        "/usr/lib/nsclient/modules"
        "/usr/share"
        "/usr/share/nsclient"
        "/etc"
        "/etc/nsclient"
        "/var"
        "/var/lib"
        "/var/log"
        "/var/log/nsclient"
    )
endif()

set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "NSClient++")
set(CPACK_PACKAGE_VENDOR "MySolutions NORDIC")
set(CPACK_PACKAGE_CONTACT "Michael Medin <michael@medin.name>")
# SET(CPACK_PACKAGE_DESCRIPTION_FILE
# "${CMAKE_CURRENT_SOURCE_DIR}/docs/readme.txt") SET(CPACK_RESOURCE_FILE_LICENSE
# "${CMAKE_CURRENT_SOURCE_DIR}/Copyright.txt")

set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Monitoring Agent")
set(CPACK_PACKAGE_NAME "nscp")
set(CPACK_PACKAGE_VERSION_MAJOR "${VERSION_SERIES}")
set(CPACK_PACKAGE_VERSION_MINOR "${VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_PATCH "${VERSION_MINOR}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "nscp-folder")
set(CPACK_RPM_PACKAGE_DESCRIPTION
    "NSClient++ (nscp) aims to be a simple yet powerful and secure monitoring daemon. It was built for Naemon/Nagios/Icinga, but nothing in the daemon is Naemon/Nagios/Icinga specific and it can be used in many other scenarios where you want to receive/distribute check metrics."
)

include(CPack)

add_custom_target(clion__build_all)
add_dependencies(
    clion__build_all
    nscp
    ${ALL_MODULE_NAMES}
    copy_files
    copy_scripts
    copy_resources
)
