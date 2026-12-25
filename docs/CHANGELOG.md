# Changelog

## Unreleased (after 0.1.0-beta3)

Entries marked **sound** change what existing presets or sessions play.

### Playing and strings

- **sound** MPE: the zone's master-channel wheel bends every string over its own range
  (it did nothing). A member channel's wheel and pressure sent before its note start the
  note, and pressure vibrates only its own string. Chord notes in Poly mode bend alone.
- **sound** A re-plucked string mutes its old note, a slide lands on its fret, and notes
  on one string keep the order they were played in.
- **sound** Strings an octave apart no longer feed each other without end.
- **sound** The whammy knob and the transpose lock work. A stored whammy position other
  than zero is now heard.
- A muted string stays muted through notes, panic and reset, and presets and sessions
  carry it.
- CC 75 to 79 (slide guitar, strum speed, strum direction, vibrato rate, humanise) hold
  until their knob moves. They lasted one block, and CC 78 did nothing.

### Guitar, amp and effects

- **sound** A part swapped while notes ring gets the same strings as one swapped in
  silence, per-string materials included.
- **sound** A pedal's dry path is held back by the pedal's own latency, bypassed or not.
  Switching a drive pedal no longer moves the reported latency, and drive below 100 % mix
  no longer combs (PB-07).
- **sound** The master limiter finishes its attack before the peak leaves the lookahead.
- Volume and tone glide over 20 ms, and coil tap, body size, tuning and speaker age
  follow their control on a held note.

### Looper, tempo and notation

- The loop survives a host that stops and restarts the plug-in, and a take that was never
  closed is no longer mixed into the next one. Fixed lengths and imported files longer
  than 30 s are kept whole, up to 240 s.
- `LuthierRenderCli --tempo` reaches the tempo-synced effects; tempos outside 20 to 300
  are refused.
- Guitar Pro export keeps dotted and triplet rhythm, ties, techniques and capo, and its
  import reads tuplets, ties, grace notes, capo, tempo and the pickup bar. A key change in
  MusicXML no longer resets the metre.
- MusicXML export fills every bar exactly: a note that rings over the next one or over the
  bar line is cut or tied instead of moving what follows. Chord symbols stand on their beat,
  and palm mute, dead note, vibrato, trill, accent, staccato, pick strokes and let ring are
  read back.
- A layer's Undo and Redo trade the takes while the audio thread is kept out, and no longer
  copy the whole loop.
- A failed export keeps the old file.

## 0.1.0-beta3 (2026-11-25, source `3078f78b`)

