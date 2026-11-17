cmake_minimum_required(VERSION 3.24)
project(spi_screen LANGUAGES C CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4 OR
   NOT CMAKE_GENERATOR_PLATFORM STREQUAL "Win32")
    message(FATAL_ERROR "Use MSVC Win32: cmake -S . -B build/host -A Win32")
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/config/lv_conf.h" CACHE PATH "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG OFF CACHE BOOL "" FORCE)
set(LV_FETCH_DEPENDENCIES OFF CACHE BOOL "" FORCE)
set(LV_USE_FIND_PACKAGE OFF CACHE BOOL "" FORCE)
set(LV_USE_PKG_CONFIG OFF CACHE BOOL "" FORCE)
add_compile_definitions(SPI_TARGET_HOST=1)
add_subdirectory(third_party/lvgl EXCLUDE_FROM_ALL)
target_compile_options(lvgl PRIVATE /W0 /MP4)
target_link_libraries(lvgl PUBLIC user32 gdi32)

add_library(spi_ui STATIC ui/ui_fan.c ui/ui_demo.c ui/ui_bench.c)
target_include_directories(spi_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/ui")
target_link_libraries(spi_ui PUBLIC lvgl)
target_compile_options(spi_ui PRIVATE /W4 /WX)

add_executable(spi_sim sim/sim_main.c)
target_link_libraries(spi_sim PRIVATE spi_ui)
target_compile_options(spi_sim PRIVATE /W4 /WX)
target_compile_definitions(spi_sim PRIVATE _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_options(spi_sim PRIVATE "/MAP:${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/spi_sim.map")

enable_testing()
foreach(scene fan full)
    add_test(NAME dumps_${scene} COMMAND powershell -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/test-sim.ps1"
        -Exe $<TARGET_FILE:spi_sim> -OutputDir "${CMAKE_CURRENT_BINARY_DIR}/tests/$<CONFIG>/${scene}"
        -Scene ${scene})
endforeach()
add_test(NAME bench_and_arguments COMMAND powershell -NoProfile -ExecutionPolicy Bypass
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/test-bench.ps1" -Exe $<TARGET_FILE:spi_sim>)
set_tests_properties(dumps_fan dumps_full bench_and_arguments PROPERTIES TIMEOUT 15)
