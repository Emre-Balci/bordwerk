# An example: the merge gate holds it to the rules for tests, not to those for code that ships.
add_executable(bordwerk-demo src/main.cpp)
target_link_libraries(bordwerk-demo PRIVATE bord::bord ${BORD_TEST_OPTIONS})
