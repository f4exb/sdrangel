#
# Cppcheck static analysis support
#

option(BUILD_CPPCHECK "Build cppcheck target" OFF)

if(NOT BUILD_CPPCHECK)
    return()
endif()

if(CMAKE_VERSION VERSION_LESS 3.19)
    # Needed for "DEFER"
    # https://cmake.org/cmake/help/latest/command/cmake_language.html#defer
    message(WARNING "BUILD_CPPCHECK requires CMake 3.19 or newer "
        "(found ${CMAKE_VERSION}); the cppcheck target is disabled")
    return()
endif()

find_program(CPPCHECK_EXECUTABLE cppcheck)

if(NOT CPPCHECK_EXECUTABLE)
    message(FATAL_ERROR
        "BUILD_CPPCHECK is ON but cppcheck was not found")
endif()

message(STATUS "cppcheck found: ${CPPCHECK_EXECUTABLE}")

# Number of parallel jobs
include(ProcessorCount)
ProcessorCount(CPPCHECK_JOBS)

if(CPPCHECK_JOBS EQUAL 0)
    set(CPPCHECK_JOBS 1)
endif()

set(CPPCHECK_OUTPUT_DIR
    ${CMAKE_BINARY_DIR}/cppcheck)

file(MAKE_DIRECTORY ${CPPCHECK_OUTPUT_DIR})

set(CPPCHECK_XML_OUTPUT
    ${CPPCHECK_OUTPUT_DIR}/cppcheck.xml)

# Optional suppressions
set(CPPCHECK_SUPPRESSIONS_FILE
    ${CMAKE_SOURCE_DIR}/cppcheck.suppress)

# Third-party / vendored c/cpp code we don't want to analyze
set(CPPCHECK_EXCLUDES
    ${CMAKE_BINARY_DIR}
    ${CMAKE_SOURCE_DIR}/plugins/feature/aircraft/sqlite
    ${CMAKE_SOURCE_DIR}/swagger/sdrangel/code
)

set(CPPCHECK_EXCLUDE_OPTIONS "")
foreach(path IN LISTS CPPCHECK_EXCLUDES)
    list(APPEND CPPCHECK_EXCLUDE_OPTIONS -i ${path})
endforeach()

# --relative-paths makes cppcheck print (and match suppressions against)
# paths relative to the source dir when the file is under it, and absolute
# paths otherwise. The build dir can be anywhere, so match on its name in
# both forms.
get_filename_component(CPPCHECK_BUILD_NAME ${CMAKE_BINARY_DIR} NAME)

# Full cppcheck suppression specs: "id" or "id:path-glob"
set(CPPCHECK_SUPPRESSIONS_LIST
    "missingIncludeSystem"
    "*:${CPPCHECK_BUILD_NAME}/external/*"      # printed relative: build/external/...
    "*:*/${CPPCHECK_BUILD_NAME}/external/*"    # printed absolute: /x/y/build/external/...
)

set(CPPCHECK_SUPPRESS_OPTIONS "")
foreach(spec IN LISTS CPPCHECK_SUPPRESSIONS_LIST)
    list(APPEND CPPCHECK_SUPPRESS_OPTIONS "--suppress=${spec}")
endforeach()

#style and performance back in later
set(CPPCHECK_OPTIONS
    --project=${CMAKE_BINARY_DIR}/compile_commands.json
    --check-level=exhaustive
    --enable=warning,portability
    --library=qt
    --inconclusive
    --inline-suppr
    --xml
    --xml-version=2
    -j${CPPCHECK_JOBS}
    ${CPPCHECK_EXCLUDE_OPTIONS}
    ${CPPCHECK_SUPPRESS_OPTIONS}
    --relative-paths=${CMAKE_SOURCE_DIR}
    --cppcheck-build-dir=${CMAKE_BINARY_DIR}/cppcheck-build
    --checkers-report=${CMAKE_BINARY_DIR}/cppcheck-report-${CMAKE_PROJECT_NAME}.txt
    --output-file=${CPPCHECK_XML_OUTPUT}
)

if(EXISTS ${CPPCHECK_SUPPRESSIONS_FILE})
    list(APPEND CPPCHECK_OPTIONS
        --suppressions-list=${CPPCHECK_SUPPRESSIONS_FILE})
endif()

add_custom_target(cppcheck
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/cppcheck-build
    # Ensure all generated Qt AUTOGEN sources referenced by
    # compile_commands.json exist before invoking cppcheck.
    COMMAND ${CMAKE_COMMAND} --build .
    COMMAND ${CPPCHECK_EXECUTABLE}
            ${CPPCHECK_OPTIONS}
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Running cppcheck static analysis"
    VERBATIM
)

# Collect every real target in the tree, recursively.
function(_cppcheck_collect_targets out dir)
    get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    set(found "")
    foreach(sub IN LISTS subdirs)
        _cppcheck_collect_targets(sub_targets "${sub}")
        list(APPEND found ${sub_targets})
    endforeach()
    get_property(local DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    list(APPEND found ${local})
    set(${out} "${found}" PARENT_SCOPE)
endfunction()

# Runs after the whole top-level CMakeLists.txt has been processed.
function(_cppcheck_wire_excluded_targets)
    _cppcheck_collect_targets(all_targets "${CMAKE_SOURCE_DIR}")

    set(excluded "")
    foreach(t IN LISTS all_targets)
        if(t STREQUAL "cppcheck")
            continue()
        endif()
        get_target_property(type ${t} TYPE)
        # Only targets that compile sources can contribute entries
        # (and generated files) to compile_commands.json.
        if(NOT type MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
            continue()
        endif()
        get_target_property(efa ${t} EXCLUDE_FROM_ALL)
        if(efa)
            list(APPEND excluded ${t})
        endif()
    endforeach()

    if(excluded)
        message(DEBUG "cppcheck: also building EXCLUDE_FROM_ALL targets: ${excluded}")
        add_dependencies(cppcheck ${excluded})
    endif()
endfunction()

cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _cppcheck_wire_excluded_targets)

#
# Optional HTML report
#
find_program(CPPCHECK_HTMLREPORT_EXECUTABLE cppcheck-htmlreport)

if(CPPCHECK_HTMLREPORT_EXECUTABLE)

    add_custom_command(TARGET cppcheck POST_BUILD

        COMMAND ${CPPCHECK_HTMLREPORT_EXECUTABLE}
            --file=${CPPCHECK_XML_OUTPUT}
            --report-dir=${CPPCHECK_OUTPUT_DIR}/html
            --source-dir=${CMAKE_SOURCE_DIR}

        COMMENT "Generating cppcheck HTML report"

        VERBATIM
    )

endif()
