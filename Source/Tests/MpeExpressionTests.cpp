/*  controllers.md 1: MPE. A member channel is one finger: its wheel and its pressure are
    that note's alone, and are sent before the note as well as during it. The master
    channel's wheel is the whole zone's. */

#include "TestFramework.h"

#include "../Controllers/ControllerProfile.h"
#include "../Controllers/ControllerStage.h"
#include "../LuthierEngine.h"
#include "../Model/Playing/MidiInterpreter.h"
#include "../Model/Playing/RubricVoicer.h"
#include "../Model/Playing/TechniqueEngine.h"
#include "../Model/Playing/TuningEngine.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    juce::MidiMessage wheel (int channel, double bipolar)
    {
        return juce::MidiMessage::pitchWheel (channel, juce::jlimit (0, 16383, 8192 + (int) std::round (bipolar * 8192.0)));
    }

    ControllerRtSettings genericMpe()
    {
        ControllerProfileLibrary library;
        return ControllerRtSettings::fromProfile (library.getProfile (juce::jmax (0, library.indexOf ("generic-mpe"))));
    }

    void makeSteady (MidiInterpreter& interpreter)
    {
        MidiInterpreter::Humanisation flat;
        flat.amount = 0.0;
        interpreter.setHumanisation (flat);
    }

    /** The interpreter on its own, one message to a block. */
    struct Rig
    {
        Rig()
        {
            tuning.prepare (kSr);
            tuning.setNumStrings (6);
            tuning.setTuningPreset (TuningPreset::Standard);
            voicer.prepare (&tuning, 6);
            technique.prepare (kSr, 6);
            interpreter.prepare (kSr, 6);
            interpreter.setEngines (&tuning, &technique, &voicer);
            interpreter.setNumStrings (6);
            makeSteady (interpreter);
            genericMpe().applyTo (interpreter);
        }

        PlayEventQueue send (std::initializer_list<juce::MidiMessage> messages)
        {
            juce::MidiBuffer midi;

            for (const auto& m : messages)
                midi.addEvent (m, 0);

            PlayEventQueue out;
            interpreter.processBlock (midi, kBlock, position, out);
            position += kBlock;
            return out;
        }

        /** Poly mode holds a note back for the chord window: blocks until it comes. */
        std::vector<NoteOnEvent> play (std::initializer_list<juce::MidiMessage> messages)
        {
            std::vector<NoteOnEvent> notes;
            auto take = [&notes] (const PlayEventQueue& q) { for (int i = 0; i < q.getNumNoteOns(); ++i) notes.push_back (q.getNoteOn (i)); };
            take (send (messages));

            for (int i = 0; i < 12; ++i)
                take (send ({}));

            return notes;
        }

        double bendOf (int s) const { return interpreter.getStringBendCents (s); }

        TuningEngine tuning;
        TechniqueEngine technique;
        RubricVoicer voicer;
        MidiInterpreter interpreter;
        int64_t position = 0;
    };

    double cents (double hz, double reference) { return 1200.0 * std::log2 (hz / reference); }
}

LUTHIER_TEST (MpeExpression, theMasterWheelBendsTheWholeZone)
{
    Rig rig;
    const auto a = rig.play ({ juce::MidiMessage::noteOn (2, 52, 0.8f) });
    const auto b = rig.play ({ juce::MidiMessage::noteOn (3, 64, 0.8f) });
    CHECK (a.size() == 1 && b.size() == 1);

    if (a.size() != 1 || b.size() != 1)
        return;

    const auto out = rig.send ({ wheel (1, 1.0) });
    CHECK (out.getNumBends() == 1 && out.getBend (0).stringIndex == -1);
    CHECK_NEAR (rig.bendOf (a[0].stringIndex), 200.0, 0.1);
    CHECK_NEAR (rig.bendOf (b[0].stringIndex), 200.0, 0.1);

    // A member's own bend is on top of it, over the member range.
    rig.send ({ wheel (3, 0.25) });
    CHECK_NEAR (rig.bendOf (a[0].stringIndex), 200.0, 0.1);
    CHECK_NEAR (rig.bendOf (b[0].stringIndex), 200.0 + 1200.0, 1.0);

    // The profile's own master range.
    auto wide = genericMpe();
    wide.masterBendSemis = 12.0;
    wide.applyTo (rig.interpreter);
    rig.send ({ wheel (3, 0.0), wheel (1, 0.5) });
    CHECK_NEAR (rig.bendOf (a[0].stringIndex), 600.0, 0.1);
}

