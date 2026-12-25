#include "TuneScoreChords.h"
#include "TuneSession.h"

namespace luthier
{

namespace
{
    constexpr double kEps = 1.0e-6;

    /** The widest stretch a moved note may ask for: the voicer's default hand
        span (rhythm-engine 3). */
    constexpr int kHandSpan = 5;

    /** The chord track's lowest note, as playback holds it. */
    const int kChordLowestNote = TuneMidiOptions {}.chordLowestNote;

    struct ChordNote
    {
        double start = 0.0, end = 0.0;
        int stringIndex = 0, fret = 0, midiNote = 0;
        double velocity = 0.8;
        int direction = 0;              // 1 down stroke, -1 up, 0 none
        bool palmMuted = false, dead = false, tied = false;
    };

    double nextBarLine (double beat, double beatsPerBar) noexcept
    {
        return (std::floor (beat / beatsPerBar + kEps) + 1.0) * beatsPerBar;
    }

    /** A rhythm engine of the export's own, over the score's tuning. */
    struct OfflinePlayer
    {
        OfflinePlayer (const ScoreTrack& track, int maxFret)
        {
            tuning.prepare (44100.0);
            tuning.setNumStrings (track.numStrings);

            for (int s = 0; s < track.numStrings; ++s)
            {
                tuning.setOpenFrequency (s, juce::MidiMessage::getMidiNoteInHertz (track.tuning[(size_t) s]));
                tuning.setMaxFrets (s, maxFret);
            }

            voicer.prepare (&tuning, track.numStrings);
            engine->prepare (44100.0, 1, &tuning, &voicer);
            engine->setNumStrings (track.numStrings);
        }

        TuningEngine tuning;
        RubricVoicer voicer;
        std::unique_ptr<RhythmEngine> engine = std::make_unique<RhythmEngine>();
        PlayEventQueue queue;
    };

