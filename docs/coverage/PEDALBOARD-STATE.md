# Pedalboard state coverage (WP4)

This implementation reconstructs the codec from the saved schema and the empty
WP4 skeleton. No prior uncommitted codec was present in this environment.

## Delivered contract

- `BoardState` offers atomic `encode/decode` for typed snapshots and `save/restore`
  for `BoardModel`, with `juce::var` and JSON string overloads. Failed operations
  leave their output/model unchanged. Model snapshots/replacement use WP2's hooks.
- Schema 1 is current; no earlier schema was shipped, so there is no invented
  migration from schema 0. Invalid/missing schema is rejected. A newer positive
  integer schema loads an empty disabled board and preserves the entire block.
- String restore/save preserves a newer block verbatim until a represented board
  value changes. The var API preserves its complete tree, without promising source
  whitespace that the caller has already discarded. `extractFromHostJson` extracts
  the exact top-level `referencePedals` object before generic host parsing. Absent
  blocks succeed with an empty result; malformed hosts/nonobject blocks/oversized
  blocks fail without overwriting the previous result.
- Strict parsing bounds nesting at 64, rejects trailing input/duplicate JSON keys,
  invalid escapes/nonfinite numbers/integer overflow. Integer parsing uses
  `from_chars`; floating parsing uses explicit C-locale `strtod_l`/`_strtod_l`.
  Serialization uses classic-locale streams with `max_digits10` so
  unknown doubles survive repeated string round trips. Current-schema output is
  canonical JSON; unknown field values survive, while their whitespace/number
  spelling may change. Newer-schema string output retains original spelling.
- Validation covers scalar types, integral enums, normalized controls, finite
  values, numeric bounds, up to 16 instances, nonnull valid UUIDs, duplicate UUIDs,
  exact order membership, loop endpoints, feedback direction/runaway opt-in,
  and eight snapshots. Multiple instances of the same model are valid. Conflicting
  automation slots are assigned in authoritative order, reserving other explicit
  slots before filling omissions. MIDI objects call WP6's `MidiState::validate`.
- Known parameters use descriptor IDs and normalized descriptor defaults. Missing
  models are flagged missing and disabled; all original controls/extras/unknown
  nested fields remain available. Audio bypass creation/publication is WP2's job.
- `BoardSettings.unknown` contains a private envelope (`source`, plus `baseline`
  and `verbatim` for forward state). `source` is the original complete tree, used
  as a merge template. Consumers should edit `midi` and `ui` directly rather than
  interpret or rewrite this envelope. The serializer overlays typed controls onto
  cloned source objects; it never mutates the stored template.
- UI window preference bridges legacy root `window` and `ui.window`; root wins
  on decode, UI edits are mirrored on save, and unknown string choices survive.
- `BoardSnapshots::capture/recall/get` provides indices 0..7. The bank persists under
  `referencePedals.snapshots`; individual snapshots contain the board schema and a
  name, without recursively embedding the bank. Capture and recall validate the
  entire resulting state and share the 256 KiB cap.
- `AssetStore` verifies SHA-256 before writes and reads (path checks stream the
  file rather than allocate its full size), uses same-directory
  temporary files plus atomic replacement, keeps prior targets on failure,
  serializes async work on an owned worker, drains jobs at destruction, and
  reports deduplicated missing/corrupt assets. Persistent references use
  `sha256:<digest>` and contain no user path. Loop audio is never emitted by the
  state codec; audio producers store assets and emit their content references.

## Verification

The focused harness compiles actual BoardModel, PedalRegistry, BoardState,
BoardSnapshots, AssetStore, MidiState, and RefPedalStateTests against real JUCE
core/cryptography. Unused package registration functions are discarded with
function-section garbage collection; no fake JUCE or registry implementation is
substituted. The descriptor used for normalization/audio tests is explicitly a
small test model, not a claim about all shipping registered models.

