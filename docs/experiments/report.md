# Vendor build reports and detached signatures

The [report tool](../../tools/wz_report.py) checks the WZ26 vendor headphone-session build and compares builds with matching settings. It does not flash hardware, hold a signing key or change the installer. A detached signature lets a recipient check the release on another computer. The FM-1 loader does not verify this report.

## Generate a report

Follow the [two-build reference procedure](reference.md) on Linux or WSL. Keep `JIELI_TOOLCHAIN` and `AC79_SDK` set and use the printed reference directory as `run`. The output path must be new. For a single build omit `--baseline`.

```sh
python3 -B tools/wz_report.py create "$run/one" --sdk "$run/sdk" \
  --baseline "$run/different-path" --out "$run/report.json"
WZ_REPORT_RUN="$run" python3 -B tests/wz_report_test.py -v
```

The report records the clean checkout's Git revision, edition, package identity, build recipe and generated configuration digests. It verifies the five vendor tools, three packaging assets and the exported AC79 1.2.13 radio SDK including headers. The SDK digest covers sorted lines of the form `sha256  ./relative/path` with LF endings in bytewise name order. Use the reference export, which contains exactly the SDK subset selected by `wz_reference.py`.

The tool compares section addresses and lengths between the ELF and map, checks the stack and Classic DMA symbols, reconstructs the application from its three loadable sections and regenerates the installer in memory. It pins the loader and checks the three frozen release hashes for the WZ26 source revision. It reports byte counts and SHA-256 digests for each artifact. Keep the raw ELF, map and local build logs private. Their filenames and debug strings can identify the build machine.

Run this directly after a clean build with the same inputs. A post-build report identifies the checkout and dependencies inspected. A signer still needs to establish that the builder ran with those inputs. A fresh independent rebuild and comparison of the three release hashes is the stronger check. For a new compiler, SDK or loader, review the pins and start a new comparison series.

Comparisons require matching target, product, audio instrumentation, compiler, SDK, packaging, linker script, generated radio settings and builder recipe. A change to the edition string alone is allowed. Positive occupied-byte deltas appear under `regressions`. The twenty largest symbol changes include additions and removals, grouped by section and symbol name. Aliases and alignment padding mean symbol deltas can differ from section totals. The open compiler and Wi-Fi targets need their own profiles before comparison.

## Verify outside CI

Use OpenSSL 3, Python 3 and this repository's tools. Obtain the trusted Ed25519 public key independently of the download. The release signer should sign the exact JSON bytes as an Ed25519 message and publish the raw detached signature. A signing service can use OpenSSL's `pkeyutl -sign -rawin` operation with a protected key outside the checkout. Do not reformat the JSON or convert line endings.

```sh
python3 -B tools/wz_report.py verify report.json trusted-release.pub report.sig Wanderzirkus-FM1-WZ26.fwsc
```

Verification requires the report, trusted PEM public key, signature and installer. Optional `--application`, `--loader`, `--elf` and `--map` arguments check corresponding local files too. Only the original path's ELF and map should be supplied. No SDK, build checkout, network, private key or USB connection is needed for verification. A valid signature authenticates the supplied bytes against the trusted key. It does not guarantee freshness or prevent rollback.

## Local evidence on 7 December 2026

Both clean vendor builds at `14d2468` produced identical 580,780-byte applications, 6,493-byte loaders and 609,649-byte installers. The ELF and map digests differed between paths. No symbol sizes or memory totals changed. The [memory layout](layout.md) checks reported the following byte counts.

| Region | Used | Remaining after reserves |
| --- | ---: | ---: |
| Application flash | 580,780 | 784 |
| RAM code with adjacent BSS | 24,444 | 132 |
| Static RAM | 93,180 | 980 |
| Buffer pool | 335,676 | 196 |
| Classic DMA addressing window inside the pool | 32,756 | 11 |

Main and interrupt stack capacities are 24,320 and 7,936 bytes. Each has a separate 256-byte guard. Runtime high-water marks and remaining stack headroom are `null` until measured on hardware.

All five [tests](../../tests/wz_report_test.py) passed with the real build pair and disposable Ed25519 keys. They rejected altered metadata, a wrong public key, a changed signature, a substituted installer, a different map, a bad loader pin, a truncated application, missing stack and DMA symbols and mismatched configurations. Omitting `WZ_REPORT_RUN` skips the real-package test explicitly. No release key was created or used. The test signature was discarded.
