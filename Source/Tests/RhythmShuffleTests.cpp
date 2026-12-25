/*  The factory strum patterns that say they swing have to be heard swinging.
    Swing moves a grid's odd steps only (RhythmEngine), so a pattern of eighths
    written on a sixteenth grid plays straight whatever its swing amount. */

#include "TestFramework.h"

#include "../Model/Playing/TuningEngine.h"
#include "../Rhythm/Patterns.h"
#include "../Rhythm/RhythmEngine.h"
#include "../Model/Playing/RubricVoicer.h"

#include <memory>
#include <set>

using namespace luthier;

namespace
{
    /** The beats, to a sample, on which one bar of the pattern strikes. */
    std::vector<double> strokeBeats (const RhythmPattern& pattern)
    {
        constexpr double rate = 48000.0, bpm = 120.0;
        constexpr int block = 64;
        const double beatsPerSample = bpm / (60.0 * rate);

        TuningEngine tuning;
        tuning.prepare (rate);
        RubricVoicer voicer;
        voicer.prepare (&tuning, 6);
        auto engine = std::make_unique<RhythmEngine>();
        engine->prepare (rate, block, &tuning, &voicer);
        engine->setEnabled (true);
        engine->setHumanise ({ 0.0, 0.0, 0.0, 0.0, 0.0 });
        engine->setPattern (pattern);

        juce::MidiBuffer midi;

        for (int note : { 45, 52, 57, 60, 64 })
            midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.8f), 0);

        engine->handleMidi (midi, 0);

        std::vector<double> out;
        PlayEventQueue queue;

        for (int start = 0; (double) start * beatsPerSample < 4.0; start += block)
        {
            const double ppq = (double) start * beatsPerSample;
            queue.clear();
            engine->processBlock (block, { bpm, ppq, true }, queue);

            // A stroke crosses its strings one after another: keep its first note.
            for (int i = 0; i < queue.getNumNoteOns(); ++i)
            {
                const double beat = ppq + queue.getNoteOn (i).sampleOffset * beatsPerSample;

                if (out.empty() || beat - out.back() > 0.2)
                    out.push_back (beat);
            }
        }

        return out;
    }
}

LUTHIER_TEST (RhythmShuffle, shufflePatternsPlaceTheirOffbeatsLate)
{
    const PatternLibrary library;
    int found = 0;

    for (int i = 0; i < library.getNumPatterns(); ++i)
    {
        const auto& pattern = library.getPattern (i);

        if (pattern.getName() != "Blues Shuffle" && pattern.getName() != "Chicago Shuffle")
            continue;

        ++found;
        const auto beats = strokeBeats (pattern);
        CHECK_MSG (beats.size() == 8, pattern.getName() + ": " + juce::String ((int) beats.size()) + " strokes");

        // The offbeat eighth sits two thirds of the way through its beat.
        for (size_t k = 0; k < beats.size(); ++k)
            CHECK_NEAR (beats[k], (double) (k / 2) + (k % 2 == 0 ? 0.0 : pattern.getSwing()), 0.002);
    }

    CHECK (found == 2);
}

LUTHIER_TEST (RhythmShuffle, everySwungFactoryPatternOnAnEighthGridHasSomethingToSwing)
{
    const PatternLibrary library;

    for (int i = 0; i < library.getNumPatterns(); ++i)
    {
        const auto& pattern = library.getPattern (i);

        if (pattern.getKind() != RhythmPattern::Kind::strum || pattern.getSubdivision() != Subdivision::eighth)
            continue;

        bool swings = false;

        for (int step = 1; step < pattern.getLength(); step += 2)
            swings = swings || ! pattern.getStrumStep (step).isRest();

        CHECK_MSG (pattern.getSwing() <= 0.5 || swings, pattern.getName());
        CHECK_MSG (pattern.getLength() == 8, pattern.getName() + " is not a bar long");
    }
}
