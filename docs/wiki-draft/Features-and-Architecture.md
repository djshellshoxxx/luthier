# Features and architecture

| From key press to audio | What to listen for | Implementation |
|---|---|---|
| MIDI interpretation and playing techniques | Note timing, velocity and articulation determine how a string is excited. | [Playing model](https://github.com/djshellshoxxx/luthier/tree/master/Source/Model/Playing) |
| Strings and body | Each string has a waveguide. Energy passes between strings at the bridge. A body response colours the result. | [Strings](https://github.com/djshellshoxxx/luthier/tree/master/Source/DSP/String) · [Acoustics](https://github.com/djshellshoxxx/luthier/blob/master/docs/GUITAR_PHYSICS.md) |
| Pickups and guitar circuit | Pickup position and the circuit determine which harmonics reach the rig. | [Pickups](https://github.com/djshellshoxxx/luthier/tree/master/Source/DSP/Pickup) · [Circuit](https://github.com/djshellshoxxx/luthier/tree/master/Source/DSP/Circuit) |
| Effects, amp, cabinet and room | Effects can sit on either side of the amp. The reference board has separate routing and bypass controls. | [Engine](https://github.com/djshellshoxxx/luthier/blob/master/Source/LuthierEngine.cpp) · [Pedalboard](Pedalboard.md) |

**Free and Pro** share the modelling engine and native plug-in formats. Free offers six guitar models, seven amps and four effects slots per rack. Pro opens the Guitar Workshop, Tune builder, additional rack slots, setlists and expanded modulation. The [edition definitions](https://github.com/djshellshoxxx/luthier/blob/master/Source/Edition.h) list the gates and limits in source.

**Reference pedalboard.** The beta offers the Four-Stage Phaser in its browser, Add menu and drag-and-drop path. The saved-session loader still understands registered legacy models. The reference board and the pre/post effects racks have separate catalogues. [Controls and placement](https://github.com/djshellshoxxx/luthier/blob/master/docs/PEDALBOARD.md)

![Rhythm controls in the published Pro Beta 3 standalone](https://raw.githubusercontent.com/djshellshoxxx/luthier/master/docs/assets/instrument-rhythm.png)

**Build targets.** C++17 and JUCE 8 provide the standalone and plug-in wrappers. The offline renderer uses the same engine to render MIDI or an audition phrase to a file. [Architecture and source map](Architecture.md) · [DSP rules](Real-Time-Rules.md) · [Build instructions](Build-System.md) · [Renderer options](https://github.com/djshellshoxxx/luthier/blob/master/spec/cli-tools.md)

[Repository](https://github.com/djshellshoxxx/luthier) · [Circuit Drift Labs](https://djshellshoxxx.github.io/circuitdriftlabs/)
