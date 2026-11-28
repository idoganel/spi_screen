/* Derived from LVGL v9.6.0 lv_conf_template.h. Keep host/target choices here. */
#if 1
#ifndef LV_CONF_H
#define LV_CONF_H

#if defined(SPI_TARGET_HOST) == defined(SPI_TARGET_CC35)
#error Select exactly one SPI_TARGET_HOST or SPI_TARGET_CC35 build target
#endif

#define LV_COLOR_DEPTH 16
#ifndef LV_PROF
#define LV_PROF 0
#endif
#ifndef LV_TRACE
#define LV_TRACE 0
#endif
/* Separate diagnostics keep the Wi-Fi build's 16 KiB DMEM audit margin. */
#define LV_USE_PROFILER (LV_PROF && !LV_TRACE)
#define LV_USE_PROFILER_BUILTIN 0
#define LV_PROFILER_INCLUDE "draw_prof_hooks.h"
#define LV_PROFILER_DRAW 1
#define LV_PROFILER_REFR 1
#define LV_PROFILER_LAYOUT 0
#define LV_PROFILER_INDEV 0
#define LV_PROFILER_DECODER 0
#define LV_PROFILER_FONT 0
#define LV_PROFILER_FS 0
#define LV_PROFILER_STYLE 0
#define LV_PROFILER_TIMER 0
#define LV_PROFILER_CACHE 0
#define LV_PROFILER_EVENT 0
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_RGB565
#define LV_USE_STDLIB_MALLOC LV_STDLIB_BUILTIN
#define LV_USE_STDLIB_STRING LV_STDLIB_BUILTIN
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_BUILTIN
#define LV_MEM_SIZE (64U * 1024U)
#define LV_MEM_ADR 0
#ifdef SPI_TARGET_HOST
/* The vendored Windows backend requires its mutex implementation. */
#define LV_USE_OS LV_OS_WINDOWS
#else
#define LV_USE_OS LV_OS_NONE
#endif
#define LV_DEF_REFR_PERIOD 16
#define LV_DPI_DEF 130
#define LV_DRAW_BUF_STRIDE_ALIGN 1
#define LV_DRAW_BUF_ALIGN 4
#define LV_DRAW_LAYER_SIMPLE_BUF_SIZE 4096
#define LV_DRAW_LAYER_MAX_MEMORY 8192
#define LV_USE_DRAW_SW 1
#define LV_DRAW_SW_DRAW_UNIT_CNT 1
#define LV_DRAW_SW_SUPPORT_RGB565 1
#define LV_DRAW_SW_SUPPORT_RGB565_SWAPPED 1
#define LV_DRAW_SW_SUPPORT_RGB565A8 1
#define LV_DRAW_SW_SUPPORT_RGB888 0
#define LV_DRAW_SW_SUPPORT_XRGB8888 0
#define LV_DRAW_SW_SUPPORT_ARGB8888 0
#define LV_DRAW_SW_SUPPORT_ARGB8888_PREMULTIPLIED 0
#define LV_DRAW_SW_SUPPORT_L8 0
#define LV_DRAW_SW_SUPPORT_AL88 0
#define LV_DRAW_SW_SUPPORT_A8 0
#define LV_DRAW_SW_SUPPORT_I1 0
#define LV_DRAW_SW_COMPLEX 1
#define LV_DRAW_SW_SHADOW_CACHE_SIZE 0
#define LV_DRAW_SW_CIRCLE_CACHE_SIZE 4
#define LV_USE_DRAW_SW_ASM LV_DRAW_SW_ASM_NONE
#define LV_USE_DRAW_SW_COMPLEX_GRADIENTS 0
#define LV_USE_MATRIX 0
#define LV_USE_VECTOR_GRAPHIC 0
#define LV_USE_THORVG 0
#define LV_USE_SNAPSHOT 0
#define LV_USE_DRAW_VG_LITE 0
#define LV_USE_DRAW_DAVE2D 0
#define LV_USE_NEMA_GFX 0
#define LV_USE_DRAW_PXP 0
#define LV_USE_PPA 0
#define LV_USE_DRAW_DMA2D 0
#define LV_USE_SIFLI_EPIC 0
#define LV_USE_DRAW_EVE 0
#define LV_USE_DRAW_NANOVG 0
#define LV_USE_DRAW_OPENGLES 0
#define LV_USE_DRAW_SDL 0
#define LV_USE_FLOAT 0
#define LV_USE_OBSERVER 1 /* sysmon uses subjects */
#define LV_USE_THEME_DEFAULT 0
#define LV_USE_THEME_SIMPLE 0
#define LV_USE_THEME_MONO 0
#if defined(SPI_TARGET_HOST) || (defined(SPI_TARGET_CC35) && defined(CC35_LVGL_DEMOS) && CC35_LVGL_DEMOS)
#define LV_CONF_LVDEMOS 1
#define LV_USE_FLEX 1
#else
#define LV_USE_FLEX 0
#endif
#define LV_USE_GRID 0
#define LV_CACHE_DEF_SIZE 0
#define LV_IMAGE_HEADER_CACHE_DEF_CNT 0

