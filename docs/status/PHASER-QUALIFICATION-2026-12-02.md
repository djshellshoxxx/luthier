# Four-Stage Phaser qualification, December 2, 2026

**The original phaser passed the five-rate offline numerical soak and missed the CPU target in both ten-trial campaigns. The first revision passed 29 of 30 CPU trials. The subsequent vectorized build lowered the median to 0.213% of one core and passed 28 of 30 trials in the full qualification probe.** The tests used the Linux x86-64 source tree published at `65fec784f88bced963e65b56dc148d0b01a8acde`, JUCE 8.0.10, GCC 14.2.0 and an AMD EPYC 9V74 virtualized host. The local build commit `a303f986` and the public commit share Git tree `32e84f63d395c9cbfdca8f0c4c6e38ab5aadffa8`. The model and both probes were compiled with `-O3`, without fast-math, architecture-specific compiler flags or changes to the model. [Phaser implementation](../../Source/ReferencePedals/Models/mxr_phase90_script.cpp) · [Model acceptance criteria](../../spec/reference-pedalboard/specs/pedals/mxr-phase90-script.md)

## Original CPU measurements

Each trial processed ten seconds of 48 kHz stereo audio in blocks of 128. The probe times the rendering thread with `CLOCK_THREAD_CPUTIME_ID`, excluding setup and input generation. The target is strictly below **0.4% of one core**. All measurements below are percentages of one core on this machine. [Unchanged response, distortion and CPU probe](../coverage/probes/phase90-e58-actual.cpp)

| Trial | Stereo phase 0° | Stereo phase 180° |
|---|---:|---:|
| 1 | 0.434123340 | 0.504320460 |
| 2 | 0.439561330 | 0.534574550 |
| 3 | 0.495058310 | 0.543123140 |
| 4 | 0.509499570 | 0.613413020 |
| 5 | 0.511816410 | 0.717086630 |

The same probe measured a maximum frequency-response error of `7.15567625e-10 dB` against its digital oracle and a maximum harmonic distortion of `0.028330842%` across the reported sine tests.

## Offline soak

The existing seed-73 test rendered 1,800 seconds **per sample rate**, for a total of 150 minutes of audio, 842,940,000 stereo frames and 1,912,164 processing blocks. It cycled through blocks of 1, 4, 16, 64, 512 and 2,048 frames while randomizing parameters, expression and pedal engagement. Both stereo outputs remained finite at every rate, all peaks stayed within the existing absolute limit of 16, and the callback allocation counter remained at zero. The counter covers ordinary unaligned C++ `new` and `new[]`, including their nothrow forms. [Unchanged seeded soak](../coverage/probes/phase90-e58-soak.cpp) · [Allocation counter](../../Source/Tests/CircuitTests.cpp)

| Rate | Frames per channel | Blocks | Peak absolute sample | Counted allocations |
|---|---:|---:|---:|---:|
| 44.1 kHz | 79,380,000 | 180,072 | 1.57293879009 | 0 |
| 48 kHz | 86,400,000 | 195,996 | 1.57856267727 | 0 |
| 88.2 kHz | 158,760,000 | 360,138 | 1.60579191684 | 0 |
| 96 kHz | 172,800,000 | 391,986 | 1.6076090469 | 0 |
| 192 kHz | 345,600,000 | 783,972 | 1.64632295616 | 0 |

The earlier qualification also recorded two completed 30-minute wall-clock component tests, including a phaser board under concurrent edits, and sampled process memory during those runs. The five-rate result above measures rendered audio duration. Real audio-device dropouts and DAW interaction still require live host qualification. This run also leaves denormal-specific slowdown, the 24-bit bypass-click measurement definition and listening against a same-revision physical pedal open. [November 19 execution record](QUALIFICATION-2026-11-19.md) · [Acceptance ledger](../coverage/PEDALBOARD-ACCEPTANCE.md)

## Optimization trials

Three local variants preserved all 16,817,280 bytes of stereo samples and oscillator phases in an independent seeded comparison across both render paths, five sample rates and changing controls. Separate alternating runs pinned to CPU 8 measured ten original-probe trials per invocation. Each row summarizes 30 variant measurements and 30 adjacent control measurements. Concurrent work on the shared host can affect CPU frequency and timing.

