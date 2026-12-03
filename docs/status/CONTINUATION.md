# Continue Luthier engineering

Updated December 2, 2026 (Pacific). The owner resumed autonomous implementation,
review, qualification and consolidation. The November 11 pause and integration-branch
instructions in older handoffs are historical. Use this file for current work;
retain dated reports for their evidence.

## Current source

- Default branch: master. This cycle began at e1bb3fb6513cb0aed2e5c4b9b0b0827ec869170f.
- Preview [PR #110](https://github.com/djshellshoxxx/luthier/pull/110) was independently
  reviewed and merged as 454bf28a8d620ec138adbfa65c582b974b9fa83a. Its parents are the
  starting master and reviewed candidate 2782da03530ec0f023420f038ce89c272a84e7f2.
  Its tree matches the locally checked merge, bcd8f4b93a32cd2893b5062792a00453a7d40403.
- That candidate passed all six Free/Pro Linux, Windows and macOS jobs, format
  validators, focused checks and CodeQL. Post-merge
  [Linux CI](https://github.com/djshellshoxxx/luthier/actions/runs/47021329033) and
  [CodeQL](https://github.com/djshellshoxxx/luthier/actions/runs/47021329229) are
  separate qualification records: check their conclusions before claiming an integrated pass.
- Published Beta 3 binaries remain at 3078f78b2352a188741d083e3349d1f59a7c52b0.
  New source does not update that release or establish new binary qualification.
- integration/luthier-completion has no unique commits relative to current master.
  Do not restart that obsolete integration branch or recreate the parked PR stack.
- Coordinator owns remote updates and integration. Storage and CI workers use
  isolated worktrees; reviewers own no production files. Recheck heads and ownership
  before writing. Never force-push a shared branch.

## Active consolidation

| PR / branch | Verified | Next gate |
|---|---|---|
| [#96](https://github.com/djshellshoxxx/luthier/pull/96), agents/luthier/ci/speed | Previous e783c3a8 passed six native jobs, focused checks and hosted release tooling. New CodeQL configuration/guard received independent review; eight regressions passed, including actual C/C++ CMake fixture builds. | Qualify this branch after synchronizing current master. Previous CodeQL exhausted 150 minutes during analysis. Require completed extraction, analysis and upload; fixture success does not close that timeout. |
| [#95](https://github.com/djshellshoxxx/luthier/pull/95), agents/luthier/testing/processor-stress | dcebe39b4667301f2d4ff9dc8699a1d608a90a76 received independent source review; five native jobs passed. | Cancelled macOS Pro was rerun in [46965378044](https://github.com/djshellshoxxx/luthier/actions/runs/46965378044). Require all checks and a coherent rebuild with #110: the continuity member changes the processor's private size. |
| [#98](https://github.com/djshellshoxxx/luthier/pull/98), agents/luthier/audio/effects-chain-retire | Test-only 4dda3c7bb5f6eb0d3ec9c647b67d501640253503 received independent review; five native jobs passed. | Cancelled macOS Pro was rerun in [46882677722](https://github.com/djshellshoxxx/luthier/actions/runs/46882677722). Normal race stress is distinct from sanitizer proof. |
| [#93](https://github.com/djshellshoxxx/luthier/pull/93), agents/luthier/gui/sizing-board | 294b2520ea10f027ff9888b218e01f07340635ec incorporates #92/#94. Its exact Linux screenshot job passed 3 suites / 203 checks; archive checksum verified and representative dock, folded-column and Workshop images inspected. | Windows Free failed two original RefPedalLooperStorage cases; macOS Pro was cancelled. A worker is qualifying verified-blob reuse. Preserve deadlines/assertions; the Windows cause remains unconfirmed until native verification. |

Preserve #92/#94 until #93 qualifies and their tips are confirmed in integrated
ancestry. Keep #91's deferred RC-5 work dormant. Do not activate #72's Pro-trial
policy or #87's credentialed autonomous workflow without the separate owner decision.

## Repairs and evidence limits

The preview repair retains releases before the first render, preserves admitted
fret-note ownership under saturation, and orders Panic across deferred rendering.
Existing callback try-locks remain.

The CodeQL-only build uses RelWithDebInfo with explicit -O0 -DNDEBUG, Pro/GUI paths,
disabled LTO and empty compiler launchers. JUCE appends -O3 to exact Release, so
changing CMAKE_CXX_FLAGS_RELEASE alone is insufficient. The generated-command guard
rejects optimization, caches, missing production translation units and altered
release/edition/GUI definitions. Native release builds and the query suite are unchanged.
A completed hosted analysis is still required. Local full configuration encountered
missing development packages and a memory-killed JUCE helper; neither is a product pass.

The storage repair validates candidate input, verifies the existing file's size and
SHA-256 before reuse, preserves valid read-only blobs, and retains atomic repair of
corrupt/truncated blobs. Local commit 5457092015e35bc15bcf62ef7737c8a98b5da6ef
adds five native regressions: the original writer failed four of 58 checks, while
the corrected writer passed all 58. Both variants used the same test/JUCE objects
and -O0 -DNDEBUG production flags. Failures reproduced unwanted synchronous,
asynchronous and empty-blob replacement and read-only permission loss on Linux.
The complete focused looper suite and Windows/macOS qualification remain separate
pending gates; the original Windows timeout cause is not yet proven.

Local release-tooling execution exposed two GPG signing-fixture failures because
gpg-agent Unix sockets are denied here; a standalone control reproduced that restriction.
Hosted signing fixtures previously passed. An initial serial -O1 component build was
killed under shared-host memory pressure. Pinned JUCE core/cryptography subsequently
built at -O0. These are functional checks, not performance measurements.

The retained [processor campaigns](processor-stress-2026-12-02/README.md) had zero
steady-state discontinuities and observed callback allocations/blocking locks. Campaign
two recorded two edit-window discontinuities. Timing gates were disabled; worst
p99/deadline ratios 0.382, 0.453 and 0.495 exceed the unchanged 0.25 target.
The [phaser CPU criterion](PHASER-QUALIFICATION-2026-12-02.md), bypass measurement
definition, physical listening, DAW/interface soak and controller acceptance stay open.
Windows signing and macOS notarization require configured identities.

Independent review approved the inspected #93 GUI changes. SnapshotGrid still has
pre-existing accessibility work: selection is mouse-driven and its descriptive
component does not provide per-cell keyboard navigation/actions. Do not label the
entire snapshot bank fully accessible.

## Reproduction and working rules

Read CONTRIBUTING.md and scripts/agents/README.md. Use pinned JUCE 8.0.10 and the
shared CLAP pin. Run native tests from their build directory with isolated user
settings per concurrent process.

```sh
python3 -m unittest discover -s scripts -p 'test_codeql_build.py'
python3 -m unittest discover -s scripts/tests -p 'test_ci_parallel_shards.py'
bash -n scripts/configure_codeql.sh scripts/ci_build.sh scripts/agents/shards.sh
# Prepared native host; analysis-only build, not release/performance qualification:
bash scripts/configure_codeql.sh
cmake --build build --parallel 1 --target LuthierTests
```

Do not count a synthetic fixture, source grep, skipped test or queued workflow as a
product pass. Preserve mixed line endings with scripts/fixeol.sh and inspect the diff.

## Execution-ready handoff

Work on djshellshoxxx/luthier as integration coordinator. Fetch master and open PR
heads, read this file and CONTRIBUTING.md, and reconcile live checks for #96, #95,
#98 and #93 against reviewed SHAs. Finish the CodeQL and verified-blob repairs on
existing PR branches; reproduce failures before fixes and retain actual native
results. Assign implementation, review and qualification with explicit file ownership.
Merge only independently reviewed candidates with all required checks passing, then
verify the resulting tree and integrated checks. Recover #92/#94 through #93 before
closing/deleting their refs. Continue with the highest-value verified core defect and
update this existing handoff each cycle.

Preserve append-only parameters, saved-state compatibility, bounded allocation-free
audio callbacks, the one-phaser Add catalogue and dormant legacy compatibility.
Do not change licensing policy, enable credentialed automation, register deferred
pedals, move release tags or close physical/performance acceptance without evidence.
End with at most three progress-summary sentences, distinguish merged from pending
changes, and provide exact remaining gates for the next worker.
