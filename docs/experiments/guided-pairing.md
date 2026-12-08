# Guided session pairing

A new partner pairs by comparing six digits. Nobody types a code. The guest picks the host by name, both panels show the same number, and each player presses OCT+ only if it matches. A remembered partner reconnects as before, without a prompt or key exchange. All results below come from host simulations on 8 December 2026. No FM-1, radio or headset was used.

## Protocol

The exchange is the numeric comparison of Bluetooth Secure Simple Pairing ([Core 5.4](https://www.bluetooth.com/specifications/specs/core-specification-5-4/), Vol 2, Part H, §7.2.1, with f1 and g from §7.7). It runs over a WPA2 link whose key is public. That link only frames packets; the exchange authenticates the partner. A pairing link never carries FM-Link and never saves a bond ([`wz_wifi.c`](../../firmware/src/wifi/wz_wifi.c)). The default build now carries the same messages in clear [raw frames](raw-link.md) and lists hosts from a broadcast announcement. `WZ_WIFI_IP=1` keeps the WPA2 link and beacon described here.

| Step | Guest A | Host B |
| --- | --- | --- |
| Discover | Lists `WZ2P-<name>` beacons and joins the chosen address | Beacons `WZ2P-<name>` |
| Keys | `KEY_A`: PKa, name A | `KEY_B`: PKb, Cb = HMAC-SHA-256(Nb, PKa ‖ name A ‖ PKb)[0..15], name B |
| Nonces | `NONCE_A`: Na | `NONCE_B`: Nb, revealed only after Na. A checks Cb |
| Compare | Number = SHA-256(T)[28..31] mod 10⁶ | Same number |
| Approve | `OK`: K[8..15] | `OK`: K[16..23]. Each side checks the other's half |

T is the 160-byte transcript PKa ‖ name A ‖ PKb ‖ Cb ‖ name B ‖ Na ‖ Nb. K = HMAC-SHA-256(DHKey, SHA-256(T)). The bond is K[0..7]. It replaces the typed code in the existing 8-byte `wifi_bond` record, so saved partners and the WPA2 reconnect path are unchanged. Keys are fresh P-192 pairs for every attempt. Each received point is checked with `uECC_valid_public_key` before ECDH, because `uECC_shared_secret` does not check it (SDK `uECC_new.h`). The full point, not only x, enters both the commitment and the transcript, which avoids the fixed-coordinate invalid-curve attack on SSP (Biham and Neumann, SAC 2019, LNCS 11959). `ABORT` carries a reason. The guest repeats its message every 300 ms. The host answers each repeat with the same reply. Timeouts are 8 s to keys, 60 s to decide and 20 s for the approved bond to bring up WPA2.

The commitment forces an attacker to fix its keys before it learns the honest nonce. Each forged run then matches both numbers with probability 10⁻⁶ (Vaudenay, CRYPTO 2005, LNCS 3621, pp. 309–326; [RFC 6189](https://www.rfc-editor.org/rfc/rfc6189) §4.4.1.1 and §7 use the same hash commitment and short authentication string in ZRTP). Two different numbers still succeed if both players approve them anyway.

If the link drops after a local approval, that side tries the bond over WPA2. Only a partner that derived the same key and also approved can complete the handshake. Otherwise nothing is saved and the panel reports a timeout.

**Primitives.** The vendor Classic library already links P-192 micro-ecc, SHA-256 ([FIPS 180-4](https://doi.org/10.6028/NIST.FIPS.180-4)) and HMAC ([RFC 2104](https://www.rfc-editor.org/rfc/rfc2104)) for SSP, from `crypto_toolbox_Osize.a`. P-192 ([SEC 2](https://www.secg.org/sec2-v2.pdf) §2.4.2) gives about 96-bit security. That exceeds the 64-bit bond the record keeps. [SP 800-186](https://doi.org/10.6028/NIST.SP.800-186) keeps P-192 for legacy use only. The same exchange on P-256 measured 732 bytes more and overflowed the Wi-Fi image by 264. It would also need a wider bond and record to matter.

**Compared with the typed code.** A passive listener formerly saw a key derived from the 16 hexadecimal digits shown on the host screen. Now it sees only public keys and nonces. Recovering the bond means solving P-192 ECDH, or brute-forcing 2⁶⁴ against a later WPA2 handshake, as before. An active attacker formerly needed the displayed code, which anyone who saw the host screen had. Now the number is not secret, and a relay succeeds only with a 10⁻⁶ chance per attempt, each attempt shown to both players. Blind online guessing of a 64-bit code was harder in absolute terms. Treat that as the trade-off for removing typing.

## Panel flow

The pages live under SESSION ([`wz_pairing.c`](../../firmware/src/wz_pairing.c)). **HOST**, **JOIN** and **TIME SYNC** open them. RADIO SETTINGS no longer has a ROLE row.

| Page | Host | Guest | OCT+ | OCT− |
| --- | --- | --- | --- | --- |
| 1 · Wait / pick | WAITING FOR A GUEST, VISIBLE AS name | PICK THE HOST: names with a 4-digit address suffix, or SEARCHING | Guest joins the highlighted host | Leave to SESSION |
| 2 · Connect | CONNECTING / KEYS with the partner name | Same | — | Cancel, back to page 1 |
| 3 · Compare | CHECK THE NUMBER, `123 456`, partner name | Same number | Approve | Decline, back to page 1 |
| 4 · Wait | WAITING FOR PARTNER, OK marked | Same | — | Cancel, back to page 1 |
| 5 · Connect | APPROVED / CONNECTING | Same | — | Leave |
| Failure | Brief message, stays on page 1 | NOT PAIRED with the reason | Retry from page 1 | Back to SESSION |

The highlight follows the host's address, not its row. OK on a host whose beacon expired is refused with HOST GONE and picks nothing else. Leaving the page keeps the attempt alive. HOME returns to the instrument and playback continues. A partner reaching the number while its player is elsewhere shows SESSION: CHECK NUMBER once.

**Typed codes are removed.** The fallback cost 624 bytes of application flash, measured by disabling it in the final build. That left too little headroom. A Wi-Fi partner on older firmware can no longer pair anew with this build. Saved partners still reconnect in both directions. The BLE WZ26 build is unchanged.

## Size

Built with the vendor toolchain and measured with [`wz_space.py`](../../tools/wz_space.py) against `9beb079`.

| Build | Application flash free | Static RAM free | Pool free |
| --- | ---: | ---: | ---: |
| Wi-Fi WZ1.0-RC1 before | 3,592 B | 2,840 B | 4,024 B |
| Wi-Fi WZ1.0-RC1 after | 468 B | 2,760 B | 3,384 B |
| BLE WZ26 before and after | 2,336 B | 948 B | 196 B |

The feature costs 3,124 bytes of flash. By linker map, the radio engine and transport add 2,519 bytes. The vendor ECDH, SHA-256 and HMAC code was already linked. The key check pulls in 198 more bytes from the same library. The panel adds about 1.1 kB of pages and drops about 0.7 kB of typed entry and duplicate code pages. Engine state (468 B) and page text (170 B) live in the zero-initialised pool.

## Simulated checks

```sh
python3 tools/build.py --gen-only
python3 tests/wifi/guided.py
python3 tests/wifi/pair.py
```

[`guided.py`](../../tests/wifi/guided.py) links two to four complete panel cores, each driving its own copy of the radio. Python carries frames between radios in the same cell and can drop or alter them. The crypto stubs call a pure-Python P-192, checked against OpenSSL when the `cryptography` package is present. Python's `hashlib` and `hmac` supply SHA-256 and HMAC. All input goes through the panel handlers.

- Both approve: the same bond is saved only after WPA2 comes up, then FM-Link payloads flow.
- The remembered pair rejoins after an outage and a cold boot without a prompt.
- The host declines. The guest cancels while searching, connecting, comparing and waiting. The host cancels. Nothing is saved and a later attempt pairs.
- A relay with its own radio towards each player shows different numbers. Both decline and nothing is saved.
- An altered nonce fails the commitment. An off-curve key is refused before the host reveals its nonce. An altered name changes the number.
- Hosts leave and return during discovery while the highlight stays on the chosen one. A stale pick is refused.
- Connect, decision and approved-bond timeouts fail closed.
- The host keeps playing and editing while a guest pairs. The guest's headset drops and returns. Digital Only and the headset bond are unchanged.

`WZ_SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"` builds the radio with sanitizers. Run it with `LD_PRELOAD=$(gcc -print-file-name=libasan.so) ASAN_OPTIONS=detect_leaks=0`. It passed. [`pair.py`](../../tests/wifi/pair.py) now enters through ROLE, finds no code to show, and checks the WPA2 transport with an approved bond and a wrong one.

## Open risks

- The vendor uECC calls, byte order and point check are linked but unverified on the target. Both units use the same library, so a byte-order difference would still agree with itself but not with the reference.
- Two P-192 multiplications run in the main loop at key generation and derivation. Their duration on the WL82 is unmeasured.
- The bond stays 64 bits, so later WPA2 handshakes remain open to offline guessing at that strength.
- Beacon names are unauthenticated until the number is compared. Two players with the same name rely on the address suffix.
- The access point serves one client. A nearby device joining first delays pairing until the 8 s timeout.
- Hardware receive filtering of `WZ2P-` beacons and pairing datagrams is unverified.
