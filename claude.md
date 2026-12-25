# Luthier

Physically modelled guitar instrument plugin: JUCE 8.0.10, C++17, CMake. VST3, CLAP,
AU (macOS) and Standalone, in Free and Pro editions. Proprietary, Circuit Drift Labs.

Rules, build commands and the pedal/test recipes are in
[CONTRIBUTING.md](CONTRIBUTING.md). Read it before the first edit. This page only
points at things and lists what is easy to get wrong.

## Where to look

| Question | File |
|---|---|
| Current work, ownership, open gates | `docs/status/CONTINUATION.md` |
| Known limits and platform qualification | `docs/KNOWN_ISSUES.md` |
| What a feature must do | `spec/INDEX.md`, then the one spec for that feature |
| Decisions already made | `spec/DECISIONS.md`, `spec/ambiguity-resolutions.md` |
| Running and filtering tests | `docs/TESTING.md` |
| Pedalboard | `docs/PEDALBOARD.md` |

Specs and status files can lag. The code and the tests are the current truth.

## Easy to get wrong

- Host parameters are append-only: never reorder, rename or remove one.
- Saved sessions and presets from released betas must keep loading.
- Audio thread: no allocation, locks, I/O or logging, and nothing destroyed there.
- Do not weaken a test, a threshold or a timing gate to get a pass.
- The RC-5 looper stays unregistered until the owner approves it.
- Trial length, entitlement and licensing are owner decisions.
- Shipped text uses no third-party brand names (`Tools/trademark_scan.py`).
- Files mix CRLF and LF on purpose. Run `scripts/fixeol.sh` before each commit.
- A new user-facing string needs its key in `Localisation.cpp` and in
  `Resources/i18n/en.json`, which must stay in sorted key order.
- Say "not verified" for anything you did not run.
