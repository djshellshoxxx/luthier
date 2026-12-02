# Full processor stress campaign

The `ProcessorStress` suite exercises the native instrument through `processBlock`. The short self-test injects faults into the measurement code on every ordinary test run. The complete campaign requires an explicit opt-in.

From the repository root on Linux, build the test binary for the edition under examination and run:

```sh
LUTHIER_SOAK=1 LUTHIER_STRESS_SECONDS=30 \
  LUTHIER_STRESS_JSON="$PWD/stress-free.json" \
  xvfb-run -a build-free/LuthierTests_artefacts/Release/LuthierTests ProcessorStress
```

Repeat with the Pro Release binary and a different report filename. Use the native binary directly on Windows or macOS. Set `LUTHIER_PERF=1` on a quiet machine to enable timing gates. `LUTHIER_STRESS_SECONDS` selects 30–1800 seconds of measured activity. The control gets 10% and each edited rate gets 18%. PR #95 runs a 167-second campaign for just over 30 measured seconds per edited rate in each Linux edition. Its build jobs attach the JSON and console log. Prepare, reporting and teardown add wall time.

The control pass uses 48 kHz and no live edits. Five further passes use 44.1, 48, 88.2, 96 and 192 kHz. Each cycles 1, 16, 37, 64, 128, 256, 481, 512, 1024 and 2048 samples per callback. Models are selected from the internal registry to exercise saved-session compatibility alongside the legacy rack.

Each pass records per-size timings, callback allocations, lock and file-access probe counts, sample peaks, RSS where available and classified discontinuities. The stress passes must exercise successful parameter and preset changes and at least one structural board edit. The campaign rejects missing block sizes, a missing or silent chord, non-finite samples, amplitudes above 16, detected callback allocations, observed blocking locks or file access, and steady-state clicks. A click is a second difference above 0.05 and four times the preceding peak envelope, with a 2 ms refractory period. Edit and note windows are reported separately. Probe coverage varies by platform. The pthread lock interposer is Linux-specific.

The performance gates retain the candidate thresholds of 100 blocks per pass, 100 attempted edits per second in the stress passes, p99 callback time at or below 25% of the audio deadline, and at most 0.1% overruns for blocks of 64 samples or more. RSS growth above 64 MB after warmup fails independently of timing mode wherever the platform supplies measurements.

Use the process exit status and the JSON fields `finished`, `pass` and `failures` together. An interrupted run may leave a partial report. Keep separate files for each edition and run.
