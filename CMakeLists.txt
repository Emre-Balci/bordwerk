cmake_minimum_required(VERSION 3.21)

project(bordwerk
    VERSION 0.1.0
    DESCRIPTION "A game-like terminal UI library and shell for command-line programs"
    LANGUAGES CXX)

option(BORD_BUILD_DEMO "Build the demo (bordwerk-demo)" ${PROJECT_IS_TOP_LEVEL})
option(BORD_BUILD_TESTS "Build the unit tests" ${PROJECT_IS_TOP_LEVEL})
option(BORD_WARNINGS_AS_ERRORS "Treat warnings as errors in bordwerk's own code" ${PROJECT_IS_TOP_LEVEL})
option(BORD_ENABLE_CLANG_TIDY "Run clang-tidy on bordwerk's own targets (external/ is not checked)" OFF)

# The merge gate in the submodule hemmwerk builds everything with its own frozen flags. It turns this on itself
# (gate/gate.toml); no other build needs the submodule.
option(BORD_HEMMWERK "Build with the frozen flags of the merge gate, for its checks" OFF)

if(NOT BORD_HEMMWERK)  # the frozen flags contain -std=c++17
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT BORD_HEMMWERK AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

if(MSVC)
    # takt::options turns exceptions and RTTI off; drop CMake's defaults to avoid cl's warning D9025.
    string(REGEX REPLACE "(^| )/(EHsc|GR)( |$)" " " CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
endif()

# The options that every target of bordwerk links: taktwerk's compiler policy, or the flags of the merge gate.
set(BORD_OPTIONS takt::options bord_warnings)
set(BORD_TEST_OPTIONS ${BORD_OPTIONS})
if(BORD_HEMMWERK)
    include(cmake/BordHemmwerk.cmake)
endif()

# --- taktwerk: the foundation library (git submodule) -------------------------------------------------
# A host project that already added taktwerk provides its targets; adding it twice would define them twice.
if(TARGET takt::base)
    message(STATUS "bordwerk: using the taktwerk that ${CMAKE_PROJECT_NAME} already added")
else()
    if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/external/taktwerk/CMakeLists.txt)
        message(FATAL_ERROR "external/taktwerk is missing: run `git submodule update --init external/taktwerk`")
    endif()
    set(TAKT_WARNINGS_AS_ERRORS ${BORD_WARNINGS_AS_ERRORS})
    set(TAKT_BUILD_TESTS OFF)
    set(TAKT_BUILD_EXAMPLES OFF)
    set(TAKT_INSTALL OFF)
    set(TAKT_BUILD_NET OFF)
    if(BORD_HEMMWERK)
        bord_add_taktwerk_for_gate()
    else()
        add_subdirectory(external/taktwerk)
    endif()
endif()
# Where that taktwerk is: the tests use its harness.
get_target_property(BORD_TAKT_DIR takt::base SOURCE_DIR)

# Whether warnings are errors in bordwerk's own code is for BORD_WARNINGS_AS_ERRORS to say, also with the taktwerk of a host,
# whose takt::options may make them errors for the host's code. Link this after takt::options: the last option on
# the command line wins (tests/embed checks it).
if(NOT BORD_WARNINGS_AS_ERRORS)
    set(CMAKE_COMPILE_WARNING_AS_ERROR OFF)  # a host may have it on; CMake would put it after all other options
endif()
add_library(bord_warnings INTERFACE)
if(BORD_WARNINGS_AS_ERRORS)
    target_compile_options(bord_warnings INTERFACE $<IF:$<CXX_COMPILER_ID:MSVC>,/WX,-Werror>)
else()
    target_compile_options(bord_warnings INTERFACE $<IF:$<CXX_COMPILER_ID:MSVC>,/WX-,-Wno-error>)
endif()

