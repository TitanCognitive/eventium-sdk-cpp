# Test suite registration.
#
# Copyright 2026 Titan Virtual Corp.
# SPDX-License-Identifier: Apache-2.0

# The mock gateway is the C SDK's, compiled here rather than reimplemented.
# A second mock would be a second opinion about what the wire looks like,
# and two opinions in one repository drift -- the same argument that makes
# this SDK a facade rather than a native client.
set(EVENTIUM_CPP_MOCK "${CMAKE_CURRENT_SOURCE_DIR}/../../c/tests/support/mock_gateway.c")
if(NOT EXISTS "${EVENTIUM_CPP_MOCK}")
    message(FATAL_ERROR
        "The C SDK's mock gateway was not found at ${EVENTIUM_CPP_MOCK}. "
        "The transport tests cannot run without it.")
endif()

add_library(eventium_cpp_test_support STATIC "${EVENTIUM_CPP_MOCK}")
# The mock derives the contract's required-parameter set from the embedded
# document, so it needs the C SDK's internal.h (for ev_contract_json) and its
# public header. Without these the mock enforces nothing -- which is the state
# that let four releases ship two chat operations that could not succeed.
target_include_directories(eventium_cpp_test_support PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../../c/tests/support"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../c/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../c/include")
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
