# Four-Stage Phaser qualification, December 2, 2026

**The production phaser passed the five-rate offline numerical soak and missed the CPU target in all ten trials.** The tests used the Linux x86-64 source tree published at `65fec784f88bced963e65b56dc148d0b01a8acde`, JUCE 8.0.10, GCC 14.2.0 and an AMD EPYC 9V74 virtualized host. The local build commit `a303f986` and the public commit share Git tree `32e84f63d395c9cbfdca8f0c4c6e38ab5aadffa8`. The model and both probes were compiled with `-O3`, without fast-math, architecture-specific compiler flags or changes to the model. [Phaser implementation](../../Source/ReferencePedals/Models/mxr_phase90_script.cpp) · [Model acceptance criteria](../../spec/reference-pedalboard/specs/pedals/mxr-phase90-script.md)

## CPU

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

## Reproduce the production measurements

From the repository root on Linux, use the pinned JUCE checkout in `ThirdParty/JUCE`, Bash, Python 3 and GCC with C++17 support. If JUCE is missing, fetch the version used by the project.

```sh
git clone --depth 1 --branch 8.0.10 https://github.com/juce-framework/JUCE.git ThirdParty/JUCE
```

```sh
CXX=g++ bash docs/coverage/probes/run-phase90-qualification.sh /tmp/luthier-phaser-qualification
```

An independent clean build with this command reproduced all five frame counts, peaks and zero-allocation results. The ten CPU measurements ranged from 0.456141120% to 0.533140560%, so the combined checker correctly exited with status 1.

The command builds the production phaser, the two original probes, JUCE core support and the native allocation hook. It writes `actual.log` and `soak.log` in the output directory, then returns failure if any CPU trial misses the original threshold. A timing failure and a passing numerical soak can therefore be inspected independently. [Build and measurement commands](../coverage/probes/run-phase90-qualification.sh)