Pre-UI-bridge focused result: **15 cases, 5,245 checks, 0 failures**, in both the normal
and ASan-instrumented harness. A `-Wall -Wextra -Wpedantic` syntax pass over the
state/snapshot/asset implementation produced no warnings. The additional UI
window-preference bridge passes the normal harness: **16 cases, 5,254 checks,
0 failures**.

Reproduce in this saved environment:

```sh
bash /workspace/luthier-evidence/state/run.sh
bash /workspace/luthier-evidence/state/run-asan.sh
```

Harness source, build commands, and results are under
`/workspace/luthier-evidence/state/`. ASan instruments the codec, asset store,
model/registry, MIDI state, and tests; reused JUCE module objects are not ASan
instrumented. The tests include:

- Atomic rejection of malformed/schema/range/type input and the 256 KiB cap.
- Verbatim forward schema and replacement after an explicit board edit.
- Unknown root/nested fields, unknown styles/mounting, missing models, and
  high-precision vendor numbers.
- Duplicate UUID rejection, legal repeated model IDs, and authoritative order with
  conflicting slots.
- All eight named snapshots across save/restore/recall.
- 1,000 deterministically seeded boards of 0..16 known/missing model instances.
- 500 concurrent complete-generation saves while the other thread replaces state.
- Descriptor defaults, keyed parameters, and bitwise-equal output of a deterministic
  registered test model after restore.
- Asset write/hash failure preservation, blocked rename, SHA-256 empty-blob golden,
  missing references, callback delivery and destruction draining.
- Exact host-block extraction with nested decoys, strings containing braces,
  escaped property names, malformed hosts, and oversized blocks.

## Verified asset reuse — December 2, 2026

Repeated writes of identical content-addressed data previously replaced an already
valid file. Native regression tests reproduced changed modification times for
synchronous, asynchronous and empty-blob writes, and loss of a read-only file's
write-access behavior on the unprivileged Linux test host.

The writer now validates the supplied hash and bytes first, then verifies the
existing target's length and full SHA-256 before returning success without
replacement. Missing, truncated and same-length corrupt targets retain the
temporary-file atomic repair path. Empty targets are verified as well. No API,
saved-state format, audio-thread path, timeout or acceptance threshold changes.

| Native evidence | Tests | Checks | Failures |
|---|---:|---:|---:|
| Original AssetStore with the new regressions | 5 | 58 | 4 |
| Corrected AssetStore with the same regressions | 5 | 58 | 0 |
| Complete focused looper target after GUI/current-master integration | 33 | 14,011 | 0 |

The before/after pair uses identical test, main and pinned JUCE 8.0.10 objects;
both AssetStore variants were compiled with GNU 14.2.0 and `-O0 -DNDEBUG`.
An independent reviewer reran both executables and reproduced those results.
The integrated suite was rebuilt cleanly, with one compiler, against local source
`d5b10f1e87fffb5efaf58615f7a44ebf43f5adc8`. That source preserves GUI PRs #92,
#93 and #94 and master `454bf28a`, including preview PR #110.

The new `RefPedalAssetStoreTests` covers synchronous/queued reuse, invalid caller
input despite a valid target, read-only preservation, corruption/truncation repair,
empty blobs and callback completion during destruction. It is registered in both
the normal test source glob and the existing focused looper target:

```sh
cmake -S scripts/looper_publication_checks -B build-looper -G Ninja \
  -DCMAKE_BUILD_TYPE=Release '-DCMAKE_CXX_FLAGS_RELEASE=-O0 -DNDEBUG'
cmake --build build-looper --parallel 1
build-looper/looper_publication_checks
```

The unchanged `restoreWaitsForOldJobsAndTimeoutKeepsLoop` and
`sparsePartialOverdubPagesPersistAndAccumulateAcrossWraps` cases pass in that Linux
suite. This is functional evidence, not a performance measurement or proof of the
earlier Windows timeout's cause. Windows/macOS integrated qualification and the
hosted ThreadSanitizer run remain required.

