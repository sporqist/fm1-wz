# Bluetooth headset workflow

The Wi-Fi session build gives each player a local **HEADPHONES** page (MENU → HEADPHONES). Its radio switch and AUTOSTART are its last two rows (BLUETOOTH, AUTOSTART); the speaker route and audio sync are under AUDIO OUTPUT. There is no WIRELESS page any more. BLUETOOTH ON is the one radio switch for the headphones and for the session link; Bluetooth LE is not used. The legacy BLE build retains the compact page and radio behaviour. No headset action issues transport or project commands.

## Panel checks

1. Open **HEADPHONES**. A unit without a saved headset offers **Scan**. A remembered headset offers **Connect** first. While streaming, K1 on **Volume** requests a change. The headset's last reported value and a pending request have separate rows. An unsupported control says **N/A**, and a missing initial reading says **Unknown**.
2. Lower MASTER before pairing. **Pair new** shows the route and warns when dropping a headset may restore the speaker. Use SELECT and OCT+ to inspect a discovery by name and four address digits, even during a search. The saved receiver has a star. The radio waits for inquiry cancellation before paging that device. OCT− always leaves the operation without waiting for the radio.
3. Once packets advance, **Can you hear it?** shows local source activity, packet progress, route and volume. It uses the existing mix. Nothing plays automatically for testing. **No sound?** offers a media restart on the same connection before a full reconnect or new pairing. Check MASTER, the headset's own volume and competing sources. Moving packets alone cannot prove audible sound.
4. **Disconnect** suspends retries until a deliberate connection or radio startup. On the disconnected page **Forget** defaults to **Keep**. Confirm only the named receiver. **Pair again** is a separate action that replaces the saved key only after finding that receiver in discovery.

The radio saves the new receiver only after the SDK takes successive media payloads. A failed attempt at another receiver leaves the previous selection in place. The local display name occupies its own CRC-protected record starting at byte 352 of the alternating settings sectors. Existing records without a name fall back to the address suffix. As with other Bluetooth settings, persistence waits for stopped transport. A bad name record cannot invalidate the session code or headset key database.

## Scope of the measurements

**BT Input** samples the signal after the local monitor fader and before analogue muting. A quiet block can be intentional. A stream with no fresh packet pull for three seconds shows **Paused**. Its source may still be active. The [queue experiment](headphone-queues.md) describes the diagnostics and one-shot media recovery. An absolute-volume request expires after 1.8 seconds without a report. A rejected command retains the previous reading.

Reviewed the pinned AC79 radio SDK at `64afb30b805af5f5d3c2e6471e970c3fd0ba40ad` from the reference inputs. Its `btstack.a` member `avrcp.c.o` handles notification IDs 13, 1, 2 and 8 in the relevant response switch and calls `emitter_rx_vol_change`. There is no exposed receiver battery notification here. The phone-battery event in `include_lib/btstack/avctp_user.h` belongs to a different profile. The panel reports **Battery N/A** and leaves the FM-1 battery indicator alone. No estimate comes from RSSI. A future SDK exposing a reliable reading would need connection-scoped expiry.

In the pinned `remote_device_db.c.o`, `delete_link_key` with a null address can traverse and erase the database. With a non-null address it compares six bytes and exits after erasing the matching 32-byte record. The panel rechecks the saved identity at confirmation. The driver refuses a missing, zero, broadcast, active, queued or mismatched identity and unsupported database indices. This SDK API has no return value to verify the erase. A physical reboot and reconnect test remains necessary.

## Repeat

Run in a Linux checkout with the reference toolchain and radio SDK environment configured.

```sh
set -e
python3 tools/build.py --gen-only
cc -O1 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src -Ifirmware/hal tests/wz_phones_panel.c -lm -o build/phones-panel
build/phones-panel build/headset-discovery.ppm
FELUCCA_BLE=1 python3 tools/build_headphone.py --standalone --wifi --package
```

The [panel test](../../tests/wz_phones_panel.c) passed with the shared list renderer and simulated LCD, including stable selection of identical names, volume turns, media restart, a changed identity during confirmation, name CRC corruption, Digital Only and a stuck close. The [radio test](../../tests/wz_phones_radio.c) runs with the Wi-Fi build against the real SDK declarations and simulated callbacks. It passed selection during inquiry, a failed receiver switch, reported and pending volume, command failure and expiry, stalled packets, targeted forget and cancellation timeout. The isolated build with provisional menu wiring passed its 65 update-reference checks, boot and loader checks. These are software results. Test both headphone models, audible output, cancellation under radio load and power-cycle persistence on physical units before release.
