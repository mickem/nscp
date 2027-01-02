cmake_minimum_required(VERSION 3.10)
if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()
set(TARGET installer_lib)
project(
    ${TARGET}
    C
    CXX
)

set(NSCP_INCLUDEDIR ${CMAKE_SOURCE_DIR}/../include)
set(BUILD_PYTHON_FOLDER "${CMAKE_SOURCE_DIR}/../build/python")
set(BUILD_CMAKE_FOLDER "${CMAKE_SOURCE_DIR}/../build/cmake")

if(WIN32)
    # Workaround for building with XP support
    add_definitions(
        -DWINVER=0x0501
        -D_WIN32_WINNT=0x0501
        -DNTDDI_VERSION=0x05010000
        -DBOOST_USE_WINAPI_VERSION=0x501
        -DBOOST_NO_CXX17_HDR_SHARED_MUTEX
        -D_USING_V110_SDK71_
        -DSTRSAFE_NO_DEPRECATE
        -Dplugin_api_NOLIB
        # socket_helpers.cpp is compiled in below rather than linked from
        # nscp_net, so its declarations must not say dllimport.
        -Dnscp_net_NOLIB
    )
endif()
set(Boost_USE_STATIC_LIBS ON)
set(Boost_USE_STATIC_RUNTIME ON)
find_package(
    Boost
    COMPONENTS
        system
        filesystem
)
if(Boost_FOUND)
    message(
        STATUS
        " - boost found in: ${Boost_INCLUDE_DIRS} / ${Boost_LIBRARY_DIRS}"
    )
else(Boost_FOUND)
    message(FATAL_ERROR " ! boost not found: BOOST_ROOT=${BOOST_ROOT}")
endif(Boost_FOUND)
set(OPENSSL_USE_STATIC_LIBS TRUE)
find_package(OpenSSL)
if(OPENSSL_FOUND)
    message(
        STATUS
        " - OpenSSL found in: ${OPENSSL_INCLUDE_DIR} / ${OPENSSL_LIBRARIES}"
    )
else(OPENSSL_FOUND)
    message(FATAL_ERROR " ! OpenSSL not found TODO=${OPENSSL_INCLUDE_DIR}")
endif(OPENSSL_FOUND)

include_directories(${NSCP_INCLUDEDIR})
include_directories(${Boost_INCLUDE_DIRS})
include_directories(${PROJECT_BINARY_DIR}/include)
include(${BUILD_CMAKE_FOLDER}/functions.cmake)
add_definitions(
    -DUNICODE
    -D_UNICODE
    -DBOOST_ALL_NO_LIB
)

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
    message(STATUS "Parsing branch version: ${BUILD_VERSION}")
    string(
        REGEX REPLACE
            "([0-9]+)\\.([0-9]+)\\.([0-9]+)-([^\.]*)\.([0-9*]*)\.([^\.]*)"
        "\\1.\\2.\\3"
        NSCP_VERSION_NUMBER
        "${BUILD_VERSION}"
    )
    string(
        REGEX REPLACE
            "([0-9]+)\\.([0-9]+)\\.([0-9]+)-([^\.]*)\.([0-9*]*)\.([^\.]*)"
        "\\5"
        VERSION_BUILD
        "${BUILD_VERSION}"
    )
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
set(INSTALL_FILES_BASE "")

