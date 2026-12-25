/*  Tune to score: chords (tab-export.md 1.2 steps 1 and 2). */

#include "TestFramework.h"

#include "../Tune/TuneMidi.h"
#include "../Tune/TuneHarmony.h"
#include "../Tune/TuneSession.h"
#include "../Notation/NotationExport.h"
#include "../Rhythm/GenreKit.h"
#include "../Rhythm/Patterns.h"

#include <map>
#include <set>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    ChordCell cell (const char* symbol, double beats = 4.0)
    {
        ChordCell c;
        ProgressionError error = ProgressionError::none;
        parseChordSymbol (symbol, c, error);
        c.durationBeats = beats;
        return c;
    }

    /** Am then F, one bar each; block chords unless a pattern is named. */
    Tune chordTune (const char* pattern = nullptr)
    {
        Tune t;
        t.meta.title = "Chords Only";
        t.meta.tempoBpm = 120.0;

        TuneSection s;
        s.name = "Verse";
        s.lengthBars = 2;
        s.chords = { cell ("Am"), cell ("F") };
        s.rhythmOn = pattern != nullptr;
        s.rhythmPatternId = pattern != nullptr ? pattern : "";
        s.genreKitId = {};
        t.addSection (s);
        return t;
    }

    struct Placed { double beat, length; int string, fret, pitch; const ScoreNote* note; };

    std::vector<Placed> placedNotes (const PerformanceScore& score)
    {
        std::vector<Placed> out;
        const auto& track = score.getTrack (0);

        for (size_t m = 0; m < track.measures.size(); ++m)
            for (const auto* n : track.measures[m].collectNotes())
                out.push_back ({ 4.0 * (double) m + n->startBeat, n->durationBeats,
                                 n->stringIndex, n->fret, n->midiNote, n });

        return out;
    }

    /** string -> fret for the notes starting at `beat`. */
    std::map<int, int> shapeAt (const PerformanceScore& score, double beat)
    {
        std::map<int, int> shape;

        for (const auto& n : placedNotes (score))
            if (std::abs (n.beat - beat) < 1.0e-9)
                shape[n.string] = n.fret;

        return shape;
    }

    juce::String describe (const std::map<int, int>& shape)
    {
        juce::String s;

        for (const auto& [string, fret] : shape)
            s << string << ":" << fret << " ";

        return s;
    }

    juce::MemoryBlock writeThrough (const PerformanceScore& score, NotationFormat format, const char* extension)
    {
        juce::TemporaryFile file (extension);
        NotationExporter exporter;
        juce::MemoryBlock bytes;

        if (exporter.write (score, format, file.getFile(), {}))
            file.getFile().loadFileAsData (bytes);

        return bytes;
    }

    using Key = std::tuple<int, int, int>;   // beat in 1/1000, string, fret

    std::multiset<Key> keys (const PerformanceScore& score)
    {
        std::multiset<Key> out;

        for (const auto& n : placedNotes (score))
            out.insert ({ (int) std::lround (n.beat * 1000.0), n.string, n.fret });

        return out;
    }
}

