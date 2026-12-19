cmake_minimum_required(VERSION 3.10)

set(ALIAS NSCP)
set(TARGET installer_${ALIAS})

project(${TARGET})

set(SRCS
    Product.wxs
    ../ui/ConfigureDlg.wxs
    ../ui/InvalidConfigDlg1.wxs
    ../ui/InvalidConfigDlg2.wxs
    ../ui/InvalidConfigDlg3.wxs
    ../ui/SelectConfigurationDlg.wxs
    ../ui/MonitoringToolDlg.wxs
    ../ui/WixUI_MondoNSCP.wxs
    ../common/web.wxs
    ../common/scripts.wxs
    ../common/op5_scripts.wxs
    ../common/op5_config.wxs
)
if(USE_STATIC_RUNTIME)
    set(RUNTIME "static")
else(USE_STATIC_RUNTIME)
    set(SRCS
        ${SRCS}
        RUNTIME_DLL.wxs
    )
    set(RUNTIME "dynamic")
endif(USE_STATIC_RUNTIME)

if(CHECK_NSCLIENT_MISSING)
    set(HAS_NSCLIENT "false")
else()
    set(HAS_NSCLIENT "true")
endif()
# GET_FILENAME_COMPONENT(_tmp_FILE WixUI_en-us.wxl ABSOLUTE)

set(LOCALIZATIONS en-us)

# candle spells the target architecture x86 / x64 / arm64, which is exactly
# the canonical form.
nscp_target_arch(ARCH)

# PythonScript is skipped whenever the Python development libraries or
# Boost.Python are missing - on a cross-compiled ARM64 build, both are. The MSI
# references PythonScript.dll and the embedded runtime by name, so the same
# condition has to reach the .wxs or light fails on the missing files.
if("PythonScript" IN_LIST ALL_MODULE_NAMES)
    set(HAS_PYTHON "true")
else()
    set(HAS_PYTHON "false")
endif()
message(STATUS "Installer: python components included: ${HAS_PYTHON}")

#WIX_FIND_MERGE_MODULE(CRT_MERGE_MODULE "Microsoft_VC143_CRT")
# Name of the Visual C++ CRT merge module to bundle in the MSI installer.
# Override at configure time with:
#   cmake -DCRT_MERGE_MODULE_NAME=Microsoft_VC143_CRT ...
# CI pipelines (.github/workflows/build-windows*.yml) set this explicitly so
# the produced MSI matches the toolset the binaries were built with. Local
# developer builds keep using the latest known module by default.
set(CRT_MERGE_MODULE_NAME
    "Microsoft_VC145_CRT"
    CACHE STRING
    "Name of the Visual C++ CRT WiX merge module (e.g. Microsoft_VC143_CRT, Microsoft_VC145_CRT)"
)
# WIX_FIND_MERGE_MODULE uses find_file() under the hood, which caches its
# result in the named variable. Drop any previously-resolved path so a
# re-configure with a new CRT_MERGE_MODULE_NAME actually re-searches.
unset(CRT_MERGE_MODULE CACHE)
WIX_FIND_MERGE_MODULE(CRT_MERGE_MODULE "${CRT_MERGE_MODULE_NAME}")
message(
    STATUS
    "CRT_MERGE_MODULE (${CRT_MERGE_MODULE_NAME}): ${CRT_MERGE_MODULE}"
)
# Visual Studio ships the redistributable merge modules per architecture, and
# which of them are installed depends on which build tools are present. Rather
# than passing the literal "...-NOTFOUND" on to candle - where it resurfaces
# much later as "LGHT0103: The system cannot find the file
# 'CRT_MERGE_MODULE-NOTFOUND'", naming nothing that helps - decide here whether
# the MSI can bundle the CRT at all and tell the .wxs about it.
# An MSI without the CRT installs an agent that cannot start on a clean
# machine, and it does so quietly - the package builds, signs and uploads. So
# a missing merge module stays a hard error, and the one configuration that is
# knowingly shipped without it has to say so out loud.
option(
    NSCP_ALLOW_MISSING_CRT_MERGE_MODULE
    "Build the MSI without the Visual C++ runtime when no merge module exists for the target architecture"
    OFF
)
if(CRT_MERGE_MODULE)
    set(HAS_CRT_MERGE_MODULE "true")
