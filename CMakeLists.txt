# Copyright 2026 Titan Virtual Corp.
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.16)

project(eventium_cpp
        VERSION 0.1.2
        DESCRIPTION "Official Eventium C++ SDK"
        HOMEPAGE_URL "https://developer.eventium.ai/sdks/"
        # C as well as CXX: the transport tests reuse the C SDK's mock
        # gateway rather than growing a second one, so a .c file is compiled
        # into this project's test targets.
        LANGUAGES CXX C)

include(GNUInstallDirs)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(EVENTIUM_CPP_IS_TOP_LEVEL ON)
else()
    set(EVENTIUM_CPP_IS_TOP_LEVEL OFF)
endif()

option(EVENTIUM_CPP_BUILD_TESTS "Build the test suite" ${EVENTIUM_CPP_IS_TOP_LEVEL})
option(EVENTIUM_CPP_BUILD_EXAMPLES "Build the examples" ${EVENTIUM_CPP_IS_TOP_LEVEL})
option(EVENTIUM_CPP_WERROR "Treat warnings as errors" ${EVENTIUM_CPP_IS_TOP_LEVEL})
set(EVENTIUM_CPP_SANITIZE "" CACHE STRING
    "Sanitizers to build with, e.g. address,undefined (GCC/Clang only)")

# C++17 is the documented minimum. The facade is written to compile
# unchanged under 17, 20 and 23 -- its Result<T> is one type on every
# standard rather than aliasing std::expected where it happens to exist,
# because an API whose error type changes shape with the compiler is worse
# than one that picks a shape.
set(CMAKE_CXX_STANDARD 17 CACHE STRING "C++ standard to build against")
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ------------------------------------------------------------- the C core
#
# Prefer an installed package; fall back to the sibling source tree when
# this is built inside the monorepo. Stated in that order on purpose: a
# consumer building from a release tarball has no sibling, and silently
# depending on one would make the build work here and nowhere else.

find_package(eventium QUIET CONFIG)
if(NOT eventium_FOUND)
    set(EVENTIUM_C_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../c")
    if(EXISTS "${EVENTIUM_C_DIR}/CMakeLists.txt")
        message(STATUS "eventium-cpp: using the sibling C SDK at ${EVENTIUM_C_DIR}")
        add_subdirectory("${EVENTIUM_C_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/eventium-c")
    else()
        message(FATAL_ERROR
            "The Eventium C library was not found. Install it and re-run, or "
            "build this from inside the monorepo where sdk/c is a sibling.")
    endif()
endif()

# ---------------------------------------------------------------- warnings

set(EVENTIUM_CPP_WARNINGS)
if(MSVC)
    list(APPEND EVENTIUM_CPP_WARNINGS /W4 /permissive-)
    if(EVENTIUM_CPP_WERROR)
        list(APPEND EVENTIUM_CPP_WARNINGS /WX)
    endif()
else()
    list(APPEND EVENTIUM_CPP_WARNINGS
        -Wall -Wextra -Wpedantic
        -Wshadow -Wconversion -Wsign-conversion
        -Wold-style-cast -Woverloaded-virtual -Wnon-virtual-dtor
        -Wcast-qual -Wdouble-promotion)
    if(EVENTIUM_CPP_WERROR)
        list(APPEND EVENTIUM_CPP_WARNINGS -Werror)
    endif()
endif()

set(EVENTIUM_CPP_SANITIZE_FLAGS)
if(EVENTIUM_CPP_SANITIZE)
    if(MSVC)
        message(FATAL_ERROR "EVENTIUM_CPP_SANITIZE is for GCC/Clang.")
    endif()
    set(EVENTIUM_CPP_SANITIZE_FLAGS -fsanitize=${EVENTIUM_CPP_SANITIZE}
                                    -fno-omit-frame-pointer -g)
endif()

# ----------------------------------------------------------------- library

add_library(eventium_cpp src/eventium.cpp)
add_library(eventium::cpp ALIAS eventium_cpp)

target_include_directories(eventium_cpp
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

# PUBLIC, not PRIVATE: the C++ header includes <eventium/eventium.h> and
# exposes C handle types in its inline accessors, so a consumer compiles
# against the C headers too. Hiding that would produce a header that only
# compiles inside this build.
target_link_libraries(eventium_cpp PUBLIC eventium::eventium)

target_compile_options(eventium_cpp PRIVATE
    ${EVENTIUM_CPP_WARNINGS} ${EVENTIUM_CPP_SANITIZE_FLAGS})
target_link_options(eventium_cpp PUBLIC ${EVENTIUM_CPP_SANITIZE_FLAGS})

target_compile_definitions(eventium_cpp PRIVATE EVENTIUM_CPP_BUILDING)
if(BUILD_SHARED_LIBS)
    target_compile_definitions(eventium_cpp PUBLIC EVENTIUM_CPP_SHARED)
endif()

set_target_properties(eventium_cpp PROPERTIES
    OUTPUT_NAME eventium-cpp
    # Without this the INSTALLED package exports `eventium::eventium_cpp`
    # while the build tree offers `eventium::cpp`, so code that works via
    # add_subdirectory fails via find_package -- which is the one direction
    # nobody tests until a user reports it. EXPORT_NAME makes the two agree.
    EXPORT_NAME cpp
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

if(EVENTIUM_CPP_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(EVENTIUM_CPP_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

# ------------------------------------------------------------------ install

install(TARGETS eventium_cpp
        EXPORT eventiumCppTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

install(FILES include/eventium/eventium.hpp
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/eventium)

install(FILES LICENSE NOTICE
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/licenses/eventium-cpp)

set(EVENTIUM_CPP_PC_REQUIRES "eventium")
configure_file(cmake/eventium-cpp.pc.in
               ${CMAKE_CURRENT_BINARY_DIR}/eventium-cpp.pc @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/eventium-cpp.pc
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)

include(CMakePackageConfigHelpers)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/eventiumCppConfigVersion.cmake
    COMPATIBILITY SameMajorVersion)
configure_package_config_file(
    cmake/eventiumCppConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/eventiumCppConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/eventiumCpp)
install(FILES
            ${CMAKE_CURRENT_BINARY_DIR}/eventiumCppConfig.cmake
            ${CMAKE_CURRENT_BINARY_DIR}/eventiumCppConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/eventiumCpp)
install(EXPORT eventiumCppTargets
        FILE eventiumCppTargets.cmake
        NAMESPACE eventium::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/eventiumCpp)
