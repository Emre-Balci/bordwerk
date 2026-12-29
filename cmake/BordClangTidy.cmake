# Runs clang-tidy on bordwerk's own targets only, when BORD_ENABLE_CLANG_TIDY is ON (CMakePresets.json's
# tidy preset). The CXX_CLANG_TIDY property is set per target instead of the CMAKE_CXX_CLANG_TIDY variable,
# because taktwerk (external/) is added by add_subdirectory() too and must not be tidied here: it is checked in
# its own repository, and the header filter below excludes its headers. The top-level CMakeLists.txt
# passes bordwerk's targets after each add_subdirectory(); tests/CMakeLists.txt passes the test programs.

if(BORD_ENABLE_CLANG_TIDY)
    find_program(BORD_CLANG_TIDY_EXE NAMES clang-tidy clang-tidy-18 REQUIRED
        DOC "clang-tidy executable used by the tidy preset")
endif()

# clang-tidy's regular expressions are POSIX (no lookahead), so .clang-tidy cannot say "but not external/". The
# header filter is therefore given here, anchored at this project's source directory: bordwerk's own headers are
# checked, and external/taktwerk/tests or external/letterwerk/... never match, wherever bordwerk itself is checked out.
string(REGEX REPLACE "([][+.*()^$?|\\])" "\\\\\\1" bord_tidy_root "${PROJECT_SOURCE_DIR}")

function(bord_enable_clang_tidy)
    if(NOT BORD_ENABLE_CLANG_TIDY)
        return()
    endif()
    # Targets that this configuration does not build (the tests with BORD_BUILD_TESTS=OFF) are not
    # created, hence the guard.
    foreach(target IN LISTS ARGN)
        if(TARGET ${target})
            set_target_properties(${target} PROPERTIES CXX_CLANG_TIDY
                "${BORD_CLANG_TIDY_EXE};--header-filter=^${bord_tidy_root}/(include/bord|src|apps|tests)/")
        endif()
    endforeach()
endfunction()