elseif(NOT RUNTIME STREQUAL "dynamic")
    # A static-runtime build (the legacy XP package) links the CRT in and
    # never references the merge module, so not finding one is not a problem
    # it has.
    set(HAS_CRT_MERGE_MODULE "false")
    set(CRT_MERGE_MODULE "none")
elseif(NSCP_ALLOW_MISSING_CRT_MERGE_MODULE)
    set(HAS_CRT_MERGE_MODULE "false")
    # A placeholder rather than an empty string: candle still gets the define,
    # and the .wxs never dereferences it because the branch that would is
    # preprocessed away.
    set(CRT_MERGE_MODULE "none")
    message(
        WARNING
        "No ${CRT_MERGE_MODULE_NAME} merge module for this architecture and NSCP_ALLOW_MISSING_CRT_MERGE_MODULE is set: the MSI will not install the Visual C++ runtime, which has to be present on the target machine already."
    )
else()
    message(
        FATAL_ERROR
        "No ${CRT_MERGE_MODULE_NAME} merge module found for this architecture. The MSI would install an agent that cannot start without the Visual C++ runtime. Install the matching redistributable merge module, or set NSCP_ALLOW_MISSING_CRT_MERGE_MODULE=ON to ship without it deliberately."
    )
endif()
message(STATUS "Installer: CRT merge module bundled: ${HAS_CRT_MERGE_MODULE}")

# installer_lib is configured and built as its own project (it needs the
# static runtime). CI builds it in a sibling of the main build directory, which
# is the default; a local tree laid out differently points at it explicitly:
#   -DNSCP_INSTALLER_LIB_DIR=C:/src/build/installer_lib/Release
get_filename_component(
    _default_installer_lib_dir
    "${NSCP_PROJECT_BINARY_DIR}/../installer_lib/Release"
    ABSOLUTE
)
set(NSCP_INSTALLER_LIB_DIR
    "${_default_installer_lib_dir}"
    CACHE PATH
    "Directory holding installer_lib.dll (the MSI custom-action DLL)"
)
if(NOT EXISTS "${NSCP_INSTALLER_LIB_DIR}/installer_lib.dll")
    message(
        WARNING
        "installer_lib.dll not found in ${NSCP_INSTALLER_LIB_DIR}: the MSI will fail to link. Build installer_lib and set NSCP_INSTALLER_LIB_DIR to its output directory."
    )
endif()
file(TO_NATIVE_PATH "${NSCP_INSTALLER_LIB_DIR}" _installer_lib_dir_native)
message(STATUS "Installer: installer_lib.dll from ${NSCP_INSTALLER_LIB_DIR}")

set(WIX_CANDLE_FLAGS
    -dboost=true
    -darch=${ARCH}
    -dhas_client=${HAS_NSCLIENT}
    -arch
    ${ARCH}
    -dVersion.Major=${VERSION_SERIES}
    -dVersion.Minor=${VERSION_MAJOR}
    -dVersion.Revision=${VERSION_MINOR}
    -dVersion.Build=${VERSION_BUILD}
    "-dWebHelpSource=${NSCP_PROJECT_BINARY_DIR_NATIVE}\\docs\\html"
    "-dWebSource=${NSCP_PROJECT_BINARY_DIR}\\web"
    "-dScriptSource=${NSCP_PROJECT_BINARY_DIR}\\scripts"
    "-dOP5ScriptSource=${NSCP_PROJECT_BINARY_DIR}\\scripts\\op5"
    "-dOP5ConfigSource=${NSCP_PROJECT_BINARY_DIR}"
    "-dInSource=${CMAKE_CURRENT_SOURCE_DIR}"
    "-dResources=${CMAKE_SOURCE_DIR}/resources"
    "-dInstallerDllPath=${_installer_lib_dir_native}"
    "-dApp.Title=NSClient++"
    "-dApp.Path=NSClient++"
    "-dApp.ShortPath=NSClient"
    "-dApp.StartMenuPath=NSClient++"
    "-dApp.ServiceName=nscp"
    "-dApp.UpgradeCode=0B36E3B7-0042-452d-B376-57E0C07ADDBB"
    -dSource=${NSCP_PROJECT_BINARY_DIR}
    -dHelpers=${NSCP_PROJECT_BINARY_DIR}/installer-dlls
    "-dCRTMergeModule=${CRT_MERGE_MODULE}"
    -dHasCRTMergeModule=${HAS_CRT_MERGE_MODULE}
    -dRuntime=${RUNTIME}
    -dDotNet=${NSCP_DOTNET_MANAGED}
    # Python version string (e.g. "python311", "python312"). The installer
    # bundles the Python runtime DLL, the standard-library zip, and the
    # Boost.Python DLL whose names embed this string verbatim
    # (python312.dll, python312.zip, boost_python312.dll). Driven by the
    # top-level NSCP_BOOST_PYTHON_VERSION CMake variable so a tree-wide
    # python bump stays a one-line change in build.cmake instead of a
    # hunt through .wxs files.
    -dBoostPythonVersion=${NSCP_BOOST_PYTHON_VERSION}
    -dHasPython=${HAS_PYTHON}
    -dWixUILicenseRtf=${CMAKE_CURRENT_SOURCE_DIR}/License.rtf
)
# The OpenSSL DLLs, when OpenSSL is linked through import libraries rather
# than statically. Their names carry the version and the architecture
# (libcrypto-3-x64.dll, libcrypto-3.dll, ...), so the top-level CMakeLists.txt
# resolves them from the import library it found and RUNTIME_DLL.wxs takes
# them from these defines; a static OpenSSL leaves them undefined and the
# installer ships no DLL.
if(NSCP_OPENSSL_CRYPTO_DLL AND NSCP_OPENSSL_SSL_DLL)
    list(
        APPEND
        WIX_CANDLE_FLAGS
        -dOpenSSLCryptoDll=${NSCP_OPENSSL_CRYPTO_DLL}
        -dOpenSSLSslDll=${NSCP_OPENSSL_SSL_DLL}
    )
