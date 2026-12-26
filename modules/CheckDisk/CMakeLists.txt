cmake_minimum_required(VERSION 3.10)

set(TARGET CheckDisk)

project(${TARGET})

CREATE_MODULE(SRCS ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})

# Platform-neutral sources (the plugin, the filters/checks, the metric builders
# and the collector). Per-OS data acquisition is added below.
set(SRCS
    ${SRCS}
    "${TARGET}.cpp"
    check_disk_io.cpp
    check_disk_health.cpp
    check_disk_write.cpp
    check_files.cpp
    check_largest_files.cpp
    check_mount.cpp
    check_single_file.cpp
    check_uncpath.cpp
    check_storagepool.cpp
    check_shadowcopy.cpp
    check_fsrm_quota.cpp
    check_share.cpp
    check_smb_client.cpp
    check_smart.cpp
    collector_thread.cpp
    filter.cpp
    growth_spots.cpp
    largest_files_scan.cpp
    ntfs_mft.cpp
    smart_data.cpp
    storage_facts.cpp
    ${NSCP_DEF_PLUGIN_CPP}
    ${NSCP_FILTER_CPP}
    ${NSCP_ERROR_CPP}
    # line_count and the checksum keywords read the file through safe_file.
    ${NSCP_SAFE_FILE_CPP}
    ${NSCP_INCLUDEDIR}/compat.cpp
)

if(WIN32)
    set(SRCS
        ${SRCS}
        check_drive_win.cpp
        check_disk_io_win.cpp
        file_finder_win.cpp
        filter_win.cpp
        growth_spots_win.cpp
        largest_files_source_win.cpp
        smb_client_source_win.cpp
        smart_source_win.cpp
        ${NSCP_INCLUDEDIR}/win/wmi/wmi_query.cpp
        # The PDH stack, for check_smb_client's counter set.
        ${NSCP_INCLUDEDIR}/win/pdh/basic_impl.cpp
        ${NSCP_INCLUDEDIR}/win/pdh/pdh_collectors.cpp
        ${NSCP_INCLUDEDIR}/win/pdh/pdh_counters.cpp
        ${NSCP_INCLUDEDIR}/win/pdh/pdh_enumerations.cpp
        ${NSCP_INCLUDEDIR}/win/pdh/pdh_interface.cpp
        ${NSCP_INCLUDEDIR}/win/pdh/pdh_object_gather.cpp
        ${NSCP_INCLUDEDIR}/win/pdh/pdh_query.cpp
        ${NSCP_INCLUDEDIR}/win/pdh/pdh_resolver.cpp
        ${NSCP_INCLUDEDIR}/win/pdh/thread_safe_impl.cpp
        # Headers (for IDE project generation).
        "${TARGET}.h"
        check_drive.hpp
        check_disk_io.hpp
        check_disk_health.hpp
        check_disk_write.hpp
        check_files.hpp
        check_largest_files.hpp
        check_mount.hpp
        check_single_file.hpp
        check_uncpath.hpp
        check_storagepool.hpp
        check_shadowcopy.hpp
        check_fsrm_quota.hpp
        check_share.hpp
        check_smb_client.hpp
        check_smart.hpp
        collector_thread.hpp
        file_finder.hpp
        filter.hpp
        growth_spots.hpp
        largest_files_scan.hpp
        ntfs_mft.hpp
        smart_data.hpp
        storage_facts.hpp
        ${NSCP_DEF_PLUGIN_HPP}
        ${NSCP_FILTER_HPP}
        ${NSCP_ERROR_HPP}
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_metrics_helper.hpp
        ${NSCP_INCLUDEDIR}/win/wmi/wmi_query.hpp
        ${NSCP_INCLUDEDIR}/win/pdh/pdh_interface.hpp
        ${NSCP_INCLUDEDIR}/win/pdh/pdh_object_gather.hpp
        ${NSCP_INCLUDEDIR}/compat.hpp
    )