### Recovered generic history regression

The generic accepted-layer undo/redo case from
`b1b86117ce089df4ece26d3472e77430ee6093df` is now registered in
`RefPedalPagedLooperHistoryTests.cpp` and the focused target. Its seed
`0x5eeda11`, 100 actions, exact sample comparisons and layer/redo/fault assertions
are unchanged. The new file uses real AssetStore and PagedLooperCore fixtures;
existing allocator assertions and all production code are untouched.

A fresh serial GNU 14.2 / JUCE 8.0.10 build at `-O0 -DNDEBUG`, with local GCC
garbage-collector memory tuning, passed **34 tests / 17,619 checks / zero failures**
on local commit `31f6e59c`. This adds 3,608 checks to the earlier 33-case result.
No deferred model, gesture/conversion implementation or old transport schema was
imported. The historical state branch retains unique work and remains preserved.

## Integration limits

The focused harness does not establish full plugin build acceptance, actual-engine
render equality across restore, transition smoothing/PDC, MIDI PC dispatch to
snapshots, UI restoration, or a TSan-clean full host session. These require the
WP2/WP6/host/UI integration gates. Capture/recall use atomic `replaceAll`, whose
current contract clears undo; undoable snapshot command integration belongs to
WP2. Existing unknown-field values are retained semantically; exact lexical bytes
of current-schema unknown JSON subtrees are not promised.

E56 momentary feedback kill: input `feedback.kill` requires a JSON boolean. Current-schema output always writes false so a held control cannot resume on load; unrelated and nested vendor feedback fields remain preserved. Focused normal suite: 17 cases / 5262 checks / 0 failures (2026-10-24).


macOS 10.13 portability correction: floating `from_chars`/`to_chars` calls were removed because recent Apple libc++ marks them unavailable at the supported deployment target. The parser still checks the complete JSON number grammar first, then calls the correctly rounded C-locale conversion without changing process locale. Representable subnormals are accepted even when libc reports ERANGE; nonfinite overflow and nonzero values rounded to zero are rejected. The immutable C locale is process-lived for concurrent saves. Integer charconv remains unchanged. Emission uses a classic-locale stream at max_digits10 and canonical exponent spelling, preserving signed zero and complete double precision.

Focused normal and ASAN/UBSAN suites: 20 cases / 9456 checks / 0 failures. Added 2060 binary values covering every finite exponent, explicit min/max/subnormal/signed-zero cases, bit-exact string round trips and deterministic repeated serialization, strict malformed/overflow/underflow atomic rejection, and both an actual German comma-decimal C locale and a custom C++ comma/grouping facet. Warning compilation is clean on Linux. macOS deployment10.13 compilation and Free/Pro CI remain pending the coordinator's next build; no deployment target was raised. Evidence: `/workspace/luthier-evidence/state/{test.log,portable-asan-full.log}`.

E62 footswitch mode: direct decode and encode validation require `instances[].extras.midi.fsMode`, when present, to be an int/int64 value0..2; double1.0, fractions, booleans, strings, null and out-of-range values fail atomically. Absence stays absent (consumer defaultLatch0); unknown nested MIDI fields survive. This mirrors BoardModel's engine validator without importing its broader checkpoint. Focused normal state suite:21 cases /9495 checks /0 failures.

Exact runtime-extra key helper: `BoardState::canonicalJson(var,String&,error)` exposes the same portable precision-preserving writer without interpreting a board schema. It preserves deterministic property order, distinguishes tiny opaque doubles (1e-200 versus2e-200), int versus double and signed zero, checks finite JSON/depth/256KiB limits, and leaves output unchanged on failure. This lets E55 runtime/recall comparisons avoid JUCE formatting collisions and preserves updated unknown payloads instead of reusing a stale model-specific template. Focused normal state suite:22 cases /9515 checks /0 failures. The portable writer itself previously passed ASAN/UBSAN20/9456; this small public wrapper's additional20 checks are normal-run evidence. Parent/engine owns consuming it in PedalPool.

