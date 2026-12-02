# Linux Pro processor stress qualification

Two independent launches of the Release Pro instrument passed the full six-pass functional campaign. A 48 kHz control ran without edits for 16.7 seconds. Five further passes each ran at least 30 seconds while a second thread changed presets, pedal order and parameters. The two runs used the same seed, 20903, and exercised all ten callback sizes from 1 to 2,048 samples.

| Observation | First run | Second run |
| --- | ---: | ---: |
| Tests and assertions passed | 2 / 40 | 2 / 40 |
| Runner elapsed time | 169.9 s | 170.6 s |
| Rendered callback blocks | 5,102,559 | 4,944,467 |
| Rendered frames | 2,330,336,081 | 2,258,130,250 |
| Attempted edits | 18,653 | 18,281 |
| Detected steady-state discontinuities | 0 | 0 |
| Detected edit-window discontinuities | 0 | 2 |
| Detected note-window discontinuities | 0 | 0 |
| Observed audio-thread allocations, blocking locks and file accesses | 0 / 0 / 0 | 0 / 0 / 0 |
| Non-finite and out-of-range samples | 0 / 0 | 0 / 0 |
| Largest RSS growth after warmup | 21.3 MiB | 9.9 MiB |
| Worst p99 time divided by the audio deadline, blocks ≥64 | 0.382 | 0.453 |
| Deadline overruns, blocks ≥64 | 431 | 836 |

The shared Linux host used GCC 14, JUCE 8.0.10, Xvfb and an AMD EPYC 9V74. The diagnostic recorded callback timing with the dedicated performance gates disabled. The highest p99 ratio in each run exceeded the 0.25 dedicated-machine threshold. Free, other operating systems, sanitizer builds and real-time performance require separate measurements.

## Source and command

The runner linked the complete production instrument with its real test main, allocation and pthread lock probes, and the changed test suites. The base was `ecef2ab973870b41d26acff3b9fe97ff7712f699`. The tested PR source is public at `f8d206cb29ae5fa0acc4799d44c0b763839c6341`. The reports record local integration commit `c9d182439b0d479d7fa1751d9c73e4dc5160178f`. The following operation on the two public inputs reproduces the same source tree, `f6e0ef02f8236b336629724d6649575d7b36ed35`.

```sh
git merge-tree --write-tree ecef2ab973870b41d26acff3b9fe97ff7712f699 f8d206cb29ae5fa0acc4799d44c0b763839c6341
```

With that tree checked out, build the normal Pro test target and run the same selector with an X display. Use a different JSON filename for each run.

```sh
cmake -S . -B build-pro -DCMAKE_BUILD_TYPE=Release -DLUTHIER_EDITION=PAID -DLUTHIER_LTO=OFF
cmake --build build-pro --target LuthierTests --config Release
env -u LUTHIER_PERF LUTHIER_SOAK=1 LUTHIER_STRESS_SECONDS=167 \
  LUTHIER_GIT_SHA="$(git rev-parse HEAD)" LUTHIER_STRESS_JSON="$PWD/linux-pro-run.json" \
  xvfb-run -a build-pro/LuthierTests_artefacts/Release/LuthierTests ProcessorStress
```

The JSON files are the original runner output. The console logs substitute the relative JSON filename for the local output path. Each report contains the rate, block-size distribution, timing, memory, edit counts and classified events for all six passes. [First report](linux-pro-run-1.json) · [First console log](linux-pro-run-1.log) · [Second report](linux-pro-run-2.json) · [Second console log](linux-pro-run-2.log) · [Campaign design](../../perf/PROCESSOR_STRESS.md)