endif()
# The Boost DLLs only the Beast web backend links (Boost.Coroutine and
# Boost.Context, behind nscp_mongoose.dll's sessions). The top-level
# CMakeLists.txt names them when it copies them for NSCP_WEB_BACKEND=beast; a
# mongoose build leaves both undefined and the installer ships neither.
if(NSCP_BOOST_COROUTINE_DLL AND NSCP_BOOST_CONTEXT_DLL)
    list(
        APPEND
        WIX_CANDLE_FLAGS
        -dBoostCoroutineDll=${NSCP_BOOST_COROUTINE_DLL}
        -dBoostContextDll=${NSCP_BOOST_CONTEXT_DLL}
    )
endif()

# The Windows build signs exactly the binaries this installer ships
# (build/python/signing_list.py). It takes their names from the File elements
# of the .wxs files and resolves the $(var.X) in them from this file, so a new
# DLL in the .wxs, or a define that renames one, is signed without an edit to
# the workflow.
set(_WIX_DEFINES "")
foreach(_flag IN LISTS WIX_CANDLE_FLAGS)
    if(_flag MATCHES "^-d([^=]+)=(.*)$")
        string(APPEND _WIX_DEFINES "${CMAKE_MATCH_1}=${CMAKE_MATCH_2}\n")
    endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/wix-defines.txt" "${_WIX_DEFINES}")
source_group(Generated FILES ${SRCS})
# set_source_files_properties(${WIXOBJ_LIST} ${WIX_DEST} PROPERTIES GENERATED 1)

source_group(Sources FILES ${SRCS})

# ICE03: component IDs from the VC CRT merge module are >72 chars - we can't
#        change names baked into Microsoft_VCxxx_CRT.msm.
# ICE30: "two components install the same file" - the NSClientConfig /
#        NSClientConfigUser pair is conditionalized on USER_WRITABLE_CONFIG so
#        the conditions are mutually exclusive; the merge-module CRT files
#        are similarly architecture-conditional. WiX cannot prove it.
list(
    APPEND WIX_LINK_FLAGS
    -sice:ICE03
    -sice:ICE30
)

ADD_WIX_INSTALLER(${ALIAS} "${SRCS}" "${DEPENDENCIES}" "${LOCALIZATIONS}")
add_dependencies(
    ${TARGET}
    ${MAIN_NSCP_TARGET}
    ${ALL_MODULE_NAMES}
    ${ALL_ZIP_MODULES}
    ${ALL_TOOL_NAMES}
    ${DEPENDENCIES}
    ${ALL_CLIENT_NAMES}
    copy_files
    build_docs_html
    copy_scripts
    copy_resources
    copy_op5_config
    copy_op5_scripts
)

set_target_properties(
    ${TARGET}
    PROPERTIES
        EXCLUDE_FROM_ALL
            true
)
set_target_properties(
    ${TARGET}
    PROPERTIES
        FOLDER
            "installers"
)