    /** One section occurrence's chord notes, in time order. */
    std::vector<ChordNote> playSection (const Tune& tune, const TuneSpan& span, const ScoreTrack& track,
                                        int maxFret, const GenreKitLibrary& kits, const PatternLibrary& patterns)
    {
        std::vector<ChordNote> notes;
        const auto& section = tune.arrangement.sections[(size_t) span.sectionIndex];
        const auto& rhythm = tune.arrangement.sections[(size_t) tune.getRhythmSourceIndex (span.sectionIndex)];
        const double beatsPerBar = tune.getBeatsPerBar();
        const double bpm = juce::jlimit (20.0, 300.0, tune.meta.tempoBpm);

        // Fresh per section, as the live engine's state boundary resets (1.2 step 1).
        OfflinePlayer player (track, maxFret);
        auto& engine = *player.engine;
        std::vector<int> held;

        for (const auto& cs : resolveChordSpans (section, beatsPerBar))
        {
            const auto& cell = section.chords[(size_t) cs.cellIndex];
            const double from = span.startBeat + cs.startBeat;
            const double to = span.startBeat + juce::jmin (cs.endBeat, span.lengthBeats);

            if (to <= from + kEps)
                continue;

            TuneRhythmChange change;
            change.patternId = cell.strumOverride.isNotEmpty() ? cell.strumOverride : rhythm.rhythmPatternId;
            change.genreKitId = rhythm.genreKitId;
            change.rhythmOn = rhythm.rhythmOn;
            change.feel = rhythm.feel;
            change.strum = rhythm.strum;
            TuneSession::applyRhythmChange (change, engine, kits, patterns);
            engine.setHumanise ({ 0.0, 0.0, 0.0, 0.0, 0.0 });

            const auto pitches = voiceChord (cell, kChordLowestNote);
            const auto pattern = engine.getPattern();

            if (rhythm.rhythmOn && ! pattern.isEmpty())
            {
                juce::MidiBuffer midi;

                for (int pitch : held)
                    midi.addEvent (juce::MidiMessage::noteOff (1, pitch), 0);

                for (int pitch : pitches)
                    midi.addEvent (juce::MidiMessage::noteOn (1, pitch, (juce::uint8) 96), 0);

                engine.handleMidi (midi, 0);
                held = pitches;

                // The engine's own grid and swing, one step per call, so that
                // everything a stroke plays belongs to that step's beat.
                const double stepBeats = 1.0 / juce::jmax (1.0e-9, subdivisionsPerBeat (pattern.getSubdivision()));
                const double swing = pattern.getSwing();
                const double beatsPerSample = bpm / (60.0 * 44100.0);
                std::vector<std::vector<ChordNote>> strokes;

                for (int index = juce::jmax (0, (int) std::floor (from / stepBeats) - 1);
                     (double) index * stepBeats < to - kEps; ++index)
                {
                    // Asked for where it swings to, written where it is counted.
                    const double grid = (double) index * stepBeats;
                    double beat = grid;

                    if ((index % 2) != 0 && swing > 0.5)
                        beat += (swing - 0.5) * 2.0 * stepBeats;

                    if (beat < from - kEps || beat >= to - kEps)
                        continue;

                    player.queue.clear();
                    engine.processBlock (1, { bpm, beat - 0.5 * beatsPerSample, true }, player.queue);
                    std::vector<ChordNote> stroke;

                    for (int i = 0; i < player.queue.getNumNoteOns(); ++i)
                    {
                        const auto& on = player.queue.getNoteOn (i);

                        ChordNote n;
                        n.start = juce::jmax (grid, from);
                        n.stringIndex = on.stringIndex;
                        n.fret = (int) std::lround (on.fretPosition);
                        n.midiNote = on.midiNote;
                        n.velocity = on.velocity;
                        n.direction = on.strumDirection;
                        n.dead = on.chuck > 0.0 || on.muteType == (int) MuteType::chuka;
                        n.palmMuted = on.technique == Technique::PalmMute;

                        // A ghost brush or a rasgueado strikes a string again on the same step.
                        stroke.erase (std::remove_if (stroke.begin(), stroke.end(),
                                                      [&n] (const ChordNote& o) { return o.stringIndex == n.stringIndex; }),
                                      stroke.end());
                        stroke.push_back (n);
                    }

                    if (! stroke.empty())
                        strokes.push_back (std::move (stroke));
                }

                for (size_t i = 0; i < strokes.size(); ++i)
                {
                    const double start = strokes[i].front().start;
                    const double end = juce::jmin (i + 1 < strokes.size() ? strokes[i + 1].front().start : to,
                                                   nextBarLine (start, beatsPerBar));

                    for (auto n : strokes[i])
                    {
                        n.end = end;
                        notes.push_back (n);
                    }
                }
            }

            else    // Block chords.
            {
                auto& voicer = player.voicer;
                const auto style = engine.getVoicingStyle();
                voicer.setPitchMode (RubricPitchMode::chordTones);
                voicer.setStyle ((RubricStyle) (int) style);
                voicer.setRootPitchClass (cell.root);
                voicer.setMaxSoundingStrings (juce::jmax (1, (int) std::round ((double) track.numStrings
                                                                                * engine.getVoicingDensity() / 100.0)));
                voicer.setAllowOpenStrings (style != VoicingStyle::barre);
                voicer.setPreferredPosition (engine.getHandPositionHint());

                const auto voicing = voicer.voice (pitches.data(), nullptr, (int) pitches.size());
                const double velocity = cell.emphasis == ChordEmphasis::accent ? 118.0 / 127.0
                                      : cell.emphasis == ChordEmphasis::ghost  ? 48.0 / 127.0 : 96.0 / 127.0;

                for (double start = from; start < to - kEps; start = nextBarLine (start, beatsPerBar))
                    for (int i = 0; i < voicing.numNotes; ++i)
                    {
                        const auto& v = voicing.notes[(size_t) i];

                        if (! v.valid)
                            continue;

                        ChordNote n;
                        n.start = start;
                        n.end = juce::jmin (to, nextBarLine (start, beatsPerBar));
                        n.stringIndex = v.stringIndex;
                        n.fret = (int) std::lround (v.fretPosition);
                        n.midiNote = v.midiNote;
                        n.velocity = velocity;
                        n.tied = start > from + kEps;
                        notes.push_back (n);
                    }
            }
        }

        return notes;
    }

