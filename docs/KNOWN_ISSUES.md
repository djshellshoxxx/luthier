# Known issues and limitations

Written honestly. A model that hides its approximations is harder to trust than one
that states them, and a "known issues" file that says "none" is never true.

Updated for the published [0.1.0-beta3 release](https://github.com/djshellshoxxx/luthier/releases/tag/v0.1.0-beta3)
(November 25, 2026), built from `3078f78b2352a188741d083e3349d1f59a7c52b0`.
The numeric project version in `CMakeLists.txt` remains 0.1.0. See
"Platform qualification" below for the completed automated gates and the
[Beta 3 release notes](beta/PRO-V01-BETA3-RELEASE-NOTES.md) for downloads and
signing status. The [November 19 consolidation record](status/CONSOLIDATION-2026-11-19.md)
describes an earlier candidate, not the published release.

---

## Modelling approximations

These are deliberate simplifications, not defects. Each is a place where the model
stops short of the physics, and each is audible if you go looking for it.

**The body loads the string through a small bank of modes.** The strings drive the
bridge and the body's strongest modes push back, so decay, wolf notes and
sympathetic ring through the body are modelled. The bank holds at most 16 modes, so
weak or closely spaced resonances of a real top are not all there.

**The pickup pulls on the string by a formula, not by a field.** Pickups set close
shorten the sustain and flatten the note, as the square of their proximity. The pull
is one figure for the whole guitar: it does not depend on the string's gauge, and
it does not produce the double-pitched beating of a badly over-set pickup.

**Dispersion is bounded.** The all-pass cascade produces the right direction and a
realistic magnitude for guitar-range stiffness, but it cannot reach the extreme
partial stretching a piano's bass strings show. At the very top of the neck the
engine also reduces the number of dispersion stages to keep the pitch accurate, so
high fretted notes are modelled slightly less stiffly than open low ones.

**The string is a lumped delay line**, not a bidirectional waveguide with an
explicit nut and bridge. The output is equivalent, but the travelling waves cannot
be tapped separately, which is why the pickup's positional comb is applied as a
filter rather than as a read at a point.

**Speaker cone breakup is linear.** A real speaker distorts at high excursion.

**The tone stack ignores the following stage's input impedance**, which loads the
network slightly in a real amp.

**Sympathetic coupling is bridge-only.** Strings also couple through the neck and
through the air. Those paths are weaker and are not modelled.

---

## Impulse responses

**They are synthesised, not measured.** Shipping real captures would mean licensing
recordings of trademarked instruments and speakers. The IRs are generated from the
same plate, Helmholtz and speaker models the engine uses, which keeps the
convolution and modal paths consistent with each other, but they do not have the
idiosyncratic fine detail of a real capture. Commercial IRs can be loaded instead;
the engine takes any WAV.

**The library is curated, not exhaustive.** 216 body IRs and 504 cabinet IRs cover
the common combinations. A body configuration with no matching IR falls back to the
nearest one for that shape, and then to modal synthesis. A cabinet with no IR falls
back to the procedural speaker model. Neither is silent, but neither is the
convolution you asked for.

**Replacement responses are prepared off the audio thread.** Cabinet and body IR
banks now prime their latency and use bounded crossfades when a prepared replacement
becomes active. The former one-block fallback handoff has been repaired; the
production-path tests and limits are recorded in
[IR-HANDOFF-2026-11-16.md](status/IR-HANDOFF-2026-11-16.md). A different IR still changes
the instrument's sound, including notes already ringing.

---

## Interface

**The guitar is drawn, not photographed.** Same licensing reason. The illustration
is generated from the live instrument settings, so it is always correct - including
for an instrument you just built, which a photograph could not be - but it is a
vector drawing, not a photograph.

**The window cutaway is drawn, not clipped.** Plugin windows are rectangular in
every host. The cutaway is carved out of the panel surface rather than out of the
window, which reads as the intended silhouette without host-dependent behaviour.

**Fonts fall back.** The interface asks for Inter and JetBrains Mono and falls back
through a list of system faces. If neither is installed the layout is unchanged but
the letterforms differ.

**The Advanced columns scroll independently.** On a short window, column four in
particular needs a lot of scrolling. Resizing the window taller is the practical
answer.

---

## Performance

**One instance with everything on is not cheap.** Six strings ringing, both pedal
racks loaded, dual-mic cabinet convolution and a large room is a genuinely
expensive patch. On a modest machine expect to need a 256-sample buffer or larger.
Options > Oversampling at 2x is the single biggest saving and is very close to 4x
in sound.

**The string engines run serially.** They are independent and could be
parallelised, but the synchronisation cost at typical buffer sizes outweighs the
benefit, and the sympathetic coupling needs all of them in step each sample. This
may change if profiling on a wider range of machines says otherwise.

**Preset changes rebuild the modal bank** on the message thread. It is staged and
swapped in atomically so the audio thread never blocks, but a very rapid sequence
of preset changes can leave the bank one block behind.

---

## Behaviour that is deliberate but surprising

**Poly mode has latency.** The chord window, 2 ms by default, is what lets a chord
split across a buffer boundary still voice as a chord. It is reported to the host,
so delay compensation handles it. Set it to zero if you would rather have neither.

**Chords are strummed, not triggered together.** Set Strum Speed to zero for a
simultaneous attack.

**The tuning is not perfect.** Realism Detune is on by default because a real
guitar is never exactly in tune. Zero it in Advanced for machine-perfect tuning.

**Notes go slightly sharp up the neck.** That is the intonation model, and real
guitars do it. Zero it in the same place.

**Every pickup off means silence** on an electric guitar. There is nothing to sense
the strings. The instrument is not broken.

**Panic is a hard stop.** It stops every string and also resets the body, cabinet,
effects, room and master stages (`LuthierEngine::panic`, `Source/LuthierEngine.cpp`),
so reverb and delay tails are cut off rather than left to ring out. It leaves the
parameter values where they were. The test
`ResetStop.panicStopsEveryPlayerAndLeavesTheSettings` checks that the players stop, no
parameter moves, and the output falls back to the idle noise floor. An earlier
version of this file said Panic leaves the reverb ringing; the code does not.

---

## Not yet implemented

Things the brief describes that are not in this release, stated plainly rather than
quietly omitted.

**Plugin formats.** Beta 3 targets Linux x64, Windows x64 and universal macOS:
VST3, CLAP and Standalone on each, plus AU on macOS. Beta 2 shipped Windows and
macOS without CLAP. The beta3 release workflow builds, validates (pluginval on the
VST3 and AU, clap-validator on the CLAP) and packages every format on every
platform, and publishes only when all of those jobs pass; that run's logs are the
evidence. Linux and CLAP have not been tested host by host. AAX is not built, so
Pro Tools is not supported.

**Linux build steps.** `scripts/setup_linux.sh` installs the build dependencies and
JUCE 8.0.10 and configures a Release Ninja tree; then
`ninja -C build LuthierTests Luthier_VST3 Luthier_Standalone`, and run the suite
under `xvfb-run -a`. `cpack` in the build tree produces the `.tar.gz` and `.deb`
packages. Linux builds; see "Platform qualification" for what has and has not been
run.

**Signed and notarised installers.** Packaging scripts can sign Windows installers
and sign/notarise macOS installers when the required identities are configured.
A successful build does not prove signing. The release's per-platform logs and
provenance must state the actual result.

**Verified host testing.** The automated suite covers the plugin's own behaviour,
including opening the editor and exercising its panels and shortcuts inside the test
binary. The CI scripts run pluginval (strictness 5 on push and pull request,
strictness 10 on manual dispatch, `.github/workflows/build.yml`) and clap-validator
(`scripts/ci_build.sh validate`). An earlier version of this file said pluginval
passed at strictness 10 with twenty-five suites and no warnings on 2026-09-19; no log
for that run is kept in the repository, so that claim is withdrawn as not verified.

The thirty-minutes-per-host matrix in the brief has not been carried out, in any host.
`HOST_COMPATIBILITY.md` describes intended handling, not tested behaviour. Testing
against physical MIDI guitar and MPE controllers, and the blind listening comparison
against real guitars, have not been carried out either.

**Drag-out export.** Audio and MIDI export work through the file dialogs; dragging
a rendered file directly out of the plugin window into a DAW track is not
implemented.

**Backing-track file formats.** The backing-track player registers JUCE's basic
formats, so WAV, AIFF, FLAC and Ogg Vorbis always load. MP3 and WMA rely on the
platform decoder — Windows Media on Windows, CoreAudio on macOS — and are not
compiled in directly, so a Linux build would reject them.

---

## Pedalboard

The reference pedalboard is a separate, newer subsystem from the two eight-slot pedal
racks in the Advanced panel. See [PEDALBOARD.md](PEDALBOARD.md) and
[EFFECTS_REFERENCE.md](EFFECTS_REFERENCE.md).

- **0.1 beta scope: one pedal.** The browser, the Add menu and drag-and-drop offer
  only the Four-Stage Phaser (`mxr-phase90-script`), the first named model developed
  (`Source/ReferencePedals/ReleaseCatalogue.h`). The original plan of six named models
  (adding two bucket-brigade choruses, a digital delay, a compressor and a looper) is
  deferred; those five stay unregistered.
- The 10 generic effects and 3 legacy prototypes remain registered only so that a
  session saved by an earlier build still loads them. They cannot be added.
- Phaser gates still open: CPU under 0.4 % of one core is not met on the 2.1 GHz Xeon
  reference measurements (0.42-0.78 %); the specification's "peak delta < 1 LSB 24b"
  bypass criterion has no ruling on how it is measured; a hardware listening
  comparison has not been run. The November 19 supplemental Linux CPU probe also
  missed the unchanged target in all ten trials (0.483628860-1.468951710 %).
- Two 30-minute concurrent component board soaks and the four-rate extended
  phaser render completed successfully. These are numerical and component
  concurrency checks, not live DAW or audio-device qualification. See
  [QUALIFICATION-2026-11-19.md](status/QUALIFICATION-2026-11-19.md) for the
  execution evidence and measurement limits.
- Board capacity is 16 slots and 8 snapshots.
- The CE-2 distortion regression was repaired without changing the original
  acceptance limits; see [CHORUS-QUALIFICATION-2026-11-16.md](status/CHORUS-QUALIFICATION-2026-11-16.md).
  The chorus stays outside the one-pedal beta catalogue. Passing its distortion
  test does not close the other model-specific acceptance gates.
- Several other pedalboard gates are open according to the project's handoff records (`docs/handoff/PEDALBOARD-2026-10-28-CONTINUATION.md`; not re-measured here): CPU budget for four of the six
  models; the looper's memory switching, MIDI program change, quantise, half-speed and
  live reverse are not implemented). These apply to the unregistered models and do not
  affect the beta's one-pedal Add catalogue. Legacy sessions can still load their
  previously registered generic/prototype pedals.
