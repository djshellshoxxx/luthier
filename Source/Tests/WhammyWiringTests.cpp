/*  TODO_SPECS_AND_BUILD_PLAN.md S12: the whammy knob, the transpose lock and the
    pitch a note starts at while the bar is held. */

#include "TestFramework.h"

#include "../LuthierEngine.h"
#include "../PluginProcessor.h"
#include "../UI/AdvancedPanel.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 512;
    using Bridge = WhammyEngine::BridgeType;

    double centsBetween (double a, double b) { return 1200.0 * std::log2 (a / b); }

    struct Rig
    {
        LuthierAudioProcessor processor;
        juce::AudioBuffer<float> buffer;
        juce::MidiBuffer midi;

        explicit Rig (Bridge bridge, float down = 2.0f, float up = 1.0f)
        {
            processor.prepareToPlay (kSr, kBlock);
            buffer.setSize (juce::jmax (2, processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels()), kBlock);
            set (ParamIDs::bridgeType, (float) (int) bridge);
            set (ParamIDs::whammyDown, down);
            set (ParamIDs::whammyUp, up);
            run (1);
            processor.getParameterBridge().flushPendingStructuralChange();
            run (2);
        }

        void set (const juce::String& id, float plain)
        {
            auto* p = processor.getState().getParameter (id);
            p->setValueNotifyingHost (p->convertTo0to1 (plain));
        }

        /** The bar's controller, 0 (dive) to 127, with 64 a shade over centre. */
        void bar (int value) { midi.addEvent (juce::MidiMessage::controllerEvent (1, 2, value), 0); }

        void run (int blocks)
        {
            for (int b = 0; b < blocks; ++b)
            {
                buffer.clear();
                processor.processBlock (buffer, midi);
                midi.clear();
            }
        }

        LuthierEngine& engine() { return processor.getEngine(); }
        WhammyEngine& whammy()  { return engine().getWhammyEngine(); }
        double offset (int s)   { return whammy().getCentOffset (s); }

        /** What `semitones` of bridge travel are on string s; the slack strings move more. */
        static double travel (Bridge bridge, double semitones, int s)
        {
            return 100.0 * semitones * (bridge == Bridge::TransTrem ? 1.0 : 0.82 + 0.36 * s / 5.0);
        }
    };
}

//==============================================================================
LUTHIER_TEST (WhammyWiring, theKnobMovesTheBar)
{
    for (auto bridge : { Bridge::VintageTrem, Bridge::FloydRose, Bridge::TransTrem, Bridge::Bigsby })
    {
        Rig rig (bridge);

        for (const float position : { -1.0f, 0.0f, 1.0f, -0.5f })
        {
            rig.set (ParamIDs::whammyPos, position);
            rig.run (40);

            for (int s = 0; s < 6; ++s)
            {
                const double want = Rig::travel (bridge, position < 0.0f ? 2.0 * position : 1.0 * position, s);
                CHECK_MSG (std::abs (rig.offset (s) - want) < 1.0,
                           "bridge " + juce::String ((int) bridge) + ", knob " + juce::String (position, 1) + ", string " + juce::String (s)
                             + ": " + juce::String (rig.offset (s), 1) + " cents, want " + juce::String (want, 1));
            }
        }
    }
}

LUTHIER_TEST (WhammyWiring, aHardtailHasNoBar)
{
    Rig rig (Bridge::Fixed);
    rig.set (ParamIDs::whammyPos, -1.0f);
    rig.run (40);

    for (int s = 0; s < 6; ++s)
        CHECK (rig.offset (s) == 0.0);
}

/*  The knob is where the bar rests; a controller moves it from there. */
LUTHIER_TEST (WhammyWiring, theControllerMovesTheBarFromTheKnob)
{
    Rig rig (Bridge::FloydRose);
    rig.set (ParamIDs::whammyPos, 0.5f);
    rig.run (4);
    CHECK_NEAR (rig.whammy().getPosition(), 0.5, 1.0e-6);

    rig.set (ParamIDs::whammyPos, 0.8f);
    rig.bar (0);
    rig.run (4);
    CHECK_NEAR (rig.whammy().getPosition(), -0.2, 1.0e-6);

    rig.bar (127);
    rig.run (4);
    CHECK_NEAR (rig.whammy().getPosition(), 1.0, 1.0e-6);
}

