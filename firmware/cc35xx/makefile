# Adapted from doom_cc35; all generated tools/artifacts stay in this worktree.
SHELL := cmd.exe
.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
# Unescaped spaces split make's path lists, and this repo may live
# under such a path (OneDrive - ...). Keep worktree targets repo-relative and run make from
# the repo root with -f firmware/cc35xx/makefile (scripts/build-fw.ps1 does).
FW_DIR := $(patsubst %/,%,$(dir $(lastword $(MAKEFILE_LIST))))
REPO_DIR := .
include $(FW_DIR)/paths.mk
override BUILD_DIR := build/fw
CC35_DEMO ?= 0
ifneq ($(words $(CC35_DEMO)),1)
$(error CC35_DEMO must be 0 or 1)
endif
ifeq ($(filter 0 1,$(CC35_DEMO)),)
$(error CC35_DEMO must be 0 or 1)
endif
ifeq ($(CC35_DEMO),1)
CC35_SIV_OTA ?= 1
CC35_LVGL_DEMOS ?= 1
endif
CC35_LVGL_DEMOS ?= 0
ifneq ($(words $(CC35_LVGL_DEMOS)),1)
$(error CC35_LVGL_DEMOS must be 0 or 1)
endif
ifeq ($(filter 0 1,$(CC35_LVGL_DEMOS)),)
$(error CC35_LVGL_DEMOS must be 0 or 1)
endif
CC35_OTA_LITE ?= 0
ifneq ($(words $(CC35_OTA_LITE)),1)
$(error CC35_OTA_LITE must be 0 or 1)
endif
ifeq ($(filter 0 1,$(CC35_OTA_LITE)),)
$(error CC35_OTA_LITE must be 0 or 1)
endif
ifeq ($(CC35_OTA_LITE),1)
VERSION ?= 0.1.0.0
OTA_LITE_VARIANT ?= A
ifneq ($(words $(OTA_LITE_VARIANT)),1)
$(error OTA_LITE_VARIANT must be A or B)
endif
ifeq ($(filter A B,$(OTA_LITE_VARIANT)),)
$(error OTA_LITE_VARIANT must be A or B)
endif
ifneq ($(words $(VERSION)),1)
$(error VERSION must be 0.minor.revision.build with TI component widths)
endif
ifneq ($(shell python -B "$(FW_DIR)/ota_lite/version.py" "$(VERSION)"),$(VERSION))
$(error VERSION must be 0.minor.revision.build with TI component widths)
endif
override BUILD_DIR := build/ota-lite/$(VERSION)/$(OTA_LITE_VARIANT)
override CC35_XFLASH := 0
override CC35_LVGL_DEMOS := 0
override LV_PROF := 0
override LV_TRACE := 0
ifneq ($(filter 1,$(CC35_HSM_I2S_TEST) $(CC35_FLASH_RADIO_TEST) $(CC35_DMA_TRACE)),)
$(error OTA lite excludes HSM/I2S, flash-radio and DMA trace test builds)
endif
OTA_LITE_CFG := -LiteBuild "$(BUILD_DIR)" -Version "$(VERSION)"
OTA_LITE_DEFINE := -DCC35_OTA_LITE=1 -DCC35_IMAGE_VERSION=\"$(VERSION)\"
OTA_LITE_KEEP := main_app bringup idle st7789 st7789_diag st7789_dma_diag st7789_math st7789_swap \
    stdio_cc35 prof sys_metrics audio_i2s wifi wifi_files wifi_port wifi_hif wifi_xmem web wifi_join \
    osi_dpl hif
