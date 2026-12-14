#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# Run by the target parabix_remove_stale_tools (cmake/ParabixStaleTools.cmake):
# deletes each left-out executable older than any Parabix library.
#
#   cmake -DINPUTS=<file setting LIBRARIES and EXECUTABLES> -P RemoveStaleTools.cmake

include(${INPUTS})
foreach(EXE ${EXECUTABLES})
    if(NOT EXISTS ${EXE})
        continue()
    endif()
    foreach(LIB ${LIBRARIES})
        # IS_NEWER_THAN is also true when the times are equal
        if(EXISTS ${LIB} AND ${LIB} IS_NEWER_THAN ${EXE} AND NOT ${EXE} IS_NEWER_THAN ${LIB})
            get_filename_component(NAME ${EXE} NAME)
            get_filename_component(LIB_NAME ${LIB} NAME)
            message(STATUS "Removing ${NAME}, older than ${LIB_NAME} (make ${NAME} builds it again)")
            file(REMOVE ${EXE})
            break()
        endif()
    endforeach()
endforeach()
