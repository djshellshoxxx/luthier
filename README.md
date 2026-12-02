# Luthier

<a href="https://djshellshoxxx.github.io/circuitdriftlabs/"><img src="docs/assets/cdl-mark.svg" alt="Circuit Drift Labs" width="48" height="48"></a>

[Explore Circuit Drift Labs](https://djshellshoxxx.github.io/circuitdriftlabs/) · [Project index](https://djshellshoxxx.github.io/circuitdriftlabs/#projects)

Luthier is a physically modelled guitar you can play from a MIDI keyboard. A note excites a simulated string, sets neighbouring strings ringing through the bridge and travels through the body, pickups, amp, cabinet and room. Change the pickup position or palm-mute a ringing string and you hear the same instrument respond to that change.

[Download Beta 3](https://github.com/djshellshoxxx/luthier/releases/tag/v0.1.0-beta3) · [Product showcase](https://djshellshoxxx.github.io/luthier/) · [User manual](docs/USER_MANUAL.md) · [GitHub Wiki](https://github.com/djshellshoxxx/luthier/wiki) · [Wiki in this repository](docs/wiki-draft/Home.md)

![Luthier Pro Beta 3 in Easy mode, with the guitar, amplifier and instrument controls visible](docs/assets/instrument-easy.png)

*Captured from the published Linux x64 Pro standalone.*

## Install Beta 3

Choose **Free** for six guitar models, seven amps and four effects slots on each side of the amp. **Pro** adds the Guitar Workshop, Tune builder, more rack slots and deeper editing and routing. Both editions include the standalone instrument, VST3 and CLAP. macOS also includes Audio Units.

| Platform | Free | Pro |
|---|---|---|
| Windows x64 | [Setup .exe](https://github.com/djshellshoxxx/luthier/releases/download/v0.1.0-beta3/Luthier-Free-0.1.0-beta3-Setup-win64.exe) | [Setup .exe](https://github.com/djshellshoxxx/luthier/releases/download/v0.1.0-beta3/Luthier-Pro-0.1.0-beta3-Setup-win64.exe) |
| macOS, Intel and Apple Silicon | [Universal .dmg](https://github.com/djshellshoxxx/luthier/releases/download/v0.1.0-beta3/Luthier-Free-0.1.0-beta3-macOS.dmg) | [Universal .dmg](https://github.com/djshellshoxxx/luthier/releases/download/v0.1.0-beta3/Luthier-Pro-0.1.0-beta3-macOS.dmg) |
| Linux x64, glibc 2.38+ | [Archive with installer](https://github.com/djshellshoxxx/luthier/releases/download/v0.1.0-beta3/Luthier-Free-0.1.0-beta3-linux-x64.tar.gz) | [Archive with installer](https://github.com/djshellshoxxx/luthier/releases/download/v0.1.0-beta3/Luthier-Pro-0.1.0-beta3-linux-x64.tar.gz) |

Close your DAW before running the installer. On Linux, extract the archive and run its `install.sh` for the current user. The Linux editions share install paths, so installing one replaces the other. Reopen your host, rescan its plug-ins and add **Luthier Free** or **Luthier Pro** to an instrument track. For a first listen without a DAW, launch the standalone app.

Windows portable ZIPs, Linux DEBs, standalone Linux archives, checksums and build provenance are on the release page. Windows packages are unsigned. On macOS the bundles are ad-hoc signed, the installer is unsigned and the release is unnotarized. The November 25, 2026 release passed automated tests and plug-in validation on the three platforms. Manual DAW and hardware coverage remains open. [Release notes and qualification](docs/beta/PRO-V01-BETA3-RELEASE-NOTES.md)

## Play your first phrase

1. In **Easy** mode, choose an instrument and style. Press **Audition** to hear the setup before connecting a keyboard.
2. Play a sustained note from a MIDI track. Turn **Drive** up to hear the amp break up, then turn **Space** up to hear the room around it.
3. Open the pedalboard from the header, switch the board on and choose **+ Add → Four-Stage Phaser**. Engage the footswitch and adjust **Speed** while a chord rings. This is the single model offered for new board slots in Beta 3. Saved sessions retain earlier board models.
4. In **Pro**, open **Workshop**, move a pickup and play the same notes. Save the result from **File** as a preset to bring it into another session.

| Guitar Workshop | Rhythm workspace |
|---|---|
| ![Luthier Pro Workshop with parts and pickup selection](docs/assets/instrument-workshop.png) | ![Luthier Pro Rhythm workspace with tempo and pattern controls](docs/assets/instrument-rhythm.png) |

[Earlier gallery of Modulation, Tune and Techniques views](docs/screenshots)

The [native capture script](scripts/capture_native.sh) records the published Linux Pro editor. The [showcase capture script](scripts/capture_showcase.py) renders the gallery for this README.

## Inside the instrument

| Stage | What changes the sound | Source |
|---|---|---|
| Playing model and strings | MIDI interpretation, articulation, string excitation and sympathetic resonance through the bridge | [Playing model](Source/Model/Playing), [string DSP](Source/DSP/String), [coupling](Source/DSP/Coupling) |
| Body and electronics | Body resonances, pickup position and guitar circuit shape the ringing strings | [Body](Source/DSP/Body), [pickups](Source/DSP/Pickup), [circuit](Source/DSP/Circuit) |
| Rig and output | Pre/post effects racks, amp, cabinet and room. The reference pedalboard has its own routing and bypass controls | [Engine](Source/LuthierEngine.cpp), [pedalboard](docs/PEDALBOARD.md), [effect controls](docs/EFFECTS_REFERENCE.md) |
| Host, editor and offline rendering | JUCE wraps the shared engine for native plug-ins and standalone use. The source build also includes a MIDI-to-audio rendering tool | [Processor](Source/PluginProcessor.cpp), [editor](Source/UI), [renderer](Tools/RenderCli.cpp) |

## Changes since Beta 3

Beta 3 is the current download. Building `master` also gives you these changes.

- If you reopen the editor on a smaller monitor, it fits the available space and remembers your preferred size. You can Tab to the paging arrows in Advanced columns and see keyboard focus on text buttons.
- Keyboard and fret previews preserve queued note presses and releases across empty audio buffers. Restarting the audio engine clears previews from the previous session.
- The session recorder keeps takes saved in the same second. Each take’s WAV and MIDI files share a timestamp and a unique ID. [Save a session take](docs/wiki-draft/Usage-Guide.md#save-a-session-take)
- If storage fills up during a WAV, AIFF or FLAC export, the previous file stays intact. The session recorder, Jam and Tune Builder also discard incomplete MIDI writes. [Export a tune with the Jam band](docs/wiki-draft/Usage-Guide.md#export-a-tune-with-the-jam-band)
- `LuthierRender --inspect` identifies the format it actually reads, and `--list-formats` lists supported notation imports and exports. The editor’s Help links open the project and its README. [Usage guide](docs/wiki-draft/Usage-Guide.md) · [Reporting a problem](docs/wiki-draft/Troubleshooting-and-FAQ.md)

The revised phaser passed a five-rate offline soak. Its median CPU use on the test machine was 0.213% of one core. Two of 30 qualification trials exceeded the 0.4% limit, so the CPU gate remains open. The release ledger also tracks outstanding host and device checks. [Release ledger](docs/status/BRANCH-RECONCILIATION-2026-12-02.md) · [Phaser qualification](docs/status/PHASER-QUALIFICATION-2026-12-02.md) · [Known issues](docs/KNOWN_ISSUES.md)

## Build and test

Start with CMake 3.22+, a C++17 compiler and JUCE 8.0.10. On apt-based Linux, `scripts/setup_linux.sh` expects permission to install system packages, fetches JUCE and the pinned CLAP extension, and configures a Release Ninja build. From the repository root:

```bash
bash scripts/setup_linux.sh
cmake --build build --config Release --parallel 2 --target Luthier_Standalone Luthier_VST3 Luthier_CLAP LuthierTests LuthierRender
xvfb-run -a ctest --test-dir build -C Release -R '^LuthierUnitTests$' --output-on-failure
xvfb-run -a ctest --test-dir build -C Release -R LuthierRenderCli --output-on-failure
```

For Windows or macOS, use the [platform build guide](docs/wiki-draft/Build-System.md). The default configuration builds Pro. Set `-DLUTHIER_EDITION=FREE` in a separate build directory to compile Free. `LUTHIER_BUILD_TESTS` and `LUTHIER_BUILD_CLI` control the test and renderer targets. The renderer accepts MIDI or a built-in audition phrase. A source build writes `LuthierRender` under `build/LuthierRender_artefacts/`. From the directory containing the executable, run

```bash
./LuthierRender --audition "Major Scale" --out scale.wav
```

For a repeatable stress campaign against an already-built native runner, see the [SoundGrind instructions](docs/TESTING.md). A seed and suite filter let you repeat the selected tests and keep the failure logs.

## Guides

| If you want to… | Read |
|---|---|
| Shape a performance or control it from a keyboard | [User manual](docs/USER_MANUAL.md) · [Playing techniques](docs/PLAYING_TECHNIQUES.md) · [Keyboard shortcuts](docs/KEYBOARD_SHORTCUTS.md) |
| Save a sound, export a performance or render from the terminal | [Preset format](docs/PRESET_FORMAT.md) · [MIDI export](docs/MIDI_EXPORT_LUTHIER_PROFILE.md) · [Renderer options](spec/cli-tools.md) |
| Track down a missing plug-in, audio issue or host limitation | [Troubleshooting](docs/TROUBLESHOOTING.md) · [Host compatibility](docs/HOST_COMPATIBILITY.md) |
| Follow the implementation or verify a change | [Guitar physics](docs/GUITAR_PHYSICS.md) · [Architecture and source map](docs/wiki-draft/Architecture.md) · [Testing](docs/TESTING.md) · [Contributing](CONTRIBUTING.md) |
| Trace a build or design decision | [Release procedure](docs/RELEASING.md) · [Changelog](docs/CHANGELOG.md) · [Design specifications](spec/INDEX.md) |

[![Desktop preview of the Luthier product showcase and its illustrated signal path](docs/assets/showcase-desktop.png)](https://djshellshoxxx.github.io/luthier/)

Luthier is proprietary Circuit Drift Labs software. [Project license](LICENSE) · [Third-party licenses](THIRD_PARTY_LICENCES.txt)
