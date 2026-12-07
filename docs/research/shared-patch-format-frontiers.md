# Portable synth patches for the FM-1

> Historical cloud research from 7 December 2026. Measurements and proposals refer to the cloud working tree. These notes do not describe a verified release or authorize Stage 2.

For the proposed synthesis-only edition, give each patch **one portable sound definition and one independently versioned rendering contract**. Give each track a project-local patch assignment. Editing a shared patch from a track forks and reassigns it in one host-accepted operation. Explicit linked editing can change every reference after showing the affected tracks. A step lock or recorded lane addresses the track and a stable engine parameter. It does not silently fork a patch. [Shared project design](session-state-opportunities.md) · [Design overview](README.md)

## What contemporary music software gets right

| Primary source reviewed on 7 December 2026 | Evidence and consequence for the FM-1 |
|---|---|
| **CLAP 1.2.11** | A stable parameter ID is the automation target. The interface distinguishes an absolute parameter value from modulation, supports per-note targets and carries sample offsets inside a process buffer. Its author guidance favors storing plain values and modulation in plain-value deltas. Persist a snare decay in an agreed quantized time unit, give pitch an explicit interval unit, and give discrete oscillator types permanent numeric choices. A logarithmic knob curve belongs to the panel. Store the base value once. A held-step lock and ongoing modulation have their own lifetimes. CLAP's transient pointer cookie is an example of a lookup optimization that must stay inside one process. [Parameters](https://github.com/free-audio/clap/blob/1.2.11/include/clap/ext/params.h) · [Events](https://github.com/free-audio/clap/blob/1.2.11/include/clap/events.h) |
| **LV2 State, URID and Patch** | LV2 State distinguishes a block safe to copy inside a process from a portable value. Hosts can map names to fast integer IDs during execution. LV2 Patch names a subject, property and value for an absolute Set and can correlate requests with replies using a sequence number. For WZ, ship a registry of permanent numeric IDs, then resolve them to compact indexes once when loading. A guest request ID identifies a retry. The host commit sequence orders accepted changes. These identifiers serve different jobs. [Portable state](https://github.com/lv2/lv2/blob/v1.18.10/include/lv2/state/state.h) · [URI mapping](https://github.com/lv2/lv2/blob/v1.18.10/include/lv2/urid/urid.h) · [Patch operations](https://github.com/lv2/lv2/blob/v1.18.10/lv2/patch.lv2/patch.meta.ttl) |
| **DAWproject** | Its schema gives automation targets a reference to a parameter, makes real-valued units explicit and gives automation points an interpolation mode. Its format can carry plug-in state alongside automation. Give the FM-1 a sound object for each patch and references with duration or interpolation for lanes and locks. The desktop editor can map those objects to an interchange format. The device only needs the schema subset it can play. [Project schema](https://github.com/bitwig/dawproject/blob/ee4dcdde75940f30e14e55401a26955a58b8322b/Project.xsd) · [Format and examples](https://github.com/bitwig/dawproject/blob/ee4dcdde75940f30e14e55401a26955a58b8322b/README.md) |
| **MIDI-CI Property Exchange** | The MIDI Association publishes separate rules for initiator/responder exchanges, discoverable resources, program lists and device-state snapshots. That division maps well to an external librarian. An editor could list patches and request or supply a snapshot through an adapter to the project model. Internal Wi-Fi needs additional guarantees for ordering and musical deadlines. A device-state exchange grants neither sample-time scheduling nor a common voice algorithm. The source reviewed here is the Association's publicly accessible specification descriptions. [Common rules](https://midi.org/common-rules-for-midi-ci-property-exchange) · [Foundational resources](https://midi.org/property-exchange-foundational-resources) · [Program list](https://midi.org/property-exchange-programlist-resource) · [Device state](https://midi.org/property-exchange-get-and-set-device-state) |

The tree already gives factory presets stable UIDs. It also maps a user preset to a physical slot and identifies multiple engine-specific controls as `P_E0..P_E7`. Two engine types can legally give the same edit slot entirely different meanings. Model changes already force the motion system to guard these fields. Migrate by the old engine, old control ID and old defaults together. Preserve unsupported assignments as inactive data in the editor and name them to the player. A store-and-recall test on two FM-1s should use deliberately different local user banks. [Preset identities](../../firmware/src/presets.c) · [Parameter positions](../../firmware/src/core.h) · [Motion and locks](../../firmware/src/motion.c)

## Suggested record, identifiers and replay

| Identifier or value | Scope and behavior |
|---|---|
| Engine family, sound revision, parameter ID | The registry assigns permanent IDs per engine family. The sound revision pins the DSP algorithm, value interpretation, defaults, smoothing law and modulation order. Retire enum choices without recycling their values. Keep a render-compatibility declaration distinct from the version of the container's grammar. |
| Project patch ID and patch revision | A local name, assignment and revision distinguish edits to the project object. A stable project ID scopes the patch ID across Save As and reconnect. Importing into a different project remaps IDs and their references consistently. Patch renaming need not invalidate cached sound bytes. |
| Sound digest | Compute over a domain-separated object type, format revision and exact canonical sound bytes, including referenced engine revision. Keep a digest separate from the human name, RAM index and destination flash slot. Two separately named patches may share identical immutable sound bytes. Qualify an existing cryptographic hash implementation or a small BLAKE2s candidate on target. A 128-bit digest adds 16 bytes to a manifest entry and can be transmitted once per sound, independent of the number of lock points. CRC remains suitable for detecting flash errors. [BLAKE2s specification](https://www.rfc-editor.org/rfc/rfc7693) |
| Performance event identity | A host-accepted durable recording has a persistent musical event ID. A transport epoch and a per-peer request ID can change after reconnect. Derive a re-playable hit's random input from its stored identity and project seed, including repeat/ratchet index and a purpose tag. An ephemeral improvised hit gets a new identity, retained when recorded. |
| Relative turns, preview and transport | Resolve relative encoder motion locally against a versioned target. Propose an absolute value with its expected revision. Coalesce only replaceable uncommitted values between boundaries. Order a hit between two changes so both renderers read the same value at note-on. An audition or local cursor need not dirty the shared project. |

Store a single logical `fork, update parameter, assign track` transaction if the patch is shared. Check both the assignment and patch revision before forking. Allocate the new ID once in the accepted transaction, so retry after a lost reply preserves the fork. A stale patch assignment or concurrent linked edit should return current affected identities for rebasing. A track-bound lane may follow the fork automatically if its semantic parameter and units are still compatible.

Use an explicit replay ordering key for accepted changes at the same musical instant. A host sequence resolves ties among accepted events, and the engine specifies the order of control interpolation, modulation, triggers and sample generation. Persist the sample rate/time mapping, exact integer curve and tie policy with the render revision. CLAP's block-relative offset is a useful renderer interface. A saved event needs a musical coordinate or project-sample coordinate independent of how the current build divides its audio blocks. [CLAP audio event header](https://github.com/free-audio/clap/blob/1.2.11/include/clap/events.h) · [Current live scheduler](../../firmware/src/bt_live.c)

## A compact format worth testing

I would prototype **deterministic CBOR with a restricted integer-only schema for durable patch objects**, paired with compact fixed-format live events that reference the already agreed project and patch revision. This gives tools a standard parser and gives the device a bounded decoder. An audited handwritten subset and schema-generated code can be compared on the same golden corpus. Decode in the foreground into fixed-size render structures, validate, then install at the agreed musical boundary. No codec or heap traversal belongs in the audio callback.

This candidate sound object has five fields, in order. The examples below use small illustrative engine/parameter IDs. The 32-parameter namespace is an experimental bound. A production schema can widen permanent IDs while retaining a separate cap on the number of active overrides. Field meanings, allowed modulation sources, route ordering, default elision and supported engine revisions belong to the application profile in addition to the grammar.

```cddl
sound = [
  format: 1,
  engine: 1..255,
  sound-revision: 1..65535,
  overrides: { * 0..31 => -32768..32767 },
  routes: [ *8 route ]
]
route = [source: 0..31, target: 0..31, depth: -32768..32767]
```

RFC 8949 §4.2.1 requires preferred encodings, definite lengths and bytewise lexicographic map-key order. With nonnegative integer parameter keys that order is ascending numeric order. Restrict key and value types, reject duplicate keys, reject trailing data, reject out-of-range values and omit overrides equal to the pinned default. Define whether route execution order is audible. When it is, preserve the order as part of the sound. Fixed-point saturation can make reorderings audible. Define how to distinguish a required sound feature from optional editorial metadata, and keep metadata extension bytes out of the sound record. A recognized parameter whose value is unsupported by this render revision must produce an explicit incompatibility result. [Core deterministic encoding](https://www.rfc-editor.org/rfc/rfc8949#section-4.2.1) · [CDDL](https://www.rfc-editor.org/rfc/rfc8610) · [CDDL grammar update, November 2024](https://www.rfc-editor.org/rfc/rfc9682)

Library names do not guarantee canonical bytes. Nordic's zcbor documents that its canonical option enforces some rules but does not check map-key ordering, and that canonical encoding can increase code and state backups. An FM-1 decoder can cheaply enforce strictly increasing keys and unique IDs with a single previous-key variable. Protocol Buffers' own documentation says deterministic serialization can change across library versions or schema changes. An immutable content digest needs a fully specified canonical representation even if a general serializer offers a deterministic switch. [zcbor canonical behavior](https://github.com/NordicSemiconductor/zcbor#canonical-encoding) · [Protocol Buffers serialization guarantees](https://protobuf.dev/programming-guides/serialization-not-canonical/)

### Actual byte counts

I encoded three synthetic patch bodies on the host. **Sparse CBOR** is the five-field record above. **Bitmap CBOR** substitutes a four-byte mask and an ascending-ID value array for the map. **Fixed binary** stores one byte each for format, engine and override count, two bytes for sound revision, one unsigned-byte ID plus a signed 16-bit value per override, then one route-count byte and four bytes per route. The host's independent libcbor 0.10 parsed and re-serialized all six CBOR objects byte-for-byte.

| Engine 7, sound revision 2 | Sparse CBOR | Bitmap CBOR | Fixed binary |
|---|---:|---:|---:|
| Initialized patch, defaults, zero routes | 6 B | 11 B | 6 B |
| Snare, four overrides and two modulation routes | 27 B | 28 B | 26 B |
| Stress case, all 32 parameters overridden and two routes | 120 B | 85 B | 110 B |

The snare's overrides are `{1: 240, 4: 36, 9: -6, 17: 900}`. The two routes are `[3,9,-12]` and `[4,17,48]`. In the dense fixture, IDs 0–31 cycle through values `[-6,36,240,900]`. The exact sparse snare bytes below make a portable compatibility fixture. These counts exclude the name, project ID, digest, manifest entry, framing, checksums and decoder. They predict neither application flash savings nor radio latency.

```text
85 01 07 02 a4 01 18 f0 04 18 24 09 25 11 19 03 84 82 83 03 09 2b 83 04 11 18 30
```

Start with a single sparse encoding for the immutable patch hash. If a substantial real patch corpus exhibits high density, use bitmap packing as a negotiated transfer representation or give it an explicitly versioned unique canonical selection rule. Allowing writers to choose either encoding freely would split hashes for the same musical object. The existing factory preset reader already knows the value of default elision. Pinning defaults to a sound revision makes that optimization reproducible across releases. [Factory preset reader](../../firmware/src/presets.c)

## The first qualification

1. **One vertical slice.** Author one snare, automate wire decay on a single step, fork the snare on the guest, rename it and save to different physical slots. Check equal sound digests across panels and editor. Check independent names and unchanged sibling assignments after the fork.
2. **Codec and migration matrix.** Compare generated versus minimal C decoder with the product PI32v2 compiler. Measure incremental linked flash, worst stack, scratch and foreground install time on maximum records. Validate goldens on C and editor, default explicit/omitted, map permutation, duplicate IDs, wrong units, unknown engine, inactive legacy locks and power interruption. Choose the simplest format whose total cost fits.
3. **Two renderers, one take.** Replay in varied block sizes on two hosts from the same reset state with a trigger between two writes, model change, parameter lock, saturation, probability and ratchet. Require identical pre-output PCM. Separately measure late-join behavior with ringing tails and both Bluetooth headsets while Wi-Fi carries missing patch bodies.
4. **External interchange after the model settles.** A desktop editor can import/export named patches and later expose MIDI-CI resources or DAW automation. Keep one validator, schema revision and conversion table across import, session proposal and named save. A resource listing does not grant another device permission to replace a project or a user's patch library.
