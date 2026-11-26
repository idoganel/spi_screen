SHELL := cmd.exe
.DEFAULT_GOAL := all
.NOTPARALLEL:
SIV_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
REPO_DIR := $(abspath $(SIV_DIR)/../..)
include $(REPO_DIR)/firmware/cc35xx/paths.mk
VERSION ?= 1.0.0.0
BUILD_DIR := $(REPO_DIR)/build/siv/$(VERSION)
TOOLBOX_RUNTIME := $(REPO_DIR)/build/fw/toolbox-runtime
SDK := $(SIMPLELINK_WIFI_SDK_INSTALL_DIR)
SDK_SRC := $(SDK)/source
CFG := $(BUILD_DIR)/syscfg
CC := "$(TICLANG_ARMCOMPILER)/bin/tiarmclang.exe"
BUILD_ID := $(shell git -C "$(REPO_DIR)" rev-parse --short HEAD 2>NUL)
export TEMP := $(BUILD_DIR)/temp
export TMP := $(BUILD_DIR)/temp
export PYTHONDONTWRITEBYTECODE := 1
export CCS_HOST_OS := win32
ARCH := -mcpu=cortex-m33 -mfloat-abi=hard -mfpu=fpv5-sp-d16
WIFI := ti/drivers/net/wifi/wifi_platform/cc35xx
OTA_INCLUDES := ti/utils/FWU/headers ti/utils/FWU ti/drivers/xmem ti/drivers/power ti/drivers/xmem/flash \
    $(WIFI)/plat $(WIFI)/inc_common ti/drivers/net/wifi/wifi_host_driver/inc_adapt \
    ti/drivers/net/wifi/wifi_host_driver/inc_common
CFLAGS := $(ARCH) -std=c11 -Oz -gdwarf-3 -Wall -DDeviceFamily_CC35XX -DCC35XX \
    -DSIV_VERSION=\"$(VERSION)\" -DSIV_BUILD_ID=\"$(BUILD_ID)\" \
    -I"$(SIV_DIR)" -I"$(SIV_DIR)/core" -I"$(CFG)" -isystem "$(SDK_SRC)" \
    -I"$(SDK)/kernel/freertos" -I"$(SDK_SRC)/ti/posix/ticlang" \
    -I"$(SDK_SRC)/third_party/freertos/include" \
    -I"$(SDK_SRC)/third_party/freertos/portable/GCC/ARM_CM33_NTZ/non_secure" \
    $(foreach dir,$(OTA_INCLUDES),-I"$(SDK_SRC)/$(dir)") \
    $(addprefix @,$(wildcard $(CFG)/*.opt)) $(SIV_DEBUG_CFLAGS)
SOURCES := $(wildcard $(SIV_DIR)/app/*.c $(SIV_DIR)/core/*.c $(SIV_DIR)/*.c $(CFG)/*.c) \
    $(BUILD_DIR)/sdk/psa_fwu.c $(BUILD_DIR)/sdk/AESCMACXXF3.c $(SDK_SRC)/$(WIFI)/plat/otfde_driver.c
OBJECTS := $(addprefix $(BUILD_DIR)/,$(notdir $(SOURCES:.c=.obj)))

.PHONY: all configure compile images FORCE
all: configure
	$(MAKE) -f "$(SIV_DIR)/makefile" compile
	$(MAKE) -f "$(SIV_DIR)/makefile" images

configure:
	python -B "$(SIV_DIR)/prepare_build.py" "$(SIV_DIR)" "$(BUILD_DIR)" "$(VERSION)" "$(SDK_SRC)"
	"$(SYSCONFIG_TOOL)" --compiler ticlang --product "$(SDK)/.metadata/product.json" --product "$(SIMPLELINK_WIFI_TOOLBOX_INSTALL_DIR)/.metadata/product.json" --output "$(CFG)" "$(BUILD_DIR)/siv_demo.syscfg"

define C_RULE
$(BUILD_DIR)/$(notdir $(1:.c=.obj)): $(1) FORCE
	@echo Compiling $(notdir $(1))
	@$(CC) $(CFLAGS) $(if $(filter $(SIV_DIR)/%,$(1)),-Werror -Wextra,) $(if $(filter ti_drivers_config.c,$(notdir $(1))),-fno-common,) -c "$$<" -o "$$@"
endef
$(foreach source,$(SOURCES),$(eval $(call C_RULE,$(source))))

compile: $(OBJECTS)
	$(CC) $(ARCH) -Wl,-u,_c_int00 $(OBJECTS) -L"$(SDK_SRC)" -L"$(CFG)" \
        "$(CFG)/ti_utils_build_linker.cmd.genlibs" "$(SIV_DIR)/siv_demo.cmd" \
        -Wl,-m,"$(BUILD_DIR)/siv_demo.map" -Wl,--rom_model -Wl,--warn_sections -llibc.a -o "$(BUILD_DIR)/siv_demo.out"

images:
	$(MAKE) -f "$(TOOLBOX_RUNTIME)/scripts/makefile" "$(BUILD_DIR)/toolbox/tool_settings.json" \
        SDK_DIR="$(SDK)" SYSCONFIG_ARTIFACT="$(CFG)" BUILD_DIR="$(BUILD_DIR)" \
        BUILD_ARTIFACT="$(BUILD_DIR)/siv_demo.out" TOOLBOX_DIR="$(TOOLBOX_RUNTIME)"
