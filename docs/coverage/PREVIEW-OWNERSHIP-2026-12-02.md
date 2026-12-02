# Fret preview ownership and deferred panic

The native processor at `234a20ef` passes all ten original preview processor tests and the four newer audition cases. Three reproducible failures remain. This checkpoint retains the original transport implementation and an optional acceptance fixture for its successor.

| Scenario | Required result | Observed result |
| --- | --- | --- |
| Press and release a fractional fret before the first render callback | The string finishes released | The note remains held |
| Play a fret, replace it with host note 73 on the same string, then release the fret | Host note 73 keeps sounding | The fret release silences note 73 |
| Exclude the renderer, queue preview note 72, panic, then deliver a new host note 61 on another channel while still excluded | Only the new host note survives | Both notes sound after rendering resumes |

On Linux Pro, the archived fixture failed three of eight assertions. The valid fresh host note passed its assertion. The matched production translation units used GCC Release optimization. The diagnostic fixture used GCC without optimization.

## Reproduce on Linux

Run these commands from a clean checkout of `234a20ef` or a descendant containing both published preview repairs. The fixture is deliberately stored outside the product's CMake test glob on this evidence branch.

```bash
git show origin/codex/luthier-preview-ABI-unqualified:docs/coverage/fixtures/PreviewOwnershipEvidence.cpp > Source/Tests/PreviewOwnershipEvidence.cpp
bash scripts/setup_linux.sh
cmake --build build --config Release --parallel 2 --target LuthierTests
xvfb-run -a build/LuthierTests_artefacts/Release/LuthierTests PreviewOwnershipEvidence
```

## Requirements for integration

**Fret gestures.** Capture the pitch and MIDI channel belonging to each accepted fret gesture across callbacks. The current producer resolves a fractional fret against mutable tuning, and the current release looks up whichever note the engine is sounding. The historical processor does the same. A tuning handoff must account for capo masks, reference pitch, temperament, per-string tuning and drift, plus structural replacement. Retain the established order between keyboard, fret and audition-stop commands.

**Panic.** Record a reset boundary while the renderer is excluded. On re-entry the engine must discard input from before that boundary, apply its reset and preserve later input. The current engine carry combines missed events at sample zero. Clearing the entire carry only when the engine receives its command loses the newer host note in the fixture. Test repeated resets, full queues, renderer exclusion and subsequent fresh input.

**Historical transport.** The two-lane queue at `f29404c7` passes its seven original standalone tests and 60 assertions. Its isolated API accepts string commands. The production adapter handles resolved note commands and panic, and rejects unresolved string commands. The branch's appended processor member also changes object size. A replacement needs coherent program-wide builds and ownership evidence before the historical transport can be reused.