| Change evaluated | Unchanged median | Variant median | Variant trials below 0.4% |
|---|---:|---:|---:|
| Disable math `errno` for the model translation unit | 0.491585% | 0.496552% | 0/30 |
| Explicit SSE2 processing of the two all-pass channels | 0.491585% | 0.544253% | 0/30 |
| Hoist block-invariant controls and avoid redundant oscillator-rate writes | 0.494331% | 0.469511% | 0/30 |

The third variant ranged from 0.412009% to 1.289858%. These experiments left the production implementation and its acceptance threshold unchanged.

## Revised processor at a866e763

The four-stage circuit now processes up to 16 samples together. Script mode has no feedback loop, so each stage can process its whole group before handing the signal to the next stage. Block mode updates the feedback path for every sample. Direct callers with partially overlapping left and right buffers retain sample-by-sample read/write order. The unchanged direct and board entry points, bypass envelopes, seeded hiss and oscillator retain their existing behavior.

For supported sample rates from 32 kHz to 1 MHz, the two alternating poles are interpolated on a logarithmic frequency axis. Other sample rates use the original circuit formula. The shared read-only lookup table costs 256 KiB per binary image and is initialized during preparation. Each instance has four additional double-precision offsets. The fixed render scratch arrays occupy 2,304 bytes on the measured platform. The per-instance admission tests continue to check the model's full owned size.

| CPU campaign | Under 0.4% | Minimum | Maximum | Missed threshold |
|---|---:|---:|---:|---|
| 1 | 9/10 | 0.281448% | 0.451952% | 180° trial 2 (0.451952%) |
| 2 | 10/10 | 0.252863% | 0.336960% | None |
| 3 | 10/10 | 0.259296% | 0.366697% | None |

The five-rate seed-73 soak passed on the revised source. It rendered 842,940,000 stereo frames, detected zero nonfinite samples and counted zero render-thread allocations. The maximum frequency-response error against the existing digital oracle was 5.46e−9 dB. Maximum measured THD was 0.028330842%. Comparing 2,102,160 output and oscillator-phase values with the original across 30 seeded configurations gave a largest absolute difference of 1.33e−10. The Linux Pro phaser and memory suites passed 19 tests and 55,063 checks, including live mismatch changes after preparation, sample-rate changes, 37-frame blocks and overlapping channel views. [Model tests](../../Source/Tests/ReferencePedals_mxr_phase90_scriptTests.cpp) · [Memory tests](../../Source/Tests/RefPedalPhase90MemoryTests.cpp)

One CPU trial still exceeded the unchanged limit. Live host/interface soak, a defined 24-bit bypass-click measurement and hardware listening are also open. Beta 3 downloads precede the DSP revision.

## Vectorized square root

Each circuit stage divides its output by the square root of `1 + 0.04 × y²`. This radicand is positive for finite samples. Making the sign explicit allowed the optimizing compiler to use packed square-root instructions under ordinary floating-point settings. All 2,102,160 measured render and oscillator values matched the preceding revision byte for byte in both Pro and Free model builds.

In three full runs of the original frequency-response, THD and CPU probe, 28 of 30 trials met the 0.4% limit. The median fell from 0.316% in the preceding revision to 0.213%. The first run measured two misses, 0.411203% at 0° and 0.501521% at 180°, both in trial 3. All ten trials passed in each of the next two runs, with maximums of 0.252413% and 0.306095%. A separate interleaved comparison using the unchanged CPU section passed 30 of 30 for this revision and 29 of 30 for the preceding revision. These timing results cover this Linux host.

The full five-rate soak again rendered 842,940,000 stereo frames with finite output and zero counted allocations. All 19 phaser and prepared-memory tests passed 55,063 checks. The recorded timing misses keep the CPU criterion open. The DAW, hardware listening and bypass-click checks also remain open.

## Tiled rendering (2026-12-24)

The two channels and four all-pass stages are now computed as vector lanes over short tiles instead of one sample at a time. The preceding revision and this one were timed on the same host, interleaved, with 60 runs of the CPU probe for each build and oscillator phase:

