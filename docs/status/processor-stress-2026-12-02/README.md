# Linux Pro processor stress qualification

Three Linux Pro launches passed the full six-pass functional campaign. The third exercised the fix for hosts that save immediately after sending automation. A 48 kHz control ran without edits for 16.7 seconds. Five further passes each ran at least 30 seconds while a second thread changed presets, pedal order and parameters. All three runs used the same seed, 20903, and exercised all ten callback sizes from 1 to 2,048 samples.

| Observation | First run | Second run | After host-save fix |
| --- | ---: | ---: | ---: |
| Tests and assertions passed | 2 / 40 | 2 / 40 | 2 / 40 |
| Runner elapsed time | 169.9 s | 170.6 s | 168.6 s |
| Rendered callback blocks | 5,102,559 | 4,944,467 | 4,731,357 |
| Rendered frames | 2,330,336,081 | 2,258,130,250 | 2,160,800,326 |
| Attempted edits | 18,653 | 18,281 | 17,343 |
| Detected steady-state discontinuities | 0 | 0 | 0 |
| Detected edit-window discontinuities | 0 | 2 | 0 |
| Detected note-window discontinuities | 0 | 0 | 0 |
| Observed audio-thread allocations, blocking locks and file accesses | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 0 |
| Non-finite and out-of-range samples | 0 / 0 | 0 / 0 | 0 / 0 |
| Largest RSS growth after warmup | 21.3 MiB | 9.9 MiB | 15.5 MiB |
| Worst p99 time divided by the audio deadline, blocks ≥64 | 0.382 | 0.453 | 0.495 |
| Deadline overruns, blocks ≥64 | 431 | 836 | 734 |

All runs used JUCE 8.0.10 and Xvfb on a shared AMD EPYC 9V74 Linux host. The first two used GCC 14. The diagnostic recorded callback timing with the dedicated performance gates disabled. The highest p99 ratio in each run exceeded the 0.25 dedicated-machine threshold. Free, other operating systems, sanitizer builds and real-time performance require separate measurements.

## Synchronous host saves

The unchanged `HostState.theSameParametersGiveTheSameStateHoweverTheyArrived` regression writes identical seeded parameters to two instances. One processes five 512-sample blocks at 48 kHz before saving. The other saves without processing. Before the fix, both editions failed this test in hosted Linux CI. The local Pro reproduction returned 72,246 and 72,253 bytes. The first difference was the selected guitar reference at byte offset 43,597. The bridge now applies a pending structural edit when the host saves on the message thread, even before the timer posts its update. Both instances then returned identical 72,253-byte states. [Original hosted check](https://github.com/djshellshoxxx/luthier/actions/runs/46881961322) · [Fix](https://github.com/djshellshoxxx/luthier/commit/1df02561788efb8bfce49da4b5faa2db300b36fa)

The corrected instrument passed the 18 host-state tests and the parameter-bridge audio-thread lock regression, totaling 8,558 checks. With both host-latency tests and the render-continuity regression included, 22 tests passed 8,587 checks. Each named test ran in its own process.

Run three used the complete GUI-enabled processor translation unit compiled with Clang 19.1.7 at `-O3`, linked with the existing GCC 14 Release DSP, stress harness, allocation hooks and JUCE objects. The unchanged host-state fixture used Clang `-O1`. Compiler output for both state capture methods matched byte-for-byte with and without precompiled headers. The shared compiler queue was idle for the campaign. The process used `MALLOC_ARENA_MAX=2` and `MALLOC_TRIM_THRESHOLD_=131072`. An earlier diagnostic run on the shared worker ended with SIGKILL after four passes in 108.1 seconds.

## Source and command

The runner linked the complete production instrument with its real test main, allocation and pthread lock probes, and the changed test suites. The base was `ecef2ab973870b41d26acff3b9fe97ff7712f699`. For the first two runs, the PR source is public at `f8d206cb29ae5fa0acc4799d44c0b763839c6341`. Those two reports record local integration commit `c9d182439b0d479d7fa1751d9c73e4dc5160178f`. The following operation on the two public inputs reproduces the same source tree, `f6e0ef02f8236b336629724d6649575d7b36ed35`.

```sh
git merge-tree --write-tree ecef2ab973870b41d26acff3b9fe97ff7712f699 f8d206cb29ae5fa0acc4799d44c0b763839c6341
```

Run three combines the same baseline with the synchronous host-save fix. This merge produces tree `3ee30b365b803947489eae57dddf60f7c812f691`. Its runner records the public PR head in the JSON.

```sh
git merge-tree --write-tree ecef2ab973870b41d26acff3b9fe97ff7712f699 1df02561788efb8bfce49da4b5faa2db300b36fa
```

With the selected tree checked out, build the normal Pro test target and run the same selector with an X display. Use a different JSON filename for each run.

```sh
cmake -S . -B build-pro -DCMAKE_BUILD_TYPE=Release -DLUTHIER_EDITION=PAID -DLUTHIER_LTO=OFF
cmake --build build-pro --target LuthierTests --config Release
env -u LUTHIER_PERF LUTHIER_SOAK=1 LUTHIER_STRESS_SECONDS=167 \
  LUTHIER_GIT_SHA="$(git rev-parse HEAD)" LUTHIER_STRESS_JSON="$PWD/linux-pro-run.json" \
  xvfb-run -a build-pro/LuthierTests_artefacts/Release/LuthierTests ProcessorStress
```

The JSON files are the original runner output. The console logs substitute the relative JSON filename for the local output path. The third console log omits a final empty line. Run `sha256sum -c SHA256SUMS` in this directory to verify all six files. Each report contains the rate, block-size distribution, timing, memory, edit counts and classified events for all six passes. [First report](linux-pro-run-1.json) · [First console log](linux-pro-run-1.log) · [Second report](linux-pro-run-2.json) · [Second console log](linux-pro-run-2.log) · [Third report](linux-pro-run-3.json) · [Third console log](linux-pro-run-3.log) · [Checksums](SHA256SUMS) · [Campaign design](../../perf/PROCESSOR_STRESS.md)
