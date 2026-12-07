# Session sample identity

Host simulation on `2197cf3` plus the two resolver changes. No physical FM-1
was connected or flashed for this test.

## Live playback

The manifest now includes a sampler SET lock on a dark step, motion with
playback disabled, and recorded layer levels or SET modulation depths that
can wake a bank. Turning on a step, applying a variation or enabling motion
can make those values audible immediately. The scanner visits the current
lock bank once for every candidate set, including when a variation is cued.
Song rows retain their engine check. A staged slot has its own patch and
locks. A silent layer with no positive level event still costs no live bank.

A project that contains a dormant reference to an installed bank can now
need a stopped transfer before playback. A guest with no free slot may have
to make space or use time sync. User banks are never evicted by the resolver.
This change does not negotiate new user banks during playback.

## Saved projects and compatibility

The lock file permits values from other engines. For example a stored value
of 127 becomes the last user bank when played as sampler SET. Previously
the guest could save it without checking or relocating that bank. Discovery
and import now use the same bounded selector. When the bank moves, the
importer writes the physical selector. Identity mappings preserve the raw
lock. Non-sampler engine controls are unchanged.

Sample-set modulation, user sampler presets and external song rows still
require matching absolute dependencies where the saved project cannot
safely relocate the references. Preset data is not rewritten. The wire and
storage formats are unchanged. A legacy recovery checkpoint whose dependency
digest omitted a clamped bank can fail validation. The old checksum cannot
prove which samples were present. Preserve the original backup and use the
matching earlier build to recover it to a named slot before upgrading.
Named slots do not depend on this checkpoint digest.

## Reproduce

```sh
python3 tools/build.py --gen-only
for wifi in 0 1; do
    cc -O1 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src -Ifirmware/hal \
        -DWZ_WIFI_SESSION=$wifi tests/wz_sample_dependencies.c -lm -o build/deps$wifi
    build/deps$wifi
done
python3 tests/session_replica_test.py
```

Both host binaries passed. Each compared all four SET routes against
`lfo_slot` over 129 signed depth values, four base sets and both signal
extremes (4,128 cases). The fixture exercised disabled locks and motion,
layer activation, model mismatch, preset and modulation restrictions, plus
physical remaps 0 to 2 and 2 to 0 with occupied personal banks. Before the
file fix the clamped selector failed the dependency-key assertion.

The complete replica suite passed, including stopped transfers with either
host, a role swap, saved project routing, recovery, loss, corruption and a
full guest with an unused silent layer. The two simulated engines produced
262,144 identical stereo frames per direction. Standalone packaging and
boot checks passed for the Wi-Fi candidate (574,980 image bytes, 91,320
bytes of data and BSS) and classic build (579,116 and 93,212 respectively).
These are isolated builds, not measurements of the final merged release.
