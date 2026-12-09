#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Simulated FM-1s use the real panel, NOR, sequencer and transport handlers.
set -eu
cd "$(dirname "$0")/.."
export CC="${CC:-cc}" PYTHONUNBUFFERED=1
python3 -c 'import sys; sys.exit(0 if __debug__ else "Enable test assertions")'
python3 -B tests/wz_soak_test.py
python3 -B tests/wz_skew_test.py
python3 tools/build.py --gen-only
mkdir -p build/host
for t in wz_master_test wz_panel_test wz_phones_panel wz_mixer_test wz_timeline_test wz_projects_audio wz_editor_test; do
    "$CC" -O1 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src -Ifirmware/hal \
        "tests/$t.c" -lm -o "build/host/$t"
    "build/host/$t"
done
"$CC" -O2 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src -Ifirmware/hal \
    tests/wz_frames.c -lm -o build/host/wz_frames
build/host/wz_frames
build/host/wz_frames --check dim
for wifi in 0 1; do
    for t in wz_session_midi wz_sample_dependencies; do
        "$CC" -O1 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src -Ifirmware/hal \
            -DWZ_WIFI_SESSION="$wifi" "tests/$t.c" -lm -o "build/host/$t-$wifi"
        "build/host/$t-$wifi"
    done
done
for t in wz_recovery_test wz_overview_test wz_projects_test wz_handover_test wz_state_test wz_concurrent_test wz_live wz_fullctl_test wz_arp_session_test wz_bulk wz_sound wifi/save wifi/pair wifi/guided wifi/hp_pairing wifi/rawlink; do
    python3 -B "tests/$t.py"
done
# The WPA2 and IPv4/UDP transport stays buildable for an IP edition.
for t in wifi/pair wifi/guided; do
    WZ_WIFI_DEFS=-DWZ_WIFI_IP=1 python3 -B "tests/$t.py"
done
