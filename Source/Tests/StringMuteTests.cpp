/*  Engine spec 5.6, preset format `muted`: a string the player mutes stays muted. It was
    one damping command, which the next note on the string undid while the fretboard and
    the Strings column still showed the mute, and presets always said "not muted". */

#include "TestFramework.h"

#include "../LuthierEngine.h"
#include "../PluginProcessor.h"
#include "../UI/FretboardComponent.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;
    constexpr int kNote = 45;

    /** Plays A2 for `seconds` and returns the string it went to and that string's level then. */
    std::pair<int, double> play (LuthierEngine& engine, double seconds)
    {
        juce::AudioBuffer<float> buffer (2, kBlock);
        int string = -1;

        for (int b = 0; b < (int) (seconds * kSr / kBlock); ++b)
        {
            juce::MidiBuffer midi;

            if (b == 0)
                midi.addEvent (juce::MidiMessage::noteOn (1, kNote, 0.8f), 0);

            engine.processBlock (buffer, midi);

            for (int s = 0; string < 0 && s < engine.getNumStrings(); ++s)
                if (engine.getStringMidiNote (s) == kNote)
                    string = s;
        }

        const double level = string < 0 ? 0.0 : engine.getString (string).getLevel();
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, kNote), 0);
        engine.processBlock (buffer, off);
        juce::MidiBuffer none;

        for (int b = 0; b < (int) (1.0 * kSr / kBlock); ++b)
            engine.processBlock (buffer, none);

        return { string, level };
    }
}

LUTHIER_TEST (StringMute, holdsThroughNotesPanicResetAndPrepare)
{
    LuthierEngine engine;
    engine.prepare (kSr, kBlock);
    const auto open = play (engine, 0.8);
    CHECK (open.first >= 0 && open.second > 0.0);

    if (open.first < 0)
        return;

    const int s = open.first;
    engine.setStringUserMuted (s, true);

    const auto isDead = [&] (const char* when)
    {
        const auto now = play (engine, 0.8);
        CHECK_MSG (now.first == s, juce::String (when) + ": the note moved to string " + juce::String (now.first));
        CHECK_MSG (now.second < 0.03 * open.second,
                   juce::String (when) + ": rings at " + juce::String (20.0 * std::log10 (now.second / open.second + 1.0e-12), 1) + " dB of the open string");
    };

    isDead ("muted");
    isDead ("the second note");
    engine.panic();
    isDead ("after a panic");
    engine.reset();
    isDead ("after a reset");
    engine.prepare (kSr, kBlock);
    isDead ("after a prepare");

    engine.setStringUserMuted (s, false);
    const auto again = play (engine, 0.8);
    CHECK_MSG (again.first == s && again.second > 0.5 * open.second, "let go, the string does not ring again");
}

/*  Let go without a note in between: free again, not left under the one-shot choke. */
LUTHIER_TEST (StringMute, lettingGoFreesTheString)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (kSr, kBlock);
    juce::AudioBuffer<float> buffer (processor.getTotalNumOutputChannels(), kBlock);
    juce::MidiBuffer midi;
    auto& string = processor.getEngine().getString (2);
    const auto block = [&] { buffer.clear(); processor.processBlock (buffer, midi); };

    block();
    processor.setStringMuted (2, true);
    block();
    CHECK (string.getDampingInForce() == StringEngine::Damping::Choked);
    CHECK (string.getCouplingReceptivity() < 0.2);

    processor.setStringMuted (2, false);
    block();
    CHECK (string.getDampingInForce() == StringEngine::Damping::Open);
    CHECK_NEAR (string.getCouplingReceptivity(), 1.0, 1.0e-9);

    // Both between two blocks.
    processor.setStringMuted (2, true);
    processor.setStringMuted (2, false);
    block();
    CHECK (string.getDampingInForce() == StringEngine::Damping::Open);

    // A firmer damping than the mute is not loosened by it.
    processor.setStringMuted (2, true);
    block();
    string.setDamping (StringEngine::Damping::Chuck, 1.0);
    CHECK (string.getDampingInForce() == StringEngine::Damping::Chuck);
    string.setDamping (StringEngine::Damping::Open, 1.0);
    CHECK (string.getDampingInForce() == StringEngine::Damping::Choked);
}

LUTHIER_TEST (StringMute, isSavedLoadedAndReset)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (kSr, kBlock);
    processor.setStringMuted (1, true);
    processor.setStringMuted (4, true);

    juce::MemoryBlock saved;
    processor.getStateInformation (saved);

    {
        // Before any audio runs, as a host restores.
        LuthierAudioProcessor restored;
        FretboardComponent board (restored);
        restored.setStringMuted (0, true);
        restored.setStateInformation (saved.getData(), (int) saved.getSize());

        for (int s = 0; s < 6; ++s)
        {
            CHECK_MSG (restored.isStringMuted (s) == (s == 1 || s == 4), "string " + juce::String (s));
            CHECK (board.isStringMuted (s) == restored.isStringMuted (s));
        }

        restored.prepareToPlay (kSr, kBlock);
        juce::AudioBuffer<float> buffer (restored.getTotalNumOutputChannels(), kBlock);
        juce::MidiBuffer midi;
        buffer.clear();
        restored.processBlock (buffer, midi);
        CHECK (restored.getEngine().getString (4).getDampingInForce() == StringEngine::Damping::Choked);
        CHECK (restored.getEngine().getString (3).getDampingInForce() != StringEngine::Damping::Choked);
    }

    // A factory preset has no strings block: nothing is muted.
    processor.getPresetManager().refresh();
    CHECK_MSG (processor.getPresetManager().loadPreset (0), processor.getPresetManager().getLastLoadError());

    for (int s = 0; s < 6; ++s)
        CHECK (! processor.isStringMuted (s));

    processor.setStringMuted (3, true);
    processor.resetEverything();
    CHECK (! processor.isStringMuted (3));
}
