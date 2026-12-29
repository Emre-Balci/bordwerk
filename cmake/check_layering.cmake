# Checks bordwerk's layering. CTest runs it as
#   cmake -DSOURCE_DIR=<repository> -P check_layering.cmake
# Rules (a file is in a group when it is under include/bord/<group>/, src/<group>/ or tests/<group>/):
#   term: includes nothing of bordwerk's other groups (bord/ui, fs, host, log, app, cli) and nothing of letter
#   fs:   includes nothing of bordwerk's other groups and nothing of letter
#   host: includes nothing of bordwerk's other groups and nothing of letter
#   log:  includes nothing of bordwerk's other groups and nothing of letter
#   ui:   includes no bord/fs, bord/host, bord/log, bord/app, bord/cli
#   cli:  includes only bord/host of bordwerk, and nothing of letter
#   public headers (include/bord/) include nothing of letter/ (letterwerk is a private dependency)

if(NOT DEFINED SOURCE_DIR)
    message(FATAL_ERROR "usage: cmake -DSOURCE_DIR=<repository> -P check_layering.cmake")
endif()

set(forbidden_term "bord/(ui|fs|host|log|app|cli)/|letter/")
set(forbidden_fs "bord/(term|ui|host|log|app|cli)/|letter/")
set(forbidden_host "bord/(term|ui|fs|log|app|cli)/|letter/")
set(forbidden_log "bord/(term|ui|fs|host|app|cli)/|letter/")
set(forbidden_ui "bord/(fs|host|log|app|cli)/")
set(forbidden_cli "bord/(term|ui|fs|log|app)/|letter/")

set(violations "")
set(count 0)
foreach(group IN ITEMS term fs host log ui cli)
    file(GLOB_RECURSE files
        "${SOURCE_DIR}/include/bord/${group}/*.hpp"
        "${SOURCE_DIR}/src/${group}/*.hpp"
        "${SOURCE_DIR}/src/${group}/*.cpp"
        "${SOURCE_DIR}/tests/${group}/*.hpp"
        "${SOURCE_DIR}/tests/${group}/*.cpp")
    foreach(file IN LISTS files)
        math(EXPR count "${count} + 1")
        file(RELATIVE_PATH relative "${SOURCE_DIR}" "${file}")
        file(STRINGS "${file}" lines REGEX "^[ \t]*#[ \t]*include[ \t]*[\"<](${forbidden_${group}})")
        foreach(line IN LISTS lines)
            string(APPEND violations "\n  ${relative} (${group}): ${line}")
        endforeach()
    endforeach()
endforeach()

file(GLOB_RECURSE public_headers "${SOURCE_DIR}/include/bord/*.hpp" "${SOURCE_DIR}/include/bord/*.h")
foreach(file IN LISTS public_headers)
    math(EXPR count "${count} + 1")
    file(RELATIVE_PATH relative "${SOURCE_DIR}" "${file}")
    file(STRINGS "${file}" lines REGEX "^[ \t]*#[ \t]*include[ \t]*[\"<]letter/")
    foreach(line IN LISTS lines)
        string(APPEND violations "\n  ${relative} (public header): ${line}")
    endforeach()
endforeach()

if(violations)
    message(FATAL_ERROR "layering violations:${violations}")
endif()
message(STATUS "checked ${count} file checks: layering holds")
