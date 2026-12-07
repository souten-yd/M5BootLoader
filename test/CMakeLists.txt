# host の単体試験（PlatformIO の外）。実行: cmake -S test -B build/test && cmake --build build/test && ctest --test-dir build/test --output-on-failure
# test_ptable は PlatformIO の gen_esp32part.py（~/.platformio/packages/framework-arduinoespressif32/tools/）と python3 が要る（GEN_ESP32PART で場所を変えられる）。
cmake_minimum_required(VERSION 3.10)
project(launcher_host_tests CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)
enable_testing()
foreach(t test_ptable test_ui test_cores3_ui test_sdcat test_cores3_tool test_applru test_xfer test_boardq test_launcher_plan test_launcher_chain)
  add_executable(${t} ${t}.cpp)
  add_test(NAME ${t} COMMAND ${t} WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/..)
endforeach()
