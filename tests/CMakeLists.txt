# Test suite registration.
#
# Copyright 2026 Titan Virtual Corp.
# SPDX-License-Identifier: Apache-2.0

# The mock gateway is the C SDK's, compiled here rather than reimplemented.
# A second mock would be a second opinion about what the wire looks like,
# and two opinions in one repository drift -- the same argument that makes
# this SDK a facade rather than a native client.
# The C SDK source tree. Overridable, because the default is a MONOREPO-RELATIVE
# path and a consumer unpacking the release tarball has no such sibling. Pointing
# this at a C checkout is what makes the transport suite runnable outside the
# monorepo.
set(EVENTIUM_C_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../c"
    CACHE PATH "Path to the Eventium C SDK SOURCE tree (needs tests/support and src)")
set(EVENTIUM_CPP_MOCK "${EVENTIUM_C_SOURCE_DIR}/tests/support/mock_gateway.c")

# Absent sibling used to be a FATAL_ERROR, which meant the published tarball could
# not even CONFIGURE with tests enabled -- reported by Phase 7 against the shipped
# v0.1.3 artifact. The C SDK's INTERNAL headers (internal.h, for ev_contract_json)
# are needed as well as its public ones, and an installed C package does not ship
# those, so there is no way to run this suite from a tarball alone.
#
# So it is not fatal now -- but registering NOTHING is not safe either, and the
# first version of this fix got that wrong. MEASURED, cmake 3.28.3: with no tests
# registered, `ctest` prints "No tests were found!!!" and then EXITS ZERO. An empty
# suite is therefore GREEN to anything that checks an exit code, which is exactly
# the vacuous pass the guard further down this file exists to prevent -- and the
# claim that ctest fails here was written into this comment before it was checked.
#
# Hence the sentinel below: one deliberately failing, self-describing test. "I
# cannot run the suite" then cannot be mistaken for "the suite passed", which is
# the only property that matters here.
if(NOT EXISTS "${EVENTIUM_CPP_MOCK}")
    message(WARNING
        "eventium-cpp: the C SDK source tree was not found at ${EVENTIUM_C_SOURCE_DIR}, "
        "so NO tests are registered and the transport is therefore UNCOVERED by this "
        "build. The library itself builds and installs normally. This is the expected "
        "state when building the release tarball, which ships no C sibling. To run the "
        "suite, clone the C SDK and configure with "
        "-DEVENTIUM_C_SOURCE_DIR=/path/to/eventium-sdk-c, or build inside the monorepo. "
        "Do NOT read a successful configure-and-build here as a passing test suite.")
    # Fails on purpose, and names itself so the ctest output explains the cause
    # without anyone reading this file.
    add_test(NAME cpp_transport_suite_unavailable_without_c_source
             COMMAND "${CMAKE_COMMAND}" -E false)
    return()
endif()

add_library(eventium_cpp_test_support STATIC "${EVENTIUM_CPP_MOCK}")
# The mock derives the contract's required-parameter set from the embedded
# document, so it needs the C SDK's internal.h (for ev_contract_json) and its
# public header. Without these the mock enforces nothing -- which is the state
# that let four releases ship two chat operations that could not succeed.
target_include_directories(eventium_cpp_test_support PUBLIC
    "${EVENTIUM_C_SOURCE_DIR}/tests/support"
    "${EVENTIUM_C_SOURCE_DIR}/src"
    "${EVENTIUM_C_SOURCE_DIR}/include")
set_target_properties(eventium_cpp_test_support PROPERTIES LINKER_LANGUAGE C)
if(WIN32)
    target_link_libraries(eventium_cpp_test_support PUBLIC ws2_32)
endif()

# Globbed on purpose. A hand-kept list here would let a new test file be
# silently absent from the suite, and a suite that quietly runs less than it
# appears to is the failure mode this programme keeps finding.
file(GLOB EVENTIUM_CPP_TESTS CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/test_*.cpp")

# A glob that matches nothing produces an empty suite, and an empty suite
# passes. That reads as green, which is worse than a build error, so it is
# one.
if(NOT EVENTIUM_CPP_TESTS)
    message(FATAL_ERROR
        "No tests matched ${CMAKE_CURRENT_SOURCE_DIR}/test_*.cpp -- an empty "
        "test suite must not be allowed to pass.")
endif()

list(SORT EVENTIUM_CPP_TESTS)

foreach(source IN LISTS EVENTIUM_CPP_TESTS)
    get_filename_component(name "${source}" NAME_WE)
    add_executable(${name} "${source}")
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(${name} PRIVATE eventium_cpp eventium_cpp_test_support)
    target_compile_options(${name} PRIVATE
        ${EVENTIUM_CPP_WARNINGS} ${EVENTIUM_CPP_SANITIZE_FLAGS})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 180)
endforeach()

list(LENGTH EVENTIUM_CPP_TESTS EVENTIUM_CPP_TEST_COUNT)
message(STATUS "eventium-cpp: registered ${EVENTIUM_CPP_TEST_COUNT} test executables")
