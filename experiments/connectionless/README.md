# Connectionless Wi-Fi on the FM-1

> Historical cloud experiment from 7 December 2026. This unencrypted transport was a bench study. No physical radio validation is claimed here.

This bench transport sends and receives FM-Link payloads of 1–20 bytes before 802.11 association. Give each endpoint the other's Wi-Fi MAC and the same channel. Start the Classic radio, then call `action_open` once. The existing FM-1 BSP loads the Wi-Fi coexistence controller. The endpoint sends unicast management frames, requests MAC acknowledgments, and polls one received frame per call. A successful send means the local DMA accepted the frame. An application requiring confirmed delivery must obtain a reply.

The wire format follows unencrypted ESP-NOW v1. The application body begins with the four ASCII bytes WZCL and a version byte of 1. This allows an ESP32 reference receiver to distinguish these messages. A 20-byte FM-Link payload uses a 64-byte MPDU before FCS. There is no IP stack, access point or association handshake. MAC address filtering identifies the intended test partner. Anyone in range could observe or imitate these frames. Peer authentication, encryption and replay protection are open requirements for carrying real session controls.

## Build and verification

From the repository root, run `make -C experiments/connectionless check target` after bootstrapping the normal toolchain. The check exchanges every supported size in both directions through the simulated MAC, checks an independent wire-format byte vector, rejects malformed or truncated frames, and models loss after local TX completion. The target builds the real DMA/register backend as `build/connectionless/radio.o`. The WZ26-WIFI firmware continues to use WPA2. The experimental object is separate from the panel build.

The target caller provides a DMA-accessible `struct action_radio` for each unit. Its two working buffers occupy 1,144 bytes before peer addresses, sequence and alignment. The WPA2 and connectionless backends both own the MAC registers and receive queue. A future selectable firmware should share those DMA buffers and give a single backend ownership at a time.

## Hardware evidence and open questions

The FM-1 BSP documents receiving an action frame on an instrument. Bidirectional ESP32 interoperability, controller timing and audible dropout rates under simultaneous A2DP still need measurement. An ESP32 comparison can use the default vendor OUI and an unencrypted peer on channel 6. Compare the FM-Link bytes at both ends, then record first exchange time, delivery rate, tail clock jitter and SBC underruns with both headphones streaming. The BSP can spend up to 10 ms waiting for an individual DMA operation. Association-free startup alone cannot predict playback timing.

[Espressif's ESP-NOW wire format and delivery semantics](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/network/esp_now.html) · [FM-1 MAC register and DMA evidence](../../firmware/third_party/fm1_wifi/fm1_wifi.h)