- MIDI learn and tempo handling on the board are partial: no MIDI clock output.
- Whether the board behaves differently in the Free edition is not verified; no
  edition gating was found in the board code.

---

## Platform qualification

[Release run 45692500167](https://github.com/djshellshoxxx/luthier/actions/runs/45692500167)
qualified and published Beta 3 from exact source
`3078f78b2352a188741d083e3349d1f59a7c52b0`.

- All six native Linux/Windows/macOS Free/Pro build and packaging jobs passed,
  with LTO, pluginval at strictness 10 and clap-validator 0.4.1.
- All 24 full-suite shards and the Windows edition-coexistence installation
  checks passed. The run has 34 successful jobs; its beta2-only consolidation
  job was intentionally skipped.
- Publication verified the source tag, provenance and exact set of 17 uploaded
  assets against their checksums.
- [PR verification run 45720731033](https://github.com/djshellshoxxx/luthier/actions/runs/45720731033)
  passed all six native suites at `521e4e9c`. Its only change after the published
  source is a synchronization fix in a paged-reverse test. macOS Free passed on
  retry after a repaint-count failure; deterministic repaint instrumentation
  remains a follow-up.
- The Windows packages are unsigned. macOS bundles are ad-hoc signed; its
  installer is unsigned and not notarized. Manual DAW, hardware and listening
  acceptance remains separate from automated qualification.

The failed [earlier release attempt 44259292225](https://github.com/djshellshoxxx/luthier/actions/runs/44259292225)
at `7fcb88c6` is historical evidence, not the status of the published Beta 3.

---

## Reporting something

If you hit something that is not on this list:

1. **Help > Debug > Export troubleshooting file.**
2. If it is a crash, also tick **Create log file on crash**, reproduce it, and
   collect that file too.
3. Describe what you were doing, the Luthier edition and version, your host
   and the expected result in the [issue tracker](https://github.com/djshellshoxxx/luthier/issues).
   Keep the files from `Documents/Luthier/Diagnostics` locally. Review their
   contents before sharing them. Issue reports are public.

The troubleshooting file includes your settings, host and audio configuration.
It contains no recorded audio.