LUTHIER_TEST (WhammyWiring, aSavedBarIsWhereItWasFromTheFirstBlock)
{
    juce::MemoryBlock state;

    {
        Rig rig (Bridge::FloydRose);
        rig.set (ParamIDs::whammyPos, -0.7f);
        rig.run (4);
        rig.processor.getStateInformation (state);
    }

    LuthierAudioProcessor reopened;
    reopened.setStateInformation (state.getData(), (int) state.getSize());
    reopened.prepareToPlay (kSr, kBlock);
    juce::AudioBuffer<float> buffer (juce::jmax (2, reopened.getTotalNumInputChannels(), reopened.getTotalNumOutputChannels()), kBlock);
    juce::MidiBuffer midi;
    buffer.clear();
    reopened.processBlock (buffer, midi);

    const auto& whammy = reopened.getEngine().getWhammyEngine();
    CHECK_NEAR (whammy.getPosition(), -0.7, 0.01);

    for (int s = 0; s < 6; ++s)
        CHECK_MSG (std::abs (whammy.getCentOffset (s) - Rig::travel (Bridge::FloydRose, -1.4, s)) < 2.0,
                   "string " + juce::String (s) + " glides in from " + juce::String (whammy.getCentOffset (s), 1) + " cents");
}

//==============================================================================
/*  spec/engine.md 8.3. The whole guitar moves by whole semitones, on the one
    bridge that has the detents, and the bar still works from there. */
LUTHIER_TEST (WhammyWiring, theTransposeLockTransposes)
{
    Rig rig (Bridge::TransTrem);
    rig.set (ParamIDs::transposeLock, 3.0f);
    rig.run (40);

    for (int s = 0; s < 6; ++s)
    {
        CHECK_NEAR (rig.offset (s), 300.0, 1.0e-6);
        CHECK_NEAR (rig.whammy().getBarCents (s), 0.0, 1.0e-6);
        CHECK_MSG (std::abs (centsBetween (rig.engine().getStringFrequency (s),
                                           rig.engine().getTuningEngine().computeFrequency (s, 0.0)) - 300.0) < 1.0,
                   "string " + juce::String (s) + " is not three semitones up");
    }

    rig.set (ParamIDs::whammyPos, -1.0f);
    rig.run (40);
    CHECK_NEAR (rig.offset (0), 100.0, 1.0);
    CHECK_NEAR (rig.whammy().getBarCents (0), -200.0, 1.0);

    rig.set (ParamIDs::whammyPos, 0.0f);
    rig.set (ParamIDs::transposeLock, 0.0f);
    rig.run (40);
    CHECK_NEAR (rig.offset (0), 0.0, 0.01);

    for (auto bridge : { Bridge::Fixed, Bridge::VintageTrem, Bridge::FloydRose, Bridge::Bigsby })
    {
        Rig other (bridge);
        other.set (ParamIDs::transposeLock, 3.0f);
        other.run (40);
        CHECK_MSG (other.offset (0) == 0.0 && other.offset (5) == 0.0, "bridge " + juce::String ((int) bridge) + " has no detents");
    }
}

//==============================================================================
/*  A note struck while the bar is down, a string set ringing by a hammer-on or a
    slide among them, sounds where the bar has it from its first sample. */
