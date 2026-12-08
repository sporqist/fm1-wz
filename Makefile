# SPDX-License-Identifier: GPL-3.0-only
PYTHON ?= python3
WZ_DEPS ?= $(CURDIR)/build/wz-deps
export WZ_DEPS
export JIELI_TOOLCHAIN ?= $(WZ_DEPS)/jieli-linux-toolchains-20260730.1
export AC79_SDK ?= $(WZ_DEPS)/package
export AC79_BT_SDK ?= $(WZ_DEPS)/radio-export
export CC
export WZ_CCACHE ?= $(shell command -v ccache)

.PHONY: check headers audio sessions headphones replica split firmware firmware-vendor loader bootstrap release compare
check: audio sessions headphones replica split
.PHONY: sanitize
sanitize: headers
	$(PYTHON) tools/build_headphone.py --host-only --sanitize
headers:
	$(PYTHON) tools/build.py --gen-only
audio: headers
	$(PYTHON) tools/build_headphone.py --host-only
sessions: headers
	$(PYTHON) tests/session_pair.py --headphone-pair
headphones:
	$(PYTHON) tests/headphone_pair.py
replica: headers
	$(PYTHON) tests/session_replica_test.py
split: headers
	$(PYTHON) tests/session_split_test.py
bootstrap:
	sh tools/wz_bootstrap.sh
# The release build is the open pi32v2 LLVM (BUILDING.md, docs/experiments/llvm.md). The update loader stays the
# pinned JieLi-built ota.bin (tools/frozen_base.txt), made by `make loader`. `make firmware-vendor` and
# `make wifi-vendor` are the vendor-compiler fallback: the same sources and gates, JieLi's installer.
loader:
	$(PYTHON) tools/build.py --loader
firmware: loader
	$(PYTHON) tools/llvm_tc.py fetch
	$(PYTHON) tools/build.py --toolchain llvm
	$(PYTHON) tools/wz_regions.py build/headphone-session-wz26-llvm
firmware-vendor:
	FELUCCA_BLE=1 DRUM_PACKAGE=1 DRUM_SITE=0 $(PYTHON) tools/build.py
	$(PYTHON) tools/build_headphone.py --package
	$(PYTHON) tools/wz_space.py build/headphone-session-wz26
release: bootstrap check
	$(MAKE) firmware wifi
compare: audio
	$(PYTHON) tools/wz_dsp_compare.py

.PHONY: candidate
CODEC_OPT ?= Os
candidate:
	$(PYTHON) tools/build_headphone.py --standalone --codec-opt "$(CODEC_OPT)" --package

.PHONY: wifi wifi-vendor wifi-test
wifi-test: headers
	$(PYTHON) tests/wifi/pair.py
	$(PYTHON) tests/wifi/save.py
	$(PYTHON) tests/wifi/guided.py
	$(PYTHON) tests/wifi/rawlink.py
	$(PYTHON) tests/wifi/txpath.py
	$(PYTHON) tests/wifi/relink.py
	$(PYTHON) tests/wifi/linkdiag_test.py
	$(PYTHON) tests/wifi/remote_test.py
	$(PYTHON) tests/wz_leave_sync.py
	$(PYTHON) tests/wz_play_loss.py
	$(PYTHON) tests/wz_guest_follow.py
	WZ_WIFI_DEFS=-DWZ_WIFI_IP=1 $(PYTHON) tests/wifi/pair.py
	WZ_WIFI_DEFS=-DWZ_WIFI_IP=1 $(PYTHON) tests/wifi/guided.py
wifi: wifi-test loader
	$(PYTHON) tools/llvm_tc.py fetch
	$(PYTHON) tools/build.py --toolchain llvm --wifi
	$(PYTHON) tools/wz_regions.py build/headphone-session-wz1.0-rc1-llvm
wifi-vendor: wifi-test
	$(PYTHON) tools/build_headphone.py --standalone --wifi --package
	$(PYTHON) tools/wz_space.py build/headphone-session-wz1.0-rc1

.PHONY: demo wifi-relink
demo:
	$(PYTHON) tools/build_firmware_room.py --fetch
wifi-relink:
	$(PYTHON) tools/wz_wifi_relink.py
