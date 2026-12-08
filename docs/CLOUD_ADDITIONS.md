# Stage 0 and Stage 1 cloud handoff review

Compared the cloud working tree based on `14d2468` with the [published handoff at 2e5c98c](https://github.com/sporqist/fm1-wz/commit/2e5c98c6ca562b9e276ae349449dda7f04ea5043) and checked the differences against [main at 337e572](https://github.com/sporqist/fm1-wz/commit/337e572a1b6cc960670dbbdf5756dfba1ee0e94b).

**Stage 1.** The panel pairing, Wi-Fi session transport, wide saves, Classic headphone integration, LAYER implementation, presets and their tests were present in the handoff. The local Wi-Fi package and two independent builds from handoff source matched SHA-256 `c3a50282d2d0ba6c189ca9ff0f8dd489d63671e6eaf46365522fa7f5561e247a`. The update-path checks matched 65 functions. The package and radio results here cover software builds and simulations. Physical coexistence, audio timing and listening remain hardware checks.

**Stage 0.** The underlying linker and ELF explorer was present. The static component tables and alignment-aware budgets were missing. The recovered page shows the top five owners and an expandable list of every owner per region with JavaScript disabled. The interactive view uses the same budgets. Both local editions showed matching totals in a 390-pixel browser viewport with scripting enabled and disabled. WZ26-WIFI has 44,896 bytes of application headroom, 4,524 bytes of static RAM headroom and 4,304 bytes of pool headroom after reserves.

The published handoff had the pinned Firmware Room builder and the host PCM comparison under its new name, `tools/wz_dsp_compare.py`. This branch restores the report and demo entry points and the [operating guide](FIRMWARE_ROOM.md). The [handoff CI workflow](../.github/workflows/wz-cloud-handoff.yml) runs host checks and compares installers in two checkouts. Its outputs stay in the runner. Main already carries a newer host CI workflow and historical reference builder. The old compiler embeds the build date, so comparing two development builds assumes the same compiler date. For a fixed-date historical comparison, main has the [pinned reference procedure](https://github.com/sporqist/fm1-wz/blob/337e572a1b6cc960670dbbdf5756dfba1ee0e94b/docs/experiments/cloud.md).

## Repeat the Wi-Fi link experiments

On Linux x86-64, run the following from the repository root with the pinned dependencies. The explorer is generated alongside the local installer.

```sh
make bootstrap
make wifi-vendor
make wifi-relink
```

The [probe](../tools/wz_wifi_relink.py) first reproduces the application bytes from the original link inputs. Each candidate uses temporary objects and the release linker script, including both DMA placement assertions. The static RAM column measures the change in the end address of BSS, including alignment. The baseline uses 536,668 application bytes.

| Isolated change | Application bytes | Static RAM bytes | Pool bytes |
| --- | ---: | ---: | ---: |
| Retain TX/RX DMA symbols and enable LTO for the Wi-Fi translation unit | −1,664 | −32 | 0 |
| Keep the fixed-peer receive path in the temporary Wi-Fi source | −1,408 | 0 | 0 |
| Combine the two changes | −2,032 | −32 | 0 |
| Compile the SBC path at Os instead of Oz | +640 | 0 | 0 |
| Compile the SBC path at O2 instead of Oz | +768 | 0 | 0 |

Omitting `lib_sbc_eng.a`, `lib_ccm_aes.a` and `circular_buf.c.o`, separately and together, produced byte-identical application sections in this Wi-Fi build. Omitting `crypto_toolbox_Osize.a`, `wl_rf_common.a`, `lbuf.c.o`, `wlc.c.o` or `encryption.c.o` individually produced unresolved references. These observations depend on the radio configuration. The relinks measure space. The regular installer retains the handoff's Wi-Fi implementation, libraries and compiler flags.
