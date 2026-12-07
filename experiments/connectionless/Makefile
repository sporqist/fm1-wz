# SPDX-License-Identifier: GPL-3.0-only
ROOT := ../..
BUILD ?= $(ROOT)/build/connectionless
WZ_DEPS ?= $(abspath $(ROOT)/build/wz-deps)
JIELI_TOOLCHAIN ?= $(WZ_DEPS)/jieli-linux-toolchains-20260730.1
AC79_SDK ?= $(WZ_DEPS)/package
BSP := $(ROOT)/firmware/third_party/fm1_wifi
HEADERS := $(BSP)/fm1_wifi.h $(BSP)/fm1_wifi_wlc.h $(BSP)/fm1_time.h $(BSP)/fm1_cc.h

.PHONY: check target
check: $(BUILD)/test
	$(BUILD)/test

target: $(BUILD)/radio.o

$(BUILD):
	mkdir -p "$@"

$(BUILD)/radio.o: radio.c radio.h $(HEADERS) | $(BUILD)
	"$(JIELI_TOOLCHAIN)/pi32v2/bin/clang" -target pi32v2 -mcpu=r3 -Oz -mllvm -pi32v2-large-program=true -I"$(AC79_SDK)/include_lib/newlib/include" -I"$(BSP)" -c $< -o "$@"

$(BUILD)/test: test.c radio.c radio.h $(HEADERS) $(ROOT)/tests/wifi/fake_mac.h | $(BUILD)
	$(CC) -std=c11 -O2 -fsanitize=undefined -I"$(ROOT)/tests/wifi" -I"$(BSP)" $< -o "$@"
