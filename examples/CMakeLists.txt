# Examples.
#
# Copyright 2026 Titan Virtual Corp.
# SPDX-License-Identifier: Apache-2.0
#
# These link eventium::cpp and include only <eventium/eventium.hpp>. If an
# example needs something the public header does not declare, it fails to
# build here rather than being discovered by whoever installs the package
# first.
#
# Listed explicitly rather than globbed, unlike tests/: each example is
# documentation and is added on purpose.

set(EVENTIUM_CPP_EXAMPLES
    health        # no credential required
    api_keys      # a paged collection, read through Json::items()
    chat_stream)  # NDJSON, and how a 200 can still be a failed turn

foreach(name IN LISTS EVENTIUM_CPP_EXAMPLES)
    add_executable(eventium_cpp_example_${name} ${name}.cpp)
    set_target_properties(eventium_cpp_example_${name} PROPERTIES OUTPUT_NAME ${name})
    target_link_libraries(eventium_cpp_example_${name} PRIVATE eventium::cpp)
    target_compile_options(eventium_cpp_example_${name} PRIVATE
        ${EVENTIUM_CPP_WARNINGS} ${EVENTIUM_CPP_SANITIZE_FLAGS})
endforeach()

# Not installed: they are source to read and copy, and a package manager
# should not drop binaries named `health` into anyone's PATH.
