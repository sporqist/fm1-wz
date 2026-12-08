# Raw Wi-Fi session link

The Wi-Fi session no longer associates or carries IP. The two FM-1s exchange authenticated 802.11 data frames directly between their addresses on channel 6. Guided pairing and remembered partners run over the same frames. WPA2, IPv4 and UDP remain available behind `WZ_WIFI_IP=1` for a later IP edition, such as Ableton Link (register R3). All results below come from host simulations and the vendor cross-build on 8 December 2026. No FM-1, MAC or radio was used. **Everything in this note is simulated or computed.**

## Frames

Every frame is a data frame with To DS and From DS clear. Address 1 holds the receiver or broadcast address, Address 2 the sender, Address 3 the wildcard BSSID. That is the address layout of data sent outside the context of a BSS: IEEE 802.11-2012 §4.3.11 has the sender "set the BSSID field to the wildcard BSSID value", and IEEE 802.11-2020 keeps it as §4.3.17 ([ETSI TR 103 667](https://www.etsi.org/deliver/etsi_tr/103600_103699/103667/01.01.01_60/tr_103667v010101p.pdf) §A.2.1, [RFC 8691](https://www.rfc-editor.org/rfc/rfc8691)). The first body byte gives the type ([`wz_link.c`](../../firmware/src/wifi/wz_link.c)).

| Type | Sender → receiver | Body | Protection |
| --- | --- | --- | --- |
| 0, 4 | Pairing partner | Ping, or a [`wz_sas.c`](../../firmware/src/wifi/wz_sas.c) message | Clear. The exchange authenticates itself |
| 5 ANNOUNCE | Pairing host → broadcast | `WZ2P-<name>` | Clear |
| 6 HELLO1 | Either unit, not linked → broadcast | Tag (4), Nj (16), claim (1; none: a firm JOIN) | Tag only |
| 7 HELLO2 | Host → guest | Nh (16), host confirmation (8) | HMAC from the bond |
| 8 HELLO3 | Guest → host | Guest confirmation (8) | HMAC from the bond |
| 9 SEALED | Session partner | PN (4), sealed type and payload, MIC (8) | AES-CCM |

**Data frames rather than vendor action frames.** The evidence favours data frames on this MAC:

- **Hardware crypto.** [`fm1_wifi.h`](../../firmware/third_party/fm1_wifi/fm1_wifi.h) documents CCMP only for data frames. The WPA2 path uses it there. The MAC is a Ralink RT3070 register layout. Linux's rt2x00 refuses hardware keys for management-frame-protected peers ("The hardware can't do MFP", `rt2x00mac.c` 470–472) and leaves those frames to software. A Vendor-specific action frame (category 127) is not robust in any case. Only category 126 is protected (hostapd `ieee802_11_defs.h`, IEEE 802.11-2020 §9.4.1.11 Table 9-51; Linux `_ieee80211_is_robust_mgmt_frame`). CCMP of a management frame sets the Management bit in the nonce (§12.5.3.3.4; Wireshark `dot11decrypt_ccmp.c`), which this pre-802.11w design is not documented to do.
- **Overhead.** ESP-NOW wraps each payload in a category, OUI, 4-byte random value and vendor element: 15 bytes before the body ([ESP-IDF ESP-NOW](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/network/esp_now.html)). A data frame needs one type byte.
- **ACK and retry.** Both kinds are individually addressed frames. The MAC acknowledges and retries either through the TXWI ACK bit. The transmitter must assign sequence numbers itself. Linux generates them in software because rt2800 "incorrectly increase[s] seqno on retransmitted data (non-QOS) and management frames" (`rt2x00queue.c` 192–204). `wz_link.c` does the same, so the MAC's duplicate filter works.
- **Filtering.** The vendor STA filter (`FM1_WIFI_RX_FILTER_STA`, 0x17F97) drops unicast to other addresses, CRC and PHY errors, duplicates and control frames in hardware. It keeps broadcast and other networks' frames. Bit layout per Linux `rt2800.h` 1754–1773. The WPA2 path accepted everything except bad CRCs.
- **Coexistence.** Both kinds go out through the same TX DMA and coexistence controller. Nothing in the BSP distinguishes them. This needs measurement with A2DP running.

ESP32 interoperability is lost. Encrypted ESP-NOW uses CCMP with a per-peer LMK on action frames, which this link does not produce. The experiment in [`experiments/connectionless`](../../experiments/connectionless) keeps the unencrypted ESP-NOW format for a reference receiver.

## Security

**Session keys.** The bond K is the 8-byte `wifi_bond` value from guided pairing, unchanged. The guest broadcasts HELLO1 with a discovery tag, HMAC-SHA-256(K, "WZRL tag")[0..3], and a fresh 16-byte Nj. The host answers with a fresh Nh. Both run HKDF-SHA-256 ([RFC 5869](https://www.rfc-editor.org/rfc/rfc5869)): salt Nj ‖ Nh, input K, info "WZRL1" ‖ host address ‖ guest address, 64 bytes. These are the host-to-guest key, the guest-to-host key, the host confirmation and the guest confirmation. HELLO2 carries the host confirmation and HELLO3 the guest's. The host installs keys only after HELLO3 verifies. A replayed or forged hello cannot disturb a running session. The guest counts as linked after the host's first sealed frame. The HMAC and SHA-256 are the vendor `crypto_toolbox_Osize.a` objects already linked for guided pairing.

**Frames.** Each direction seals with its own key using AES-CCM ([RFC 3610](https://www.rfc-editor.org/rfc/rfc3610)). M = 8 and L = 2, the CCMP parameters of IEEE 802.11-2020 §12.5.3. The nonce has CCMP's layout: priority 0, the sender's address and a 48-bit PN with the top 16 bits zero. The associated data are the three addresses. The type byte and payload are encrypted. The PN starts at 1 for each session and never wraps. At 2³² − 1 the link stops sending and rekeys after the 3.5 s timeout. The receiver keeps the highest PN and a 32-frame bitmap. It checks the window before opening a frame and records the PN only after the MIC verifies.

| Threat | Raw link | WPA2 path (`WZ_WIFI_IP=1`) |
| --- | --- | --- |
| Eavesdropping | AES-CCM, fresh keys per session | MAC CCMP, keys from the WPA2 handshake |
| Injection | 64-bit MIC checked in software | MAC MIC. The RXWI exposes no MIC result |
| Replay | PN window per direction | None in software. The MAC strips the CCMP header (see below) |
| Reflection | Direction keys and address-bound nonce and associated data | Address-bound nonce and associated data |
| Offline guessing of K | 2⁶⁴ against HELLO2 | 2⁶⁴ against the 4-way handshake (PMK from PRF, no PBKDF2) |

The raw link is at least as strong as the WPA2 path against every listed threat and stronger against replay. Linux documents that rt2800 hardware decryption strips the IV/EIV. Its descriptor "doesn't contain any fields with the EIV/IV data either, so they can't be restored" (`rt2800usb.c` 530–559). With the IV stripped, mac80211 skips the CCMP replay check (`rx.c` 2073–2075, `mac80211.h` 1555–1557). If the FM-1 MAC behaves the same, the WPA2 path has no replay protection. Its MIC failures appear in RXINFO (`RXD_W0_CIPHER_ERROR`), not in the 16-byte RXWI that the FM-1 DMA returns.

**Pairing.** Guided pairing is unchanged. It runs over clear type-4 frames instead of a WPA2 link whose key was public. Its security never depended on that link: the commitment, P-192 point validation, six-digit comparison, key confirmation and fail-closed timeouts are in `wz_sas.c`. The host's `WZ2P-<name>` beacon becomes a 46-byte broadcast announcement. The host locks onto the first partner that addresses it, as the access point accepted one client. A remembered partner reconnects through the session hello without a prompt or key exchange.

## Backends

`wz_link.c` keeps the two crypto backends separate:

- **Software, the default.** CCM over `wc_aes128_encrypt` from [`wifi_crypto.c`](../../firmware/third_party/fm1_wifi/wifi_crypto.c), forward cipher only. Frames go out with the Protected bit clear at an unkeyed WCID, so the MAC never touches them. Nothing here depends on unconfirmed MAC behaviour.
- **MAC CCMP, `WZ_LINK_HW_CCMP=1`.** The host-to-guest key goes into WCID 1 for both directions, as the WPA2 path installs its TK. The sealed frame carries the Protected bit. The MAC adds the CCMP header and MIC and removes both on receipt. The inner PN still drives the replay window. The hello stays HMAC-based. This backend saves the AES and CCM code. The simulated MAC cannot encrypt, so it covers only the session behaviour.

Physical confirmation needed before the MAC backend may replace software sealing, in this order:

1. **CCMP without association.** Does the MAC encrypt a To DS 0 / From DS 0 data frame at keyed WCID 1 with no BSSID or association state? Does it decrypt such a frame by transmitter address? Compare a software-backend unit's frames on a sniffer, or decrypt the MAC's output with the Python reference in `rawlink.py`.
2. **MIC failures.** Does a frame with a bad MIC from the keyed address reach the RX DMA? Is any flag visible beyond the RXWI? If it arrives unflagged, the MAC backend cannot be used.
3. **Unprotected frames from a keyed address.** Clear hello frames must pass. Forged clear sealed frames must be refused. The backend refuses sealed frames without the Protected bit, but the bit's state after decryption is unmeasured.
4. **Header stripping.** If the MAC keeps the CCMP header and MIC, the inner PN layout must change.

Both backends also need:

- **Reception.** Do the STA filter and own-address registers deliver unicast data with a wildcard BSSID, and broadcast data, while unassociated? Does the MAC acknowledge them?
- **Coexistence.** Delivery rate, retries and A2DP underruns with both headsets streaming.
- **CPU time.** Software CCM expands the AES key for every block. A 20-byte payload takes 8 block encryptions and a 192-byte file reply 30. The WL82 time is unmeasured.
- **Oversized frames.** A frame longer than the RX buffer makes `fm1_wifi_rx` return −1 without fetching it, so it stays at the head of the MAC's queue and every later read fails the same way. The STA filter passes other networks' group frames, so the raw link's buffer now holds 2,400 bytes: any non-HT MPDU (2,346 bytes) with its RXWI, for 1,368 bytes of static RAM. The IP build keeps 1,024. Whether the MAC really keeps the frame, and how often such frames arrive, the diagnostics build shows as RX errors with the length word.

## Size

Built with the vendor toolchain (`make wifi-vendor`, `WZ_WIFI_DEFS` for the variants) and measured with [`wz_space.py`](../../tools/wz_space.py). The `wz_wifi.o` column sums its sections in the linker map. Every build passed the update-reference, Bluetooth boot and loader checks.

| Build | Application flash free | Static RAM free | Pool free | `wz_wifi.o` in flash |
| --- | ---: | ---: | ---: | ---: |
| `2aa2996`, WPA2 and UDP | 468 B | 2,760 B | 3,384 B | 17,581 B |
| Raw link, software CCM (default) | 9,316 B | 3,400 B | 3,384 B | 8,720 B |
| Raw link, `WZ_LINK_HW_CCMP=1` | 10,532 B | 3,400 B | 3,384 B | 7,500 B |
| `WZ_WIFI_IP=1` | 564 B | 2,760 B | 3,384 B | 17,490 B |

The default build frees 8,848 bytes of flash and 640 bytes of static RAM. The WPA2, IPv4, UDP, DHCP, ARP, IGMP, SHA-1, PBKDF2, PRF and key-wrap code is gone, along with AES decryption. The transmit buffer shrinks from 600 to 264 bytes, because a raw frame never exceeds 238. Software sealing costs 1,216 bytes over the MAC backend: CCM 538, AES encryption 264, S-box 256 and the nonce and window helpers. HKDF reuses the vendor HMAC and SHA-256 that guided pairing already links. The IP build is 96 bytes smaller than before because both transports now share one send path.

## Timing and overhead

From `rawlink.py`. Each simulated millisecond, every radio services once and receives at most one frame. Airtime is computed for 1 Mb/s DSSS with a long preamble: 192 µs PLCP, 8 µs per byte including the FCS, then SIFS and a 14-byte ACK. The simulated MAC adds no CCMP, so the WPA2 frame size includes the 16 bytes its MAC would add.

| Transport | Join | Join frames | Join bytes | 20-byte FM-Link MPDU | Airtime with ACK | Rejoin after outage | Guest restart |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Raw link | 3 ms | 5 | 203 | 58 B | 1,002 µs | 104 ms | 3 ms |
| WPA2 and UDP | 55 ms | 11 | 1,007 | 97 B | 1,314 µs | 55 ms | 100 ms |

Per-frame overhead falls from 77 to 38 bytes before the FCS. Raw uses 24 bytes of header, the sealed type, a 4-byte PN, the payload type and an 8-byte MIC. WPA2 and UDP used 24 bytes of header, 8 of CCMP header, 8 of LLC/SNAP, 20 of IPv4, 8 of UDP, the type and an 8-byte MIC. A 20-byte FM-Link frame takes 312 µs less airtime, 24%. Joining needs no beacon wait, authentication, association or 4-way handshake. HELLO1 repeats every 102 ms, the old beacon interval, so a rejoin after an outage waits up to one interval once the 3.5 s link timeout has passed. The WPA2 guest was already listening for beacons. A restarted guest relinks while the host keeps its session, because the host installs new keys only after HELLO3.

## Relinking a bonded pair

Each unit restores the session role saved with its own session (JOIN AT BOOT, SESSION > RECONNECT). The two saved roles can disagree. On hardware (2026-12-08) both units restarted, came up as HOST and waited for minutes: a HOST sent nothing until a guest's HELLO1 arrived, so neither unit ever transmitted. Two JOINs would have helloed with nobody answering.

So every unit that is not linked broadcasts HELLO1 every 102 ms, and the hello carries a claim byte: the panel's role (1 JOIN, 2 HOST), plus 4 when that role is the one saved with the session rather than a default. Both units apply the same rule to the two claims, so exactly one answers (`wz_link.c` `answers`):

- a HOST answers a JOIN, and a JOIN never answers a HOST;
- of two equal claims, the one saved with the session keeps it: a saved HOST answers, a default HOST does not; a default JOIN answers a saved JOIN;
- of two equally firm equal claims, the unit with the lower address answers.

The unit that answered hosts the link. When that is not the role its panel claimed, `wz_wifi_link_role()` reports the settled role, the link keeps it until the panel has taken it, and the panel takes it as HOST or JOIN would (`bt_page.c` `bt_session_adopt`): the clock role, the saved role, a pending share for the host or the join offer for the guest. The saved role is then firm for the next relink. A firm JOIN sends the 21-byte HELLO1 without the claim byte, as before, so a host on older firmware still answers it; a 21-byte HELLO1 counts as a firm JOIN. `tests/wifi/relink.py` restarts a paired, synced pair from flash with real panels and radios: both JOIN AT BOOT, either unit 4 s first, RECONNECT on both at once or while the partner waits, LEAVE and RECONNECT, 30 % frame loss, and saved roles that disagree (both HOST, one without a saved role, both JOIN). Each links within 0.7 s of the later unit starting and syncs the project within 3.4 s. With `RELINK_LEGACY=1` against the previous firmware, the disagreeing roles never link.

**How often a waiting unit transmits.** A unit that is not linked sends HELLO1 every 102 ms for 10 s after it starts waiting (a new role, a new bond or a lost link), then every 1,020 ms, so a unit left waiting next to a headphone stream does not use the air and the coexistence controller ten times a second for ever. The partner answers a HELLO1 at once, so a relink after a long wait takes at most about a second. HELLO3 retries keep 102 ms. The 5 s fresh-nonce restart no longer cuts off a hello the unit has just answered (with the slower pace it could land between HELLO2 and HELLO3). Measured in `tests/wifi/relink.py`: 91 HELLO1 in the first 10 s, 118 in the next 110 s, and a partner switched on after two minutes links 30 ms after its AUTOSTART. Guided pairing's ANNOUNCE keeps 102 ms: it runs only while a host is visible on the pairing page.

## Coexistence table

The open Wi-Fi start (`fm1_wifi_up`) writes the coexistence controller's words that JieLi's `wlc_main` writes for table 0, captured in `fm1_wifi_wlc.h`. Table 0 is the library default: `coexistence_index` is initialised to 0 in `cpu.a` `wlc.c.o` (its bitcode, read with clang: `@coexistence_index = internal global i8 0`), and `wlc_main` applies `prio_init_table[coexistence_index]`, `weight_init_table[...]` and `cca_busy_en_table[...]`. The SDK selects other tables only from application code. `include_lib/driver/cpu/wl82/asm/rf_coexistence_config.h` lists them: 0 balanced mode 1 (Wi-Fi up, before EDR pairing), 5 balanced mode 3 (EDR connected, mostly sending), 6 balanced mode 4 (EDR mostly receiving), 7 balanced mode 5 (while the device pages and reconnects over EDR). The SDK's Wi-Fi + A2DP source application `apps/wifi_story_machine` calls `switch_rf_coexistence_config_table(5)` in `bt_ble/bt_decode.c` when the emitter's SBC encoder opens ("audio bt emitter server open"), 6 when it plays as a sink, 7 before it pages a device and 0 when that ends.

The FM-1 is an A2DP source. `wz_wifi_coex` (ble.c, each pass) now calls the linked `switch_rf_coexistence_config_table` with 5 while the headphone encoder runs (`headphone_audio_active`, set by `a2dp_sbc_encoder_init`, the same event) and 0 otherwise, only on a change and only once the Wi-Fi side is up: with both RF paths on it writes that table's words at once, and `fm1_wifi_up` itself writes table 0's. Table 7 while the headset pages is not taken over: the FM-1 does not know the vendor stack's paging state as the story machine does. Whether table 5 removes the dropouts heard in the Pixel Buds while Wi-Fi announces or relinks needs listening on the pair.

## Simulated checks

```sh
python3 tools/build.py --gen-only
python3 tests/wifi/rawlink.py
python3 tests/wifi/pair.py
python3 tests/wifi/guided.py
WZ_WIFI_DEFS=-DWZ_WIFI_IP=1 python3 tests/wifi/pair.py        # the IP path
WZ_WIFI_DEFS=-DWZ_LINK_HW_CCMP=1 python3 tests/wifi/guided.py # the MAC backend, session behaviour only
```

[`rawlink.py`](../../tests/wifi/rawlink.py) runs real radio copies on a simulated air that records, withholds, alters and injects frames. Its own AES-128, CCM and HKDF are checked against FIPS-197 C.1, RFC 3610 packet vector 1 and RFC 5869 test case 1. From the bond and the hellos on the air, it derives the keys an eavesdropper holding the bond would derive. It opens every sealed frame the radios send and compares the plaintext. Without the bond:

- **Eavesdropping.** Payload bytes never appear on the air.
- **Tampering.** Every single-bit change to a sealed data frame is rejected, at bits 0 and 7 of each byte, across addresses, PN, ciphertext and MIC. So are truncation and padding.
- **Replay.** Replayed frames are rejected. A frame withheld and released after newer ones arrives once, then never again.
- **Reflection.** A frame sent back to its sender, an address-swapped copy and the host's confirmation offered as the guest's are all rejected.
- **Wrong bond.** A unit with another bond copies the guest's hello under its own address, forges a confirmation and runs its own hellos. It never links. The running session continues.
- **Stale hello.** During a session, a replayed HELLO1 and HELLO3 leave it intact. After a new HELLO1, an old HELLO2, HELLO3 and old traffic are refused.
- **Nonce reuse.** The guest's generator repeats Nj across two sessions. The host's fresh Nh gives new keys. The same PN and plaintext seal differently, and the old traffic does not open.

`pair.py`, `guided.py`, `save.py` and `wz_bulk.py` pass unchanged at the session-service layer on all three builds: raw software, raw MAC CCMP and `WZ_WIFI_IP=1`. Their harnesses now install the simulated HMAC and pass `WZ_WIFI_DEFS`. `guided.py`'s byte-offset tamper cases hold because pairing messages keep their type bytes at the end of the frame. `rawlink.py` and `guided.py` also passed under `WZ_SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"`.

## Transmit path

Two units in a live session (diagnostics build, 2026-12-08) showed on the host 8,603 unicast sends, 3,845 TX DMA errors, 537 stale done bits and DMA waits up to 10,691 us; the guest received 2,749 frames and failed to open 264. The cause was in `fm1_wifi_tx`. It started the TX DMA without asking whether the MAC's packet buffer had room, so a transfer stalled for as long as the air was busy, and it gave up after 10 ms while the DMA stayed armed. The link built the next frame in the same single buffer, sealing it in place. When the MAC finally took the old transfer it read a half-rewritten frame, which fails its MIC at the receiver. The 537 stale done bits are such transfers completing after they were given up. Each send could also hold the main loop for 10 ms.

The vendor driver (`wl_usb_to_sdio.c` `usb_submit_urb`, `wl_sdio.c` `wl30_mmc_io_rw_extended`, read from the SDK's bitcode) does it differently. It copies each frame into its own staging buffer. Before every transfer it reads TXRXQ_PCNT, TXRXQ_STA and PBF_DBG and yields until the frame's queue has room. Only then does it start the DMA and poll the done bit with no timeout. RX and TX run under separate mutexes, so the two DMAs overlap. `fm1_wifi.h` now has `fm1_wifi_tx_room`, `fm1_wifi_tx_start`, `fm1_wifi_tx_done` and `fm1_wifi_tx_abort` with those checks.

`wz_wifi.c` keeps four TX buffers in a ring. `frame()` always returns one that is neither queued nor owned by the DMA. `transmit()` queues a frame and returns. `tx_pump()` starts the oldest frame only when no transfer is open and the MAC has room, and frees a buffer only after its done bit. A full queue (three frames) refuses a send and counts it. A transfer still open after 100 ms is abandoned and counted. Every service pass also drains TX_STA_FIFO. One call costs at most three starts, each followed by at most 40 us of done-bit polling, plus a few register reads. Before the change the cost was up to 10 ms for each send.

The diagnostics section `X` grows to 17 words: frames queued and refused, transfers started, completed and abandoned, frames that waited for MAC room, the deepest queue, the longest main-loop time per call, and the MAC queue registers at the last wait. `tests/wifi/txpath.py` holds every transfer in a stand-in MAC (`fake_mac.h`) and checks that no buffer changes after hand-off, that no transfer starts while another is open or the packet buffer is full, and that accepted payloads arrive once and in order.

## Diagnostics build

The first run on two units (1.2.0, LLVM build) listed the host on the guest, so broadcast announcements arrived. The guest then showed CONNECTING / KEYS for 8 s and TIMED OUT. No individually addressed clear frame got through in at least one direction. A diagnostics build reports what each unit sends, receives and refuses, without changing the link:

```sh
WZ_LINK_DIAG=1 make wifi      # -DWZ_LINK_DIAG=1 for felucca.c and wz_wifi.c; package identity and USB descriptors unchanged
```

**Query.** The update protocol's framing ([`ota.c`](../../firmware/src/ota.c)) with command 0x12, next to its 0x11 handshake: `F0 pack7(00 59 12 len24 body chk) F7`, where `chk` is the inverted low byte of the body's sum. The plain query is `F0 00 32 49 00 00 00 40 7F F7`. A body of `01` and a little-endian 32-bit value also writes that value to the RX filter (0x1400), at once and after every role change, until power-off. A value of 0 restores the link's own filter. [`editor.c`](../../firmware/src/editor.c) answers before it would treat the frame as update traffic, so the web editor stays awake. The answer has the same framing and command. Its 604-byte body is laid out in [`wz_link_diag.c`](../../firmware/src/wifi/wz_link_diag.c). It holds:

- role, pairing, link and SAS state, our address and the partner's;
- readbacks of MAC_SYS_CTRL, MAC_ADDR_DW0/1, MAC_BSSID_DW0/1, MAX_LEN_CFG, RX_FILTR_CFG, AUTO_RSP_CFG, TX_RTY_CFG, the RF path enable and the channel register;
- the MAC's clear-on-read RX_STA_CNT0–2 and TX_STA_CNT0–1, summed since power-on, and the TX status FIFO (entries, success, ACK required);
- per service pass: frames taken, RX DMA errors with the last length word, passes that left a frame waiting, and the largest burst;
- each refusal reason of `receive()` (not data, frame-control flags, BSSID, group sender, own address, unicast to another address), broadcast and to-us counts, pairing frames dropped for role or partner, failed unseals;
- received and sent frames by body type, sent broadcast and unicast-with-ACK, TX DMA errors;
- the last 8 received frames addressed to us or carrying the wildcard BSSID: time, length, RSSI, RXWI WCID and the first 28 bytes;
- a tagged section `X`: transfers that found the TX DMA's done bit already set, transfers started less than 2 ms after the previous one, the shortest and longest TX DMA wait, the longest gap between service passes since the last query, and the RX DMA's frame-waiting bit;
- a tagged section `H` from `editor.c`: the headphone stream's `phones stats` ([headphone queues](headphone-queues.md)), the render's longest time since the last query and its load, DAC halves, pulled packets, the ACL RSSI and the state label. Flags bit 32 means Bluetooth is started; bit 64 means the Wi-Fi side has been switched on since power-on. Nothing switches it off again.

The script prints the headphone rows with per-second deltas and a hint. **SINK/RADIO** means the headset stopped pulling (`pull_ms`, `full`). **CPU** means the render missed its half (`dma_late`, over 85 % of the 5.8 ms budget) or the encoder service came late (`gap_ms`, `drops` while the sink pulls). **COEX** means the Wi-Fi side is on while streaming.

The counters cost a few increments per frame in the main loop. Registers are read only when a query arrives and only while the link owns the MAC. Reading TX_STA_FIFO once a second drains it, which the release never does.

**Remote panel.** The same build also takes keys and knob turns and answers with the screen as text (command 0x13): [`remote-panel.md`](remote-panel.md), [`tools/fm1_remote.py`](../../tools/fm1_remote.py).

**Host script.** [`tools/linkdiag.py`](../../tools/linkdiag.py) polls every port named Hortator or WZ FM-1 once a second. It prints the units side by side with per-second rates and logs every answer as JSON lines. It uses python-rtmidi when installed, else winmm through ctypes. Run `python tools/linkdiag.py --list` to see the ports, `--ports "Hortator 0" "2 - Hortator 1"` to choose them, and `--filter 0x17F93` / `--filter 0x17F9F` / `--filter default` for the RX filter. [`tests/wifi/linkdiag_test.py`](../../tests/wifi/linkdiag_test.py) checks the framing and the counters on the simulated air.

**Candidate causes, most likely first.** All are read from the code and Linux rt2800; none is measured yet. On the second run the host also showed CONNECTING / KEYS. The guest's unicast ping therefore reached the host, and the host's replies never made the guest connected. The host then timed out instead of reporting LOST, so its pings kept arriving with a one-byte payload. The MPDU length therefore excludes the FCS.

1. **Receive starvation on the guest.** The radio took one frame per main-loop pass. Each pass also gives the Bluetooth tasks up to 5 ms. The STA filter keeps every beacon and group frame from other networks on channel 6, and the guest also receives the host's announcement every 102 ms. When the MAC's RX FIFO is full, new frames are lost, including a 400 ms unicast ping. Fixed: up to 8 frames a pass. The diagnostics show passes that left a frame waiting, the longest pass gap and the MAC's RX FIFO overflows. `--filter 0x17F9F` also drops other BSSIDs in the MAC, since the link's frames carry the wildcard BSSID that the BSSID register holds. Whether the MAC matches an all-ones BSSID is unmeasured, so the default filter is unchanged.
2. **A long frame wedges reception.** A group frame over 1,024 bytes from another network stops every later read on that unit. Fixed: the buffer holds 2,400 bytes. The diagnostics show the wedge as RX errors with the same length word at every pass.
3. **The guest's own-address match.** If one unit's MAC drops unicast to its address, that unit fails only as guest. Swap the roles. Compare `to us` with the partner's `TX ucast`, and the address register with the link's address. `--filter 0x17F93` keeps unicast to any address and leaves the check to `receive()`. Use it only with the fixed build.
4. **The host's transmit path.** Only the host sends two frames back to back: an announcement, then a ping. `fm1_wifi_tx` waits for the done bit. If that bit is still set from the last transfer, it returns while the DMA still reads the shared buffer, and the next frame overwrites it. The release never drains the TX status FIFO. Section `X` counts stale done bits, back-to-back sends and the shortest DMA wait. The TX status FIFO and TX_STA_CNT show ACK failures.
5. **The unicast TXWI.** Word 0 is the SDK's 0xB0, which sets AMPDU (bit 4) and MPDU density 5 on a CCK frame at unkeyed WCID 8. Both directions use it, so it cannot explain the asymmetry alone.
6. **Coexistence.** Classic Bluetooth holds the shared radio. It should lower delivery but not stop it. Run once with the headsets off.

## Risks

- **No IP interoperability.** The default build cannot reach a phone, laptop or Link peer. An IP edition must build with `WZ_WIFI_IP=1` and accept the larger image. The two transports cannot talk to each other. Units must run the same edition to pair or reconnect.
- **Unknown reception.** No FM-1 has yet received a wildcard-BSSID data frame. The connectionless probe's action-frame reception is the nearest evidence.
- **Both generators repeating.** If both units' random generators repeated Nj and Nh, a session would reuse keys and PNs. One fresh side is enough. The WPA2 path has the same dependence on its two handshake nonces.
- **Hello denial of service.** Anyone who has seen the tag can make the host derive keys and answer. That costs three HMACs and one frame, comparable to an association request. A radio attacker can jam either path.
- **Static tag.** The 4-byte tag identifies a pair across sessions, as the `WZ2-` SSID did.
- **64-bit bond.** It is unchanged and still open to offline guessing at 2⁶⁴.
