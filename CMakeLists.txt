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
option(LV_PROF "Enable allocation-free LVGL drawing profiler" OFF)
add_compile_definitions(SPI_TARGET_HOST=1 LV_PROF=$<BOOL:${LV_PROF}>)
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/common")
add_subdirectory(third_party/lvgl EXCLUDE_FROM_ALL)
target_compile_options(lvgl PRIVATE /W0 /MP4)
target_link_libraries(lvgl PUBLIC user32 gdi32)
add_library(draw_prof STATIC common/draw_prof.c)
target_compile_options(draw_prof PRIVATE /W4 /WX)
target_link_libraries(lvgl PUBLIC draw_prof)

add_library(spi_ui STATIC ui/ui_fan.c ui/ui_demo.c ui/ui_bench.c ui/ui_fan_atlas.c)
target_include_directories(spi_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/ui")
target_link_libraries(spi_ui PUBLIC lvgl)
target_compile_options(spi_ui PRIVATE /W4 /WX)

add_executable(spi_sim sim/sim_main.c sim/sim_assets.c)
target_link_libraries(spi_sim PRIVATE spi_ui spi_assets)
target_compile_options(spi_sim PRIVATE /W4 /WX)
target_compile_definitions(spi_sim PRIVATE _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_options(spi_sim PRIVATE "/MAP:${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/spi_sim.map")

add_executable(spi_icon_atlas sim/sim_icon_atlas.c ui/ui_fan_blades.c)
target_include_directories(spi_icon_atlas PRIVATE ui)
target_link_libraries(spi_icon_atlas PRIVATE lvgl)
target_compile_options(spi_icon_atlas PRIVATE /W4 /WX)
target_compile_definitions(spi_icon_atlas PRIVATE _CRT_SECURE_NO_WARNINGS)

enable_testing()
add_executable(test_draw_prof tests/test_draw_prof.c)
target_link_libraries(test_draw_prof PRIVATE draw_prof)
target_compile_options(test_draw_prof PRIVATE /W4 /WX)
add_test(NAME draw_prof COMMAND test_draw_prof)
add_executable(test_ui_demo tests/test_ui_demo.c)
target_link_libraries(test_ui_demo PRIVATE spi_ui)
target_compile_options(test_ui_demo PRIVATE /W4 /WX)
add_test(NAME ui_demo COMMAND test_ui_demo)
foreach(scene fan full)
    add_test(NAME dumps_${scene} COMMAND powershell -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/test-sim.ps1"
        -Exe $<TARGET_FILE:spi_sim> -OutputDir "${CMAKE_CURRENT_BINARY_DIR}/tests/$<CONFIG>/${scene}"
        -Scene ${scene})
endforeach()
add_test(NAME dumps_fan_realistic COMMAND powershell -NoProfile -ExecutionPolicy Bypass
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/test-sim.ps1"
    -Exe $<TARGET_FILE:spi_sim> -OutputDir "${CMAKE_CURRENT_BINARY_DIR}/tests/$<CONFIG>/realistic"
    -Scene fan -Demo realistic)
add_test(NAME bench_and_arguments COMMAND powershell -NoProfile -ExecutionPolicy Bypass
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/test-bench.ps1" -Exe $<TARGET_FILE:spi_sim>
    -ProfilerEnabled $<BOOL:${LV_PROF}>)
set_tests_properties(dumps_fan dumps_full bench_and_arguments PROPERTIES TIMEOUT 15)

# A1: LZ4 comes from LVGL's existing source glob and shared configuration.
add_library(spi_assets STATIC assets/asset_pack.c assets/asset_video.c assets/asset_anim.c)
target_include_directories(spi_assets PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/assets")
target_link_libraries(spi_assets PUBLIC lvgl)
target_compile_options(spi_assets PRIVATE /W4 /WX)
add_library(asset_encoder STATIC tools/assetpack/asset_encode.c)
target_include_directories(asset_encoder PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/tools/assetpack")
target_link_libraries(asset_encoder PUBLIC spi_assets)
target_compile_options(asset_encoder PRIVATE /W4 /WX)
target_compile_definitions(asset_encoder PRIVATE _CRT_SECURE_NO_WARNINGS)
add_executable(assetpack tools/assetpack/assetpack.c)
target_link_libraries(assetpack PRIVATE asset_encoder)
target_compile_options(assetpack PRIVATE /W4 /WX)
target_compile_definitions(assetpack PRIVATE _CRT_SECURE_NO_WARNINGS)
add_executable(test_assets tests/test_assets.c)
target_link_libraries(test_assets PRIVATE asset_encoder)
target_compile_options(test_assets PRIVATE /W4 /WX)
add_test(NAME asset_roundtrip_and_validation COMMAND test_assets)
add_test(NAME asset_ffmpeg COMMAND python -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_assets_ffmpeg.py"
    --exe $<TARGET_FILE:assetpack> --sim $<TARGET_FILE:spi_sim>
    --output "${CMAKE_CURRENT_BINARY_DIR}/tests/$<CONFIG>/assets")
set_tests_properties(asset_roundtrip_and_validation asset_ffmpeg PROPERTIES TIMEOUT 15)
