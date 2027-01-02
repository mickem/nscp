cmake_minimum_required(VERSION 3.10)

set(TARGET nscp_update)

# The pure half of `nscp update`: the signed release manifest, version
# comparison and choosing the package for this host (include/update/update.hpp).
# The manifest signature is Ed25519, verified through libs/onboarding, so this
# exists only when OpenSSL does.
if(NOT NSCP_SELF_UPDATE)
    message(STATUS "   - NSCP_SELF_UPDATE is OFF (self-update library disabled)")
    return()
endif()

if(NOT OPENSSL_FOUND)
    message(STATUS "   - OpenSSL not found (self-update library disabled)")
    return()
endif()

include_directories(${BOOST_INCLUDE_DIRS})
link_directories(${BOOST_LIB_DIRS})

add_definitions(${NSCP_GLOBAL_DEFINES})

set(update_SRCS update.cpp release_keys.cpp)
if(WIN32)
    set(update_SRCS ${update_SRCS} ${NSCP_INCLUDEDIR}/update/update.hpp)
endif(WIN32)

add_library(${TARGET} STATIC ${update_SRCS})

target_link_libraries(${TARGET} onboarding ${Boost_JSON_LIBRARY})
set_target_properties(${TARGET} PROPERTIES FOLDER "libraries")
if(CMAKE_COMPILER_IS_GNUCXX)
    nscp_apply_pic(${TARGET})
endif(CMAKE_COMPILER_IS_GNUCXX)

NSCP_CREATE_TEST(
    nscp_update_test
    SOURCES
        update_test.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_update
        onboarding
        ${OPENSSL_LIBRARIES}
        ${Boost_FILESYSTEM_LIBRARY}
        ${Boost_SYSTEM_LIBRARY}
        ${Boost_THREAD_LIBRARY}
        ${Boost_DATE_TIME_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
        ${OPENSSL_INCLUDE_DIR}
)
