# bordwerk-run: bordwerk over any command-line program described in a bord.json manifest (bord/cli/manifest.hpp).
add_executable(bordwerk-run src/main.cpp)
target_link_libraries(bordwerk-run PRIVATE bord::bord takt::options bord_warnings)