Exact known-field overlay follow-up: JUCE NamedValueSet::set compares doubles approximately and can suppress an intentional tiny update or signed-zero change. The codec now directly assigns an existing property while retaining insertion order and cloning the persisted source. Regressions cover tiny mix/feedback/known-parameter updates, -0.0, unchanged opaque vendor values and unchanged source templates. Independent adjacent-double objects (1e-200 and nextafter(1e-200,1.0)) additionally prove distinct canonical keys; the earlier 1e-200 versus2e-200 example alone was not evidence of a JUCE formatter collision. Focused normal suite:23 cases /9533 checks /0 failures. ASAN run:23 cases /9533 checks /0 failures; no sanitizer diagnostics. JUCE shared module objects remain uninstrumented. Evidence: /workspace/luthier-evidence/state/exact-overlay-asan-full.log.


Mac post-prepare exact-state QA: CI run40109481251 / Pro job120918194986 reports only the final byte-equality assertion in HostState.aSessionSurvivesThePrepareThatFollowsIt failing; all9 preceding LFO/step checks pass and the unprepared/prepared comparison passes. No original JSON pair was available, so no field-level cause is claimed. The unchanged coherent b5 Linux binary passes those two original tests:2 cases /11 checks /0 failures. Failure-only diagnostics now retain exact numeric lexemes, sanitized first differing JSON path/types, key order/membership, token/container lengths and first byte offset. Known schema numeric fields may print their original lexemes; all strings, unknown property names and opaque values (including dynamic parameter/extras maps) are redacted. Existing temporary JSON copies are written first, exceptions in diagnostics cannot replace the original false result, and both original test bodies/assertions remain byte-identical.

Diagnostic fixtures:41 checks /0 failures in normal and ASAN/UBSAN; includes signed zero, int/decimal/scientific and adjacent double lexemes, JSON type/order/length, escaped strings/keys, duplicate membership, malformed/deep input and explicit private/opaque redaction. Replacing only HostStateTests.o in the frozen b5 object set passes3 cases /52 checks /0 failures. Root-compatible full-file syntax and root patch apply check pass; -Wall/-Wextra/-Wpedantic helper compilation is clean (the full root include graph has pre-existing comment warnings). Evidence: /workspace/luthier-evidence/state/host-{b5-original-linux,json-diagnostic-normal-test,json-diagnostic-asan-test,diagnostic-b5/test}.log and host-json-diagnostic-manifest.json. Next Mac CI is required to produce the actual differing path; this is diagnostic instrumentation, not a state-reproduction fix or acceptance change.


macOS native failure evidence collection checkpoint: scripts/collect_native_failure_evidence.py marks the first ci_build.sh invocation in a CI job using a timestamp and hash of public job identifiers. Failure collection considers only regular, nonsymlink LuthierTests/LuthierRender .ips/.crash files whose mtimes fall between that boundary and collection, in existing user/system DiagnosticReports and their Retired directories. Directory components/handles remain pinned without following symlinks. Process identity is verified again inside each report. At most32 reports /16MiB each and256 frames per trace are processed; omitted/rejected/unavailable counts and exact absence notes are explicit. Only allowlisted exception/termination metadata, public code-frame identifiers/offsets and referenced image build UUIDs survive; paths, registers, application-specific text, device/incident IDs and unknown fields are omitted. Raw reports and full temporary host-state pairs are never copied or searched. Existing HostState diagnostic lines are independently reconstructed/redacted into host-state-diff.log; unknown property ordinals remain opaque. Previous owned artifacts are cleared on repeat/new-job collection so stale reports do not masquerade as current evidence.