set(CONFIG_BOOT_CONF_LOCATION
    "\${exe-path}/boot.ini"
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
set(CONFIG_MODULE_FOLDER "\${exe-path}/modules" CACHE STRING "modules folder")
set(CONFIG_WEB_FOLDER "\${shared-path}/web" CACHE STRING "web folder")
set(CONFIG_SCRIPTS_FOLDER "\${exe-path}/scripts" CACHE STRING "script folder")
set(CONFIG_CERT_FOLDER
    "\${shared-path}/security"
    CACHE STRING
    "security (certificates) folder"
)
set(CONFIG_DEFAULT_CACHE_PATH
    "\${shared-path}/cache"
    CACHE STRING
    "Path for caching stuff"
)
set(CONFIG_LOG_FOLDER "\${shared-path}/log" CACHE STRING "Path for log files")
# This target configures the same config.h.in, so every define it grows has to
# be set here too or it substitutes to an empty string. Windows-only target, so
# these mirror the Windows values from the top-level CMakeLists.
# The service whose account the ACL helper looks up.
set(CONFIG_DEFAULT_SERVICE_NAME "NSCP" CACHE STRING "The name of the service")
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
set(CONFIG_DEFAULT_LOG_LOCATION
    "\${log-path}/nsclient.log"
    CACHE STRING
    "PAth for log file"
)
set(CONFIG_DEFAULT_CONF_INI_LOCATION
    "${CONFIG_DEFAULT_CONF_INI_BASE}nsclient.ini"
    CACHE STRING
    "Default location for ini files"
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

configure_file(
    ${NSCP_INCLUDEDIR}/config.h.in
    ${PROJECT_BINARY_DIR}/include/config.h
    @ONLY
)
configure_file(
    ${NSCP_INCLUDEDIR}/version.hpp.in
    ${PROJECT_BINARY_DIR}/include/version.hpp
    @ONLY
)

include_directories(${OPENSSL_INCLUDE_DIR})
add_definitions(-DUSE_SSL)

set(SRCS
    ${TARGET}.cpp
    ${NSCP_INCLUDEDIR}/win/service_control.cpp
    ${NSCP_INCLUDEDIR}/error/error_w32.cpp
    ${NSCP_INCLUDEDIR}/net/socket/socket_helpers.cpp
    ${NSCP_INCLUDEDIR}/bytes/base64.c
    ../libs/settings_manager/settings_manager_impl.cpp
    ../libs/settings_manager/settings_handler_impl.cpp
    ../libs/settings_manager/settings_validation.cpp
    # Shared with the service (which exports the same bundle at boot): the
    # installer needs a trust anchor of its own to verify an https:// settings
    # source, since it runs before any file is installed.
    ../service/windows_ca_store.cpp
    ../service/windows_ca_store.hpp
    # The layout mover and the ACL helper, shared with the service and with
    # `nscp settings --migrate-layout`: both are free of the core so a custom
    # action can call them. See include/nscp/layout_migration.hpp.
    ${NSCP_INCLUDEDIR}/nscp/layout_migration.cpp
    ${NSCP_INCLUDEDIR}/nscp/layout_migration.hpp
    # The password hash, shared with WEBServer / NSClientServer: the installer
    # writes the shared inbound password in the same stored form the CLI does.
    ${NSCP_INCLUDEDIR}/nscp/password_hash.cpp
    ${NSCP_INCLUDEDIR}/nscp/password_hash.hpp
    ${NSCP_INCLUDEDIR}/win/acl.cpp
    ${NSCP_INCLUDEDIR}/win/acl.hpp
    # Fleet onboarding (enrollment) shared with the core client, see
    # libs/onboarding and include/onboarding/onboarding.hpp.
    ../libs/onboarding/identity.cpp
    ../libs/onboarding/enroll.cpp
    ../libs/onboarding/state.cpp
    ../libs/onboarding/bundle_crypto.cpp
    # Boost.JSON compiled in, header-only. The rest of the tree links the
    # Boost.JSON library instead, but the installer custom actions run inside
    # msiexec before anything is installed, so they link the static runtime,
    # a static OpenSSL and a Boost built with system and filesystem only (see
    # build.md). This is the one place that still needs its own copy.
    ${NSCP_INCLUDEDIR}/json/use_json.cpp
    ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
    ${NSCP_INCLUDEDIR}/str/utf8.cpp
    ${NSCP_INCLUDEDIR}/win/credentials.cpp
    ${NSCP_INCLUDEDIR}/win/credentials.hpp
    "${TARGET}.def"
    installer_helper.hpp
    keys.hpp
    # Header only, and free of MSI, so tests/CMakeLists.txt can build
    # nrpe_mode_test.cpp against it on every platform.
    nrpe_mode.hpp
    # Likewise, for vcredist_test.cpp.
    vcredist.hpp
    # Likewise, for conf_flag_test.cpp.
    conf_flag.hpp
    # Likewise, for named_config_test.cpp.
    named_config.hpp
    ${NSCP_INCLUDEDIR}/win/service_control.hpp
    ${NSCP_ERROR_CPP}
    ${NSCP_ERROR_HPP}
    # Logger
    ${NSCP_INCLUDEDIR}/nsclient/logger/log_level.cpp
)

add_definitions(${NSCP_GLOBAL_DEFINES})

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(${TARGET} SHARED ${SRCS})

if(WIN32 AND NOT CMAKE_CL_64)
    OPENSSL_LINK_FIX(${TARGET})
endif(WIN32 AND NOT CMAKE_CL_64)

target_link_libraries(
    ${TARGET}
    ${Boost_FILESYSTEM_LIBRARY}
    ${OPENSSL_LIBRARIES}
    CRYPT32
    ADVAPI32
    Msi.lib
    # GetFileVersionInfo, for the Visual C++ runtime on disk (DetectVCRedist).
    Version
)
# SET_LIBRARY_OUT_FOLDER_MODULE(${TARGET})