LUTHIER_TEST (MpeExpression, aBendSentBeforeTheNoteStartsIt)
{
    for (auto mode : { PlayingMode::GuitarController, PlayingMode::Poly, PlayingMode::Mono })
    {
        Rig rig;
        rig.interpreter.setPlayingMode (mode);
        const juce::String what = "mode " + juce::String ((int) mode) + ": ";

        rig.send ({ wheel (5, 2.0 / 48.0) });   // two semitones up of 48
        const auto notes = rig.play ({ juce::MidiMessage::noteOn (5, 57, 0.8f) });
        CHECK_MSG (notes.size() == 1, what + "no note");

        if (notes.size() != 1)
            continue;

        const int s = notes[0].stringIndex;
        CHECK_MSG (std::abs (cents (notes[0].pitchHz, midiToHz (57.0, 440.0)) - 200.0) < 3.0,
                   what + "started " + juce::String (cents (notes[0].pitchHz, midiToHz (57.0, 440.0)), 1) + " cents up");
        CHECK_NEAR (rig.bendOf (s), 200.0, 1.0);
        CHECK_MSG (notes[0].midiChannel == 5, what + "channel " + juce::String (notes[0].midiChannel));

        // Moving the wheel goes on from there, and the next note on the channel has it too.
        rig.send ({ wheel (5, 1.0 / 48.0) });
        CHECK_NEAR (rig.bendOf (s), 100.0, 1.0);
        rig.play ({ juce::MidiMessage::noteOff (5, 57) });
        const auto next = rig.play ({ juce::MidiMessage::noteOn (5, 57, 0.8f) });
        CHECK_MSG (next.size() == 1 && std::abs (rig.bendOf (next[0].stringIndex) - 100.0) < 1.0, what + "the next note lost the bend");
        rig.play ({ juce::MidiMessage::noteOff (5, 57) });

        // Another channel's note on that string starts true.
        const auto other = rig.play ({ juce::MidiMessage::noteOn (6, 57, 0.8f) });
        CHECK_MSG (other.size() == 1 && std::abs (rig.bendOf (other[0].stringIndex)) < 1.0e-9, what + "channel 6 took channel 5's bend");
    }
}

LUTHIER_TEST (MpeExpression, aBentNoteUnderThePedalStaysBent)
{
    Rig rig;
    const auto notes = rig.play ({ juce::MidiMessage::noteOn (4, 57, 0.8f) });
    CHECK (notes.size() == 1);

    if (notes.size() != 1)
        return;

    const int s = notes[0].stringIndex;
    rig.send ({ wheel (4, 1.0 / 48.0), juce::MidiMessage::controllerEvent (1, 64, 127) });
    rig.send ({ juce::MidiMessage::noteOff (4, 57) });
    CHECK_NEAR (rig.bendOf (s), 100.0, 1.0);

    // The finger is gone: the wheel it leaves behind is the next note's.
    rig.send ({ wheel (4, 0.0) });
    CHECK_NEAR (rig.bendOf (s), 100.0, 1.0);
}

LUTHIER_TEST (MpeExpression, everyNoteOfAPolyChordBendsAlone)
{
    Rig rig;
    rig.interpreter.setPlayingMode (PlayingMode::Poly);
    const auto notes = rig.play ({ juce::MidiMessage::noteOn (2, 52, 0.8f), juce::MidiMessage::noteOn (3, 59, 0.8f),
                                   juce::MidiMessage::noteOn (4, 64, 0.8f) });
    CHECK (notes.size() == 3);

    for (const auto& n : notes)
    {
        const int channel = n.midiNote == 52 ? 2 : n.midiNote == 59 ? 3 : 4;
        rig.send ({ wheel (channel, channel / 48.0) });
    }

    for (const auto& n : notes)
        CHECK_NEAR (rig.bendOf (n.stringIndex), (n.midiNote == 52 ? 2 : n.midiNote == 59 ? 3 : 4) * 100.0, 1.0);
}

