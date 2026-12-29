# Checks how bordwerk is compiled in a host project that makes warnings errors in its own code, through its own taktwerk
# (tests/embed/host). There BORD_WARNINGS_AS_ERRORS is off, so a warning of a newer compiler in bordwerk's or letterwerk's
# code must not stop the host's build. CTest runs it as
#   cmake -DSOURCE_DIR=<repository> -DWORK_DIR=<directory of its own> -DGENERATOR=<generator> -DMAKE_PROGRAM=<ninja>
#         -DCXX=<compiler> [-DCXX_FLAGS=<flags>] -P check_embedding.cmake
# The host is only configured, not built: what counts is the last of -Werror and -Wno-error on each command line.

foreach(variable IN ITEMS SOURCE_DIR WORK_DIR GENERATOR MAKE_PROGRAM CXX)
    if(NOT DEFINED ${variable})
        message(FATAL_ERROR "${variable} is missing; see the top of check_embedding.cmake")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
execute_process(
    COMMAND ${CMAKE_COMMAND} -S "${SOURCE_DIR}/tests/embed/host" -B "${WORK_DIR}" -G "${GENERATOR}"
        "-DCMAKE_MAKE_PROGRAM=${MAKE_PROGRAM}" "-DCMAKE_CXX_COMPILER=${CXX}" "-DCMAKE_CXX_FLAGS=${CXX_FLAGS}"
        "-DBORD_DIR=${SOURCE_DIR}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE output)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "the host project cannot be configured:\n${output}")
endif()

file(READ "${WORK_DIR}/compile_commands.json" commands)
string(JSON count LENGTH "${commands}")
math(EXPR last "${count} - 1")
set(wrong "")
set(of_bord 0)
set(of_host 0)
foreach(index RANGE ${last})
    string(JSON file GET "${commands}" ${index} file)
    string(JSON command GET "${commands}" ${index} command)
    string(REGEX MATCHALL "-W(no-)?error " switches "${command}")
    if(NOT switches)
        continue()  # third-party code, whose warnings are off
    endif()
    list(POP_BACK switches decides)
    string(STRIP "${decides}" decides)
    file(RELATIVE_PATH relative "${SOURCE_DIR}" "${file}")
    if(relative MATCHES "^(src|external/letterwerk)/")
        set(wanted "-Wno-error")
        math(EXPR of_bord "${of_bord} + 1")
    else()
        set(wanted "-Werror")  # the host's own choice, which bordwerk leaves alone
        math(EXPR of_host "${of_host} + 1")
    endif()
    if(NOT decides STREQUAL wanted)
        string(APPEND wrong "\n  ${relative}: ${decides}, not ${wanted}")
    endif()
endforeach()

if(wrong)
    message(FATAL_ERROR "warnings are treated wrongly in a host project:${wrong}")
endif()
if((of_bord LESS 40) OR (of_host LESS 10))
    message(FATAL_ERROR "found only ${of_bord} files of bordwerk and letterwerk and ${of_host} of the host's taktwerk")
endif()
message(STATUS "${of_bord} files of bordwerk and letterwerk: warnings are no errors in a host; ${of_host} of the host's: they are")
