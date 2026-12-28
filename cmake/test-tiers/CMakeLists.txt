# The last subdirectory added, so that ctest reads summary.cmake after the tests of the others.
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${CMAKE_CURRENT_SOURCE_DIR}/summary.cmake)
