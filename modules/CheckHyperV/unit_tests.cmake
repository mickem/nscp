# The unit test covers check_hyperv_internal.hpp, hyperv_facts.cpp and
# vm_refresher.cpp, which are platform-neutral: the record building, the state
# decoding, the facts records and the metrics thread's life cycle (its walk is
# passed in) carry no WMI or PDH. So it is registered on every platform - from
# CMakeLists.txt with the module on Windows, and from module.cmake everywhere
# else, where the module itself is not built - which puts it in front of the
# Linux and sanitizer jobs too. Included, not add_subdirectory'd, so paths are
# relative to this file.
# vm_refresher pulls in threads/stop_signal.hpp, which formats Win32 errors.
set(check_hyperv_test_PLATFORM_SRCS)
if(WIN32)
    set(check_hyperv_test_PLATFORM_SRCS ${NSCP_INCLUDEDIR}/error/error_w32.cpp)
endif()

NSCP_CREATE_TEST(
    check_hyperv_test
    SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/check_hyperv_test.cpp
        ${CMAKE_CURRENT_LIST_DIR}/hyperv_facts_test.cpp
        ${CMAKE_CURRENT_LIST_DIR}/hyperv_facts.cpp
        ${CMAKE_CURRENT_LIST_DIR}/vm_refresher_test.cpp
        ${CMAKE_CURRENT_LIST_DIR}/vm_refresher.cpp
        ${check_hyperv_test_PLATFORM_SRCS}
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_helper.cpp
        ${NSCP_INCLUDEDIR}/str/utf8.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_protobuf
        ${PLUGIN_API_TARGET}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
        ${Boost_PROGRAM_OPTIONS_LIBRARY}
        ${Boost_REGEX_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${CMAKE_CURRENT_LIST_DIR}
)
