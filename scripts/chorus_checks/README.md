# Focused chorus checks

Build the real BBD, CE2, and CE2W production sources with JUCE 8.0.10 and the
native regression tests, without Linux GUI or audio-device dependencies:

```sh
git clone --depth 1 --branch 8.0.10 https://github.com/juce-framework/JUCE.git ThirdParty/JUCE
cmake -S scripts/chorus_checks -B build-chorus -DCMAKE_BUILD_TYPE=RelWithDebInfo -DSANITIZE=address,undefined
cmake --build build-chorus --parallel 2
build-chorus/chorus_checks
```

The target covers 15 tests in `RefPedalCe2`, `RefPedalBbdCore`,
`RefPedalBufferedTimeFx`, and `RefPedalBbdCurvature`. It includes the existing
distortion acceptance tests without changing their thresholds. It does not
qualify GUI integration, processor allocation behavior, native plugins, or
hardware fidelity. Free and Pro quick-check jobs also run the broader chorus,
board-routing, bypass, and memory suites in the full native test executable.

Sanitizer startup failure is not a passing result. Local traced environments
that cannot run LeakSanitizer may use `ASAN_OPTIONS=detect_leaks=0`; record that
limitation separately from address/undefined-behavior results.

## Historical CE2 measurements

The [November 11 probe](https://github.com/djshellshoxxx/luthier/blob/910971f410fc0af82753c298979b88b55c5e56cc/Source/Tests/Ce2BbdThdProbeTests.cpp)
measured wet-path distortion, output hashes, CPU time and levels. Its
[research notes](https://github.com/djshellshoxxx/luthier/blob/910971f410fc0af82753c298979b88b55c5e56cc/docs/handoff/PEDALBOARD-2026-11-11-CE2-BBD-THD.md)
describe the original estimate. The
[November 16 qualification](../../docs/status/CHORUS-QUALIFICATION-2026-11-16.md)
records the accepted software model, its assumptions and the distortion gates.

On December 2, the same `Ce2BbdProbe.hashes` case was compiled separately
against the November 11 source and the production source at `b46b5782`.
The 100 Linux x86-64 render hashes matched across all five sample rates.
The SHA-256 of each 100-line hash report was
`50e6fe42cb3e9d0815e86ac8b62322c7bb20b1613ff0faea9248ab0b0d6ac5bf`.
This was a same-host comparison. The current focused suite also passed all
15 tests and 439 checks, including the original pedal-output distortion gates.