#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_DEFAULT LV_FONT_DEFAULT_MONTSERRAT_14
#define LV_USE_FONT_COMPRESSED 0
#define LV_USE_FONT_MANAGER 0
#define LV_USE_FREETYPE 0
#define LV_USE_TINY_TTF 0

#define LV_WIDGETS_HAS_DEFAULT_VALUE 0
#define LV_USE_ARC 1
#define LV_USE_LABEL 1
#define LV_LABEL_TEXT_SELECTION 0
#define LV_USE_ANIMIMG 0
#define LV_USE_ARCLABEL 0
#ifdef LV_CONF_LVDEMOS
#define LV_USE_BAR 1
#define LV_USE_BUTTON 1
#else
#define LV_USE_BAR 0
#define LV_USE_BUTTON 0
#endif
#ifdef SPI_TARGET_HOST
/* The Windows IME handler references these classes even without text inputs. */
#define LV_USE_BUTTONMATRIX 1
#define LV_USE_KEYBOARD 1
#define LV_USE_TEXTAREA 1
#else
#define LV_USE_BUTTONMATRIX 0
#define LV_USE_KEYBOARD 0
#define LV_USE_TEXTAREA 0
#endif
#define LV_USE_CALENDAR 0
#define LV_USE_CANVAS 0
#define LV_USE_CHART 0
#define LV_USE_CHECKBOX 0
#define LV_USE_DROPDOWN 0
#define LV_USE_IMAGE 1
#define LV_USE_IMAGEBUTTON 0
#define LV_USE_LED 0
#define LV_USE_LINE 0
#define LV_USE_LIST 0
#define LV_USE_MENU 0
#define LV_USE_MSGBOX 0
#define LV_USE_ROLLER 0
#define LV_USE_SCALE 0
#define LV_USE_SLIDER 0
#define LV_USE_SPAN 0
#define LV_USE_SPINBOX 0
#define LV_USE_SPINNER 0
#define LV_USE_SWITCH 0
#define LV_USE_TABLE 0
#ifdef LV_CONF_LVDEMOS
#define LV_USE_TABVIEW 1
#else
#define LV_USE_TABVIEW 0
#endif
#define LV_USE_TILEVIEW 0
#define LV_USE_WIN 0

#define LV_USE_RLE 0
#define LV_USE_LZ4 1
#define LV_USE_LZ4_INTERNAL 1
#define LV_USE_LODEPNG 0
#define LV_USE_LIBPNG 0
#define LV_USE_BMP 0
#define LV_USE_TJPGD 0
#define LV_USE_LIBJPEG_TURBO 0
#define LV_USE_LIBWEBP 0
#define LV_USE_SVG 0
#define LV_USE_FFMPEG 0
#define LV_USE_GIF 0
#define LV_USE_FS_STDIO 0
#define LV_USE_FS_POSIX 0
#define LV_USE_FS_WIN32 0
#define LV_USE_FS_FATFS 0
#define LV_USE_FS_LITTLEFS 0
#define LV_USE_FS_ARDUINO_ESP_LITTLEFS 0
#define LV_USE_FS_ARDUINO_SD 0
#define LV_USE_FS_UEFI 0
#define LV_USE_FS_FROGFS 0
#define LV_USE_FS_MEMFS 0
#define LV_USE_LINUX_DRM 0
#define LV_USE_LINUX_FBDEV 0
#define LV_USE_GENERIC_MIPI 0
#define LV_USE_ST7789 0 /* F2 supplies the transport port. */
#define LV_USE_EVDEV 0
#define LV_USE_LIBINPUT 0
#define LV_USE_NUTTX 0
#define LV_USE_OPENGLES 0
#define LV_USE_GLFW 0
#define LV_USE_QNX 0
#define LV_USE_SDL 0
#define LV_USE_UEFI 0
#define LV_USE_WAYLAND 0
#define LV_USE_X11 0
#define LV_USE_SYSMON 1
#define LV_USE_PERF_MONITOR 1
#define LV_USE_PERF_MONITOR_POS LV_ALIGN_BOTTOM_RIGHT
#define LV_USE_PERF_MONITOR_LOG_MODE 0
#define LV_USE_MEM_MONITOR 1
#define LV_BUILD_EXAMPLES 0
#define LV_BUILD_DEMOS 0

#ifdef SPI_TARGET_HOST
#define LV_USE_WINDOWS 1
#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 1
#else
#define LV_USE_WINDOWS 0
#define LV_USE_LOG 0
#define LV_SYSMON_GET_IDLE lvport_idle_percent
/* The built-in TLSF pool must leave the 64 KiB DTCM for hot state/bands. */
#define LV_ATTRIBUTE_LARGE_RAM_ARRAY __attribute__((section(".internalRAM.bss.lvgl"), aligned(8)))
#if LVGL_FAST_MEM
#define LV_ATTRIBUTE_FAST_MEM __attribute__((section(".TI.ramfunc")))
#endif
#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1
#define LV_USE_ASSERT_STYLE 0
#define LV_USE_ASSERT_MEM_INTEGRITY 0
#define LV_USE_ASSERT_OBJ 0
/* lvport installs the scheduler's monotonic millisecond callback. */
#endif

#endif
#endif
