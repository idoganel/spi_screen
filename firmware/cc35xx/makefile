# Adapted from doom_cc35; all generated tools/artifacts stay in this worktree.
SHELL := cmd.exe
.DEFAULT_GOAL := all
.NOTPARALLEL:
FW_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_DIR := $(abspath $(FW_DIR)/../..)
include $(FW_DIR)/paths.mk
override BUILD_DIR := $(REPO_DIR)/build/fw
TOOLBOX_RUNTIME := $(BUILD_DIR)/toolbox-runtime
CC := "$(TICLANG_ARMCOMPILER)/bin/tiarmclang.exe"
# F1 deliberately supports only the proven board #2X image configuration.
override CC35_HAVE_PSRAM := 1
override CC35_FLASH := IS25WJ032F
UART_BAUD := 115200
EXTRA_SOURCE_DIRS ?=
EXTRA_INCLUDE_PATHS ?=
GIT_SHA := $(shell git -C "$(REPO_DIR)" rev-parse --short HEAD 2>NUL)
export TEMP := $(BUILD_DIR)/temp
export TMP := $(BUILD_DIR)/temp
export PYTHONDONTWRITEBYTECODE := 1
export CCS_HOST_OS := win32
SYSCFG_CMD = "$(SYSCONFIG_TOOL)" --compiler ticlang --product "$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/.metadata/product.json" --product "$(SIMPLELINK_WIFI_TOOLBOX_INSTALL_DIR)/.metadata/product.json"
CFLAGS := -std=c11 -Oz -gdwarf-3 -Wall -DDeviceFamily_CC35XX \
    -mcpu=cortex-m33 -mfloat-abi=hard -mfpu=fpv5-sp-d16 \
    -DSPI_TARGET_CC35=1 -DLV_CONF_PATH=\"$(REPO_DIR)/config/lv_conf.h\" \
    -DCC35_BUILD_ID=\"$(GIT_SHA)\" -DCC35_HAVE_PSRAM=1 \
    -I"$(REPO_DIR)/platform/cc35xx" -I"$(BUILD_DIR)/syscfg" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/kernel/freertos" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/ti/posix/ticlang" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/third_party/freertos/include" \
    -I"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source/third_party/freertos/portable/GCC/ARM_CM33_NTZ/non_secure" \
    $(foreach dir,$(EXTRA_INCLUDE_PATHS),-I"$(dir)") \
    $(addprefix @,$(wildcard $(BUILD_DIR)/syscfg/*.opt))
SOURCES := $(FW_DIR)/app/main_app.c \
    $(wildcard $(REPO_DIR)/platform/cc35xx/*.c) \
    $(foreach dir,$(EXTRA_SOURCE_DIRS),$(wildcard $(dir)/*.c)) \
    $(wildcard $(BUILD_DIR)/syscfg/*.c)
OBJECTS := $(foreach source,$(SOURCES),$(BUILD_DIR)/$(notdir $(source:.c=.obj)))

.PHONY: all configure compile images FORCE
all: configure
	$(MAKE) -C "$(BUILD_DIR)" -f "$(FW_DIR)/makefile" compile
	$(MAKE) -C "$(BUILD_DIR)" -f "$(FW_DIR)/makefile" images
configure:
	powershell -NoProfile -ExecutionPolicy Bypass -File "$(FW_DIR)/stage-toolbox.ps1" -Source "$(SIMPLELINK_WIFI_TOOLBOX_INSTALL_DIR)" -Destination "$(TOOLBOX_RUNTIME)"
	$(SYSCFG_CMD) --output "$(BUILD_DIR)/syscfg" "$(FW_DIR)/spi_screen.syscfg"
define C_RULE
$(BUILD_DIR)/$(notdir $(1:.c=.obj)): $(1) FORCE
	$(CC) $(CFLAGS) $(if $(filter ti_drivers_config.c,$(notdir $(1))),-fno-common,) -c "$$<" -o "$$@"
endef
$(foreach source,$(SOURCES),$(eval $(call C_RULE,$(source))))
compile: $(OBJECTS)
	$(CC) -mcpu=cortex-m33 -mfloat-abi=hard -mfpu=fpv5-sp-d16 -Wl,-u,_c_int00 $(OBJECTS) \
        -L"$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)/source" -L"$(BUILD_DIR)/syscfg" \
        "$(BUILD_DIR)/syscfg/ti_utils_build_linker.cmd.genlibs" "$(FW_DIR)/cc35xx_freertos.cmd" \
        -Wl,-m,"$(BUILD_DIR)/spi_screen.map" -Wl,--rom_model -Wl,--warn_sections \
        -L"$(TICLANG_ARMCOMPILER)/lib" -llibc.a -o "$(BUILD_DIR)/spi_screen.out"
images:
	$(MAKE) -f "$(TOOLBOX_RUNTIME)/scripts/makefile" "$(BUILD_DIR)/toolbox/tool_settings.json" \
        SDK_DIR="$(SIMPLELINK_WIFI_SDK_INSTALL_DIR)" SYSCONFIG_ARTIFACT="$(BUILD_DIR)/syscfg" \
        BUILD_DIR="$(BUILD_DIR)" BUILD_ARTIFACT="$(BUILD_DIR)/spi_screen.out" TOOLBOX_DIR="$(TOOLBOX_RUNTIME)"