[Published release](https://github.com/djshellshoxxx/luthier/releases/tag/v0.1.0-beta3):
Free and Pro packages for Windows x64, universal macOS and Linux x64, with CLAP
on all three platforms. [Release qualification](https://github.com/djshellshoxxx/luthier/actions/runs/45692500167)
passed all six native builds and all 24 full-suite shards.

Entries added after the 2026-11-04 summary below; not a summary of every commit since.

### Host and MIDI

- CLAP: a fresh instance reports its startup guitar's values as the defaults of the 33
  guitar-owned parameters (the ones a guitar load writes, `ParamIDs::isGuitarOwned`), so
  it sits on the defaults it reports (clap-validator 0.4.1 `param-default-values`).
  VST3, AU and Standalone keep the declared defaults. Only three things differ in CLAP:
  the host's reset to default, a knob's reset menu, double-click and at-default dot, and the search
  `default` keyword return a guitar-owned parameter to the startup guitar's value, even
  after a guitar change. Reset ends on the startup guitar's parts in every format, and
  randomise re-draws every unlocked guitar-owned parameter, so neither differs. Presets,
  sessions, the sound and the loudness table are unchanged in every format. Release
  CI passed clap-validator and the `HostDefaults` tests for both editions on Linux,
  Windows and macOS. See `spec/DECISIONS.md` (2026-11-25).
- Re-activating at an unchanged rate and block size no longer rebuilds the cabinet and
  body convolutions or the TONE MATCH slots, which cost 240-330 ms each time: each
  constructed `juce::dsp::Convolution` starts a loader thread, each destroyed one waits
  for it to wake, and each of the 14 responses one re-activation loaded polled that
  thread. Retired banks are kept and a file a bank still holds is republished, the
  latency probe is measured once per specification, and a response is installed
  synchronously before its bank is published. An identical re-prepare went from
  240-330 ms to 7 ms (`PrepareCost`), and clap-validator 0.4.1 `param-fuzz-basic` and
  `param-fuzz-bounds` from 17.8 s and 17.5 s to 2.1-2.9 s and 1.6-1.9 s alone on Linux
  Pro (they timed out at 45 s on the macOS runner). The sound, the latency and IR
  switching are unchanged: a republished bank is the same response at the same
  specification, reset. These timings were measured on Linux; macOS Free and Pro
  subsequently passed release qualification. The Linux timings are not macOS measurements.
- Luthier Free: an identical re-prepare built two cabinet responses again (`PrepareCost`
  failed on Linux and Windows CI). Its startup guitar's compiled and factory cabinets
  are one file, and a load of the response the convolution already plays built it a
  second time; it now takes back the replacement queued after it. A fresh engine also
  starts on the guitar the instance plays (the Classic T-Style in Free, not the
  Stratocaster), so the first prepare loads the IRs every later one does. The sound is
  unchanged.
- Host state on Apple Silicon: a session saved, reloaded and saved again is the same
  bytes (clap-validator 0.4.1 `state-reproducibility-binary`, which failed on macOS in
  both editions). The reference board took a host-written lane gain, reamp gain, loop
  send or return, limiter ceiling, feedback low pass or slot trim from the host's raw
  normalised number, but a reload restores the parameter's stored value, and where the
  compiler fuses JUCE's range conversion into one multiply-add (arm64) the two land a
  float ULP apart, so the board saved one value and reloaded another. The board now
  takes every host write from the parameter's own value. x86 builds do not fuse it,
  which is why Linux and Windows passed. Tests:
  `HostState::aRandomisedHostSessionSavesTheSameBytesAfterAReload` and
  `HostState::aRandomisedHostSessionWithPedalsSavesTheSameBytesAfterAReload`.

## Unreleased (2026-10-17 to 2026-11-04, source `ca14934e`)

This section summarises the commits after the last changelog entry (2026-10-16) up to
`ca14934e`. Nothing in it is a release. The project version in `CMakeLists.txt` is
0.1.0. No native macOS or Windows release qualification exists for this source; see
`KNOWN_ISSUES.md`, "Platform qualification". Sources: `git log`, and for pedalboard
status the handoff records under `docs/handoff/` (their numbers are quoted, not
re-measured).

### Pedalboard engine

- A reference pedalboard was added as a separate subsystem from the two legacy pedal
  racks (`Source/ReferencePedals/**`): board model with add, remove, move, duplicate,
  trims, mounting and grouped bounded undo and redo; validated board state with lossless
  restore; series, parallel, A/B and loop routing with send and return loops and bounded
  feedback; equal-power A/B and bounded auxiliary sends. See `PEDALBOARD.md`.
- Bypass contracts for buffered and tail-preserving models, board-owned equal-power
  bypass fades, and dry-latency read taps inside structural transitions.
- Host automation: append-only extended automation lanes captured allocation-free for
  board processing; host intent preserved through state reload without replay.
- Scene capture and snapshot recall as undoable, runtime-aware commands (no on-screen
  control for them yet; see `PEDALBOARD.md`).
- Estimated CPU admission budgets per model, prepared-memory accounting before
  construction, a CPU governor fed by processor measurements, bounded retirement of
  audio plans, and rejection of failed pedal preparation without replacing the live
  runtime.
- Host sidechain slices routed into pedal detectors.

### Models

- Ten generic effects (four drive and dynamics, modulation, delay, three reverb
  topologies) with double-precision smoothing and sample-rate behaviour tests. These
  are registered and available on the board, along with three prototypes: 13 models in
  all.
- Six named models for the first pedalboard release (a phaser, two bucket-brigade
  choruses, a digital delay, a compressor and a looper) were implemented as
  prototypes. **They are not registered and are not available to users.** Open gates
  recorded in the handoff: CPU budgets, and several acoustic criteria awaiting owner
  decisions.
- A bucket-brigade delay core shared by the chorus models. A transfer nonlinearity
  added to the first chorus model was then reverted; its test `RefPedalCe2.bbdOnOriginalThdGate` stays failing
  on purpose and has not been loosened.
- Phaser and compressor CPU work with bit-exact output, a corrected phaser bypass, and
  a corrected sync freeze. A digital-delay tail regression and sync boundary latching
  were fixed.
- Shipped descriptor strings no longer carry third-party names.

### Looper

- A bounded layered looper core, then a paged looper with streaming asset pages,
  compact layers, versioned caches, undo and redo preservation, stopped reverse
  playback, explicit resume, and encoded model-owned assets.
- A first wrapper for the looper model (rhythm helper, tap tempo, double-press stop,
  transactional memory metadata). Several features remain unimplemented: 99-memory audio
  switching, MIDI program change, quantise and automatic length, half speed, live
  reverse and MIDI clock out. It is not registered.
- Fixed: restart before the stop fade finished, restored cache collisions across ragged
  wraps, loop origin eviction while recording.

### UI

- Model-backed board window with dock and pop-out; dock needs an editor 840 pixels
  tall. Descriptor-driven controls and physical pedal faces, nonmodal settings and MIDI
  mapping panels, keyboard operation (reorder, fine and coarse knob steps), live drag
  with a ghost and rollback, compact layout, board search routed to real controls.
- UI tests: ten thousand native UI operations, a 16-pedal paint budget (now the best of
  three 300-frame batches), and the dock-floor and aspect-ratio fix in the lifecycle
  test.

### Host and MIDI

- Board MIDI routing: bounded, sample-offset rendering, shared canonical targets,
  channel-local profiles, footswitch modes, learn, actual MIDI feedback, malformed
  input rejection, bounded host MIDI output, and a canonical tempo source with
  phase-continuous clock glide.
- Three appended pedalboard output buses; tests confirm legacy buses and layouts are
  unchanged.
- A pinned patch to the CLAP wrapper preserves same-value host write intent.
- Discrete parameters map to their natural ranges.
- Persisted pedalboard window preferences are restored.

### CI and release tooling

- Native diagnostics workflow, macOS failure evidence collection, and a PR digest of
  native logs that now includes crash frames and the log tail.
- Cached focused Linux preflight, Unix build concurrency caps, parallel focused Pro and
  Free regression gates.
- Release packaging: parameterised, strictly validated beta asset versions and tags,
  per-edition identities, manifest validation, and draft-only release creation. A
  workflow for a second beta was added; no release is claimed here. See `RELEASING.md`
  for the publishing hazard.

### Fixes

- Tiny host block sizes (1 to 4 samples) with convolution: the convolution engines
  are prepared with a minimum internal capacity of 8; the root cause of an earlier heap
  abort is not proven (`docs/handoff/BUFFER-SIZE-1-4-HEAP-CORRUPTION-2026-10-26.md`).
- A deliberate guitar selection is no longer overridden by earlier preset writes
  within a host transaction.
- Output normalisation host writes are deterministic; the Free loudness cache is
  isolated from Pro factory measurements.
- Looper takes are preserved and the room reflection buffer is sized from geometry.
- Reader retirement and callback re-entry are bounded.
- Exact numbers and raw host state blocks are preserved when saving board state; an
  allocation under MSVC while building a change key was removed.
- The interface is labelled as software artwork.

### Documentation

- New: `PEDALBOARD.md`, `EFFECTS_REFERENCE.md`, `TESTING.md`, `CONTRIBUTING.md`; the
  luthier-render flag reference in `spec/cli-tools.md`; wiki drafts reorganised.
- `KNOWN_ISSUES.md` corrected (formats, version, Panic behaviour, unevidenced
  validator claim) and extended.

## 0.1.0-beta (release preparation)

Public tag: `v0.1-beta`. The numeric plug-in version is 0.1.0; beta builds include
the source SHA in diagnostics. This supersedes the development version label
1.0.0 without replacing its existing draft release or assets. Publication remains
blocked until the verification recorded in `docs/coverage/PRO-V01-RELEASE.md` passes.

- Prepare Windows x64, macOS universal and Linux x64 Pro archives with verified
  executable architectures, factory content, source provenance and SHA-256 checksums.
- Make streamed backing-track tests wait for real input readiness.
- Account for fixed string-state redraws in Low quality without allowing animation.
- Exercise the same factory-normalization regression combinations across platforms.

## Earlier unreleased implementation

The eleven extension specs in `INDEX.md` and the subsequent features below were
implemented under the development version label 1.0.0.

### Added

- **The real guitar on screen** (`guitar-illustration.md`) - every guitar is
  drawn from its parts: body outline, finish (bursts, grain, sparkle, aging),
  bridge, pickups, pickguard, neck, headstock and strings by material.
- **The Workshop** (`workshop-ui.md`) - the WORKSHOP tab (and an Easy-mode
  overlay from the header): click parts, drag pickups and saddles, audition
  parts with Alt-hover, A-H bench slots, a spectrum delta that shows what a
  change did, and a family switch.
- **MIDI export** (`midi-export.md`) - per-string MIDI files in the Luthier
  profile (realism events ride along and round-trip) or a generic profile for
  other instruments, and live MIDI out. The MIDI OUT tab sets the export
  profile (saved as your default, or as a `.midprofile`), exports or drags out
  the last take, and switches what goes out live - including squeaks, pick,
  buzz and clank events and Workshop part changes as Luthier SysEx.
- **Aux 8: a noise output** (`pick-noise.md` 1.3) - every pick click, squeak,
  buzz and clank on its own stereo bus, so noise can be gated or balanced
  separately. It is added after the per-string outputs, so existing
  sessions' bus numbers do not change; the ROUTING tab has a strip for it.
- **Feedback that behaves like feedback** (`ambiguity-resolutions.md` 1) - the
  amp's sound reaches the strings through the air: stand closer or face the
  speaker and it comes sooner, and each string sustains at its own note (or an
  octave of it). The guitar's pickups, volume knob and the amp's gain are all
  inside the loop, so rolling the volume back tames it. Five new parameters in
  the SUSTAIN card - Feedback, Distance, Angle, Focus, Octave - with an
  indicator that lights when the loop takes over.
  The old Feedback switch, Threshold and Speed remain for saved automation but
  do nothing; presets that used them get a moderate amount.
- **A real E-Bow** (`ambiguity-resolutions.md` 2.2) - choose which strings it
  drives (any held note, or particular strings that keep going after you let
  go), how hard, and which harmonic it brings out; switching it off stops the
  string within 200 ms. Three new parameters; the parameter count is 401.
- **A Doubler pedal** (`ambiguity-resolutions.md` 3) - the classic studio
  double-track in the post-amp rack, before the cabinet: delay, a few cents
  out of tune, panned away from the original, with a mirror-image second take
  in stereo, and its own tone filters. It replaces the old Doubler switch
  (which sat after the cabinet); presets that used it get the pedal.
- **A Gater pedal** - a rhythmic (trance) gate in the post-amp rack: a clock
  opens and shuts the signal in a stutter rhythm. Rate is a note division of
  the host tempo (or Free), Size the fraction of each cycle the gate is open,
  Shape runs from hard square edges to raised-cosine fades, and Frequency is
  the free-running clock in Hz. Its LED on the rack flashes with the gate.
  No new host parameters: it uses the slot's own.
- **Preset morph** (`ambiguity-resolutions.md` 5) - turn on Morph in the
  preset browser, load a preset into A and another into B, and the slider
  blends between them: knob settings glide, switches and pedal choices change
  over at the middle, and each end sounds exactly like its preset. The slider
  is automatable (`preset_morph_position`; the parameter count is 402). A
  snapshot recall ends the morph.
- **The TUNE tab** (`tune-builder.md`) - sketch a song: type a progression,
  pick a genre kit per section, draw or generate a melody, and play it
  through the guitar. The rhythm engine strums the chords while the melody,
  bass and layers play as written; it follows the host transport when the
  host plays and keeps its own time otherwise, with a count-in and
  metronome. Record a take from MIDI in; the tune is saved with the session
  and can go out over MIDI.
- **The PRACTICE tab** (`practice-tools.md` 11) - your practice history
  (time per day and per tool, trainer accuracy, tempo progress, streak, CSV
  export), routines you can build and start (the drawer follows each step,
  with a routine strip to pause, skip or stop), defaults for every tool, and
  the library of loops, sessions and recent tab files. The drawer's session
  recorder now keeps the length set here.
- **Click to main out** (`practice-tools.md` 0.2) - the metronome click
  goes to the monitor bus unless you switch CLICK TO MAIN on, and to the
  main output when there is no monitor bus (so the standalone app now
  hears it).
- **Chord fingering by the rubric** (`ambiguity-resolutions.md` 4) - chords
  you play and chords the rhythm engine strums are fingered by one scoring
  rubric: open strings, the style's shape, fewer muted strings, and staying
  near the last chord. A new Bass voicing style plays the root (or root and
  fifth) for bass instruments.
- **String scraping** (`string-scraping.md`) - drag the pick along a wound
  string: every winding it crosses catches, faster or slower with the sweep,
  darker when palm-muted, from a keyswitch, a CC, a zone or the button, or
  held on the mod wheel. The rake across the strings (`pick-noise.md` 5) now
  has triggers too. Both reach the Noise output. Fourteen new parameters.
- **Strums that move like a hand** (`strum-dynamics.md`) - a strum
  accelerates through the strings, up-strokes are quicker and lighter, the
  hand tilts and now and then misses a string, and what strikes the strings
  can be a pick, thumb, nails, flesh, a thumbpick or a brush, separately for
  down and up. A chuck stroke mutes as it strikes. A pattern or genre kit
  can set its own crossing speed. The RHYTHM tab's new STRUM group has the
  controls; nine new parameters (the parameter count is 425).
- **DI before or after the guitar's circuit** (`performance-budget.md` 4) -
  `aux1_pre_circuit` taps Aux 1 before the GuitarCircuit (volume, tone,
  cable), so the DI is the pickup itself for re-amping. Off by default, which
  is the DI as before. One new parameter, appended; the parameter count is
  451.
- **Amp and pedal faces in the rack** (`proposals/visual-polish.md` 2-3) -
  each pedal in the rack is drawn as its enclosure, with its own knob caps,
  and the amp card in Easy and Advanced modes shows the amp's faceplate. The
  slot's own dry / wet knob is labelled BLEND so it is not confused with a
  pedal's Mix.
- **The NOTATION tab** (`notation-export.md`) - everything you play is kept
  (the last ten minutes by default, or arm a deliberate take) as what the
  guitar actually played - string and fret - and shown as scrolling tab with
  the chord changes. Export it as MusicXML, Guitar Pro, ASCII tab or MIDI,
  whole or the last few seconds, optionally quantised, with a preview; also
  from the header menu.
- **The guitar-shop look** (`proposals/visual-polish.md` 6) - rosewood,
  walnut and brass, bell knobs, mini toggles, engraved plates, Lato and Bebas
  Neue. The colourblind, High-contrast and Light palettes now actually apply.
- **Easy mode's rig strip and tone strip** (`gui-integration.md` 3) - four new
  parameters, appended at the end of the list: Input Gain,
  Wet/Dry, Stereo Width and the Character macro.
- **Advanced ranges** (`advanced-ranges.md`) - every physical parameter has a
  stock range and an advanced one. Options -> RANGES, the header padlock,
  right-click unlock and restrict, the warning-colour arc and `*` readout, and
  a one-time explainer. Presets carry a `ranges` block, applied before their
  values. Past-the-knob amp settings are now audible.
- **GuitarCircuit** (`volume-knob-interaction.md`) - the pickup, volume and
  tone pots, tone cap, treble bleed, cable and amp input solved as one
  network, replacing `CableSim`. Turning the volume down darkens a passive
  guitar the way a real one does; an Active toggle buffers it. The CIRCUIT
  panel replaces CABLE, with a live response view. Eleven new parameters: the
  parameter count is 363.

- **Routing and IO** - a main stereo output plus seven auxiliary stereo buses and
  twelve mono per-string buses, all created disabled so a stereo-only host still
  sees layout A. Sidechain input, MIDI out, re-amp, per-output latency.
- **Modulation matrix** - 8 LFOs, 4 DAHDSR envelopes, 2 step sequencers, 2
  envelope followers, note/CC/macro/random sources and a 1024-route matrix.
  Modulation is applied in one place, `ParameterBridge::value`, so every one of
  the 351 parameters is a legal destination with no per-parameter plumbing. (The
  set grew from 1.0.0's 342 as the extension specs landed and is 352 now that the
  capo is one of them; the count is asserted exactly by
  `Parameters::everyParameterHasAUniqueIdAndSaneDefault`, because a host indexes
  its saved automation against this list.)
- **Rhythm engine** - chord detector, voicer, strum and fingerpick schedulers, 37
  factory patterns (26 strum, 11 fingerpick), 28 genre kits.
- **Live performance** - 128 snapshots with crossfade and morph, setlists, tap
  tempo, kill switch, monitor mix, expression calibration.
- **Controllers** - 9 profiles, per-string channel map, latency wizard, pitch dead
  zone, lazy note-off handling, multi-controller merge.
- **Practice tools** - metronome, looper, backing-track player, scale and ear
  trainers, tab reader, progression looper, session recorder.
- **Tone match** - user IR loading, cab match by sweep/MLS/burst, EQ match, capture.
- **Notation export** - live TAB view, MusicXML, Guitar Pro, ASCII tab and MIDI,
  with importers.
- **Character and wear** - dead spots, fret wear, tuner drift, aged electronics,
  body break-in, temperature and humidity.
- **Accessibility** - screen reader, keyboard-only navigation, colourblind
  palettes, UI scale, localisation.
- **Updates and telemetry** - update checks, opt-in telemetry, crash reporting,
  license activation, privacy dashboard.
- **New preset (`Ctrl+N`) and Reveal preset file (`Ctrl+Alt+E`)**, the last two
  rows of gui-integration.md section 17 that were not blocked on an unwritten
  spec. New preset loads the Init factory preset, which had been in the set all
  along, and pushes an undo state first. Reveal needed somewhere to reveal:
  `PresetManager::getCurrentPresetFile` records where the current preset came
  from, which the index alone could not give for a preset opened through the
  header's Open dialog. With nothing loaded it says so rather than opening an
  arbitrary folder.
- **A capo that changes the pitch** (ambiguity-resolutions.md 4.5). There were
  already two capos in the build and neither did: RhythmEngine had one that moved
  where chords were voiced, and the fretboard had one that drew itself and was
  read by nothing. `ParamIDs::capoFret` is the one capo now, owned by
  TuningEngine where section 19 puts it, automatable and saved with the preset.
  Fret positions are measured from the capo, open strings sound the capo'd notes,
  and the playable neck gets shorter by the capo. All three of section 19's UI
  homes reach it: Advanced column 1 GUITAR, the headstock popover, and the
  fretboard's right-click "Set capo here" - which `docs/USER_MANUAL.md` has
  described all along, accurately, for a control that until now moved a line on a
  picture and nothing else. The capo applies as a fret position rather than a
  cent offset on the open string, which only differs under an unequal
  temperament: a capo at 5 gives exactly what fret 5 gives. Partial capos take
  their string mask from the Workshop's capo part and remain blocked.
  The parameter count is 352.
- **Advanced Mode columns** - gui-integration.md section 4's scheme, in section
  4's order: GUITAR/BODY/STRINGS/WHAMMY, PICKUPS/CABLE/PRE-FX,
  AMP/POST-FX/CAB/ROOM/SUSTAIN, and a tabbed workspace. Section 4.5's widths
  came with it - 260 points a column over a 220 floor, 480 for the workspace,
  columns 2 and 3 stacked into one slot below 1280 rather than one of them being
  hidden - and the mode is unavailable below 1000 points, where it now refuses
  and says why instead of laying out four columns that do not fit. CIRCUIT is
  still CABLE: `volume-knob-interaction.md` is written now and the panel follows
  the `GuitarCircuit` module rather than preceding it. The
  sections section 4 has no slot for are kept on the nearest column, each with a
  comment saying why: dropping a working control to match a layout list would
  have cost a feature to close a table row.
- **The column 4 tab strip** - MOD, RHYTHM, LIVE, ROUTING, TONE MATCH, CHARACTER
  and CONTROLLERS in section 4.4's relative order, one on screen at a time, in
  place of the vertical stack five of them were in. The six tabs section 4.4
  lists that have no panel behind them are absent rather than present and empty.
- **The LIVE tab**, which is section 4.4's setup surface against the live strip's
  runtime one. The snapshot bank had no editor at all before this: snapshots
  could be captured and recalled, and never surveyed, renamed or reordered. It
  shows the 128 slots as a grid rather than a list - what a player wants at a
  glance is which pads are filled, which is a shape - with the setlist below it
  as a list, because there the order is the content, plus the crossfade time and
  morph configuration. Expression-pedal calibration, which section 4.4 also lists
  here, stays on the Options page that already has it: it writes a user-global
  file, and two editors would be two writers to it. **The last-used tab persists
  across sessions** (4.4) in `Documents/Luthier/config/ui.json`, through a new
  `UiPreferences` store: settings global to this copy of the plugin, which is
  neither what `AccessibilitySettings` holds (the person) nor what `uiState`
  holds (the sound), and which had nowhere to live before.
- **Easy mode instrument interactions** - section 3.1's headstock and bridge hit
  regions on `GuitarBodyComponent`, joining the volume and tone knobs, the
  selector switch and the pickups, which were already live. The headstock opens a
  tuning popover carrying the six per-string offsets - a preset field that
  loading a guitar and recalling a preset could write but no control anywhere
  could author. The bridge opens the whammy setup, and on a hardtail says why it
  does nothing. The popover's six sliders write the engine directly, so they are
  not automatable and cost MIDI Learn on those controls: there is no per-string
  tuning parameter to attach them to, and adding one is a parameter-count and
  preset-schema change rather than a UI one. That is `GAPS.md` A4. The popover
  said on its face that capo was not built; it now carries the capo control, and
  says instead that partial capos need the Workshop.
- **Options pages** - the overlay now carries gui-integration.md section 5's tab
  list in section 5's order: AUDIO, MIDI, APPEARANCE, ACCESSIBILITY,
  LOCALIZATION, EXPRESSION, UPDATES, PRIVACY, DIAGNOSTICS and FILE LOCATIONS.
  Ten tabs - section 5's eleven minus RANGES, whose page follows the
  `PhysicalRange` mechanism - with nothing present that section 5 does not name. The old GENERAL
  tab is gone, its contents distributed to the tabs that own them. Where a page
  could not build something section 5 lists - the accent tint, the changelog
  viewer, the feature-flag mirror, the Workshop folders - it says so instead of
  showing a dead control.
- **CONTROLLERS moved to Advanced column 4**, which is where gui-integration.md
  section 19 always put controller setup. It sat in RANGES' slot on the Options
  overlay only because that tab strip did not exist. The page is moved rather
  than copied: `ControllersPage` owns its `ControllerProfileLibrary` by value, so
  two pages would scan the Controllers folder separately and go stale against
  each other the moment either saved a profile - whereas one page has nothing to
  keep in sync. It refreshes when its tab is opened, as the overlay used to
  refresh it, because a controller can be unplugged while the tab is not looking.
- **Notification banners** (gui-integration.md section 15), which had not been
  built at all. Non-modal, under the header strip, 32 points, dismissible, one at
  a time with the rest queued. A banner auto-dismisses after five seconds unless
  it carries an action button, in which case the clock is never started - a
  banner offering to review a crash report should not evaporate while the user is
  reaching for it. Four of section 15's nine triggers are wired, all checked when
  the window opens: a crash dump from the last session (its button opens the
  Privacy page, which shows exactly what would be uploaded - Review, not Send), a
  licence in its grace period, settings managed by an administrator's policy
  file, and an available update. The update check is the only one that touches
  the network and runs only when the user has opted in, since opening a window is
  not a reason to make a request someone declined. The other five triggers need
  the preset loader to report what it substituted, or advanced ranges, or a place
  for the audio thread to leave a sample-rate message; GAPS.md A6 has them.
- **A preset that will not load now says so.** `loadPreset` already returned false
  and wrote an error-log line, but most callers discard the bool - the header's
  Open dialog worst of all, where a preset that would not load did nothing at all
  with no message anywhere the user could see. `PresetManager::getLastLoadError`
  carries a sentence naming the file, and the window raises it as a banner.
- **A missing IR now says so too.** A preset naming an IR that is no longer on
  disk already fell back to the built-in model with the reason recorded; nothing
  displayed it. The banner offers a button to the TONE MATCH tab. Both of these
  are read on the window's timer rather than pushed from the loader, because
  presets load from five places, and they post only when the message changes, so
  a dismissed banner stays dismissed.
- **A sample-rate change says so**, with section 15's whole sentence including
  the half that explains the gap in the audio: the IRs and circuit filters were
  re-resampled. Announced once, and only for a real change - `prepareToPlay` is
  called whenever the host feels like it, a buffer-size change alone does it, and
  the first prepare of all is the rate the plugin opened at rather than news.
- `AdvancedPanel::setWorkspaceTabNamed`, the column 4 counterpart of
  `showPageNamed`, for the same reason: a banner should not send the user to a
  tab index that a future tab would shift.
- `OptionsPanel::showPageNamed`, so a banner can send the user to a specific
  Options page by name rather than by an index that RANGES would shift.
- `scripts/build.ps1`, which PROGRESS.md had referenced without it existing.
- **Coverage for right-click → Modulate**, which had none. The menu itself is not
  new - it has offered every modulation source since the phase 1 extension work -
  but nothing in the plugin goes through it except a user, so every one of its
  behaviours could have broken in a release without a failure anywhere. It is now
  built by `buildParameterContextMenu` and performed by
  `applyParameterMenuResult`, either side of `showMenuAsync`, so a test can walk
  the real items and drive the real handler instead of a human opening the menu
  and looking at it.
- **Editor tests.** `Source/UI/` and `PluginEditor.cpp` now build into
  `LuthierTests`, which compiles with `LUTHIER_HEADLESS=0`, and the new `Editor`
  suite opens the window: the size the processor hands back, layout and paint at
  940x560, 1200x720 and 1920x1080, every overlay shortcut opening its own overlay
  and closing on escape, advanced mode and the practice drawer and Live Mode
  flipping and flipping back, and all five Options tabs putting their own page on
  screen. It renders into an offscreen image, so it needs no desktop window.
  Before this, nothing in the repository constructed a
  `LuthierAudioProcessorEditor` and the panels were verified only by running
  pluginval or a host by hand. The suite has since grown to cover the work above:
  every workspace tab putting its own panel - and only its own - on screen (the
  list there and the Options list are what stop CONTROLLERS existing in both
  places at once), the
  tab stepping and wrapping and surviving a round trip through the config file,
  Advanced Mode refusing both routes in below 1000 points with the notice
  painted, a grid swept over the whole illustration to collect what every hit
  region says, and the headstock popover reaching the engine one string at a
  time and actually moving the pitch, and the right-click menu offering every
  modulation source group by name, building a route at the depth it claims, and
  refusing to route past a destination's limit.

### Fixed

- **The reported latency matches the audio.** The master limiter's 1.5 ms
  lookahead was never reported to the host, and the amp's oversampler
  reported about half its real delay (3 / 5 / 6 samples at 2x / 4x / 8x
  against a measured 6 / 10 / 11), so host delay compensation was short by
  about 77 samples at the defaults.
- **Nothing allocates or locks on the audio thread.** The parameter bridge
  built a few hundred temporary strings every block; the MIDI-out routing
  config took a lock every block; the looper's MIDI recording and MIDI Learn
  allocated while recording or learning. All four are lock-free now, and a
  test renders the whole plugin with allocation and lock traps armed.
- **An amp no longer thumps when it starts cold.** The preamp's tube bias
  stepped in on the first sample; the step is gone and the sound is
  otherwise unchanged.
- **Delay at Mix 0 is a true bypass.** Its DC blocker sat on the dry path.
- **Factory presets now load their pedals as designed.** Every preset's
  pedals were reset to the pedal's defaults as they loaded, so a preset's
  drive, delay or chorus settings never reached the sound. A pedal you pick
  yourself still starts at its defaults.
- **Rendering the same thing twice now gives the same audio**, including the
  first render after a preset change. Several parts of the engine kept state
  through a reset: pedal mix and bypass ramps, the pickup selector fade, a
  slide's long glide and last pitch on strings that were not played, MIDI
  controller values, the fret-buzz setup (it kept the previous guitar's scale),
  and a few others. Four factory presets did not even match themselves.
- **Per-string outputs were wrong when only they were enabled.** With the
  per-string buses on and the aux buses off, each string's audio went to the
  wrong output or to none. Outputs are now matched by name.
- **Chords played in Poly mode started early.** A chord (or single note) went
  out on the first sample of the audio block it arrived in rather than where
  it was played, up to a block early; and a note played just after a chord
  could be swallowed into it. They now sound where they were played.
- Undo was off by one both ways: a single action could not be undone, and the
  first undo after two actions reverted both.
- **The ASCII tab importer read its own beat ruler as a string of the tab.**
  `looksLikeTab` tested only for "mostly dashes" and never for a bar line, which
  the writer's `1---2---3---4---` ruler passes. Every import therefore invented a
  note per beat and shifted every real string index down by one. The function's own
  comment had specified the bar-line rule; the code never implemented it.
- **`Capture` could not be default-constructed.**
  `JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR` declares a deleted copy
  constructor, which suppresses the implicit default constructor. `PluginProcessor`
  holds one by value, so this broke both the plugin and the test build.
- **`LuthierRender` did not compile.** `RenderCli.cpp` had a literal newline
  inside a string constant where a newline escape was meant, so the offline
  renderer had not built since the phase-1 extension commit. The executable on
  disk was two days older than the source and nobody had noticed - the same
  stale-binary trap as the test runner, and the reason the build script's exit
  code is now checked rather than the build's output being read.
- **`TuningEngine::reset()` was missing braces**, leaving
  `characterDriftCents = 0.0` outside the loop it belonged to, so character drift
  survived a reset.

### Fixed in the tests

- `eqMatchFitsKnownCurves` expected a low shelf to reach full gain at its corner
  frequency, which is by definition the half-gain point. The fit was correct to
  0.07 dB; the expectation was wrong.
- `deadSpotsReduceSustainWhereTheyAre` used a fixed eight-fret reference that could
  land on a deeper dead spot, so it sometimes compared two dead notes.

### Note on how these were found

Five test suites - ToneMatch, Notation, Character, Accessibility and Telemetry -
existed in the tree but had never been linked into a running binary, because the
build that should have produced it failed and left the previous executable in
place. `Source/UI/` was excluded from the test target at the time, so eight new
panels had never been compiled at all. Everything under "Fixed" above surfaced
the first time that code actually ran.

## 1.0.0

First release. Everything below is new, so rather than list every file this records
the shape of what was built and — more usefully — the defects found along the way
and what caused them.

### The instrument

- Extended Karplus–Strong waveguide strings: a fractional delay line, a one-pole
  loop filter whose gain comes from a measured T60, and a cascade of first-order
  all-pass sections for stiffness dispersion. Up to twelve strings.
- Inharmonicity from the real coefficient, `B = π³Qd⁴/(64TL²)`, using the **core**
  diameter of a wound string rather than its overall diameter.
- Excitation models for pick, finger, nail, thumb and slide, each with its own
  spectrum and its own contact noise.
- Sympathetic coupling through a symmetric bridge matrix, per sample, with the
  total energy capped so it can never run away.
- Bodies as Helmholtz air resonance plus a thin-plate modal bank, or as
  convolution against a body response.
- Pickups as a positional comb plus an LCR tank, with the coil's own resonance
  moving as the tone control loads it.
- 25 instruments, from a Telecaster to a 12-string to a five-string bass.

### The amplifier

- Passive three-band tone stacks solved by nodal analysis and bilinear-transformed
  to a third-order IIR, so the controls interact the way the real network does.
- Valve stages with grid conduction, bias shift and supply sag.
- Polyphase all-pass half-band oversampling, 1× to 8×, 4× by default.
- Cabinets as dual-microphone convolution with time-of-flight alignment, falling
  back to an analytic speaker model.
- An FDN room with a Householder feedback matrix.

### Playing

- MIDI interpretation with four modes, MPE, per-string channels, a chord window
  and strum modelling.
- A chord voicer that only produces fingerings a hand can make, and that stays
  near where the hand already was.
- Techniques inferred from what you play: hammer-ons, pull-offs, slides, palm
  mutes, harmonics, tapping.

### The interface

- Easy and Advanced panels, a drawn instrument that reflects the current build, a
  live fretboard, a pedal rack.
- 342 parameters, all automatable, all with proper names and text round-trips.
- Presets, A/B, randomise with locks, MIDI learn on every control, audio and MIDI
  export, a help section, a troubleshooting export, and a hidden effect.

---

## Defects found and fixed during the build

Kept because the causes are more interesting than the fixes, and because anyone
changing this code can walk into the same ones.

**The oversampler passed aliasing.** The polyphase all-pass difference equation
had a sign error: `a * (x - y2) + x2` had been written with the terms the other way
round. It sounded almost right, which is why it needed a sweep test rather than an
ear to find.

**Every strummed chord was nearly silent.** Notes scheduled past the end of the
current block were dropped instead of being carried, so a strum lost all but its
first note. Fixed with a persistent scheduled-event array that survives the block
boundary.

**Two crashes.** One in the excitation, where a negative pluck length was derived
before being clamped; one where a host block larger than the prepared size ran off
the end of the scratch buffers. Both now clamp before deriving, and the engine
splits oversized blocks.

**Acoustic and classical presets were silent.** Wound nylon strings were being
given nylon's density for the whole string, including the metal winding, which put
the tension far outside anything playable. Wound strings now carry a separate
winding density.

**Every bass was flagged unplayable.** The validator applied guitar tension limits
to a 34-inch scale. Tension range is now a function of scale length.

**65% of real time on one instance.** The loop filter coefficients were being
recomputed with `pow` and `exp` every sample. They are now recomputed only when the
pitch has actually moved, which took it to about a third of real time.

**Renders were not reproducible.** Three separate causes, all found by rendering
the same state twice and comparing:

- String and interpreter random state carried across a `reset()`. Both reseed now.
- Parameter smoothers were left mid-ramp, so the first render had a 20 ms fade the
  second did not. `reset()` now snaps them to their targets.
- Articulation state — fret positions, string assignments, LFO phases and the chord
  voicer's hand position — was not cleared by `reset()`, so the second note of a
  session started from a slide rather than from the nut.

**The first block after an impulse response changed was heard with no speaker on
it.** `juce::dsp::Convolution` loads on its own thread and only installs the new
response the next time `process()` is called, so for a block or two it is still a
unit impulse — meaning the raw amp, which is the loudest and harshest thing the
signal path can make, arriving exactly on the transient a preset change makes. It
also made rendering non-deterministic, since whether the response was in yet
depended on how many blocks had gone by.

The loader now drives the swap to completion on the thread that asked for it, and
the audio thread try-locks: for the one block a swap can overlap, it uses the
analytic speaker and body models instead. See
`Source/DSP/Common/ConvolutionInstaller.h`.

**A read-only install folder left the preset browser empty.** The factory bank is
written to the folder inside the installed bundle, which under Program Files a
standard user cannot write to. Nothing failed loudly; the bank simply was not
there. The folder is now probed by writing to it, and falls back to one under
Documents, which is what the troubleshooting guide already said happened. The
folder inside the bundle is still scanned, so a bank installed by hand beside the
plugin is found either way.

**The offline renderer listed no presets.** It set up the preset manager the way
the plugin does but never installed the bank first, so `--list-presets` printed
nothing and `--preset <name>` never matched.

---

## Testing

98 tests, covering the DSP primitives, the string and body physics, the model
layer, every parameter, every preset, a ten-thousand-state fuzz, and the whole
signal path end to end.

The suite found nine genuine defects, including both crashes above, the
oversampler sign error and the silent-strum bug. Where a test was asserting the
wrong thing it was changed and the reason written next to it.

### Added — realism phase

- **The eleven missing realism specs** (`advanced-ranges.md`,
  `volume-knob-interaction.md`, `pick-noise.md`, `string-squeak.md`,
  `fret-buzz.md`, `slide-guitar.md`, `guitar-workshop.md`,
  `part-acoustics.md`, `workshop-ui.md`, `strum-dynamics.md`,
  `bass-techniques.md`), plus `notation-export.md` 6 (performance capture)
  and `practice-tools.md` 11 (the PRACTICE setup surface). `INDEX.md` gains
  the engine module inventory and an eleven-step build order.
- **`PhysicalRange`** (advanced-ranges.md), the first of that build order.
  Every physical parameter now declares a stock range - what the real
  object does - and an advanced range - what the model will do. Stock is
  the default and advanced is opt-in per preset, carried in the preset's
  `ranges` block. Widening a family is silent and leaves every value
  alone; narrowing clamps and reports how many values it moved, because a
  silent clamp is the failure ground rule 0.2 exists to prevent.
  Registered for the amp family and `cable_length` so far; the other five
  families acquire their parameters with their own specs' modules.
