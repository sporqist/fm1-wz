# Incremental WZ26 builds

**Keep the clean release build.** Use the [opt-in driver](../../tools/wz_incremental.py) for a verified WZ26 lookup or to experiment with smaller compilation units. In this run, a one-word menu edit still required rebuilding both large core objects. Reusing the other 23 entries barely moved the elapsed time.

## Reproduce

Use the Linux or WSL [reference inputs and environment](reference.md), Python 3.11+, Pillow and [Ninja](https://ninja-build.org/manual.html). A local Git clone with the release tag is required. These commands only build host files.

```sh
# Small synthetic fixtures, including corrupt and incomplete cache entries
python3 tests/wz_incremental_test.py

# Use a new, local directory to measure a cold build and the reference lookup
cache=$(mktemp -d)
python3 tools/wz_incremental.py --cache "$cache" --compare-clean
python3 tools/wz_incremental.py --cache "$cache"

# Example after editing the Bluetooth page locally
python3 tools/wz_incremental.py --cache "$cache" --overlay firmware/src/bt_page.c --compare-clean
```

By default the driver reads **only Git revision `14d2468`**. Select another trusted WZ26-compatible commit with `--revision HEAD`. Include each uncommitted file explicitly with `--overlay` and a repository-relative path. The file must exist in that revision. For the measured UI change, replace the quoted string `"RECOVERY"` in that file with `"RECOVER!"` in a disposable WZ26 checkout. The radio-only probe appends `typedef int wz_experiment_unused_type;` to `firmware/src/ble/headphone_radio.c` and passes just that path as its overlay. Use LF line endings.

The default cache is ignored `build/incremental/`. The driver prints the archive path for each attempt. It preserves the staged inputs and logs even on failure. A comparison occupied about 162 MiB. Use a trusted, private cache on the Linux filesystem. A lock serializes access. The cache is local and unsigned. It provides no protection against an attacker replacing an object and its digest together. A missing dependency, bad checksum or abandoned staging directory fails the run. Select a fresh cache for recovery.

## Dependency boundaries

- The [reference pins](../../tools/wz_reference.py) cover the vendor compiler, linker and packaging tools, SDK archive revision, update tag and expected loader. Only the unchanged frozen release can take the short path. It rechecks the three published digests. It does not rerun the tests. Use `--compare-clean` to exercise the toolchain again.
- On a build, the runner clones the requested revision into empty staging directories and exports the radio SDK from its pinned Git object. The working SDK checkout cannot substitute its own headers. Changes to compiler flags, expanded source and header contents affect the target object keys. Preprocessing runs on every attempted object hit. Absolute include paths and line markers are retained.
- The base build uses a Ninja graph for missing fonts, tables, samples and seek headers. The font key includes both branded PNGs and the font directory. The sample key includes its WAV assets, sample helpers and wave generator. Seek generation depends on the sample key and consumes the generated header. The headphone-specific generation and packing code still runs unmodified.
- Changed inputs always go through both links, the host tests and existing update, boot, memory and packaging checks. Candidate builds never populate the verified release directory. With `--compare-clean` the driver separately invokes the original scripts in a second fresh checkout and compares the app, loader and installer. Inspect only successful runs. Failed attempts can contain partial artifacts.

## Results on 7 December 2026

WSL, Linux x86-64 filesystem, Python 3.13.5, Ninja 1.12.1, vendor bundle 20260730.1. Single wall-clock samples under shared load. The paired driver times include each source clone and both firmware stages. They exclude common SDK export and pin verification. The unchanged lookup records the full driver time.

| Case | Cache hits / misses | Incremental | Original scripts |
| --- | ---: | ---: | ---: |
| Cold reference | 0 / 25 | 38.46 s | 37.42 s |
| Exact reference lookup | Three verified outputs | 0.25 s | — |
| Edited Bluetooth label | 23 / 2 | 36.07 s | 36.33 s |
| Radio-only typedef | 24 / 1 | 25.14 s | 38.13 s |

The isolated radio edit saved 12.99 s in this pair. Only `headphone_radio.o` recompiled. The unused type changed the preprocessed source while leaving the final bytes identical. The menu case spent most of the saved time recompiling the two `felucca.o` objects.

The clean and incremental pairs agreed on every output. The menu edit changed the application SHA-256 to `502eb5bbbde9c9d9cdc699e1879333e9ead58a15355e768b7b18ef9035f155b3` and the installer to `7a48f55dfa404522c2c11e3509b11141358ee2170aee743b368031689c5b75e8`. The pinned loader remained unchanged. Appending a deliberate `#error` to the overlaid `firmware/src/ble/sdkcfg/app_config.h` stopped the warm build at preprocessing. The [host tests](../../tests/wz_incremental_test.py) exercise individual generator changes, transitive sample inputs, cache corruption and failed tasks.

This experiment covers the WZ26 build graph. New generator imports, assembler file inclusions, alternative SDKs and other firmware editions require a dependency review and fresh comparisons. The manual dependency lists and preprocessing cost are reasons to keep the experiment optional. No hardware was flashed.