else()
    # POSIX: the file finder, the filter glue, the write probe and the checksum
    # code are portable and stay `_unix`, and so do check_drivesize and the
    # free-space half of the collector, which read the mount table through
    # mount_source.hpp. Only the data sources below are per-kernel, and those
    # are named for the kernel they read.
    set(SRCS
        ${SRCS}
        check_drive_unix.cpp
        check_disk_io_unix.cpp
        file_finder_unix.cpp
        filter_unix.cpp
        largest_files_source_unix.cpp
        smb_client_source_unix.cpp
        mount_source.hpp
        # Rates from cumulative byte, operation and time counters. Only the
        # macOS reader has such counters, but the arithmetic asks no kernel
        # and is tested on Linux too.
        disk_io_rates.cpp
        disk_io_rates.hpp
    )
    # The per-kernel readers, and the tests of the seams only they have. The
    # two lists define the same functions: mounts (mntent(3) on Linux,
    # getfsstat(2) on macOS), disk statistics (/proc/diskstats; the IOKit
    # block storage drivers), the places that fill a disk, and SMART (SG_IO
    # and the NVMe admin ioctl; none on macOS yet).
    if(APPLE)
        set(CHECKDISK_PLATFORM_SRCS
            mount_source_darwin.cpp
            mount_source_darwin.hpp
            check_disk_io_darwin.cpp
            check_disk_io_darwin.hpp
            growth_spots_darwin.cpp
            smart_source_darwin.cpp
        )
        set(CHECKDISK_PLATFORM_TEST_SRCS check_disk_darwin_test.cpp)
        # The disk statistics and the walk from a volume to its disk.
        find_library(CORE_FOUNDATION_FRAMEWORK CoreFoundation)
        find_library(IOKIT_FRAMEWORK IOKit)
        set(CHECKDISK_PLATFORM_LIBS ${CORE_FOUNDATION_FRAMEWORK} ${IOKIT_FRAMEWORK})
    else()
        set(CHECKDISK_PLATFORM_SRCS
            mount_source_linux.cpp
            check_disk_io_linux.cpp
            growth_spots_linux.cpp
            smart_source_linux.cpp
        )
        set(CHECKDISK_PLATFORM_TEST_SRCS check_disk_linux_test.cpp)
    endif()
    set(SRCS ${SRCS} ${CHECKDISK_PLATFORM_SRCS})
endif()

add_definitions(${NSCP_GLOBAL_DEFINES})

add_library(${TARGET} MODULE ${SRCS})
NSCP_DEBUG_SYMBOLS(${TARGET})

set(EXTRA_LIBS ${CHECKDISK_PLATFORM_LIBS})
if(WIN32)
    set(EXTRA_LIBS version.lib Wbemuuid.lib)
endif()

target_link_libraries(
    ${TARGET}
    ${Boost_FILESYSTEM_LIBRARY}
    ${Boost_REGEX_LIBRARY}
    ${Boost_DATE_TIME_LIBRARY}
    ${Boost_THREAD_LIBRARY}
    ${Boost_PROGRAM_OPTIONS_LIBRARY}
    ${NSCP_DEF_PLUGIN_LIB}
    ${NSCP_FILTER_LIB}
    expression_parser
    ${EXTRA_LIBS}
)

# OpenSSL powers the check_files content checksums (md5/sha*). Optional: without
# it the checksum keywords compile but return empty strings.
if(OPENSSL_FOUND)
    target_include_directories(${TARGET} PRIVATE ${OPENSSL_INCLUDE_DIR})
    target_link_libraries(${TARGET} ${OPENSSL_LIBRARIES})
    target_compile_definitions(${TARGET} PRIVATE CHECKDISK_HAVE_OPENSSL)
    if(WIN32)
        # Static libcrypto pulls in the CAPI engine / cert store and BIO sockets.
        target_link_libraries(${TARGET} CRYPT32 ws2_32)
    endif()
endif()

include(${BUILD_CMAKE_FOLDER}/module.cmake)