OTA_LITE_SOURCES = $(filter $(addprefix %/,$(addsuffix .c,$(OTA_LITE_KEEP))),$(SOURCES)) \
    $(wildcard $(BUILD_DIR)/syscfg/*.c) $(wildcard $(FW_DIR)/ota_lite/*.c) \
    $(if $(filter B,$(OTA_LITE_VARIANT)),$(LVGL_SOURCES)) \
    $(SIV_SOURCES) $(SIV_INSTALL_SOURCES) \
    $(foreach dir,$(EXTRA_SOURCE_DIRS),$(wildcard $(dir)/*.c))
OTA_LITE_LVGL := $(filter B,$(OTA_LITE_VARIANT))
-include $(BUILD_DIR)/syscfg/mem_cfg_extra.txt
OTA_LITE_LINK = -Wl,--define=CC35_OTA_LITE_VENDOR_KIB=$(vendor_app_slot1_size)
endif
# O1c: 16 MB W25Q12PW main flash with a Toolbox OTA layout (two vendor slots), full product image.
# 4 stays the default; the 4 MB build must not change. 16 builds into build/mb16/<VERSION>.
CC35_FLASH_MB ?= 4
ifneq ($(words $(CC35_FLASH_MB)),1)
$(error CC35_FLASH_MB must be 4 or 16)
endif
ifeq ($(filter 4 16,$(CC35_FLASH_MB)),)
$(error CC35_FLASH_MB must be 4 or 16)
endif
ifeq ($(CC35_FLASH_MB),16)
ifeq ($(CC35_OTA_LITE),1)
$(error CC35_FLASH_MB=16 builds the full product; CC35_OTA_LITE=1 is the 4 MB lite image)
endif
ifeq ($(CC35_DEMO),1)
# The demo panel uses SPI0 for the strip and streams from PSRAM.
CC35_XFLASH ?= 0
CC35_LED ?= 1
endif
CC35_SIV_OTA ?= 1
VERSION ?= 0.3.0.0
ifneq ($(words $(VERSION)),1)
$(error VERSION must be 0.minor.revision.build with TI component widths)
endif
ifneq ($(shell python -B "$(FW_DIR)/ota_lite/version.py" "$(VERSION)"),$(VERSION))
$(error VERSION must be 0.minor.revision.build with TI component widths)
endif
# The Toolbox NVS area (unused: nothing links NVOCMP). 128 KB matches every image proven on this board.
CC35_NVS_KB ?= 128
override BUILD_DIR := build/mb16/$(VERSION)
MB16_CFG := -Mb16Build "$(BUILD_DIR)" -Version "$(VERSION)" -NvsKb "$(CC35_NVS_KB)"
-include $(BUILD_DIR)/syscfg/mem_cfg_extra.txt
MB16_LINK = -Wl,--define=CC35_FLASH16_VENDOR_KIB=$(vendor_app_slot1_size)
# The vendor app slot size (KB) comes from the generated Mem_cfg, so the HTTP limits follow the layout.
MB16_DEFINE := -DCC35_IMAGE_VERSION=\"$(VERSION)\" -DCC35_OTA_SLOT_KB=$(vendor_app_slot1_size)
endif
TOOLBOX_RUNTIME := build/fw/toolbox-runtime
TOOLBOX_CMD := $(TOOLBOX_RUNTIME)/simplelink-wifi-toolbox.exe --temp_dir $(BUILD_DIR)/temp
CC_EXE := $(TICLANG_ARMCOMPILER)/bin/tiarmclang.exe
CC := "$(CC_EXE)"
FW_MAKE_JOBS ?= $(or $(MAKE_JOBS),$(NUMBER_OF_PROCESSORS),1)
# F1 deliberately supports only the proven board #2X image configuration.
override CC35_HAVE_PSRAM := 1
override CC35_FLASH := IS25WJ032F
CC35_CONSOLE_BAUD ?= 4000000
console_cflags = $(if $(filter main_app.c ota_lite.c bringup.c asset_player.c,$(notdir $(1))), -DCC35_CONSOLE_BAUD=$(CC35_CONSOLE_BAUD) -DCC35_CONSOLE_BAUD_TEXT=\"$(CC35_CONSOLE_BAUD)\")
CC35_WIFI ?= 1
ifeq ($(filter $(CC35_WIFI),0 1),)
$(error CC35_WIFI must be 0 or 1)
endif
CC35_FLASH_RADIO_TEST ?= 0
CC35_ERASE_AUDIO ?= 0
CC35_AUDIO_FRAMES ?= $(if $(filter 1,$(CC35_ERASE_AUDIO)),512,256)
CC35_ERASE_AUDIO_MS ?= 60
ifneq ($(words $(CC35_ERASE_AUDIO)),1)
$(error CC35_ERASE_AUDIO must be 0, 1 or 2)
endif
ifeq ($(filter 0 1 2,$(CC35_ERASE_AUDIO)),)
$(error CC35_ERASE_AUDIO must be 0, 1 or 2)
endif
ifeq ($(CC35_ERASE_AUDIO),1)
ifneq ($(words $(CC35_AUDIO_FRAMES)),1)
$(error CC35_AUDIO_FRAMES must be 256, 512, 1024 or 2048)
endif
ifeq ($(filter 256 512 1024 2048,$(CC35_AUDIO_FRAMES)),)
$(error CC35_AUDIO_FRAMES must be 256, 512, 1024 or 2048)
endif
else ifneq ($(CC35_AUDIO_FRAMES),256)
$(error CC35_AUDIO_FRAMES is configurable only with CC35_ERASE_AUDIO=1)
endif
ifneq ($(CC35_ERASE_AUDIO),0)
ifneq ($(filter 1,$(CC35_OTA_LITE) $(CC35_HSM_I2S_TEST)),)
$(error FE1 requires the full product and a separate build from the HSM/I2S experiment)
endif
ERASE_AUDIO_CFLAGS := -DCC35_ERASE_AUDIO=$(CC35_ERASE_AUDIO) -DCC35_AUDIO_FRAMES=$(CC35_AUDIO_FRAMES)
ifeq ($(CC35_ERASE_AUDIO),2)
ERASE_AUDIO_CFLAGS += -DCC35_ERASE_AUDIO_MS=$(CC35_ERASE_AUDIO_MS)
endif
ERASE_AUDIO_XMEM := $(BUILD_DIR)/erase_audio_sdk/XMEMWFF3.c
ERASE_AUDIO_PREPARE := python -B "$(FW_DIR)/prepare-erase-audio.py" "$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/ti/drivers/xmem/XMEMWFF3.c" "$(ERASE_AUDIO_XMEM)"
endif
CC35_HSM_I2S_TEST ?= 0
ifneq ($(words $(CC35_HSM_I2S_TEST)),1)
$(error CC35_HSM_I2S_TEST must be 0 or 1)
endif
ifeq ($(filter $(CC35_HSM_I2S_TEST),0 1),)
$(error CC35_HSM_I2S_TEST must be 0 or 1)
endif
CC35_DMA_TRACE ?= 0
CC35_LCD_DMA_SDK ?= 0
CC35_XFLASH ?= 1
ifneq ($(words $(CC35_XFLASH)),1)
$(error CC35_XFLASH must be 0 or 1)
endif
ifeq ($(filter $(CC35_XFLASH),0 1),)
$(error CC35_XFLASH must be 0 or 1)
endif
ifneq ($(words $(CC35_LCD_DMA_SDK)),1)
$(error CC35_LCD_DMA_SDK must be 0 or 1)
endif
ifeq ($(filter $(CC35_LCD_DMA_SDK),0 1),)
$(error CC35_LCD_DMA_SDK must be 0 or 1)
endif
ifneq ($(words $(CC35_DMA_TRACE)),1)
$(error CC35_DMA_TRACE must be 0 or 1)
endif
ifeq ($(filter $(CC35_DMA_TRACE),0 1),)
$(error CC35_DMA_TRACE must be 0 or 1)
endif
CC35_WIFI_BOUNCE_CPU ?= 1
ifneq ($(words $(CC35_FLASH_RADIO_TEST)),1)
$(error CC35_FLASH_RADIO_TEST must be 0 or 1)
endif
ifeq ($(filter $(CC35_FLASH_RADIO_TEST),0 1),)
$(error CC35_FLASH_RADIO_TEST must be 0 or 1)
endif
ifneq ($(words $(CC35_WIFI_BOUNCE_CPU)),1)
$(error CC35_WIFI_BOUNCE_CPU must be 0 or 1)
endif
ifeq ($(filter $(CC35_WIFI_BOUNCE_CPU),0 1),)
$(error CC35_WIFI_BOUNCE_CPU must be 0 or 1)
endif
# Benchmark experiments (docs/benchmark-experiments.md). HSM_BLOCKING: SIV verify waits on the
# HSM interrupt instead of spinning. MEDIA_PRIO: video, LVGL and stream producer run above
# HTTP/Wi-Fi (1: priority 2, audio 3) or also above the SDK receive path (2: priority 8,
# audio 9) so OTA only gets spare CPU.
CC35_HSM_BLOCKING ?= 0
# Product default 2 (V5, owner 2026-11-27): media above the SDK receive path gave 0 dropped
# frames under OTA in the soak (docs/benchmark-experiments.md). The lite image keeps the
# board-verified O1b2 priorities.
ifeq ($(CC35_OTA_LITE),1)
CC35_MEDIA_PRIO ?= 0
else
CC35_MEDIA_PRIO ?= 2
endif
ifneq ($(words $(CC35_HSM_BLOCKING) $(CC35_MEDIA_PRIO)),2)
$(error CC35_HSM_BLOCKING must be 0 or 1 and CC35_MEDIA_PRIO 0, 1 or 2)
endif
ifeq ($(filter $(CC35_HSM_BLOCKING),0 1),)
$(error CC35_HSM_BLOCKING must be 0 or 1)
endif
ifeq ($(filter $(CC35_MEDIA_PRIO),0 1 2),)
$(error CC35_MEDIA_PRIO must be 0, 1 or 2)
endif
ifeq ($(CC35_FLASH_RADIO_TEST),1)
ifneq ($(CC35_WIFI),1)
$(error CC35_FLASH_RADIO_TEST=1 requires CC35_WIFI=1)
endif
endif
EXTRA_SOURCE_DIRS ?=
EXTRA_INCLUDE_PATHS ?=
ASSET_PACK ?= build/assets-short.bin
LVGL_FAST_MEM ?= 1
LVPORT_DEFAULT_MODE ?= dtcm8s
ifeq ($(filter $(LVPORT_DEFAULT_MODE),dtcm8s dtcm8c dmem16),)
$(error LVPORT_DEFAULT_MODE must be dtcm8s, dtcm8c or dmem16)
endif
ifeq ($(filter $(LVGL_FAST_MEM),0 1),)
$(error LVGL_FAST_MEM must be 0 or 1)
endif
# Configure publishes both path manifests before the compile submake reads them.
ifneq ($(filter compile link,$(MAKECMDGOALS)),)
-include $(BUILD_DIR)/lvgl_sources.mk
endif
GIT_SHA = $(shell git -C "$(REPO_DIR)" rev-parse --short HEAD 2>NUL)
BUILD_EPOCH = $(or $(SOURCE_DATE_EPOCH),$(shell git -C "$(REPO_DIR)" show -s --format=%ct HEAD))
export TEMP := $(CURDIR)/$(BUILD_DIR)/temp
export TMP := $(CURDIR)/$(BUILD_DIR)/temp
export PYTHONDONTWRITEBYTECODE := 1
export CCS_HOST_OS := win32
# LVGL's software renderer is the hot path; the later -O flag overrides -Oz
# for third_party/lvgl objects only. Flash has ample room (see docs/firmware.md).
LVGL_OPT ?= -Oz
CC35_VIDEO_PROFILE ?= 0
ifeq ($(CC35_OTA_LITE),1)
CC35_LZ4_FAST ?= 0
else
CC35_LZ4_FAST ?= 2
endif
CC35_VIDEO_PREFETCH ?= 0
CC35_VIDEO_XFER ?= host8
ifneq ($(words $(CC35_VIDEO_PROFILE) $(CC35_LZ4_FAST) $(CC35_VIDEO_PREFETCH) $(CC35_VIDEO_XFER)),4)
$(error Specify one value for each VP1 flag)
endif
ifeq ($(filter 0 1,$(CC35_VIDEO_PROFILE)),)
$(error CC35_VIDEO_PROFILE must be 0 or 1)
endif
ifeq ($(filter 0 1 2,$(CC35_LZ4_FAST)),)
$(error CC35_LZ4_FAST must be 0, 1 (LVGL -O2) or 2 (custom))
endif
ifeq ($(filter 0 cpu udma,$(CC35_VIDEO_PREFETCH)),)
$(error CC35_VIDEO_PREFETCH must be 0 or cpu)
endif
ifeq ($(CC35_VIDEO_PREFETCH),udma)
$(error CC35_VIDEO_PREFETCH=udma rejected by the firmware audit: Insufficient DMEM static margin)
endif
ifeq ($(filter host8 host16dmem hdr32,$(CC35_VIDEO_XFER)),)
$(error CC35_VIDEO_XFER must be host8, host16dmem or hdr32)
endif
VIDEO_PREFETCH := $(if $(filter cpu,$(CC35_VIDEO_PREFETCH)),1,0)
VIDEO_XFER := $(if $(filter host16dmem,$(CC35_VIDEO_XFER)),1,$(if $(filter hdr32,$(CC35_VIDEO_XFER)),2,0))
LV_PROF ?= 0
LV_TRACE ?= 0
ifeq ($(filter $(LV_TRACE),0 1),)
$(error LV_TRACE must be 0 or 1)
endif
ifeq ($(LV_TRACE),1)
ifneq ($(LV_PROF),1)
$(error LV_TRACE=1 requires LV_PROF=1)
endif
endif
CC35_INPUT_BTN_EVENTS ?= 1
ifeq ($(filter $(CC35_INPUT_BTN_EVENTS),0 1),)
$(error CC35_INPUT_BTN_EVENTS must be 0 or 1)
endif
ifeq ($(filter $(LV_PROF),0 1),)
$(error LV_PROF must be 0 or 1)
endif
CFLAGS := -std=c11 -Oz -gdwarf-3 -Wall -DDeviceFamily_CC35XX \
    $(OTA_LITE_DEFINE) $(MB16_DEFINE) -DCC35_FLASH_MB=$(CC35_FLASH_MB) $(if $(OTA_LITE_LVGL),-DCC35_OTA_LITE_LVGL=1 -I"$(FW_DIR)/ota_lite") \
    $(if $(filter 1,$(CC35_LVGL_DEMOS)),-DCC35_LVGL_DEMOS=1) \
    -DCC35_XFLASH=$(CC35_XFLASH) \
    -DCC35_LCD_DMA_SDK=$(CC35_LCD_DMA_SDK) \
    -DCC35_DMA_TRACE=$(CC35_DMA_TRACE) -DCC35_FLASH_RADIO_TEST=$(CC35_FLASH_RADIO_TEST) -DCC35_WIFI_BOUNCE_CPU=$(CC35_WIFI_BOUNCE_CPU) \
    -DCC35_MEDIA_PRIO=$(CC35_MEDIA_PRIO) \
    -include "$(REPO_DIR)/platform/cc35xx/idle.h" \
    -mcpu=cortex-m33 -mfloat-abi=hard -mfpu=fpv5-sp-d16 \
    -DSPI_TARGET_CC35=1 -DCC35_WIFI=$(CC35_WIFI) -DCC35_INPUT_BTN_EVENTS=$(CC35_INPUT_BTN_EVENTS) -DLV_PROF=$(LV_PROF) -DLV_TRACE=$(LV_TRACE) -I"$(REPO_DIR)/common" -I"$(REPO_DIR)" -DLV_CONF_PATH=\"$(if $(OTA_LITE_LVGL),firmware/cc35xx/ota_lite/lv_conf_lite.h,config/lv_conf.h)\" \
    -DLVGL_FAST_MEM=$(LVGL_FAST_MEM) -DLVPORT_DEFAULT_MODE=\"$(LVPORT_DEFAULT_MODE)\" \
    -I"$(REPO_DIR)/third_party/lvgl" -I"$(REPO_DIR)/ui" -I"$(REPO_DIR)/assets" \
    -DCC35_HAVE_PSRAM=1 \
    -I"$(REPO_DIR)/platform/cc35xx" -I"$(BUILD_DIR)/syscfg" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/kernel/freertos" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/ti/posix/ticlang" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/third_party/freertos/include" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/third_party/freertos/portable/GCC/ARM_CM33_NTZ/non_secure" \
    $(foreach dir,$(EXTRA_INCLUDE_PATHS),-I"$(dir)") \
    $(addprefix @,$(wildcard $(BUILD_DIR)/syscfg/*.opt))
SOURCES := $(FW_DIR)/app/main_app.c \
    $(wildcard $(REPO_DIR)/assets/*.c) \
    $(wildcard $(REPO_DIR)/platform/cc35xx/*.c) \
    $(wildcard $(REPO_DIR)/ui/*.c) $(wildcard $(REPO_DIR)/common/*.c) $(LVGL_SOURCES) \
    $(if $(filter 1,$(CC35_LVGL_DEMOS)),$(wildcard $(REPO_DIR)/ui/lvdemos/*.c)) \
    $(foreach dir,$(EXTRA_SOURCE_DIRS),$(wildcard $(dir)/*.c)) \
    $(wildcard $(BUILD_DIR)/syscfg/*.c)
SOURCES := $(filter-out %/wifi.c %/wifi_files.c %/wifi_port.c %/wifi_hif.c %/wifi_xmem.c %/web.c %/asset_service.c,$(SOURCES))
SOURCES := $(filter-out %/flash_stress.c %/flash_stress_core.c,$(SOURCES))
SOURCES := $(filter-out %/hsm_i2s_test.c %/hsm_i2s_core.c,$(SOURCES))
ifneq ($(CC35_ERASE_AUDIO),2)
SOURCES := $(filter-out %/audio_erase.c,$(SOURCES))
endif
SOURCES += $(ERASE_AUDIO_XMEM)
ifeq ($(CC35_HSM_I2S_TEST),1)
CFLAGS += -DCC35_HSM_I2S_TEST=1
HSM_I2S_SDK_CFLAGS := -DENABLE_KEY_STORAGE=1 -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/third_party/mbedtls/include" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/third_party/mbedtls/ti/port"
SOURCES += $(REPO_DIR)/platform/cc35xx/hsm_i2s_test.c $(REPO_DIR)/common/hsm_i2s_core.c \
    $(BUILD_DIR)/hsm_i2s_sdk/HSMXXF3.c $(BUILD_DIR)/hsm_i2s_sdk/I2SWFF3.c
endif
# O1a: compile the shared verifier only for the Wi-Fi product proof of concept.
CC35_SIV_OTA ?= 0
ifneq ($(words $(CC35_SIV_OTA)),1)
$(error CC35_SIV_OTA must be 0 or 1)
endif
ifeq ($(filter 0 1,$(CC35_SIV_OTA)),)
$(error CC35_SIV_OTA must be 0 or 1)
endif
CC35_BENCH_TRACE ?= $(CC35_SIV_OTA)
ifneq ($(words $(CC35_BENCH_TRACE)),1)
$(error CC35_BENCH_TRACE must be 0 or 1)
endif
ifeq ($(filter 0 1,$(CC35_BENCH_TRACE)),)
$(error CC35_BENCH_TRACE must be 0 or 1)
endif
CFLAGS += -DCC35_BENCH_TRACE=$(CC35_BENCH_TRACE)
# Per-task CPU time on the SYS LOG stream (a second "SYS TASKS" line after each "SYS t=" line), so the PC
# panel's CSV log gets per-thread load at the stream rate, also during ASSET PLAY. Off by default: each line
# takes one task snapshot (scheduler suspended) and about 0.5 KB of UART time. Costs no RAM (reuses the
# SYS CPU snapshot arrays and line buffer). See docs/firmware.md, "SYS TASKS".
CC35_SYS_TASKLOG ?= $(if $(filter 16,$(CC35_FLASH_MB)),1,0)
ifneq ($(words $(CC35_SYS_TASKLOG)),1)
$(error CC35_SYS_TASKLOG must be 0 or 1)
endif
ifeq ($(filter 0 1,$(CC35_SYS_TASKLOG)),)
$(error CC35_SYS_TASKLOG must be 0 or 1)
endif
CFLAGS += -DCC35_SYS_TASKLOG=$(CC35_SYS_TASKLOG)
# Fan bring-up diagnostics (FAN DIAG, FAN PULLUP). Off by default since FS1 to keep the product
# above the 64 KiB signed-headroom floor until the 16 MB flash; FAN CHECK stays (benchrun uses it).
CC35_FAN_DIAG ?= 0
ifeq ($(filter 0 1,$(CC35_FAN_DIAG)),)
$(error CC35_FAN_DIAG must be 0 or 1)
endif
CFLAGS += -DCC35_FAN_DIAG=$(CC35_FAN_DIAG)
ifeq ($(CC35_FLASH_MB),16)
ifneq ($(CC35_SIV_OTA),1)
$(error CC35_FLASH_MB=16 requires CC35_SIV_OTA=1 (the Toolbox OTA layout is only for the installing image))
endif
endif
SIV_LINK_FLAGS := -Wl,--define=CC35_SIV_OTA=$(CC35_SIV_OTA)
ifeq ($(CC35_SIV_OTA),1)
ifneq ($(CC35_WIFI),1)
$(error CC35_SIV_OTA=1 requires CC35_WIFI=1)
endif
ifeq ($(CC35_HSM_I2S_TEST),1)
$(error CC35_SIV_OTA and CC35_HSM_I2S_TEST require separate builds)
endif
SIV_DEMO_DIR := $(REPO_DIR)/firmware/siv_demo
CFLAGS += -DCC35_SIV_OTA=1 -DSIV_HSM_CHUNK=4096u -I"$(SIV_DEMO_DIR)" -I"$(SIV_DEMO_DIR)/core" \
    -I"$(REPO_DIR)/common/ota" -I"$(REPO_DIR)/platform/cc35xx/ota"
SIV_SOURCES := $(REPO_DIR)/common/ota/siv_ota.c $(REPO_DIR)/platform/cc35xx/ota/ota_verify.c \
    $(SIV_DEMO_DIR)/siv_hsm.c $(addprefix $(SIV_DEMO_DIR)/core/,siv.c siv_container.c siv_update.c) \
    $(BUILD_DIR)/ota_sdk/AESCMACXXF3.c
SIV_CFG_ARG := -SivOta 1
SIV_PREPARE := python -B "$(FW_DIR)/prepare-siv-ota.py" "$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source" "$(BUILD_DIR)/ota_sdk"
SIV_CMAC_CFLAGS := -DENABLE_KEY_STORAGE=1
SIV_FWU_INCLUDES := ti/utils/FWU/headers ti/utils/FWU ti/drivers/xmem ti/drivers/power
ifeq ($(CC35_OTA_LITE),1)
SIV_PREPARE += --install
SIV_INSTALL_SOURCES := $(SIV_DEMO_DIR)/app/siv_fwu.c $(BUILD_DIR)/ota_sdk/psa_fwu.c $(REPO_DIR)/assets/asset_http.c
CFLAGS += -DCC35_OTA_INSTALL=1 -I"$(SIV_DEMO_DIR)/app" \
    $(foreach dir,$(SIV_FWU_INCLUDES),-I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/$(dir)")
else
SOURCES += $(SIV_SOURCES)
# O1c: the 16 MB product links the same install adapter as the lite image (adapted psa_fwu.c from
# prepare-siv-ota.py --install, and siv_fwu.c). assets/asset_http.c is already a product source.
ifeq ($(CC35_FLASH_MB),16)
SIV_PREPARE += --install
SOURCES += $(SIV_DEMO_DIR)/app/siv_fwu.c $(BUILD_DIR)/ota_sdk/psa_fwu.c
CFLAGS += -DCC35_OTA_INSTALL=1 -I"$(SIV_DEMO_DIR)/app" \
    $(foreach dir,$(SIV_FWU_INCLUDES),-I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/$(dir)")
endif
endif
else
SIV_FWU_LIB := ti/utils/FWU/lib/ticlang/FWU.a
endif
# The strip has no chip select. It must own SPI0 MOSI exclusively.
CC35_LED ?= 0
ifeq ($(CC35_LED),1)
ifneq ($(CC35_OTA_LITE)$(CC35_XFLASH)$(CC35_LCD_DMA_SDK),000)
$(error CC35_LED requires CC35_XFLASH=0, CC35_OTA_LITE=0 and CC35_LCD_DMA_SDK=0)
endif
CC35_LED_RING_TOP ?= 0
CC35_LED_RING_CW ?= 1
CFLAGS += -DCC35_LED=1 -DCC35_LED_RING_TOP=$(CC35_LED_RING_TOP) -DCC35_LED_RING_CW=$(CC35_LED_RING_CW)
else ifeq ($(CC35_LED),0)
SOURCES := $(filter-out $(REPO_DIR)/platform/cc35xx/led_%.c,$(SOURCES))
else
$(error CC35_LED must be 0 or 1)
endif
ifeq ($(CC35_XFLASH),0)
SOURCES := $(filter-out %/xflash.c %/xflash_core.c %/xflash_console.c %/asset_xflash.c %/asset_xpack.c %/asset_xstore.c %/asset_stream.c,$(SOURCES))
ifeq ($(CC35_LED),0)
SOURCES := $(filter-out %/spi0_guard.c,$(SOURCES))
endif
endif
ifeq ($(CC35_FLASH_RADIO_TEST),1)
SOURCES += $(REPO_DIR)/platform/cc35xx/flash_stress.c $(REPO_DIR)/common/flash_stress_core.c
endif
ifeq ($(CC35_WIFI),1)
SDK_NET := $(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/examples/rtos/LP_EM_CC35X1/demos/network_terminal
SOURCES += $(addprefix $(REPO_DIR)/platform/cc35xx/,wifi.c wifi_files.c wifi_port.c wifi_hif.c wifi_xmem.c web.c asset_service.c) \
    $(SDK_NET)/adaptation/osi_dpl.c \
    $(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/ti/drivers/net/wifi/wifi_platform/cc35xx/plat/hif.c
WIFI_INCLUDES := ti/drivers/net/wifi/wifi_platform/cc35xx/inc_common ti/net/wifi_stack/inc_common \
    ti/drivers/net/wifi/wifi_platform/cc35xx/plat \
    ti/drivers/net/wifi/wifi_host_driver/inc_common ti/drivers/net/wifi/wifi_host_driver/inc_adapt \
    third_party/lwip/lwip-stack/src/include third_party/lwip/ti_config/lwip-port/osi/include \
    third_party/mbedtls/include third_party/mbedtls/ti third_party/mbedtls/ti/port
CFLAGS += -DCC35XX -DMBEDTLS_CONFIG_FILE="<configs/config-hsm.h>" \
    -DMBEDTLS_PSA_CRYPTO_CONFIG_FILE="<configs/config-psa-crypto-hsm.h>" \
    $(foreach dir,$(WIFI_INCLUDES),-I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/$(dir)") \
    -I"$(SDK_NET)/adaptation" -I"$(SDK_NET)"
WIFI_LIBS := third_party/lwip/lib/ticlang/lwip.a third_party/hostap/lib/ticlang/hostap.a \
    third_party/nimble/lib/ticlang/nimble.a ti/net/wifi_stack/lib/ticlang/wifi_stack.a \
    ti/net/ble_interface/lib/ticlang/ble_interface.a \
    ti/drivers/net/wifi/wifi_host_driver/lib/ticlang/wifi_host_driver.a \
    ti/drivers/net/wifi/wifi_platform/cc35xx/lib/ticlang/wifi_platform_cc35xx.a $(SIV_FWU_LIB)
WIFI_LINK_FLAGS := -Wl,--reread_libs $(foreach lib,$(WIFI_LIBS),-Wl,-l"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/$(lib)")
endif
object_name = $(if $(findstring /third_party/lvgl/,$(1)),lvgl_$(subst /,_,$(patsubst $(REPO_DIR)/third_party/lvgl/src/%,%,$(1:.c=.obj))),$(notdir $(1:.c=.obj)))
BUILD_SOURCES := $(if $(OTA_LITE_DEFINE),$(OTA_LITE_SOURCES),$(SOURCES))
BUILD_LVGL := $(if $(OTA_LITE_DEFINE),$(OTA_LITE_LVGL),1)
OBJECTS := $(foreach source,$(BUILD_SOURCES),$(BUILD_DIR)/$(call object_name,$(source))) $(if $(OTA_LITE_DEFINE),,$(BUILD_DIR)/asset_blob.obj)

.PHONY: all configure compile link images missing-object-metadata
all: configure
	$(MAKE) -f "$(FW_DIR)/makefile" compile
ifneq ($(FW_UNSIGNED),1)
	$(MAKE) -f "$(FW_DIR)/makefile" images
endif
configure:
ifeq ($(CC35_VIDEO_XFER),host16dmem)
	@echo WARNING: host16dmem: panel shows only the first frame on board #2X, 2026-11-28, not usable
endif
	@echo CC35_XFLASH=$(CC35_XFLASH)
	@echo CC35_LED=$(CC35_LED)
	@echo CC35_DEMO=$(CC35_DEMO) CC35_LVGL_DEMOS=$(CC35_LVGL_DEMOS)
	@echo CC35_BENCH_TRACE=$(CC35_BENCH_TRACE) CC35_FAN_DIAG=$(CC35_FAN_DIAG) CC35_SYS_TASKLOG=$(CC35_SYS_TASKLOG)
	@echo CC35_LCD_DMA_SDK=$(CC35_LCD_DMA_SDK)
	@echo CC35_DMA_TRACE=$(CC35_DMA_TRACE) CC35_FLASH_RADIO_TEST=$(CC35_FLASH_RADIO_TEST) CC35_WIFI_BOUNCE_CPU=$(CC35_WIFI_BOUNCE_CPU) CC35_WIFI=$(CC35_WIFI)
ifneq ($(CC35_ERASE_AUDIO),0)
	@echo CC35_ERASE_AUDIO=$(CC35_ERASE_AUDIO) CC35_AUDIO_FRAMES=$(CC35_AUDIO_FRAMES) CC35_ERASE_AUDIO_MS=$(CC35_ERASE_AUDIO_MS)
endif
	$(if $(filter 1,$(FW_UNSIGNED)),,powershell -NoProfile -ExecutionPolicy Bypass -File "$(FW_DIR)/stage-toolbox.ps1" -Source "$(SIMPLELINK_WIFI_TOOLBOX_INSTALL_DIR)" -Destination "$(TOOLBOX_RUNTIME)")
	powershell -NoProfile -ExecutionPolicy Bypass -File "$(FW_DIR)/configure-wifi.ps1" -Wifi $(CC35_WIFI) -HsmI2s $(CC35_HSM_I2S_TEST) $(OTA_LITE_CFG) $(MB16_CFG) $(SIV_CFG_ARG)
	python -B tools/fw_build_files.py sysconfig "$(BUILD_DIR)/syscfg" "$(SYSCONFIG_TOOL)" "$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/.metadata/product.json" "$(SIMPLELINK_WIFI_TOOLBOX_INSTALL_DIR)/.metadata/product.json" "$(BUILD_DIR)/spi_screen.syscfg"
	$(SIV_PREPARE)
	$(ERASE_AUDIO_PREPARE)
ifeq ($(CC35_HSM_I2S_TEST),1)
	python -B "$(FW_DIR)/prepare-hsm-i2s.py" "$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/ti/drivers" "$(BUILD_DIR)/hsm_i2s_sdk"
endif
	$(if $(BUILD_LVGL),python -B "$(REPO_DIR)/tools/lvgl_sources.py" "$(BUILD_DIR)")

APP_SOURCE := $(FW_DIR)/app/main_app.c
ID_SOURCES := $(APP_SOURCE) $(FW_DIR)/ota_lite/ota_lite.c
HSM_BLOCKING_SOURCES := $(APP_SOURCE) $(SIV_DEMO_DIR)/siv_hsm.c
ifneq ($(filter compile link,$(MAKECMDGOALS)),)
BUILD_ID_FLAG := -DCC35_BUILD_ID=\"$(GIT_SHA)\"
APP_EPOCH := $(BUILD_EPOCH)
endif
source_cflags = $(if $(filter $(1),$(ID_SOURCES)),$(BUILD_ID_FLAG))$(call console_cflags,$(1)) \
    $(if $(filter main_app.c audio_i2s.c audio_erase.c av_player.c ota_verify.c flash_stress.c sys_stats.c XMEMWFF3.c,$(notdir $(1))),$(ERASE_AUDIO_CFLAGS)) \
    $(if $(filter $(1),$(APP_SOURCE)),-DCC35_VIDEO_PREFETCH_NAME=$(CC35_VIDEO_PREFETCH) -DCC35_VIDEO_XFER_NAME=$(CC35_VIDEO_XFER)) \
    $(if $(filter main_app.c asset_player.c av_player.c asset_playback.c video_profile.c st7789.c,$(notdir $(1))),-DCC35_VIDEO_PROFILE=$(CC35_VIDEO_PROFILE)) \
    $(if $(filter main_app.c asset_player.c av_player.c asset_playback.c video_prefetch.c video_profile.c,$(notdir $(1))),-DCC35_VIDEO_PREFETCH=$(VIDEO_PREFETCH)) \
    $(if $(filter main_app.c asset_player.c av_player.c asset_playback.c video_profile.c st7789.c,$(notdir $(1))),-DCC35_VIDEO_XFER=$(VIDEO_XFER)) \
    $(if $(filter main_app.c asset_pack.c asset_lz4.c,$(notdir $(1))),-DCC35_LZ4_FAST=$(CC35_LZ4_FAST)) \
    $(if $(filter $(1),$(HSM_BLOCKING_SOURCES)),-DCC35_HSM_BLOCKING=$(CC35_HSM_BLOCKING)) \
    $(if $(filter HSMXXF3.c hsm_i2s_test.c ti_drivers_config.c,$(notdir $(1))),$(HSM_I2S_SDK_CFLAGS)) \
    $(if $(filter $(BUILD_DIR)/ota_sdk/AESCMACXXF3.c,$(1)),$(SIV_CMAC_CFLAGS)) \
    $(if $(findstring /third_party/lvgl/,$(1)),-w $(LVGL_OPT)) \
    $(if $(and $(filter 1,$(CC35_LZ4_FAST)),$(filter %/libs/lz4/lz4.c,$(1))),-O2) \
    $(if $(filter %/asset_lz4.c,$(1)),-munaligned-access) \
    $(if $(filter hif.c,$(notdir $(1))),-Wno-unknown-pragmas -DXMEMWFF3_read=wifi_xmem_read -DXMEMWFF3_write=wifi_xmem_write -DHIFRead=wifi_hif_read -DHIFWrite=wifi_hif_write) \
    $(if $(filter ti_drivers_config.c,$(notdir $(1))),-fno-common)
# main_app reports a reproducible source timestamp alongside its commit ID.
# Keep both definitions out of unrelated translation units.
c_command = $(if $(filter $(1),$(APP_SOURCE)),set "SOURCE_DATE_EPOCH=$(APP_EPOCH)" && )$(CC) $(CFLAGS) $(call source_cflags,$(1)) -MMD -MP -MF "$(2).d" -MQ "$(2)" -c "$(1)" -o "$(2)"
asset_command = $(CC) -mcpu=cortex-m33 -c "$(BUILD_DIR)/asset_blob.s" -o "$(BUILD_DIR)/asset_blob.obj"

# The 4 MB product's console uses fixed-point fields with LV_PROF off. Keep
# unused float conversions out of that image to preserve signed slot headroom.
ifeq ($(CC35_FLASH_MB),4)
ifeq ($(filter 1,$(CC35_OTA_LITE) $(CC35_SIV_OTA) $(CC35_LVGL_DEMOS) $(LV_PROF)),)
PRINTF_LINK := -Wl,--symbol_map=__TI_printfi=__TI_printfi_nofloat
endif
endif
LINK_CMD = $(CC) -mcpu=cortex-m33 -mfloat-abi=hard -mfpu=fpv5-sp-d16 -Wl,-u,_c_int00 $(filter-out $(BUILD_DIR)/lvgl_%,$(OBJECTS)) $(if $(BUILD_LVGL),"$(BUILD_DIR)/lvgl_link.cmd") \
    -L"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source" -L"$(BUILD_DIR)/syscfg" \
    $(WIFI_LINK_FLAGS) "$(BUILD_DIR)/syscfg/ti_utils_build_linker.cmd.genlibs" -Wl,--define=CC35_WIFI=$(CC35_WIFI) -Wl,--define=CC35_XFLASH=$(CC35_XFLASH) -Wl,--define=CC35_DMA_TRACE=$(CC35_DMA_TRACE) -Wl,--define=CC35_HSM_I2S_TEST=$(CC35_HSM_I2S_TEST) $(OTA_LITE_LINK) $(MB16_LINK) $(SIV_LINK_FLAGS) "$(FW_DIR)/cc35xx_freertos.cmd" \
    $(PRINTF_LINK) -Wl,-m,"$(BUILD_DIR)/spi_screen.map" -Wl,--rom_model -Wl,--warn_sections \
    -L"$(TICLANG_ARMCOMPILER)/lib" -llibc.a -o "$(BUILD_DIR)/spi_screen.out"

define newline


endef
empty :=
space := $(empty) $(empty)
compile:
	$(if $(filter-out $(words $(sort $(OBJECTS))),$(words $(OBJECTS))),$(error Duplicate firmware object name))
	$(file >$(BUILD_DIR)/commands.tmp,link.flags|$(OBJECTS) | $(LINK_CMD)$(newline)$(if $(OTA_LITE_DEFINE),,asset_blob.obj.flags|$(asset_command)$(newline))$(foreach source,$(BUILD_SOURCES),$(call object_name,$(source)).flags|$(call c_command,$(source),$(BUILD_DIR)/$(call object_name,$(source)))$(newline)))
	$(file >$(BUILD_DIR)/objects.txt,$(subst $(space),$(newline),$(strip $(OBJECTS))))
	python -B tools/fw_build_files.py compile "$(BUILD_DIR)" "$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)" "$(TICLANG_ARMCOMPILER)"
	$(if $(OTA_LITE_DEFINE),,python -B tools/embed_assets.py "$(ASSET_PACK)" "$(BUILD_DIR)/asset_blob.s")
	$(MAKE) -j$(FW_MAKE_JOBS) -Otarget --no-print-directory -f "$(FW_DIR)/makefile" link

ifeq ($(MAKECMDGOALS),link)
escape_make = $(subst $(space),\ ,$(1))
win_path = $(subst /,\,$(1))
COMPILER_INPUTS := $(call escape_make,$(CC_EXE)) $(wildcard $(BUILD_DIR)/syscfg/*.opt)
# The source manifest includes template files that never include lv_conf.h.
# Keep the entire LVGL set tied to the configuration selected for this link.
LVGL_CONFIG_INPUTS := config/lv_conf.h $(if $(OTA_LITE_LVGL),$(FW_DIR)/ota_lite/lv_conf_lite.h)
LINK_COMMAND_FILES := $(FW_DIR)/cc35xx_freertos.cmd $(BUILD_DIR)/syscfg/ti_build_linker.cmd.toolbox \
    $(BUILD_DIR)/syscfg/ti_utils_build_linker.cmd.genlibs $(if $(BUILD_LVGL),$(BUILD_DIR)/lvgl_link.cmd)
WIFI_LIB_INPUTS := $(foreach lib,$(WIFI_LIBS),$(call escape_make,$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/$(lib)))
include $(BUILD_DIR)/link-inputs.mk

asset_obj := $(BUILD_DIR)/asset_blob.obj
$(asset_obj): $(BUILD_DIR)/asset_blob.s $(asset_obj).flags $(call escape_make,$(ASSET_PACK)) $(call escape_make,$(CC_EXE)) $(if $(wildcard $(asset_obj).diag),,missing-object-metadata)
	@echo Compiling asset_blob.s
	@$(asset_command) > "$@.diag" 2>&1 || (type "$(call win_path,$@.diag)" & if exist "$(call win_path,$@)" del /q "$(call win_path,$@)" & exit /b 1)
	@type "$(call win_path,$@.diag)"

define C_RULE
$(2): $(1) $(2).flags $(COMPILER_INPUTS) $(if $(findstring /third_party/lvgl/,$(1)),$(LVGL_CONFIG_INPUTS)) $(if $(and $(wildcard $(2).d),$(wildcard $(2).diag)),,missing-object-metadata)
	@echo Compiling $(notdir $(1))
	@$(call c_command,$(1),$(2)) > "$$@.diag" 2>&1 || (type "$(call win_path,$(2).diag)" & if exist "$(call win_path,$(2))" del /q "$(call win_path,$(2))" & exit /b 1)
	@type "$(call win_path,$(2).diag)"
endef
$(foreach source,$(BUILD_SOURCES),$(eval $(call C_RULE,$(source),$(BUILD_DIR)/$(call object_name,$(source)))))
-include $(addsuffix .d,$(filter-out $(asset_obj),$(OBJECTS)))

link: $(BUILD_DIR)/spi_screen.out $(BUILD_DIR)/spi_screen.map
$(BUILD_DIR)/spi_screen.out $(BUILD_DIR)/spi_screen.map &: $(OBJECTS) $(BUILD_DIR)/link.flags $(BUILD_DIR)/link-inputs.mk $(LINK_COMMAND_FILES) $(LINK_INPUTS) $(WIFI_LIB_INPUTS) $(call escape_make,$(CC_EXE))
	$(LINK_CMD)
endif

images:
	$(MAKE) -j1 -f "$(TOOLBOX_RUNTIME)/scripts/makefile" "$(BUILD_DIR)/toolbox/tool_settings.json" \
        SDK_DIR="$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)" SYSCONFIG_ARTIFACT="$(BUILD_DIR)/syscfg" \
        BUILD_DIR="$(BUILD_DIR)" BUILD_ARTIFACT="$(BUILD_DIR)/spi_screen.out" TOOLBOX_DIR="$(TOOLBOX_RUNTIME)" TOOLBOX_CMD="$(TOOLBOX_CMD)"
	python -B tools/toolbox_settings.py "$(BUILD_DIR)/toolbox/tool_settings.json"