LUTHIER_TEST (TuneScore, aChordsOnlyTuneWritesVoicedBlockChordsThroughEveryWriter)
{
    PerformanceScore score;
    buildTuneScore (chordTune(), score);

    CHECK (score.getTotalNoteCount() >= 8);

    // The open Am, x02210, on the upper five strings. What the voicer does with
    // the low E is its own business; the export writes what it plays (below).
    auto am = shapeAt (score, 0.0);
    CHECK_MSG (am.size() >= 5, describe (am));
    am.erase (5);
    CHECK_MSG ((am == std::map<int, int> { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 2 }, { 4, 0 } }), describe (am));
    CHECK (shapeAt (score, 4.0).size() >= 4);

    const auto& tuning = score.getTrack (0).tuning;

    for (const auto& n : placedNotes (score))
    {
        CHECK (n.pitch == tuning[(size_t) n.string] + n.fret);
        const int pc = n.pitch % 12;
        CHECK (n.beat < 4.0 ? (pc == 9 || pc == 0 || pc == 4) : (pc == 5 || pc == 9 || pc == 0));
        CHECK_NEAR (n.length, 4.0, 1.0e-9);
    }

    NotationImporter reader;
    const auto tab = writeThrough (score, NotationFormat::asciiTab, ".txt");
    PerformanceScore fromTab;
    CHECK (reader.readAsciiTab (tab.toString(), fromTab));
    CHECK (fromTab.getTotalNoteCount() == score.getTotalNoteCount());

    const auto xml = writeThrough (score, NotationFormat::musicXml, ".musicxml");
    PerformanceScore fromXml;
    CHECK (reader.readMusicXml (xml.toString(), fromXml));
    CHECK (keys (fromXml) == keys (score));

    const auto midi = writeThrough (score, NotationFormat::midi, ".mid");
    PerformanceScore fromMidi;
    CHECK (reader.readMidi (midi.getData(), midi.getSize(), fromMidi));
    CHECK (keys (fromMidi) == keys (score));
}

LUTHIER_TEST (TuneScore, aStrummedSectionMatchesLivePlaybackOnTheGrid)
{
    const auto tune = chordTune ("Folk Down Up");
    PerformanceScore score;
    buildTuneScore (tune, score);

    // The live rhythm engine, block by block, on the same chords.
    TuningEngine tuning;
    tuning.prepare (48000.0);
    RubricVoicer voicer;
    voicer.prepare (&tuning, 6);
    auto engine = std::make_unique<RhythmEngine>();
    engine->prepare (48000.0, 256, &tuning, &voicer);

    PatternLibrary patterns;
    GenreKitLibrary kits;
    TuneRhythmChange change;
    change.patternId = "Folk Down Up";
    TuneSession::applyRhythmChange (change, *engine, kits, patterns);
    engine->setHumanise ({ 0.0, 0.0, 0.0, 0.0, 0.0 });

    std::map<int, std::map<int, int>> live;   // eighth index -> string -> fret
    const double beatsPerBlock = 256.0 * 120.0 / (60.0 * 48000.0);
    const auto chords = tune.arrangement.sections[0].chords;
    int held = -1;
    PlayEventQueue queue;

    for (double ppq = 0.0; ppq < 8.0 - 1.0e-9; ppq += beatsPerBlock)
    {
        // The block that holds the bar line already plays the new chord.
        const int want = ppq + beatsPerBlock <= 4.0 ? 0 : 1;

        if (want != held)
        {
            juce::MidiBuffer midi;

            if (held >= 0)
                for (int pitch : voiceChord (chords[(size_t) held], 40))
                    midi.addEvent (juce::MidiMessage::noteOff (1, pitch), 0);

            for (int pitch : voiceChord (chords[(size_t) want], 40))
                midi.addEvent (juce::MidiMessage::noteOn (1, pitch, (juce::uint8) 96), 0);

            engine->handleMidi (midi, 0);
            held = want;
        }

        queue.clear();
        engine->processBlock (256, { 120.0, ppq, true }, queue);

        for (int i = 0; i < queue.getNumNoteOns(); ++i)
        {
            const auto& on = queue.getNoteOn (i);
            const int eighth = (int) std::floor ((ppq + beatsPerBlock) * 2.0);
            live[eighth][on.stringIndex] = (int) std::lround (on.fretPosition);
        }
    }

    CHECK (live.size() == 16);

    for (const auto& [eighth, shape] : live)
    {
        const double beat = 0.5 * eighth;
        CHECK_MSG (shapeAt (score, beat) == shape,
                   "beat " + juce::String (beat) + " score " + describe (shapeAt (score, beat))
                     + "live " + describe (shape));
    }

    // Every note is on an eighth, lasts to the next stroke, and says which way.
    for (const auto& n : placedNotes (score))
    {
        CHECK_NEAR (std::fmod (n.beat, 0.5), 0.0, 1.0e-9);
        CHECK_NEAR (n.length, 0.5, 1.0e-9);
        const bool down = std::fmod (n.beat, 1.0) < 0.25;
        CHECK (n.note->hasTechnique (down ? ScoreTechnique::Type::pickStrokeDown
                                          : ScoreTechnique::Type::pickStrokeUp));
    }

    const auto xml = writeThrough (score, NotationFormat::musicXml, ".musicxml").toString();
    CHECK (xml.contains ("<down-bow/>") && xml.contains ("<up-bow/>"));

    PerformanceScore again;
    buildTuneScore (tune, again);
    CHECK (writeThrough (again, NotationFormat::musicXml, ".musicxml").toString() == xml);
    CHECK (writeThrough (again, NotationFormat::midi, ".mid") == writeThrough (score, NotationFormat::midi, ".mid"));
}

