# Architecture

Luthier processes MIDI through interpretation and playing techniques, computes string pitch and excitation, and renders string, body and pickup response before passing the result through guitar electronics, pedals, amplifier, cabinet, room and master output. The engine uses per-string waveguides and sympathetic coupling. The body can use generated impulse responses or modal synthesis; the pickup includes position and electrical response.

```mermaid
flowchart TD
  MIDI[MIDI input] --> Play[Interpretation and techniques]
  Play --> Strings[Strings and coupling]
  Strings --> Body[Body and pickups]
  Body --> Rig[Electronics, pedals and amp]
  Rig --> Out[Cabinet, room and output]
```

## Where the pedalboard sits

The reference pedalboard is a separate subsystem from the two legacy pedal racks. Each board pedal has a placement: before the legacy pre-effects rack, after the legacy post-effects rack (before the cabinet), or after the cabinet (before the room). See `Source/LuthierEngine.cpp` (the three `referencePedals.processStereo` calls) and [Pedalboard](https://github.com/djshellshoxxx/luthier/blob/master/docs/PEDALBOARD.md).

## What to follow in the source

| For a change to… | Start here |
|---|---|
| Host parameters and processor state | [PluginProcessor.cpp](https://github.com/djshellshoxxx/luthier/blob/master/Source/PluginProcessor.cpp) and [parameter management](Parameter-Management.md) |
| MIDI interpretation, string excitation or resonance | [Playing model](https://github.com/djshellshoxxx/luthier/tree/master/Source/Model/Playing), [string DSP](https://github.com/djshellshoxxx/luthier/tree/master/Source/DSP/String) and [coupling](https://github.com/djshellshoxxx/luthier/tree/master/Source/DSP/Coupling) |
| Body, pickups or electronics | [Body](https://github.com/djshellshoxxx/luthier/tree/master/Source/DSP/Body), [pickups](https://github.com/djshellshoxxx/luthier/tree/master/Source/DSP/Pickup) and [circuit](https://github.com/djshellshoxxx/luthier/tree/master/Source/DSP/Circuit) |
| Amplifier, effects racks or board | [Amp](https://github.com/djshellshoxxx/luthier/tree/master/Source/DSP/Amp), [rack effects](https://github.com/djshellshoxxx/luthier/tree/master/Source/DSP/Effects) and [reference pedals](https://github.com/djshellshoxxx/luthier/tree/master/Source/ReferencePedals) |
| Interface, performance controls and arrangements | [Editor and panels](https://github.com/djshellshoxxx/luthier/tree/master/Source/UI), [tunes](https://github.com/djshellshoxxx/luthier/tree/master/Source/Tune) and [rhythm](https://github.com/djshellshoxxx/luthier/tree/master/Source/Rhythm) |
| Factory sounds, files and offline rendering | [Presets](https://github.com/djshellshoxxx/luthier/tree/master/Source/Presets), [resources](https://github.com/djshellshoxxx/luthier/tree/master/Resources), [notation](https://github.com/djshellshoxxx/luthier/tree/master/Source/Notation) and [render CLI](https://github.com/djshellshoxxx/luthier/blob/master/Tools/RenderCli.cpp) |
| Validation and distribution | [Native tests](https://github.com/djshellshoxxx/luthier/tree/master/Source/Tests), [workflow definitions](https://github.com/djshellshoxxx/luthier/tree/master/.github/workflows) and [packaging](https://github.com/djshellshoxxx/luthier/tree/master/packaging) |

The waveguide uses fifth-order Lagrange interpolation so its delay can follow rapid pitch changes. Bridge coupling runs for each sample to avoid a discontinuity at block boundaries. The pickup-position response is applied per string before the strings are summed. [Design decisions and DSP rules](https://github.com/djshellshoxxx/luthier/blob/master/spec/README.md)

## Entry points

[`spec/README.md`](https://github.com/djshellshoxxx/luthier/blob/master/spec/README.md) is the original architecture overview, [`spec/engine.md`](https://github.com/djshellshoxxx/luthier/blob/master/spec/engine.md) the DSP rules, [`spec/gui-integration.md`](https://github.com/djshellshoxxx/luthier/blob/master/spec/gui-integration.md) UI placement and [`spec/ui-wiring.md`](https://github.com/djshellshoxxx/luthier/blob/master/spec/ui-wiring.md) parameter and backend attachment. The specs include proposed work; inspect the compiled source and tests before describing a detail as implemented. Start reading the code at `Source/PluginProcessor.cpp` and `Source/LuthierEngine.*`.
