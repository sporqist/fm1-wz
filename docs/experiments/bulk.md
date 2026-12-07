# Stage 1 project transfer over Wi-Fi

The paired simulation with Split handover now meets the cached-project join and
revalidation targets in [Stage 1](../WZ-STAGE-1.md). Hardware timing, radio
contention, stack high-water marks and listening checks remain open.

## Wire compatibility and bounds

The guest proposes `0x32575052` in the unused QUERY offset. Only an INFO
with bit 7 of the cue byte set enables bulk replies for this part. GET still
carries a 32-bit offset. An older host ignores the proposal and subsequent
queries use the previous `0x31575052` negotiation. An older guest never
proposes bulk. Classic retains the 20-byte transport.

The Wi-Fi datagram filter admits the marked replica DATA type alongside
the existing file replies. The eight-byte header holds the type, flags
and part, 32-bit cookie and low 16 offset bits. The part byte reserves
bits 7, 6 and 5 for bulk, offset bit 16 and packing. Each request permits
one reply carrying at most 192 payload bytes. Samples stay raw and stop
at the next 256-byte page boundary. The existing header-last sample
commit and part integrity checks remain in effect.

For sparse data a little-endian 16-bit expanded length precedes groups
of eight bytes. Each mask identifies nonzero literals. A zero mask and
one byte encode 1–256 empty groups. Packing runs only when it advances
farther than raw copying. Each service turn expands at most 2 KiB into
the existing scratch space. The encoder uses a 192-byte local array.
Malformed data cannot advance the receive offset, and the checked
part must complete before installation. Active bulk fetches and initial
surveys, including the position request, retry after 24 ms. A guest that finishes a survey just before
clock lock reserves its position request until lock arrives.

## Paired simulation

Run `python3 -B tests/wz_bulk.py` with the Linux host test dependencies.
The fixture advances two firmware instances and local mixers in 32-sample
blocks, with 11 blocks of link delay each way (about 8 ms). Loss drops
every 97th and duplicates every 43rd transmission. Join starts at the
panel action after initial clock acquisition. Revalidation starts on
link restoration and includes clock and position. Entry also includes
waiting for the next bar. These are deterministic model times in ms.

| Case | Join | Join payload bytes | Revalidate | Position | Entry |
| --- | ---: | ---: | ---: | ---: | ---: |
| 20-byte control | 7969.96 | 19054 | 8401.54 | 427.22 | 9330.69 |
| Wi-Fi bulk | 851.54 | 4537 | 945.11 | 44.25 | 1333.89 |
| 20-byte with loss | 8770.01 | 19534 | 9220.44 | 446.08 | 11329.71 |
| Wi-Fi with loss, either host | 874.75 | 4574 | 962.52 | 44.25 | 1333.89 |
| Missing 5555-byte sample with loss | 1693.65 | 12300 | 942.93 | 44.25 | 1333.89 |
| Missing 66049-byte sample and damage | 9984.94 | 89078 | 972.67 | 44.25 | 1333.89 |

Both mixed-version simulations use 20-byte frames and join in 7969.96 ms. The damaged
case runs through the firmware WPA2 handshake and IPv4/UDP stack on a
mock MAC. It crosses the 64 KiB offset boundary, drops a reply, corrupts
a literal, requires a new cookie and checks rejection of malformed,
out-of-order and stale traffic. Other cases inject at the packet boundary.
Missing samples are cached before the second join. Both simulated SBC
sinks reported zero queue drops. The checks include post-entry transport
and random sequence agreement. No physical FM-1 or headset was involved.

Additional regressions passed with `python3 -B tests/wifi/save.py` and
`python3 -B tests/wifi/pair.py --layer-bench`. The fully enabled pair used
146 file replies of at most 200 bytes. Mixed and legacy pairs used
668 of at most 20 bytes. The lost-ack test now explicitly checks that
the Wi-Fi guest has already received the checked track at the interim
observation while the Classic guest is still waiting.

## Target build

With the pinned [reference inputs](reference.md), run
`python3 -B tools/build_headphone.py --wifi` and repeat without `--wifi`.
In the initial isolated prototype at e2cdf44 before integrating handover
and tuning the startup retry, the Wi-Fi image grew from 536668 to 537612
bytes (+944). Static RAM stayed at 89636 bytes and the pool at 331568.
Classic built at 581308 bytes, static RAM 93180 and pool 335676.
Both passed the RAM, loader, Bluetooth boot and 65-function updater gates.
These are build checks only. No installer was flashed.
