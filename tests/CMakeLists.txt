# Tests that run on the PC, without hardware:
#   cmake -S tests -B build/tests && cmake --build build/tests && ctest --test-dir build/tests --output-on-failure
cmake_minimum_required(VERSION 3.20)
project(fei30-tests C CXX)
enable_testing()

add_executable(test_display_power test_display_power.c ../src/display_power.c)
target_include_directories(test_display_power PRIVATE ../src)
add_test(NAME display_power COMMAND test_display_power)

add_executable(test_local_time test_local_time.cpp)
target_include_directories(test_local_time PRIVATE ../esp01/include)
add_test(NAME local_time COMMAND test_local_time)

foreach(t scenes link adsb update)
    add_executable(test_${t} test_${t}.c ../shared/scenes.c ../shared/link.c ../shared/adsb.c)
    target_include_directories(test_${t} PRIVATE ../shared ../src)
    target_link_libraries(test_${t} PRIVATE m)
    add_test(NAME ${t} COMMAND test_${t})
endforeach()
target_sources(test_update PRIVATE ../src/update.c ../src/install.c)

foreach(t test_display_power test_local_time test_scenes test_link test_adsb test_update)
    target_compile_options(${t} PRIVATE -Wall -Wextra)
endforeach()
