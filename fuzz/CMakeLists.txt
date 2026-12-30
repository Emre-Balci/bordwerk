# One program per parser: libFuzzer supplies main() and the input loop. The merge gate builds them (gate/gate.toml).
# Without this, libFuzzer does not see which code of the parsers an input reaches, and only guesses.
foreach(library IN ITEMS bord takt-base)
    target_compile_options(${library} PRIVATE -fsanitize=fuzzer-no-link)
    target_link_options(${library} INTERFACE -fsanitize=fuzzer-no-link)  # for the tests, which link without a fuzzer
endforeach()

function(bord_add_fuzzer name)
    add_executable(fuzz_${name} fuzz_${name}.cpp)
    target_link_libraries(fuzz_${name} PRIVATE bord::bord ${BORD_TEST_OPTIONS})
    target_compile_options(fuzz_${name} PRIVATE -fsanitize=fuzzer)
    target_link_options(fuzz_${name} PRIVATE -fsanitize=fuzzer)
endfunction()

bord_add_fuzzer(input_decoder)
bord_add_fuzzer(manifest)
bord_add_fuzzer(log_text)
