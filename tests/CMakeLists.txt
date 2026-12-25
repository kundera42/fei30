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

foreach(t test_display_power test_local_time)
    target_compile_options(${t} PRIVATE -Wall -Wextra)
endforeach()
