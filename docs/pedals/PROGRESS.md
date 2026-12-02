# Pedal models feature: progress log

Branch: claude/vigilant-babbage-2dwdec. Updated at each milestone; the 6-hourly check reads this file.

## Circuit primitive verification · December 2, 2026

The original shunt clipper test drove 10 V through 4.7 kΩ and 1 µF at 1 kHz. At 48 kHz the node peaked at 0.338 V, below the 0.55–0.70 V clipping interval the test required. The revised fixture retains this case for the capacitor response. At 100 Hz the same network reaches the existing diode thresholds. The positive peaks are 0.615 V for one diode and 1.224 V for two in series.

All seven original primitive test cases passed 68 assertions on Linux x64 with GCC 14. Removing the shunt capacitor failed the two new response checks. Forcing both stacks to the same length failed the asymmetric clipping check. An independent long-double bisection calculation matched the archived solver’s node voltages within 2.23 × 10⁻¹⁵ V across 44.1, 48, 96 and 192 kHz, both drive frequencies, and both stack configurations.

This result covers the circuit primitive on this research branch. The running instrument uses the [current board engine](https://github.com/djshellshoxxx/luthier/tree/master/Source/ReferencePedals) and its [release catalogue](https://github.com/djshellshoxxx/luthier/blob/master/Source/ReferencePedals/ReleaseCatalogue.h).

## Decisions
- D1 Trademark policy (spec/roadmap/v2/cables-and-brands.md rule 1, Tools/trademark_scan.py, TrademarkTests): no brand or product name in code, data or UI. Pedals are modelled on the real circuits and faces reproduce enclosure colour, knob layout and finish, but ship under original generic names and without logos. Real names appear only in docs/research.
- D2 Accuracy gate: a pedal ships only if its research note has Verdict MODEL (component values corroborated by >=2 sources). Otherwise it is skipped.
- D3 Waiting for the ChatGPT pedal spec; it will be reconciled with spec/design/v2/pedalboard before building.

## Milestones
- [x] M0 Repo survey, baseline build started, research workers launched (4 categories)
- [ ] M1 Research complete, spec reconciled, architecture doc
- [ ] M2 Core: model registry, pedal DSP modules, faces, UI add/remove/swap
- [ ] M3 Audit + extensive tests + QA, fixes
- [ ] M4 Windows Pro build green