LUTHIER_TEST (TuneScore, theMelodyKeepsItsStringAndTheChordGivesWay)
{
    auto tune = chordTune();
    MelodyTrack melody;
    melody.notes.push_back (MelodyNote::make (0.0, 4.0, 64, 100));   // open top E, which Am also uses
    tune.arrangement.sections[0].melody = melody;

    PerformanceScore score;
    buildTuneScore (tune, score);

    const auto first = shapeAt (score, 0.0);
    CHECK_MSG (first.count (0) == 1 && first.at (0) == 0, describe (first));
    CHECK (first.size() >= 4);

    int onTopString = 0;

    for (const auto& n : placedNotes (score))
        if (n.string == 0 && n.beat < 4.0 - 1.0e-9)
        {
            ++onTopString;
            CHECK (n.pitch == 64);
            CHECK_NEAR (n.length, 4.0, 1.0e-9);
        }

    CHECK (onTopString == 1);

    // The melody is the first voice of its bar; the chord is beside it.
    const auto& bar = score.getTrack (0).measures[0];
    CHECK (bar.voices.size() == 2);
    CHECK (bar.voices[0].notes.size() == 1 && bar.voices[0].notes[0].midiNote == 64);

    NotationImporter reader;
    PerformanceScore fromXml;
    CHECK (reader.readMusicXml (writeThrough (score, NotationFormat::musicXml, ".musicxml").toString(), fromXml));
    CHECK (keys (fromXml) == keys (score));
}

LUTHIER_TEST (TuneScore, aSwungStrumIsWrittenOnTheStraightGrid)
{
    const PatternLibrary patterns;
    const RhythmPattern* swung = nullptr;

    for (int i = 0; i < patterns.getNumPatterns() && swung == nullptr; ++i)
        if (const auto& p = patterns.getPattern (i);
            p.getKind() == RhythmPattern::Kind::strum && p.getSwing() > 0.6)
            swung = &p;

    CHECK (swung != nullptr);

    if (swung == nullptr)
        return;

    PerformanceScore score;
    buildTuneScore (chordTune (swung->getName().toRawUTF8()), score);

    const double step = 1.0 / subdivisionsPerBeat (swung->getSubdivision());
    bool sawOffbeat = false;

    for (const auto& n : placedNotes (score))
    {
        const double index = n.beat / step;
        CHECK_NEAR (index, std::round (index), 1.0e-9);
        sawOffbeat = sawOffbeat || ((int) std::lround (index) % 2) != 0;
    }

    CHECK (sawOffbeat);
}

LUTHIER_TEST (TuneScore, notesTheGuitarCannotHoldAreCounted)
{
    auto tune = chordTune();
    MelodyTrack melody;
    melody.notes.push_back (MelodyNote::make (0.0, 4.0, 64, 100));
    melody.notes.push_back (MelodyNote::make (4.0, 1.0, 120, 100));   // above the last fret
    tune.arrangement.sections[0].melody = melody;

    PerformanceScore score;
    TuneScoreReport report;
    buildTuneScore (tune, score, {}, &report);

    CHECK (report.melodyNotesDropped == 1);

    // The chord note on the melody's string went somewhere: moved or left out.
    CHECK (report.chordNotesMoved + report.chordNotesDropped == 1);
}
