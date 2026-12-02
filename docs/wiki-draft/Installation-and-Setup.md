# Installation and setup

Download **v0.1.0-beta3**. Free includes six guitar models, seven amps and four pre-amp and four post-amp effects slots. Choose Pro if you need the Guitar Workshop, Tune builder or expanded routing. The edition appears in the package filename. [Release downloads and SHA256SUMS](https://github.com/djshellshoxxx/luthier/releases/tag/v0.1.0-beta3)

| System | Install | Instrument formats |
|---|---|---|
| Windows x64 | Close the DAW, run the **Setup-win64.exe** for the chosen edition, then rescan the host. The portable ZIP includes instructions for manually placing each component. | Standalone, VST3, CLAP |
| macOS, Intel or Apple Silicon | Open the universal DMG and run the installer. Choose the components for your host, then restart and rescan it. | Standalone, VST3, CLAP, AU |
| Linux x64, glibc 2.38+ | Extract the full **linux-x64.tar.gz** and run its `install.sh` for the current user, or install the edition's amd64 DEB. The standalone-only archive contains no plug-ins. | Standalone, VST3, CLAP |

The Linux editions share their command, desktop entry and content folder. Installing a different edition replaces the previous Linux installation. The standalone needs ALSA and an X11 or XWayland display. On an RPM-based distribution use the archive installer.

The release's Windows packages are unsigned. The macOS bundles use ad-hoc signatures and the installer is unsigned and unnotarized. Calculate the downloaded package's SHA-256 and compare it with the matching filename in the release's checksum manifest. [Signing details and build provenance](https://github.com/djshellshoxxx/luthier/blob/master/docs/beta/PRO-V01-BETA3-RELEASE-NOTES.md)

Launch the standalone and press **Audition** in Easy mode, or add the installed instrument to a MIDI track. [Usage guide](Usage-Guide.md) · [Plug-in scan paths](Plugin-Installation-Paths.md) · [Building from source](Build-System.md)

[Repository](https://github.com/djshellshoxxx/luthier) · [Circuit Drift Labs](https://djshellshoxxx.github.io/circuitdriftlabs/)
