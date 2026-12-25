/*  CC 75 to 79 (docs/PLAYING_TECHNIQUES.md) move settings that are parameters too. The
    parameter is pushed on every block, so a controller's value lasted until the next one,
    and CC 78's never reached the strings. Whichever moved last holds. */

#include "TestFramework.h"

#include "../PluginProcessor.h"

#include <functional>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    void render (LuthierAudioProcessor& p, int blocks, std::initializer_list<juce::MidiMessage> messages = {})
    {
        juce::AudioBuffer<float> buffer (p.getTotalNumOutputChannels(), kBlock);

        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;

            if (b == 0)
                for (const auto& m : messages)
                    midi.addEvent (m, 0);

            buffer.clear();
            p.processBlock (buffer, midi);
        }
    }

    struct Case
    {
        const char* name;
        int cc;
        const char* parameter;
        float moved;          ///< where the parameter goes to take the setting back, real units
        std::function<double (LuthierEngine&)> read;
    };
}

LUTHIER_TEST (SharedSetting, theLastToMoveHolds)
{
    const Case cases[] = {
        { "slide guitar",    75, ParamIDs::slideGuitar,      1.0f,   [] (LuthierEngine& e) { return e.getTechniqueEngine().isSlideGuitarMode() ? 1.0 : 0.0; } },
        { "strum speed",     76, ParamIDs::strumCrossingSps, 160.0f, [] (LuthierEngine& e) { return e.getMidiInterpreter().getStrumSpeedMs(); } },
        { "strum direction", 77, ParamIDs::strumDir,         1.0f,   [] (LuthierEngine& e) { return (double) e.getMidiInterpreter().getStrumDirection(); } },
        { "vibrato rate",    78, ParamIDs::vibratoRate,      7.0f,   [] (LuthierEngine& e) { return e.getMidiInterpreter().getVibratoRate(); } },
        { "humanise",        79, ParamIDs::macroHumanize,    0.7f,   [] (LuthierEngine& e) { return e.getMidiInterpreter().getHumanisation().amount; } },
    };

    for (const auto& c : cases)
    {
        const juce::String name (c.name);
        LuthierAudioProcessor processor;
        processor.prepareToPlay (kSr, kBlock);
        render (processor, 2);
        auto& engine = processor.getEngine();
        const double before = c.read (engine);

        render (processor, 1, { juce::MidiMessage::controllerEvent (1, c.cc, 127) });
        const double sent = c.read (engine);
        CHECK_MSG (std::abs (sent - before) > 1.0e-6, name + ": the controller did nothing");
        render (processor, 3);
        CHECK_MSG (std::abs (c.read (engine) - sent) < 1.0e-9, name + ": the controller's value was gone after three blocks");

        // The knob moves: it takes over, and stays.
        auto* parameter = processor.getState().getParameter (c.parameter);
        CHECK (parameter != nullptr);

        if (parameter == nullptr)
            continue;

        parameter->setValueNotifyingHost (parameter->convertTo0to1 (c.moved));
        render (processor, 3);
        LuthierAudioProcessor fresh;
        fresh.getState().getParameter (c.parameter)->setValueNotifyingHost (parameter->getValue());
        fresh.prepareToPlay (kSr, kBlock);
        render (fresh, 3);
        const double knob = c.read (fresh.getEngine());
        CHECK_MSG (std::abs (c.read (engine) - knob) < 1.0e-6,
                   name + ": the knob did not take over, " + juce::String (c.read (engine), 4) + " for " + juce::String (knob, 4));

        // A reset forgets the controller.
        render (processor, 1, { juce::MidiMessage::controllerEvent (1, c.cc, 40) });
        CHECK_MSG (std::abs (c.read (engine) - knob) > 1.0e-6, name + ": the controller did not take it back");
        engine.getMidiInterpreter().reset();
        engine.getTechniqueEngine().reset();
        render (processor, 1);
        CHECK_MSG (std::abs (c.read (engine) - knob) < 1.0e-6, name + ": a reset left the controller's value");

        render (processor, 1, { juce::MidiMessage::controllerEvent (1, c.cc, 40) });
        processor.resetEverything();
        render (processor, 2);
        CHECK_MSG (std::abs (c.read (engine) - before) < 1.0e-6, name + ": Reset left the controller's value");
    }
}

/*  CC 75 and a note in one block: the note is played with the bar. */
LUTHIER_TEST (SharedSetting, cc75PutsTheBarUnderTheNextNote)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (kSr, kBlock);
    render (processor, 2);
    auto& engine = processor.getEngine();
    const auto barred = [&engine]
    {
        int n = 0;

        for (int s = 0; s < engine.getNumStrings(); ++s)
            n += engine.getSlideEngine().isUnderBar (s) ? 1 : 0;

        return n;
    };

    render (processor, 4, { juce::MidiMessage::noteOn (1, 57, 0.8f) });
    CHECK (barred() == 0);
    render (processor, 40, { juce::MidiMessage::noteOff (1, 57) });

    render (processor, 4, { juce::MidiMessage::controllerEvent (1, 75, 127), juce::MidiMessage::noteOn (1, 57, 0.8f) });
    CHECK_MSG (barred() > 0, "the note after CC 75 was fretted");
    render (processor, 40, { juce::MidiMessage::noteOff (1, 57) });

    render (processor, 4, { juce::MidiMessage::controllerEvent (1, 75, 0), juce::MidiMessage::noteOn (1, 57, 0.8f) });
    CHECK_MSG (! engine.getSlideEngine().isEnabled(), "the bar did not come off");
}