LUTHIER_TEST (WhammyWiring, aNoteStartsWhereTheBarHoldsIt)
{
    struct Case { const char* what; Technique technique; double slideFrom; };

    for (const auto& c : { Case { "a pluck", Technique::Pluck, -1.0 }, Case { "a hammer-on", Technique::HammerOn, -1.0 },
                           Case { "a slide", Technique::Slide, 5.0 } })
        for (const float knob : { -1.0f, 1.0f, 0.0f })
        {
            Rig rig (Bridge::VintageTrem);
            rig.set (ParamIDs::whammyPos, knob);
            rig.run (40);

            auto& engine = rig.engine();
            auto& tuning = engine.getTuningEngine();

            if (c.slideFrom >= 0.0 || c.technique == Technique::HammerOn)
            {
                NoteOnEvent first;
                first.stringIndex = 4;
                first.fretPosition = 5.0;
                first.midiNote = 50;
                first.velocity = 0.7;
                first.pitchHz = tuning.computeFrequency (4, 5.0);
                engine.triggerNoteNow (first);
                rig.run (6);
            }

            NoteOnEvent note;
            note.stringIndex = 4;
            note.fretPosition = 7.0;
            note.midiNote = 52;
            note.velocity = 0.7;
            note.technique = c.technique;
            note.pitchHz = tuning.computeFrequency (4, 7.0);
            note.slideFromFret = c.slideFrom;
            note.slideSeconds = c.slideFrom >= 0.0 ? 0.1 : 0.0;
            engine.triggerNoteNow (note);

            const double start = engine.getString (4).getTargetFrequency();
            const double now = engine.getString (4).getCurrentFrequency();
            const double from = tuning.computeFrequency (4, c.slideFrom >= 0.0 ? c.slideFrom : 7.0, rig.offset (4));
            rig.run (1);
            const auto what = juce::String (c.what) + " with the knob at " + juce::String (knob, 0) + ": ";
            CHECK_MSG (std::abs (centsBetween (start, engine.getString (4).getTargetFrequency())) < 2.0,
                       what + "moved by " + juce::String (centsBetween (engine.getString (4).getTargetFrequency(), start), 1) + " cents at the next block");
            CHECK_MSG (std::abs (centsBetween (now, from)) < 6.0, what + "began " + juce::String (centsBetween (now, from), 1) + " cents out");
        }
}

/*  The bar swept by the host from block to block. */
LUTHIER_TEST (WhammyWiring, automatingTheBarDoesNotClick)
{
    const auto steepest = [] (bool sweep)
    {
        Rig rig (Bridge::VintageTrem);
        rig.midi.addEvent (juce::MidiMessage::noteOn (1, 52, 0.8f), 0);
        rig.run (1);
        float previous = 0.0f, step = 0.0f;

        for (int b = 0; b < 200; ++b)
        {
            if (sweep)
                rig.set (ParamIDs::whammyPos, (float) std::sin (b * 0.15));

            rig.run (1);

            for (int i = 0; i < kBlock; ++i)
            {
                const float x = rig.buffer.getSample (0, i);
                if (b > 20)
                    step = juce::jmax (step, std::abs (x - previous));
                previous = x;
            }
        }

        return step;
    };

    const float still = steepest (false), swept = steepest (true);
    CHECK (still > 0.0f);
    CHECK_MSG (swept < 1.5f * still, "stepped by " + juce::String (swept, 4) + " against " + juce::String (still, 4) + " with the bar still");
}

//==============================================================================
/*  audit GI-7: a knob that can do nothing says so. */
LUTHIER_TEST (WhammyWiring, theBridgeDecidesWhichKnobsWork)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (kSr, kBlock);
    AdvancedPanel panel (processor);

    const std::function<LuthierKnob* (juce::Component&, const juce::String&)> find = [&] (juce::Component& c, const juce::String& id) -> LuthierKnob*
    {
        if (auto* knob = dynamic_cast<LuthierKnob*> (&c))
            if (knob->getParameterId() == id)
                return knob;

        for (auto* child : c.getChildren())
            if (auto* found = find (*child, id))
                return found;

        return nullptr;
    };

    struct Row { Bridge bridge; bool bar, springs, lock; };

    for (const auto& row : { Row { Bridge::Fixed, false, false, false }, Row { Bridge::VintageTrem, true, false, false },
                             Row { Bridge::FloydRose, true, true, false }, Row { Bridge::TransTrem, true, false, true } })
    {
        auto* p = processor.getState().getParameter (ParamIDs::bridgeType);
        p->setValueNotifyingHost (p->convertTo0to1 ((float) (int) row.bridge));

        for (const auto& [id, enabled] : { std::pair<const char*, bool> { ParamIDs::whammyPos, row.bar }, { ParamIDs::whammyDown, row.bar },
                                           { ParamIDs::whammyUp, row.bar }, { ParamIDs::whammySprings, row.springs },
                                           { ParamIDs::transposeLock, row.lock } })
        {
            auto* knob = find (panel, id);
            CHECK_MSG (knob != nullptr, juce::String (id) + " is not on the panel");
            if (knob != nullptr)
                CHECK_MSG (knob->isEnabled() == enabled, juce::String (id) + " with bridge " + juce::String ((int) row.bridge));
        }
    }
}
