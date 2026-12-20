# host の単体試験（PlatformIO の外）。実行: cmake -S test -B build/test && cmake --build build/test && ctest --test-dir build/test --output-on-failure
# test_ptable は PlatformIO の gen_esp32part.py（~/.platformio/packages/framework-arduinoespressif32/tools/）と python3 が要る（GEN_ESP32PART で場所を変えられる）。
cmake_minimum_required(VERSION 3.10)
project(launcher_host_tests CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)
enable_testing()
foreach(t test_ptable test_instplan test_ui test_cores3_ui test_home test_icon test_sdcat test_cores3_tool test_applru test_xfer test_boardq test_launcher_plan test_launcher_chain test_selfupd test_sdsync test_wifipick test_catwait test_compact test_updplan test_touchcal test_savesync test_osplan)
  add_executable(${t} ${t}.cpp)
  add_test(NAME ${t} COMMAND ${t} WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/..)
endforeach()

# 画面を実際に描いて確かめる（tools/uishot）。M5GFX のソースが手元にあるときだけ（pio run を 1 回通すと .pio/libdeps に入る）。
# 確かめること: 丸い画面（StopWatch）の円の外に何も描いていないこと・文言の表（src/strings.h）に画面で □ になる字が無いこと。
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../.pio/libdeps/stopwatch/M5GFX/src/lgfx/v1/LGFX_Sprite.hpp OR M5GFX_SRC)
  add_subdirectory(../tools/uishot uishot)
  add_test(NAME uishot_check COMMAND uishot --check WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/..)
else()
  message(STATUS "M5GFX が無いので uishot_check は省きます（pio run -e stopwatch の後にもう一度 cmake）")
endif()

# Fleet protocol: compile the actual firmware serial/NVS adapter against
# scoped host fakes for both roles, never opening or flashing hardware.
foreach(side stopwatch cores3)
  add_executable(test_fleet_usb_${side} test_fleet_usb.cpp ../os/fleet_store.cpp)
  target_include_directories(test_fleet_usb_${side} PRIVATE fleet_stubs)
  target_compile_definitions(test_fleet_usb_${side} PRIVATE M5OS_FLEET_USB_ENABLE)
  if(side STREQUAL "cores3")
    target_compile_definitions(test_fleet_usb_${side} PRIVATE BOARD_CORES3)
  endif()
  add_test(NAME test_fleet_usb_${side} COMMAND test_fleet_usb_${side})
endforeach()
