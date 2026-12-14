#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# Removal of stale left-out executables.
#
# The research tools and the IDISA test tools are added with EXCLUDE_FROM_ALL:
# make builds each only by name (make editd).  Their binaries stay in bin/ when
# the libraries are rebuilt, and are then linked against older libraries: a
# changed signature makes them fail to load (dyld: Symbol not found), and the
# tests that run whatever tools are present (QA/tool_io_test.py) fail with
# them.  So every build ends by deleting each left-out executable older than
# any Parabix library; building it by name makes it again.
#
# Usage:
#   parabix_stale_tools_add_library(<target>)
#       Records a target whose library file the left-out executables link
#       (each module built as a library, and the single library).
#   parabix_stale_tools_add_executable(<target>)
#       Records an executable, from parabix_add_executable.
#   parabix_stale_tools_finalize()
#       Once every target is defined: adds the target parabix_remove_stale_tools
#       (part of all, run after the libraries are linked).

set(PARABIX_STALE_TOOLS_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/RemoveStaleTools.cmake)

function(parabix_stale_tools_add_library TARGET)
    set_property(GLOBAL APPEND PROPERTY PARABIX_STALE_TOOLS_LIBRARIES ${TARGET})
endfunction()

function(parabix_stale_tools_add_executable TARGET)
    set_property(GLOBAL APPEND PROPERTY PARABIX_STALE_TOOLS_EXECUTABLES ${TARGET})
    set_property(GLOBAL PROPERTY PARABIX_STALE_TOOLS_DIR_${TARGET} ${CMAKE_CURRENT_SOURCE_DIR})
endfunction()

# Whether the targets of directory DIR are left out of all: DIR or one of its
# ancestors has the EXCLUDE_FROM_ALL directory property.
function(parabix_stale_tools_dir_excluded DIR RESULT)
    set(${RESULT} FALSE PARENT_SCOPE)
    while(DIR)
        get_property(EXCLUDED DIRECTORY ${DIR} PROPERTY EXCLUDE_FROM_ALL)
        if(EXCLUDED)
            set(${RESULT} TRUE PARENT_SCOPE)
            return()
        endif()
        get_property(DIR DIRECTORY ${DIR} PROPERTY PARENT_DIRECTORY)
    endwhile()
endfunction()

function(parabix_stale_tools_finalize)
    get_property(LIBRARIES GLOBAL PROPERTY PARABIX_STALE_TOOLS_LIBRARIES)
    get_property(EXECUTABLES GLOBAL PROPERTY PARABIX_STALE_TOOLS_EXECUTABLES)
    set(LEFT_OUT "")
    foreach(EXE ${EXECUTABLES})
        get_property(DIR GLOBAL PROPERTY PARABIX_STALE_TOOLS_DIR_${EXE})
        get_target_property(TARGET_EXCLUDED ${EXE} EXCLUDE_FROM_ALL)
        parabix_stale_tools_dir_excluded(${DIR} DIR_EXCLUDED)
        if(TARGET_EXCLUDED OR DIR_EXCLUDED)
            list(APPEND LEFT_OUT ${EXE})
        endif()
    endforeach()
    if(NOT LEFT_OUT OR NOT LIBRARIES)
        return()
    endif()
    set(CONTENT "set(LIBRARIES\n")
    foreach(LIB ${LIBRARIES})
        string(APPEND CONTENT "    \"$<TARGET_FILE:${LIB}>\"\n")
    endforeach()
    string(APPEND CONTENT ")\nset(EXECUTABLES\n")
    foreach(EXE ${LEFT_OUT})
        string(APPEND CONTENT "    \"$<TARGET_FILE:${EXE}>\"\n")
    endforeach()
    string(APPEND CONTENT ")\n")
    set(INPUTS ${CMAKE_BINARY_DIR}/parabix_stale_tools_$<CONFIG>.cmake)
    file(GENERATE OUTPUT ${INPUTS} CONTENT "${CONTENT}")
    add_custom_target(parabix_remove_stale_tools ALL
        COMMAND ${CMAKE_COMMAND} -DINPUTS=${INPUTS} -P ${PARABIX_STALE_TOOLS_SCRIPT}
        VERBATIM)
    add_dependencies(parabix_remove_stale_tools ${LIBRARIES})
endfunction()
