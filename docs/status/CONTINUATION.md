# Continue Luthier engineering

Updated December 2, 2026 (Pacific). The owner resumed autonomous implementation,
review, qualification and consolidation. The November 11 pause and old integration
instructions are historical. Use this file for current work and retain dated reports
for their evidence.

## Current source and ownership

- Master began this cycle at e1bb3fb6513cb0aed2e5c4b9b0b0827ec869170f.
- Independently reviewed [preview PR #110](https://github.com/djshellshoxxx/luthier/pull/110)
  merged as 454bf28a8d620ec138adbfa65c582b974b9fa83a. Its parents are the starting
  master and qualified head 2782da03530ec0f023420f038ce89c272a84e7f2; its tree
  bcd8f4b93a32cd2893b5062792a00453a7d40403 matches the locally checked merge.
- That candidate passed all six Free/Pro Linux, Windows and macOS jobs, format
  validators, focused checks and CodeQL. Separate post-merge
  [Linux CI](https://github.com/djshellshoxxx/luthier/actions/runs/47021329033) and
  [CodeQL](https://github.com/djshellshoxxx/luthier/actions/runs/47021329229) now include fresh post-merge passes. Linux Free passed 3,059 tests / 16,460,412
  checks; Linux Pro passed 3,077 / 16,461,273. Both passed VST3 pluginval and CLAP
  validation (34 passed, zero failed, one warning, nine skipped). CodeQL completed
  successfully. Follow-on Cadence/macOS/possible Windows jobs remain separate gates.
- Published Beta 3 binaries remain at 3078f78b2352a188741d083e3349d1f59a7c52b0.
  New source does not update that release or establish binary qualification.
- Coordinator owns remote updates and merges. Workers use isolated worktrees with
  explicit ownership. Recheck heads before writing; never force-push a shared branch.
- integration/luthier-completion has no unique commits relative to master, but
  remains the base of deferred PRs. Do not restart its obsolete integration stack.

## One combined qualification candidate

Existing [PR #93](https://github.com/djshellshoxxx/luthier/pull/93),
agents/luthier/gui/sizing-board, is the consolidation lane. The previously published
4a931ba2fb3a0dc099c90a0d887c2d598065ccde has tree
fd16ef9d62c4f3ea9a4e61b492c6f5179152eeaa. It includes the reviewed GUI/LIVE and
verified-asset changes, master, original #92/#94 tips and recovered history test.
Its parents are the prior GUI/storage head 88e55bc2 and these three reviewed heads:

| PR / preserved head | Evidence | Outstanding gate |
|---|---|---|
| [#96](https://github.com/djshellshoxxx/luthier/pull/96), 4995cf7bdbdc5343674f4c58632f7a981738eae5 | Eight CodeQL regression tests passed independently. Its real-project generated-command guard passed in hosted CodeQL. Fresh hosted tooling passed all 193 tests, including GPG signing fixtures. | The full CodeQL extraction build completed and analysis/upload are pending. Windows Free and Linux Pro completed builds and early regressions; the six-job matrix remains a separate pending result. |
| [#95](https://github.com/djshellshoxxx/luthier/pull/95), dcebe39b4667301f2d4ff9dc8699a1d608a90a76 | Independent source review; five native jobs passed. Rerun macOS Pro completed its build and entered early tests. | Complete [46965378044](https://github.com/djshellshoxxx/luthier/actions/runs/46965378044), then qualify the combined source. The continuity member changes the processor's private size; never mix stale objects. |
| [#98](https://github.com/djshellshoxxx/luthier/pull/98), 4dda3c7bb5f6eb0d3ec9c647b67d501640253503 | Independent review of the test-only change; five native jobs passed. Rerun macOS Pro completed its build and entered early tests. | Complete [46882677722](https://github.com/djshellshoxxx/luthier/actions/runs/46882677722). Normal race stress is distinct from sanitizer proof. |
| GUI #92/#94, 06799719bad9075c0661cfe80308bddef746ba88 and 4de70f6fce1b082180975932cd8793f05681fe23 | Both complete tips are ancestors of #93. Earlier exact GUI head 294b2520 passed 3 screenshot suites / 203 checks; all 65 PNGs decoded and representative layouts were inspected. | Fresh native tests and images on the combined head. Earlier Windows Free looper failures and cancelled macOS Pro are not relabeled as passes. |

This continuation adds the independently reviewed download-preservation repair below.
Fetch the current PR head before qualification; the earlier 4a931ba2 run cannot
qualify subsequently added source. The local GUI build remains frozen at 8fee2f52,
whose tree exactly equals 4a931ba2, until a coordinated incremental rebuild.

The only #95 merge conflict was adjacent workflow steps. Both processor stress and
GUI screenshot qualification are retained. The original 167-second, six-pass Linux
Free/Pro processor campaign now also runs on same-repository #93 at its exact named
branch, alongside the original #95 condition. No timing gate, query suite, edition or
native platform job was removed. All six platform/edition jobs remain mandatory.

The initial combined-head runs are [native 47031496403](https://github.com/djshellshoxxx/luthier/actions/runs/47031496403),
[CodeQL 47031496335](https://github.com/djshellshoxxx/luthier/actions/runs/47031496335),
[tooling 47031496309](https://github.com/djshellshoxxx/luthier/actions/runs/47031496309)
and [quick 47031496302](https://github.com/djshellshoxxx/luthier/actions/runs/47031496302).
They were queued at the last observation; obtain fresh runs for any newer head.

Original PR reruns use historical merge bases; they do not prove integration with
newer master. Fetch the latest #93 head and check its exact complete matrix before
merging. Primary master remains independent of this unqualified candidate. Close
or remove #92/#94 only after the combined work qualifies and reaches master.

## Implemented repairs and actual evidence

### Asset preservation and looper history

The writer validates incoming bytes/hash before considering reuse, then verifies
existing length and full SHA-256. Valid files retain their identity and permissions;
missing, truncated and same-length corrupt files retain atomic repair. No public
API, state format, callback path or timeout changed.

- Original writer: five new native cases, 58 checks, four failures.
- Corrected writer with identical test/JUCE objects and production flags:
  five cases, 58 checks, zero failures. An independent reviewer reran both.
- Clean GUI/master plus storage integration: 33 focused cases, 14,011 checks,
  zero failures. Both original Windows-failing cases passed locally unchanged.
- Recovered the generic seeded undo/redo case from b1b86117ce089df4ece26d3472e77430ee6093df
  in a separate test file. Its seed, 100 actions and exact audio/count/fault assertions
  are unchanged. The fresh focused suite passed 34 cases / 17,619 checks / zero
  failures on local commit 31f6e59c. Existing allocator tests and production sources
  were untouched; this adds 3,608 checks.
- These are Linux functional results using GNU 14.2, JUCE 8.0.10 and -O0 -DNDEBUG.
  The last build used local GCC garbage-collector flags after host OOM/recovery.
  They are not performance measurements. The original Windows timeout cause remains
  unconfirmed; native Windows/macOS qualification is still required.

Details: [state/asset coverage](../coverage/PEDALBOARD-STATE.md).

### Download preservation

`UpdateDownloader` deleted a predictable `.part` path and JUCE's final move deleted
any destination created while fetching. The repair acquires a unique staging
directory atomically, closes the completed stream, then publishes without replacing
an existing name. Definite name collisions retry; only owned staging is cleaned.
Linux/macOS can use a non-overwriting hard link when exclusive rename is unsupported.
Filesystems supporting neither operation report a save error and direct the user
to the existing Release notes/browser path; no unsafe check-then-rename fallback.
Windows uses a same-volume move without replacement or copy flags.

- Five deterministic native regressions reproduce partial-file deletion on success
  and failure, late file/directory replacement, and overlapping download loss.
- Original writer: five cases / 33 checks / 13 failures. Repaired writer: the same
  five compiled test/main/JUCE objects, 33 checks / zero failures. An independent
  worker reran both binaries and verified the shared object hashes. GNU 14.2,
  `-O0 -DNDEBUG`, freshly built normally patched JUCE 8.0.10; functional evidence.
- A sixth Unix regression forces native collision retry using a dangling symlink.
  Its full test translation unit was externally killed during compilation, with no
  C++ diagnostic. A monitored retry sampled 141,020 KiB RSS and at least 1.16 GiB
  reported available memory; the kill's cause is unproven. The writer itself then
  compiled successfully at 182,508 KiB maximum child RSS. Do not relabel the sixth
  case as executed or infer an OOM cause from the signal alone.
- Independent source review approved native declarations, ownership, error paths,
  test coverage and the existing browser recovery control. Windows/macOS native
  execution and the sixth case remain required gates. Run normal `LuthierTests Updates`
  on the final combined source; five-case component results are not a full suite.

The new regressions are in `Source/Tests/UpdateDownloaderTests.cpp`; the existing
installer tests and assertions are retained. No network policy, signature, activation,
parameter, audio callback, or release artifact changes are part of this repair.

### LIVE snapshot selection

All 128 slots now have labeled, selection-only accessibility actions and one
keyboard traversal stop. Arrows/Home/End follow responsive rows, focus is visible,
and selection/Tab escape reveals the focused control. Ctrl/Cmd+K, LIVE, Enter uses
the existing search path to enter the bank. Recall/capture/clear remain separate.
Seven new catalog labels match their built-in fallbacks.

The exact six-file change received independent review. Production, localization
and four new test cases passed syntax checks in both Pro and Free; the four new
GUI cases have not yet executed locally. The native build lane successfully
configured the full product after environment recovery, built and executed juceaide,
and verified an authenticated loopback X display connection with Unix transports
disabled. Full coherent LuthierTests compilation/runtime remains the next gate.

Default global shortcuts and the owner's Tab binding outside the bank are preserved.
A pre-existing ancestor Viewport limitation for arbitrary rebound navigation keys
remains. Do not claim NVDA/VoiceOver/Orca runtime certification from source or syntax
checks.

### CodeQL and native CI

Analysis uses RelWithDebInfo with -O0 -DNDEBUG, Pro/GUI paths, no LTO or compiler
launchers, and disabled ccache. Exact Release would append JUCE's later -O3.
The guard checks actual generated commands for every production Source translation
unit, optimization/cache/LTO flags and release/edition/GUI definitions. The full
LuthierTests target and normal query suite remain enabled.

Fresh [hosted tooling](https://github.com/djshellshoxxx/luthier/actions/runs/47024450794)
passed 193 tests on 4995cf7b. Earlier local 183/185 results included two GPG-agent
socket failures; hosted signing fixtures passed. The
[CodeQL run](https://github.com/djshellshoxxx/luthier/actions/runs/47024450721)
passed real-project setup/guard and completed its full target build before entering
analysis. The earlier 150-minute timeout is not closed until analysis/upload complete. Focused sanitizer and native matrix results remain separate.

## Preserved scope and remaining release gates

Keep #91's deferred RC-5 work dormant. Do not activate #72 trial policy or #87's
credentialed automation without a separate owner decision. Preserve append-only
parameters, saved-state compatibility, bounded audio callbacks, the one-phaser
Add catalogue and dormant legacy load compatibility.

Historical state branch a0733cf3 retains substantive excluded Ditto/gesture/conversion
work and must not be retired after recovering one generic test. Its codec is already
present; master's newer snapshot undo/runtime capture and schema-2/stopped-restore
semantics must win. The old engine branch also contains historical evidence; all
137 of its RefPedal test names are present among master's 551 at 454bf28a, which
does not establish whole-branch equivalence or authorize dropping unique work.

The [processor campaigns](processor-stress-2026-12-02/README.md) recorded zero
steady-state discontinuities and observed callback allocations/blocking locks.
Campaign two had two edit-window discontinuities. Timing gates were report-only;
worst p99/deadline ratios 0.382, 0.453 and 0.495 exceed the unchanged 0.25 target.
The [phaser CPU criterion](PHASER-QUALIFICATION-2026-12-02.md), bypass measurement
definition, physical listening, DAW/interface soak, clean installation/recall and
controller acceptance remain open. Windows signing and macOS notarization need
configured identities. Existing callback try-locks remain.

## Local resource checkpoint

The active coherent GUI build retains all production/JUCE/header-check objects.
An independently reviewed earlier-runner plan preserves the original link ordering,
normal TestMain, allocation and lock interposers, X-atom initializer and Resources,
while selecting the requested LIVE/Theme/Search/lifecycle/retirement/processor and
installer cases. Its output is separate from the full LuthierTests target; neither
successful linking nor execution is claimed at this checkpoint.

Disk capacity required retiring the completed, clean local assets, CI-review and
LIVE-access worktrees. Their implementation commits remain preserved; original
asset/native objects, binaries, logs and CI configure evidence were archived with
SHA-256 manifests under `evidence/retired-worktrees` in the coordinator scratch root.
Active GUI/download worktrees and canonical patched JUCE were retained. No remote
branch or PR was deleted. Continue with one compiler, resource guards, and exact
source/tree checks; unrelated projects and their artifacts are outside this cleanup.

## Reproduction and execution-ready handoff

Read CONTRIBUTING.md and scripts/agents/README.md. Use pinned JUCE 8.0.10 with the
repository's normal patches and shared CLAP pin. Isolate user settings per native
process and run tests from their build directory.

```sh
python3 -m unittest discover -s scripts -p 'test_codeql_build.py'
python3 -m unittest discover -s scripts/tests -p 'test_ci_parallel_shards.py'
bash -n scripts/configure_codeql.sh scripts/ci_build.sh scripts/agents/shards.sh
cmake -S scripts/looper_publication_checks -B build-looper -G Ninja \
  -DCMAKE_BUILD_TYPE=Release '-DCMAKE_CXX_FLAGS_RELEASE=-O0 -DNDEBUG'
cmake --build build-looper --parallel 1
build-looper/looper_publication_checks
```

Continue as integration coordinator: fetch master and current #93/#95/#96/#98 heads;
read this handoff, reconcile live checks against exact SHAs, and finish the combined
coherent build. Run SnapshotGridAccessibility, existing LIVE/Theme/Search/lifecycle
cases, all six new download cases where supported, processor stress, retirement
and the full required native matrix/validators. Preserve the frozen GUI build until
its owner can switch source and rebuild coherently; the download repair needs its
one production object and newly registered test object in that subsequent build.
Audit any failure, repair it without relaxing gates, independently review and retest.
Merge only qualified candidates, verify the resulting tree and integrated checks,
then consolidate redundant PRs/refs without losing unique or deferred work. Use
fresh workers with explicit ownership and continue the highest-value actionable
defect. Update this existing handoff, distinguishing actual passes, pending results
and physical/environment blockers. Do not move release tags or publish new binaries
as part of a source-only qualification claim.
