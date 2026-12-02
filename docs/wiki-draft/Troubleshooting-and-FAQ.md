# Troubleshooting and FAQ

| Symptom | First check |
|---|---|
| The DAW cannot find Luthier | Close the host, verify you installed the plug-in format it scans, then reopen and rescan. On Linux check that you chose the full archive if you need VST3 or CLAP. [Installation paths](Plugin-Installation-Paths.md) |
| The instrument loads but MIDI is silent | Press **Audition** first. If the phrase plays, check MIDI routing, monitoring and the receiving track. If it is silent too, check the audio device, instrument output, master volume and amp standby. [Audio troubleshooting](https://github.com/djshellshoxxx/luthier/blob/master/docs/TROUBLESHOOTING.md) |
| A dense patch crackles | Try a 256-sample or larger buffer and reduce oversampling to 2×. Compare the same phrase before and after. [Performance limits](https://github.com/djshellshoxxx/luthier/blob/master/docs/KNOWN_ISSUES.md) |
| A saved board has a pedal missing from the Add menu | The current catalogue offers one new-slot model, the Four-Stage Phaser. The loader retains older registered models for existing sessions. [Pedalboard](Pedalboard.md) |
| The binary fails to start on an older Linux distribution | The published x64 binaries require glibc 2.38 or later. Use a compatible system or build from source for your environment. [Build guide](Build-System.md) |
| The installer shows a publisher warning | Windows packages are unsigned. macOS bundles use ad-hoc signatures, and the installer is unsigned and unnotarized. Check the package against the published checksum and follow your system's software policy. [Release notes](https://github.com/djshellshoxxx/luthier/blob/master/docs/beta/PRO-V01-BETA3-RELEASE-NOTES.md) |

## What was qualified?

Beta 3's automated release jobs ran native test suites for Free and Pro, validated VST3 and AU with pluginval and CLAP with clap-validator, and checked the packaged downloads. The earlier November 19 candidate passed two 30-minute Linux component soaks (generic board and phaser board) and a phaser render of 30 minutes per rate at 44.1, 48, 96 and 192 kHz. A live host and device soak, hardware listening, per-DAW checks, the CPU target and an agreed bypass-click measurement remain open. [Detailed soak results](https://github.com/djshellshoxxx/luthier/blob/master/docs/status/QUALIFICATION-2026-11-19.md) [Release run](https://github.com/djshellshoxxx/luthier/actions/runs/45692500167) · [Host compatibility](https://github.com/djshellshoxxx/luthier/blob/master/docs/HOST_COMPATIBILITY.md) · [Pedalboard acceptance](https://github.com/djshellshoxxx/luthier/blob/master/docs/coverage/PEDALBOARD-ACCEPTANCE.md)

For a reproducible report include the edition, release or source SHA, operating system, host and plug-in format, audio backend, sample rate, buffer size, preset and shortest sequence of steps that demonstrates the problem. [Issue tracker](https://github.com/djshellshoxxx/luthier/issues)

[Repository](https://github.com/djshellshoxxx/luthier) · [Circuit Drift Labs](https://djshellshoxxx.github.io/circuitdriftlabs/)
