# FM-Link timer wrap and packet order

**The worst simulated phase error fell from 89.48 seconds to 1.007 ms** in a deliberately difficult starting configuration. This measures sequencer position in software. The Stage 1 output-skew target still needs a recording of both physical outputs on a common timebase.

## Failure and repair

The two 24 MHz timers start independently. A difference near half their range can place the two directional delay measurements on opposite sides of the signed integer boundary. Taking their ordinary signed average then loses half a counter cycle. FM-Link now compares nearby samples, finds their midpoint and smooths the estimate using modular differences. The filter still requires eight independent samples in each direction. Duplicate and reordered PONG and TIME packets no longer create a false lock.

An older PLAY could also overwrite a newer STOP, tempo, shared song flag and track layout. The guest now compares eight-bit STATE sequence numbers across wrap, accepts advances of 1 through 127 and ignores duplicates and older updates. After two seconds without an accepted STATE it can establish a new baseline, even if HELLO continued. This assumes fewer than 128 outstanding updates and a bounded packet lifetime. A replay after a long silence cannot be distinguished from a sender reset by this wire format. Host and guest reuse mutually exclusive timestamp storage. Packet formats and local audio rendering are unchanged.

## Reproduction

Use a Linux checkout with GCC, Python and the normal generation dependencies. The first two tests compile the firmware source directly. For the pre-fix run copy just the two new test files onto `bb5acf4`.

```sh
set -e
python3 tools/build.py --gen-only
gcc -O2 -fsanitize=undefined -fno-sanitize-recover=all tests/wz_clock_test.c -o build/clk
build/clk
gcc -O2 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src tests/wz_clock_glue.c -lm -o build/glue
build/glue
gcc -O2 tests/fmlink_test.c -o build/upclk
build/upclk
gcc -O2 -DFELUCCA_BLE=1 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src -Itests tests/bt_fml_test.c -lm -o build/upglue
build/upglue
python3 tests/wz_pair.py --json build/clock-pair.json
sha256sum build/clock-pair.json
```

The [clock test](../../tests/wz_clock_test.c) runs the existing Time Sync simulator at 120 BPM with 32-frame blocks. The counters start half a cycle apart plus or minus 4 ms. Opposite crystal errors drive them across the signed offset boundary during a five-second outage. The link uses 15 ms connection events, up to 1.5 ms arrival jitter and 5% seeded packet loss outside a protected 300 ms PLAY window. The bare simulator lacks the panel's repeated PLAY announcements. Sampling starts after this window and compares beat positions every 10 ms. Both counters wrap during each run.

| Host minus guest | Before fix, worst | First 70 s | 5 s outage | Next 110 s |
| --- | ---: | ---: | ---: | ---: |
| +55 ppm | 89,480.705 ms | 1.007 ms | 0.412 ms | 0.603 ms |
| −55 ppm | 89,477.547 ms | 0.946 ms | 0.687 ms | 0.854 ms |

Both simulated players kept running through the outage after the fix. The separate [panel test](../../tests/wz_clock_glue.c) reproduced a stale update overwriting a local pending tempo edit on the old build. It passed with the fix, as did the original FM-Link suites. The [shared-project and dual-SBC simulation](pair.md) exercises a different reconnect path, including a quiet guest waiting for a verified position and the next bar. Its JSON SHA-256 remained `e76ee2104e61d0d0750a45946b674414c56953afb6c5ff9ece8d52886bb39f4e`.

Both standalone PI32V2 packages built in isolation from the same patched tree. The Bluetooth image used 581,420 bytes and 93,180 bytes of static RAM. The Wi-Fi image used 536,812 bytes and 89,636 bytes of static RAM. The build checked all 65 update-reference functions, boot and loader paths. Neither package was flashed.