if(WIN32)
    NSCP_CREATE_TEST(
        check_disk_test
        SOURCES
            check_disk_io_test.cpp
            check_disk_io_check_test.cpp
            check_disk_health_test.cpp
            check_disk_write_test.cpp
            check_drive_test.cpp
            drive_trend_test.cpp
            used_history_test.cpp
            check_drive_growth_test.cpp
            growth_spots_test.cpp
            check_files_test.cpp
            check_largest_files_test.cpp
            check_single_file_test.cpp
            check_disk_access_test.cpp
            check_uncpath_test.cpp
            check_storagepool_test.cpp
            check_shadowcopy_test.cpp
            check_fsrm_quota_test.cpp
            check_share_test.cpp
            check_smb_client_test.cpp
            check_smart_test.cpp
            collector_thread_test.cpp
            file_finder_filter_test.cpp
            storage_facts_test.cpp
            # Module sources under test.
            check_disk_io.cpp
            check_disk_io_win.cpp
            check_disk_health.cpp
            check_disk_write.cpp
            check_drive_win.cpp
            check_files.cpp
            check_largest_files.cpp
            largest_files_scan.cpp
            largest_files_source_win.cpp
            ntfs_mft.cpp
            check_single_file.cpp
            check_uncpath.cpp
            check_storagepool.cpp
            check_shadowcopy.cpp
            check_fsrm_quota.cpp
            check_share.cpp
            # Without its source: the test drives check_smb_client_from().
            check_smb_client.cpp
            check_smart.cpp
            smart_data.cpp
            smart_source_win.cpp
            collector_thread.cpp
            file_finder_win.cpp
            filter.cpp
            ${NSCP_SAFE_FILE_CPP}
            filter_win.cpp
            growth_spots.cpp
            growth_spots_win.cpp
            storage_facts.cpp
            ${NSCP_INCLUDEDIR}/nscapi/nscapi_metrics_helper.cpp
            ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
            ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
            ${NSCP_INCLUDEDIR}/nscapi/settings/helper.cpp
            ${NSCP_INCLUDEDIR}/parsers/filter/modern_filter.cpp
            ${NSCP_INCLUDEDIR}/parsers/filter/cli_helper.cpp
            ${NSCP_INCLUDEDIR}/win/wmi/wmi_query.cpp
            ${NSCP_INCLUDEDIR}/error/error_w32.cpp
            ${NSCP_INCLUDEDIR}/str/utf8.cpp
        LIBRARIES
            GTest::gtest_main
            nscp_protobuf
            ${NSCP_FILTER_LIB}
            expression_parser
            ${PLUGIN_API_TARGET}
            ${Boost_FILESYSTEM_LIBRARY}
            ${Boost_THREAD_LIBRARY}
            ${Boost_DATE_TIME_LIBRARY}
            ${Boost_PROGRAM_OPTIONS_LIBRARY}
            ${Boost_REGEX_LIBRARY}
            Wbemuuid.lib
            ole32
            version.lib
        INCLUDES
            ${NSCP_INCLUDEDIR}
            ${CMAKE_CURRENT_SOURCE_DIR}
    )
    if(OPENSSL_FOUND AND TARGET check_disk_test)
        target_include_directories(check_disk_test PRIVATE ${OPENSSL_INCLUDE_DIR})
        target_link_libraries(check_disk_test ${OPENSSL_LIBRARIES} CRYPT32 ws2_32)
        target_compile_definitions(check_disk_test PRIVATE CHECKDISK_HAVE_OPENSSL)
    endif()
