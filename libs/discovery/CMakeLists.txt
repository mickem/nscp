cmake_minimum_required(VERSION 3.10)

set(TARGET nscp_discovery)

# Discovery as a caller sees it, shared by the two things that offer it: the
# WEBServer module (/api/v2/discovery) and the command line (`nscp discovery`).
# The rules that turn what is on a host into modules worth enabling
# (recommender), and around them the gathering - the two presence probes and
# the module list, asked through an `agent` each caller fills in its own way -
# and the JSON and text both answer with. Beside it the rules that turn the
# same kind of facts into checks worth adding (check_recommender), and the
# gathering and rendering around those (check_suggestions). And the setup
# wizard (setup): the monitoring systems it can set up, and the plan that
# turns a choice of system and checks into settings changes.
#
# Static: it is a few small translation units, and a module and the service
# executable cannot share a DLL boundary's worth of std::function anyway.

include_directories(${BOOST_INCLUDE_DIRS})
link_directories(${BOOST_LIB_DIRS})
add_definitions(${NSCP_GLOBAL_DEFINES})

set(discovery_SRCS
    recommender.cpp
    check_recommender.cpp
    discovery_api.cpp
    check_suggestions.cpp
    setup.cpp
)
if(WIN32)
    set(discovery_SRCS
        ${discovery_SRCS}
        ${NSCP_INCLUDEDIR}/discovery/recommender.hpp
        ${NSCP_INCLUDEDIR}/discovery/check_recommender.hpp
        ${NSCP_INCLUDEDIR}/discovery/discovery_api.hpp
        ${NSCP_INCLUDEDIR}/discovery/check_suggestions.hpp
        ${NSCP_INCLUDEDIR}/discovery/setup.hpp
        ${NSCP_INCLUDEDIR}/discovery/target_settings.hpp
    )
endif(WIN32)

add_library(${TARGET} STATIC ${discovery_SRCS})

# nscp_protobuf carries the generated discovery/facts/registry messages, and
# the dependency that puts their headers in the build tree before this
# compiles.
target_link_libraries(
    ${TARGET}
    nscp_protobuf
    ${Boost_JSON_LIBRARY}
)

set_target_properties(
    ${TARGET}
    PROPERTIES
        FOLDER
            "libraries"
)

if(CMAKE_COMPILER_IS_GNUCXX)
    nscp_apply_pic(${TARGET})
endif(CMAKE_COMPILER_IS_GNUCXX)

NSCP_CREATE_TEST(
    discovery_test
    SOURCES
        recommender_test.cpp
        check_recommender_test.cpp
        discovery_api_test.cpp
        check_suggestions_test.cpp
        setup_test.cpp
        # The discovery record builder the tests answer with reuses the facts
        # key rules.
        ${NSCP_INCLUDEDIR}/nscapi/nscapi_facts_helper.cpp
    LIBRARIES
        GTest::gtest_main
        nscp_discovery
        nscp_protobuf
        ${PROTOBUF_LIBRARY}
        ${Boost_JSON_LIBRARY}
    INCLUDES
        ${NSCP_INCLUDEDIR}
)
# nscapi_facts_helper.cpp is compiled in rather than imported from plugin_api;
# see the same definition on WEBServer_test.
if(NSCP_BUILD_TESTS)
    target_compile_definitions(discovery_test PRIVATE plugin_api_NOLIB)
endif()