# --- letterwerk: banners and ASCII art (git submodule); only its core library is built ---------------------
if(NOT TARGET letter::core)
    if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/external/letterwerk/CMakeLists.txt)
        message(FATAL_ERROR "external/letterwerk is missing: run `git submodule update --init external/letterwerk`")
    endif()
    if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/external/letterwerk/external/stb/stb_image.h)
        message(FATAL_ERROR "external/letterwerk/external/stb is missing: run "
                "`git -C external/letterwerk submodule update --init external/stb` "
                "(do not initialise letterwerk's own external/taktwerk)")
    endif()
    # Normal variables shadow the cache, so only letterwerk's core is built and nothing is written to the cache.
    # LETTER_BUILD_GUI is a cache STRING (default AUTO); letterwerk's set(... CACHE) leaves the normal variable
    # alone (CMP0126/CMP0077 NEW under cmake_minimum_required 3.21), so OFF wins.
    set(LETTER_BUILD_CLI OFF)
    set(LETTER_BUILD_TESTS OFF)
    set(LETTER_BUILD_GUI OFF)
    set(LETTER_WARNINGS_AS_ERRORS ${BORD_WARNINGS_AS_ERRORS})
    set(LETTER_ENABLE_CLANG_TIDY OFF)
    add_subdirectory(external/letterwerk)
    # letterwerk's option reaches only a taktwerk that letterwerk adds itself, so what holds for bordwerk's code is said here.
    get_target_property(bord_letter_core letter::core ALIASED_TARGET)
    if(NOT BORD_HEMMWERK)
        target_link_libraries(${bord_letter_core} PRIVATE bord_warnings)
    endif()
endif()

find_package(Threads REQUIRED)

include(cmake/BordClangTidy.cmake)

configure_file(cmake/version.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/include/bord/version.hpp @ONLY)

add_library(bord
    src/app/about.cpp
    src/app/app.cpp
    src/app/clock.cpp
    src/app/log_panel.cpp
    src/app/metrics.cpp
    src/app/settings.cpp
    src/app/workers.cpp
    src/cli/manifest.cpp
    src/app/scenes/dashboard.cpp
    src/app/scenes/files.cpp
    src/app/scenes/hub.cpp
    src/app/scenes/log.cpp
    src/app/scenes/overlays.cpp
    src/app/scenes/runner.cpp
    src/app/scenes/settings.cpp
    src/app/scenes/title.cpp
    src/host/command.cpp
    src/host/registry.cpp
    src/log/takt_bridge.cpp
    src/log/export.cpp
    src/log/filter.cpp
    src/log/inbox.cpp
    src/log/level.cpp
    src/log/logger.cpp
    src/log/source.cpp
    src/log/store.cpp
    src/log/text.cpp
    src/log/wall_clock.cpp
    src/term/cell.cpp
    src/term/cell_buffer.cpp
    src/term/input_decoder.cpp
    src/term/memory_backend.cpp
    src/term/screen.cpp
    src/term/utf8.cpp
    src/ui/animation.cpp
    src/ui/canvas.cpp
    src/ui/chart.cpp
    src/ui/chrome.cpp
    src/ui/layout.cpp
    src/ui/list.cpp
    src/ui/log_view.cpp
    src/ui/sprite.cpp
    src/ui/table.cpp
    src/ui/text.cpp
    src/ui/text_input.cpp
    src/ui/theme.cpp)
# Platform code: the Windows console backend comes later (DESIGN.md D-6).
if(WIN32)
    message(FATAL_ERROR "bordwerk has no Windows terminal backend yet (docs/DESIGN.md D-6)")
else()
    target_sources(bord PRIVATE src/cli/process_posix.cpp src/fs/file_ops_posix.cpp src/term/terminal_posix.cpp)
endif()
add_library(bord::bord ALIAS bord)
target_include_directories(bord
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
           ${CMAKE_CURRENT_BINARY_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(bord PUBLIC cxx_std_17)
# letterwerk stays private: no public header of bordwerk includes one of its headers (tests/check_layering).
target_link_libraries(bord
    PUBLIC takt::takt Threads::Threads
    PRIVATE ${BORD_OPTIONS} letter::core)
bord_enable_clang_tidy(bord)

if(BORD_BUILD_DEMO)
    add_subdirectory(apps/demo)
    add_subdirectory(apps/run)
    bord_enable_clang_tidy(bordwerk-demo bordwerk-run)
endif()

if(BORD_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(BORD_HEMMWERK AND PROJECT_IS_TOP_LEVEL)
    # What the gate checks as code that ships. The demo is an example.
    add_custom_target(product DEPENDS bord bordwerk-run)
    if(RT_BUILD_FUZZERS)
        add_subdirectory(fuzz)
    endif()
endif()
