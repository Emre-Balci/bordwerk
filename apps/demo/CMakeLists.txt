add_executable(bordwerk-demo src/main.cpp)
target_link_libraries(bordwerk-demo PRIVATE bord::bord takt::options bord_warnings)