LUTHIER_TEST (MpeExpression, pressureIsItsOwnNotes)
{
    Rig rig;
    rig.send ({ juce::MidiMessage::channelPressureChange (3, 64) });   // before its note
    const auto a = rig.play ({ juce::MidiMessage::noteOn (2, 52, 0.8f) });
    const auto b = rig.play ({ juce::MidiMessage::noteOn (3, 64, 0.8f) });
    CHECK (a.size() == 1 && b.size() == 1);

    if (a.size() != 1 || b.size() != 1)
        return;

    CHECK_NEAR (rig.interpreter.getStringVibratoDepth (a[0].stringIndex), 0.0, 1.0e-9);
    CHECK_NEAR (rig.interpreter.getStringVibratoDepth (b[0].stringIndex), 64.0 / 127.0, 1.0e-9);

    rig.send ({ juce::MidiMessage::channelPressureChange (2, 127) });
    CHECK_NEAR (rig.interpreter.getStringVibratoDepth (a[0].stringIndex), 1.0, 1.0e-9);
    CHECK_NEAR (rig.interpreter.getStringVibratoDepth (b[0].stringIndex), 64.0 / 127.0, 1.0e-9);

    // The mod wheel is every string's, and the deeper of the two counts.
    rig.send ({ juce::MidiMessage::controllerEvent (1, 1, 100) });
    CHECK_NEAR (rig.interpreter.getStringVibratoDepth (a[0].stringIndex), 1.0, 1.0e-9);
    CHECK_NEAR (rig.interpreter.getStringVibratoDepth (b[0].stringIndex), 100.0 / 127.0, 1.0e-9);

    // The master channel's pressure is the zone's.
    rig.send ({ juce::MidiMessage::controllerEvent (1, 1, 0), juce::MidiMessage::channelPressureChange (1, 127) });
    CHECK_NEAR (rig.interpreter.getStringVibratoDepth (b[0].stringIndex), 1.0, 1.0e-9);
}

/*  Through the engine: only the pressed string's pitch moves, and only the bent one's. */
LUTHIER_TEST (MpeExpression, onlyThePressedStringWobbles)
{
    LuthierEngine engine;
    engine.prepare (kSr, kBlock);
    genericMpe().applyTo (engine.getMidiInterpreter());
    makeSteady (engine.getMidiInterpreter());

    juce::AudioBuffer<float> buffer (2, kBlock);
    std::array<double, 6> low {}, high {};
    low.fill (1.0e9);

    for (int b = 0; b < (int) (2.0 * kSr / kBlock); ++b)
    {
        juce::MidiBuffer midi;

        if (b == 0)
        {
            midi.addEvent (juce::MidiMessage::noteOn (2, 45, 0.8f), 0);
            midi.addEvent (juce::MidiMessage::noteOn (3, 64, 0.8f), 0);
            midi.addEvent (juce::MidiMessage::channelPressureChange (3, 127), 1);
        }

        engine.processBlock (buffer, midi);

        if (b > (int) (kSr / kBlock))
            for (int s = 0; s < 6; ++s)
            {
                const double hz = engine.getString (s).getTargetFrequency();
                low[(size_t) s] = juce::jmin (low[(size_t) s], hz);
                high[(size_t) s] = juce::jmax (high[(size_t) s], hz);
            }
    }

    const int pressed = engine.getMidiInterpreter().getLastStringForChannel (3);
    const int other = engine.getMidiInterpreter().getLastStringForChannel (2);
    CHECK (pressed >= 0 && other >= 0 && pressed != other);

    if (pressed < 0 || other < 0)
        return;

    CHECK_MSG (cents (high[(size_t) pressed], low[(size_t) pressed]) > 10.0, "the pressed string has no vibrato");
    CHECK_MSG (cents (high[(size_t) other], low[(size_t) other]) < 1.0,
               "the other string moved " + juce::String (cents (high[(size_t) other], low[(size_t) other]), 2) + " cents");
}
