# The tests use taktwerk's dependency-free harness (TEST_CASE, CHECK, REQUIRE). A test's group is the directory it is in.
# Each group is a program of its own, because the harness holds 512 tests at most, and ctest runs one entry per group.
# One test: bord_tests_<group> <part of its name>.
add_custom_target(bord_tests)  # all of them

# bord_add_tests(<group> <name>...): the tests in <group>/test_<name>.cpp
function(bord_add_tests group)
    set(program bord_tests_${group})
    list(TRANSFORM ARGN PREPEND ${group}/test_)
    list(TRANSFORM ARGN APPEND .cpp)
    add_executable(${program} ${BORD_TAKT_DIR}/tests/test_main.cpp ${ARGN})
    target_include_directories(${program} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${BORD_TAKT_DIR}/tests)
    target_link_libraries(${program} PRIVATE bord::bord ${BORD_TEST_OPTIONS})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_libraries(${program} PRIVATE util)  # openpty() for the Terminal tests
    endif()
    bord_enable_clang_tidy(${program})
    add_dependencies(bord_tests ${program})
    add_test(NAME bord_tests.${group} COMMAND ${program})
    set_tests_properties(bord_tests.${group} PROPERTIES TIMEOUT 300)
endfunction()

# taktwerk's test_main.cpp is taktwerk's code, tidied in taktwerk's repository with taktwerk's checks (CMake 3.27+).
set_source_files_properties(${BORD_TAKT_DIR}/tests/test_main.cpp PROPERTIES SKIP_LINTING ON)

bord_add_tests(app about app clock log_panel metrics scenes_dashboard scenes_files scenes_game scenes_runner settings
    workers)
bord_add_tests(cli manifest process)
bord_add_tests(fs file_ops)
bord_add_tests(host command takt_cli registry)
bord_add_tests(log takt_bridge export filter inbox level logger source store text wall_clock)
bord_add_tests(term cell cell_buffer input_decoder memory_backend screen terminal utf8)
bord_add_tests(ui animation canvas chart chrome layout list log_view sprite table text text_input theme)

# bordwerk as a host project sees it. A host has RTTI and exceptions, the compiler's default, which bordwerk's library is
# compiled without; these options come after those of takt::options. (vptr: this check of UBSan needs the type
# information that the classes in bordwerk's library do not have.)
bord_add_tests(embed host_classes)
add_library(bord_host_defaults INTERFACE)
target_compile_options(bord_host_defaults INTERFACE -frtti -fexceptions -fno-sanitize=vptr)
target_link_libraries(bord_tests_embed PRIVATE bord_host_defaults)

# MemorySanitizer of the merge gate gives false alarms in these, because the C++ library is built without it: it does not
# see what std::map, std::unordered_map and the handling of exceptions write. All other sanitizers run them.
set_tests_properties(bord_tests.app bord_tests.fs bord_tests.embed PROPERTIES LABELS no-gate-msan)

add_test(NAME bord_layering
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -P ${PROJECT_SOURCE_DIR}/cmake/check_layering.cmake)
add_test(NAME bord_embedding
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/embedding
        -DGENERATOR=${CMAKE_GENERATOR} -DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM} -DCXX=${CMAKE_CXX_COMPILER}
        -DCXX_FLAGS=${CMAKE_CXX_FLAGS} -P ${PROJECT_SOURCE_DIR}/cmake/check_embedding.cmake)