| Compiler | Phase | Median before | Median after | Below 0.4% before | Below 0.4% after | Slowest after |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| GCC | 0° | 0.3580% | 0.2851% | 52/60 | 60/60 | 0.3376% |
| GCC | 180° | 0.3766% | 0.2974% | 42/60 | 60/60 | 0.3408% |
| Clang | 0° | 0.2316% | 0.1784% | 60/60 | 60/60 | 0.2624% |
| Clang | 180° | 0.2469% | 0.1827% | 59/60 | 60/60 | 0.3012% |

The production CPU probe passed 10 of 10 trials, from 0.205% to 0.243%, and the maximum harmonic distortion stayed at 0.02833%. The threshold is unchanged. The five-rate soak was not repeated for this revision, and these timings cover one Linux host. The bypass-click criterion and the DAW and listening checks remain open.

## Reproduce the production measurements

From the repository root on Linux, use the pinned JUCE checkout in `ThirdParty/JUCE`, Bash, Python 3 and GCC with C++17 support. If JUCE is missing, fetch the version used by the project.

```sh
git clone --depth 1 --branch 8.0.10 https://github.com/juce-framework/JUCE.git ThirdParty/JUCE
```

```sh
CXX=g++ bash docs/coverage/probes/run-phase90-qualification.sh /tmp/luthier-phaser-qualification
```

On the original source, an independent clean build with this command reproduced all five frame counts, peaks and zero-allocation results. The ten CPU measurements ranged from 0.456141120% to 0.533140560%, so the combined checker correctly exited with status 1.

The command builds the production phaser, the two original probes, JUCE core support and the native allocation hook. It writes `actual.log` and `soak.log` in the output directory, then returns failure if any CPU trial misses the original threshold. A timing failure and a passing numerical soak can therefore be inspected independently. [Build and measurement commands](../coverage/probes/run-phase90-qualification.sh)

### Compare two source revisions

The optional [stream probe](../coverage/probes/phase90-render-stream.cpp) writes the left channel, right channel and one oscillator phase per block. It runs 30 seeded cases across five rates, both render entry points and three starting stereo phase settings. Each case uses 96 blocks, including 1-frame and 37-frame blocks, with parameter, tempo, playhead and bypass changes. The result is 2,102,160 finite native-endian doubles (16,817,280 bytes).

From a checkout containing the [capture script](../coverage/probes/capture-phase90-stream.sh) and pinned JUCE, run both builds on the same Linux machine. The script compiles the same probe with the same JUCE headers, Release flags and Pro edition against each checkout’s phaser. Set `CXX` to the same compiler for both. This example compares the original and vectorized revisions.

```bash
(
  set -e
  work=$(mktemp -d)
  git worktree add --detach "$work/before" 65fec784
  git worktree add --detach "$work/after" 61507e07
  for rev in before after; do
    CXX=g++ bash docs/coverage/probes/capture-phase90-stream.sh "$work/$rev" > "$work/$rev.f64"
  done
  python3 - "$work/before.f64" "$work/after.f64" <<'PY'
from array import array
from pathlib import Path
import sys

streams = []
for filename in sys.argv[1:]:
    payload = Path(filename).read_bytes()
    if len(payload) != 16_817_280:
        raise SystemExit(f"Incomplete stream: {filename}")
    values = array("d")
    values.frombytes(payload)
    streams.append(values)
print("Maximum absolute difference:", max(abs(a - b) for a, b in zip(*streams)))
PY
  git worktree remove "$work/before"
  git worktree remove "$work/after"
  echo "Streams retained in $work"
)
```

With GCC 14.2.0 on the measured Linux x86-64 system, the original and vectorized streams differed by at most 1.33e−10. To reproduce the byte-for-byte comparison, replace `65fec784` with `a866e763` and use `cmp` on the two files. The optimized revisions produced SHA-256 `e8a6c7ae740858fcb9f16a2fe4c86f25a2ebe63f63ea6b933e858a97ba862825`. The CPU gate and offline soak still use the qualification command above.
