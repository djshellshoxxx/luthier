# Troubleshooting and FAQ

| Symptom | First check |
|---|---|
| The DAW cannot find Luthier | Close the host, verify you installed the plug-in format it scans, then reopen and rescan. On Linux check that you chose the full archive if you need VST3 or CLAP. [Installation paths](Plugin-Installation-Paths.md) |
| The instrument loads but MIDI is silent | Press **Audition** first. If the phrase plays, check MIDI routing, monitoring and the receiving track. If it is silent too, check the audio device, instrument output, master volume and amp standby. [Audio troubleshooting](https://github.com/djshellshoxxx/luthier/blob/master/docs/TROUBLESHOOTING.md) |
| A dense patch crackles | Try a 256-sample or larger buffer and reduce oversampling to 2×. Compare the same phrase before and after. [Performance limits](https://github.com/djshellshoxxx/luthier/blob/master/docs/KNOWN_ISSUES.md) |
| A saved board has a pedal missing from the Add menu | The current catalogue offers one new-slot model, the Four-Stage Phaser. The loader retains older registered models for existing sessions. [Pedalboard](Pedalboard.md) |
| The binary fails to start on an older Linux distribution | The published x64 binaries require glibc 2.38 or later. Use a compatible system or build from source for your environment. [Build guide](Build-System.md) |
| The installer shows a publisher warning | Windows packages are unsigned. macOS bundles use ad-hoc signatures, and the installer is unsigned and unnotarized. Check the package against the published checksum and follow your system's software policy. [Release notes](https://github.com/djshellshoxxx/luthier/blob/master/docs/beta/PRO-V01-BETA3-RELEASE-NOTES.md) |

## The editor opens on a smaller monitor

Current source fits the restored editor to the usable area of the host monitor and keeps the preferred size for a larger display. Include the display scale, monitor dimensions, host and source commit when reporting a layout problem. [Editor and host qualification](https://github.com/djshellshoxxx/luthier/blob/master/docs/status/BRANCH-RECONCILIATION-2026-12-02.md)

## What was qualified?

Beta 3’s native release jobs built Free and Pro, validated the VST3, AU and CLAP formats, and checked the packages. The November 19 candidate passed two 30-minute Linux component soaks and a four-rate offline phaser render. For later CPU and offline-soak measurements, see the December report. Live DAW and interface soaks and hardware listening require separate evidence. [Beta 3 release run](https://github.com/djshellshoxxx/luthier/actions/runs/45692500167) · [November qualification](https://github.com/djshellshoxxx/luthier/blob/master/docs/status/QUALIFICATION-2026-11-19.md) · [December phaser measurements](https://github.com/djshellshoxxx/luthier/blob/master/docs/status/PHASER-QUALIFICATION-2026-12-02.md) · [Host compatibility](https://github.com/djshellshoxxx/luthier/blob/master/docs/HOST_COMPATIBILITY.md)

In current source, **Help → GitHub** opens the repository and **Homepage** opens its README. For a problem report, use the repository’s issue tracker. You can export a troubleshooting file from **Help → Debug** and review it before sharing. Include the edition, release or source commit, OS, host and plug-in format, audio device, sample rate, buffer size, preset and the shortest steps that reproduce the problem. [Issue tracker](https://github.com/djshellshoxxx/luthier/issues)

[Repository](https://github.com/djshellshoxxx/luthier) · [Circuit Drift Labs](https://djshellshoxxx.github.io/circuitdriftlabs/)
