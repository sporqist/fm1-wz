# SPDX-License-Identifier: GPL-3.0-only
PYTHON ?= python3
WZ_DEPS ?= $(CURDIR)/build/wz-deps
export WZ_DEPS
export JIELI_TOOLCHAIN ?= $(WZ_DEPS)/jieli-linux-toolchains-20260730.1
export AC79_SDK ?= $(WZ_DEPS)/package
export AC79_BT_SDK ?= $(WZ_DEPS)/radio-export
export CC
export WZ_CCACHE ?= $(shell command -v ccache)

.PHONY: check headers audio sessions headphones replica split loader bootstrap release compare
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
# The release build is the open pi32v2 LLVM (BUILDING.md, docs/experiments/llvm.md): `make wifi`. The update loader
# stays the pinned JieLi-built ota.bin (tools/frozen_base.txt), made by `make loader`. `make wifi-vendor` is the
# vendor-compiler fallback: the same sources and gates, JieLi's installer.
loader:
	$(PYTHON) tools/build.py --loader
release: bootstrap check
	$(MAKE) wifi
compare: audio
	$(PYTHON) tools/wz_dsp_compare.py

.PHONY: wifi wifi-vendor wifi-test store
wifi-test: headers
	$(PYTHON) tests/wifi/pair.py
	$(PYTHON) tests/wifi/save.py
	$(PYTHON) tests/wifi/guided.py
	$(PYTHON) tests/wifi/hp_pairing.py
	$(PYTHON) tests/wifi/rawlink.py
	$(PYTHON) tests/wifi/txpath.py
	$(PYTHON) tests/wifi/relink.py
	$(PYTHON) tests/wifi/linkdiag_test.py
	$(PYTHON) tests/fm1_crash_test.py
	$(PYTHON) tests/ed_diag_test.py
	$(PYTHON) tests/vec_diag_test.py
	$(PYTHON) tests/wifi/remote_test.py
	$(PYTHON) tests/wz_leave_sync.py
	$(PYTHON) tests/wz_play_loss.py
	$(PYTHON) tests/wz_guest_follow.py
	$(PYTHON) tests/wz_session_modes.py
	$(PYTHON) tests/wz_fullctl_test.py
	$(PYTHON) tests/wz_arp_session_test.py
	$(PYTHON) tests/wz_soak.py
	WZ_WIFI_DEFS=-DWZ_WIFI_IP=1 $(PYTHON) tests/wifi/pair.py
	WZ_WIFI_DEFS=-DWZ_WIFI_IP=1 $(PYTHON) tests/wifi/guided.py
wifi: wifi-test loader
	$(PYTHON) tools/llvm_tc.py fetch
	$(PYTHON) tools/build.py --toolchain llvm
	$(PYTHON) tools/wz_regions.py build/headphone-session-wz1.0-rc1-llvm
store:                                       # the last wifi build, named, with its ELF / map, into $WZ_PKG_DIR
	$(PYTHON) tools/wz_store.py
wifi-vendor: wifi-test
	$(PYTHON) tools/build_headphone.py --standalone --package
	$(PYTHON) tools/wz_space.py build/headphone-session-wz1.0-rc1

.PHONY: demo wifi-relink
demo:
	$(PYTHON) tools/build_firmware_room.py --fetch
wifi-relink:
	$(PYTHON) tools/wz_wifi_relink.py
