#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Host-only checks. No target compiler, SDK, USB device or project dump needed.
set -eu
cd "$(dirname "$0")/.."
export CC="${CC:-cc}"
export PYTHONUNBUFFERED=1
python3 -c 'import PIL, sys; print(sys.version, "Pillow", PIL.__version__); sys.exit(0 if __debug__ else "Enable Python assertions")'
"$CC" --version
python3 tools/build.py --gen-only
mkdir -p build/host
"$CC" -O2 -fsanitize=undefined -fno-sanitize-recover=all tests/wz_clock_test.c -o build/host/clock
build/host/clock
"$CC" -O2 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src tests/wz_clock_glue.c -lm -o build/host/clock-glue
build/host/clock-glue
"$CC" -O2 -fsanitize=integer-divide-by-zero -fno-sanitize-recover=all \
    -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src \
    tests/usb8_test.c tests/usb8_ref.c -lm -o build/host/usb8
build/host/usb8
python3 tools/build_headphone.py --host-only
out=$(PYTHONPATH=tools python3 -c 'import build_headphone; print(build_headphone.OUT)')
# Golden from WZ26 at 14d2468 with GCC 14 and Clang 19. Review changes by listening
# and decoding the capture before updating the reference for a new sound engine.
echo "fc05a5415661b483311f4d3e12159dd52a05f0c090f29f4e9874ef1ef01440c6  $out/mix.sbc" | sha256sum -c -
if [ "${SANITIZE:-0}" = 1 ]; then
    codec=firmware/third_party/libsbc
    "$CC" -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
        -fno-sanitize-recover=all -Wno-int-to-pointer-cast \
        -DFELUCCA_HEADPHONE_AUDIO=1 -DFELUCCA_COMPACT_DIAGNOSTICS=1 \
        -I"$out" -Ibuild/gen -Ifirmware/src -I"$codec/include" tests/audio_isr_test.c \
        firmware/src/ble/headphone_audio.c "$codec/src/sbc.c" "$codec/src/bits.c" \
        -lm -o "$out/sanitized-audio"
    HEADPHONE_SBC_CAPTURE="$out/sanitized.sbc" "$out/sanitized-audio"
    cmp "$out/mix.sbc" "$out/sanitized.sbc"
fi
python3 tests/session_replica_test.py
python3 tests/session_split_test.py