else()
    NSCP_CREATE_TEST(
        check_disk_unix_test
        SOURCES
            check_disk_unix_test.cpp
            # The platform's readers, and the tests of the seams only they
            # have (a Linux filesystem type, a macOS mount flag).
            ${CHECKDISK_PLATFORM_SRCS}
            ${CHECKDISK_PLATFORM_TEST_SRCS}
            check_disk_io_unix.cpp
            disk_io_rates.cpp
            check_drive_unix.cpp
            # The module class itself: its settings parsing and dispatch
            # wrappers are ordinary C++ that only needs a stubbed core, and
            # the branches they add (bad intervals, "collector not started",
            # the legacy deprecation responses) are unreachable from a running
            # daemon - so the integration suite cannot cover them.
            check_disk_module_test.cpp
            "${TARGET}.cpp"
            ${NSCP_INCLUDEDIR}/compat.cpp
            ${NSCP_INCLUDEDIR}/nscapi/nscapi_plugin_impl.cpp
            check_disk_health_test.cpp
            check_disk_io_check_test.cpp
            check_disk_health.cpp
            check_disk_io.cpp
            check_disk_write.cpp
            check_disk_write_test.cpp
            drive_trend_test.cpp
            used_history_test.cpp
            check_drive_growth_test.cpp
            growth_spots.cpp
            growth_spots_test.cpp
            check_files.cpp
            check_files_checksum_test.cpp
            check_files_test.cpp
            check_largest_files.cpp
            check_largest_files_test.cpp
            largest_files_scan.cpp
            largest_files_source_unix.cpp
            ntfs_mft.cpp
            check_disk_access_test.cpp
            check_mount.cpp
            check_mount_test.cpp
            check_single_file.cpp
            # The Windows-only checks: their data acquisition is #ifdef'd out
            # here (query() returns nothing), but the keyword registry, the
            # flag/status decoding and the rendering are ordinary C++ that the
            # win32 build shares - and it was going untested on this platform
            # only because the test target it lived in is if(WIN32).
            check_fsrm_quota.cpp
            check_fsrm_quota_test.cpp
            check_shadowcopy.cpp
            check_shadowcopy_test.cpp
            check_share.cpp
            check_share_test.cpp
            check_smb_client.cpp
            check_smb_client_test.cpp
            smb_client_source_unix.cpp
            # check_smart: the decoders and the check run over canned
            # drives; the platform's SMART reader only needs to link (no disk
            # is touched unless a test calls read_drives()).
            check_smart.cpp
            check_smart_test.cpp
            smart_data.cpp
            check_storagepool.cpp
            check_storagepool_test.cpp
            check_uncpath.cpp
            check_uncpath_test.cpp
            check_windows_checks_unix_test.cpp
            collector_thread.cpp
            collector_thread_test.cpp
            file_filter_obj_test.cpp
            file_finder_unix.cpp
            filter.cpp
            ${NSCP_SAFE_FILE_CPP}
            filter_unix.cpp
            storage_facts.cpp
            storage_facts_test.cpp
            ${NSCP_FILTER_CPP}
            ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
            ${NSCP_INCLUDEDIR}/nscapi/nscapi_metrics_helper.cpp
            ${NSCP_INCLUDEDIR}/nscapi/nscapi_program_options.cpp
            ${NSCP_INCLUDEDIR}/str/utf8.cpp
        LIBRARIES
            GTest::gtest_main
            nscp_protobuf
            ${NSCP_FILTER_LIB}
            expression_parser
            ${PLUGIN_API_TARGET}
            ${Boost_FILESYSTEM_LIBRARY}
            ${Boost_THREAD_LIBRARY}
            ${Boost_DATE_TIME_LIBRARY}
            ${Boost_PROGRAM_OPTIONS_LIBRARY}
            ${Boost_REGEX_LIBRARY}
            ${CHECKDISK_PLATFORM_LIBS}
        INCLUDES
            ${NSCP_INCLUDEDIR}
            ${CMAKE_CURRENT_SOURCE_DIR}
    )
    if(OPENSSL_FOUND AND TARGET check_disk_unix_test)
        target_include_directories(check_disk_unix_test PRIVATE ${OPENSSL_INCLUDE_DIR})
        target_link_libraries(check_disk_unix_test ${OPENSSL_LIBRARIES})
        target_compile_definitions(check_disk_unix_test PRIVATE CHECKDISK_HAVE_OPENSSL)
    endif()
endif()
