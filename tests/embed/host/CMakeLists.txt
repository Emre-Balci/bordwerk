# A host project that brings its own taktwerk and makes warnings errors in it, and so in all code that links
# takt::options. cmake/check_embedding.cmake configures it and looks at how bordwerk would be compiled in it.
cmake_minimum_required(VERSION 3.21)
project(bord_test_host LANGUAGES CXX)

set(TAKT_WARNINGS_AS_ERRORS ON)
set(CMAKE_COMPILE_WARNING_AS_ERROR ON)  # CMake's own way, from 3.24 on
set(TAKT_BUILD_NET OFF)
add_subdirectory(${BORD_DIR}/external/taktwerk common)
add_subdirectory(${BORD_DIR} bord)