    /** Melody wins (see the header). Melody positions are from the tune's start. */
    void giveWayToMelody (std::vector<ChordNote>& notes, const std::vector<ChordNote>& melody,
                          const ScoreTrack& track, int maxFret, TuneScoreReport& report)
    {
        auto melodyUses = [&melody] (int string, const ChordNote& n)
        {
            return std::any_of (melody.begin(), melody.end(), [string, &n] (const ChordNote& m)
            {
                return m.stringIndex == string && m.start < n.end - kEps && n.start < m.end - kEps;
            });
        };

        std::vector<ChordNote> kept;
        kept.reserve (notes.size());

        for (size_t first = 0; first < notes.size();)
        {
            size_t last = first + 1;

            while (last < notes.size() && std::abs (notes[last].start - notes[first].start) < kEps)
                ++last;

            std::array<bool, kMaxStrings> taken {};
            int lowest = 1000, highest = 0;
            std::vector<ChordNote> moving;

            auto place = [&] (const ChordNote& n)
            {
                taken[(size_t) n.stringIndex] = true;

                if (n.fret > 0)
                {
                    lowest = juce::jmin (lowest, n.fret);
                    highest = juce::jmax (highest, n.fret);
                }

                kept.push_back (n);
            };

            for (size_t i = first; i < last; ++i)
            {
                if (melodyUses (notes[i].stringIndex, notes[i]))
                    moving.push_back (notes[i]);
                else
                    place (notes[i]);
            }

            for (auto n : moving)
            {
                int best = -1;

                for (int s = 0; s < track.numStrings && best < 0; ++s)
                {
                    const int fret = n.midiNote - track.tuning[(size_t) s];
                    const bool reachable = fret == 0 || lowest > highest
                                             || juce::jmax (highest, fret) - juce::jmin (lowest, fret) < kHandSpan;

                    if (fret >= 0 && fret <= maxFret && ! taken[(size_t) s] && reachable && ! melodyUses (s, n))
                    {
                        best = s;
                        n.fret = fret;
                    }
                }

                if (best < 0)
                {
                    ++report.chordNotesDropped;
                    continue;
                }

                n.stringIndex = best;
                ++report.chordNotesMoved;
                place (n);
            }

            first = last;
        }

        notes = std::move (kept);
    }
}

//==============================================================================
void addTuneChords (const Tune& tune, PerformanceScore& score, int maxFret, TuneScoreReport& report)
{
    auto& track = score.getTrack (0);
    const double beatsPerBar = tune.getBeatsPerBar();
    const PatternLibrary patterns;
    const GenreKitLibrary kits;

    std::vector<ChordNote> notes;

    for (const auto& span : tune.getPlayOrder())
    {
        const auto section = playSection (tune, span, track, maxFret, kits, patterns);
        notes.insert (notes.end(), section.begin(), section.end());
    }

    if (notes.empty())
        return;

    std::vector<ChordNote> melody;

    for (size_t m = 0; m < track.measures.size(); ++m)
        for (const auto* note : track.measures[m].collectNotes())
        {
            ChordNote n;
            n.start = (double) m * beatsPerBar + note->startBeat;
            n.end = n.start + note->durationBeats;
            n.stringIndex = note->stringIndex;
            melody.push_back (n);
        }

    giveWayToMelody (notes, melody, track, maxFret, report);

    // The chords' voice in each bar: the first one the melody leaves free.
    std::vector<size_t> voiceFor;

    for (const auto& measure : track.measures)
        voiceFor.push_back (measure.voices.size() == 1 && measure.voices[0].notes.empty()
                              ? 0 : measure.voices.size());

    for (size_t i = 0; i < notes.size(); ++i)
    {
        const auto& n = notes[i];
        const int m = (int) std::floor (n.start / beatsPerBar + kEps);

        if (! juce::isPositiveAndBelow (m, (int) track.measures.size()))
            continue;

        ScoreNote note;
        note.startBeat = juce::jmax (0.0, n.start - (double) m * beatsPerBar);
        note.durationBeats = n.end - n.start;
        note.stringIndex = n.stringIndex;
        note.fret = n.fret;
        note.midiNote = n.midiNote;
        note.pitchHz = juce::MidiMessage::getMidiNoteInHertz (n.midiNote);
        note.velocity = n.velocity;

        // A tie needs the note it continues, which may have given way.
        note.tiedFromPrevious = n.tied && std::any_of (notes.begin(), notes.end(), [&n] (const ChordNote& o)
        {
            return o.stringIndex == n.stringIndex && o.midiNote == n.midiNote && std::abs (o.end - n.start) < kEps;
        });

        auto add = [&note] (ScoreTechnique::Type type, double value)
        {
            ScoreTechnique t;
            t.type = type;
            t.value = value;
            note.techniques.push_back (t);
        };

        if (n.direction > 0)      add (ScoreTechnique::Type::pickStrokeDown, 0.0);
        else if (n.direction < 0) add (ScoreTechnique::Type::pickStrokeUp, 0.0);

        if (n.dead)               add (ScoreTechnique::Type::deadNote, 0.0);
        else if (n.palmMuted)     add (ScoreTechnique::Type::palmMute, 1.0);

        auto& voices = track.measures[(size_t) m].voices;

        if (voices.size() <= voiceFor[(size_t) m])
            voices.resize (voiceFor[(size_t) m] + 1);

        voices[voiceFor[(size_t) m]].notes.push_back (note);
    }

    // The writers expect each voice in time order, a chord lowest string first.
    for (size_t m = 0; m < track.measures.size(); ++m)
        if (voiceFor[m] < track.measures[m].voices.size())
            std::stable_sort (track.measures[m].voices[voiceFor[m]].notes.begin(),
                              track.measures[m].voices[voiceFor[m]].notes.end(),
                              [] (const ScoreNote& a, const ScoreNote& b)
            {
                if (a.startBeat != b.startBeat)
                    return a.startBeat < b.startBeat;

                return a.stringIndex > b.stringIndex;
            });
}

} // namespace luthier