ci_build.sh calls the collector only after test/render failure and exposes collect-failure-evidence for a coordinator-owned macOS failure() workflow step covering early crashes. Existing log upload already includes LOG_DIR/native-failure-evidence; build.yml was not edited in this lane. Native unit exits139/23 remain unchanged even if the collector fails; render-smoke failure still fails the gate and Linux keeps its original path. No debugger rerun, core/ulimit/security/credential changes or test/equality weakening. Python fixture suite:17 tests /0 failures on Linux, including current/wrong-process/age selection, strict directory/file/parent symlinks, stale-output cleanup, privacy injection, absent/malformed/unsupported reports, report cap, job marker reuse and failure exit preservation. Bash syntax/root patch checks pass. Evidence: /workspace/luthier-evidence/state/native-evidence-test.log. This is synthetic/Unix filesystem evidence, not an actual macOS collection pass. Root's workflow call and the next real macOS CI remain required. IPS structure reference: https://developer.apple.com/documentation/xcode/interpreting-the-json-format-of-a-crash-report .


Fresh combined build6 QA (Linux Pro/Release, source280e182a, binary SHA256143e9c59daa6a8c1f1dbd988306f9853bbb60fdaacfb10a540643a1dc407eb67): codec23/9533, selected board snapshot/history/runtime14/8197, StateModel18/130, GuitarMigration+PresetForwardCompatibility6/68, preset-error/block11/63, morph/snapshot5/38 and looper-state4/139 pass. The HostState OR-substring selection runs30 tests/8573 checks including related Jam/Fuzz tests;3 backup checks fail. The original3-case isolated reproduction is3 failures/8 checks. The unreadable-file error fixture returns0 checks under its existing readable-file guard, so permission-denied coverage is not claimed. RefPedalExtraState inventory is0 tests, not a pass; later engine exact-extra consumer hardening remains outside this binary. Original post-prepare exact JSON comparison passes on Linux; no original Mac JSON pair or Mac fix is established.

Backup failure is environmental/test isolation: actual JUCE user-documents resolution is/home/agent/Documents/Luthier/Diagnostics, nonexistent. Its nearest existing ancestor/home/agent is UID1000 mode0700 but W_OK=false and statvfs ST_RDONLY=true. Original TempDiagnostics redirected ErrorLog only, while state backups bypassed that hook. Scoped fix routes backups through ErrorLog::getFolder, whose default remains exactly Diagnostics::getDiagnosticsFolder, and scopes the remaining HostState backup test to a unique temporary diagnostics folder. No HOME/environment/permission change, production fallback path or assertion weakening. New regression checks default lookup/reset,23 restores maintaining the20-file limit and every retained byte.

Private candidate recompiles only HostStateFormat.cpp and HostStateTests.cpp with the exact LuthierTests target flags against819 independently preserved280e object/library inputs. Candidate SHA25659dd19ca2f800b5488bc4a82133deb4b2d59224a3f55e088bca7fa3412bf7806: targeted4/58, full HostState selection31/8623, StateModel18/130 and migration-forward6/68 all pass. Root binary/source were not changed. The earlier invalid overlay used plugin-target flags for HostStateFormat and crashed; its binary/commands/logs are preserved separately and do not qualify the product. Correct-target rebuild resolves that construction error. This candidate is not a new full root build or a Mac result.

DSP-qualified runtime resources contain70 active presets plus4 migration backups generated through unchanged lazy refresh; all1253 preexisting files are unchanged. Full resource manifest SHA2563889c619451ec496668a56b41a9b06409b59fc020c3ba990a769cebe0690d39d matches prior b5. Active70 hashes remain unchanged after these tests. This is controlled test setup, not a recovered/shipped bank. User Documents remains absent after candidate tests. Exact commands, hashes, source provenance, preserved failures, filesystem probe and candidate outcomes: /workspace/luthier-evidence/state/build6-280e/qualification.json and adjacent per-run manifests/logs. Integration and a full rebuild remain the coordinator's next gate.
