/*  The tuning controls that follow the player between structural passes keep
    moving while a tab holds its own tuning. Stop has to land where they are now,
    not where they were when playback began: nothing pushes them again. */

#include "TestFramework.h"

#include "../PluginProcessor.h"
#include "../Practice/TabPlaybackTuningSession.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    struct Player
    {
        LuthierAudioProcessor processor;
        TabPlaybackTuningSession session { processor.getEngine() };
        juce::AudioBuffer<float> buffer;

        Player()
        {
            processor.prepareToPlay (kSr, kBlock);
            buffer.setSize (juce::jmax (2, processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels()), kBlock);
            block();
        }

        void set (const char* id, float plain)
        {
            auto* p = processor.getState().getParameter (id);
            p->setValueNotifyingHost (p->convertTo0to1 (plain));
            block();
        }

        void block()
        {
            juce::MidiBuffer midi;
            buffer.clear();
            processor.processBlock (buffer, midi);
        }

        bool startTab()
        {
            ScoreTrack track;
            track.numStrings = 6;
            track.tuning = { { 64, 59, 55, 50, 45, 38, 0, 0, 0, 0, 0, 0 } };
            return session.begin (track);
        }

        TuningEngine& tuning() { return processor.getEngine().getTuningEngine(); }
    };

    void checkSameTuning (luthier::tests::TestContext& ctx, Player& tab, Player& plain, const juce::String& what)
    {
        for (int s = 0; s < 6; ++s)
        {
            const auto a = tab.tuning().getStringTuning (s), b = plain.tuning().getStringTuning (s);
            const auto where = what + ", string " + juce::String (s) + ": ";
            CHECK_MSG (std::abs (a.openFrequencyHz - b.openFrequencyHz) < 1.0e-6,
                       where + juce::String (a.openFrequencyHz, 3) + " Hz instead of " + juce::String (b.openFrequencyHz, 3));
            CHECK_MSG (std::abs (a.intonationSlope - b.intonationSlope) < 1.0e-9,
                       where + "intonation " + juce::String (a.intonationSlope, 3) + " instead of " + juce::String (b.intonationSlope, 3));
            CHECK_MSG (std::abs (a.realismDetuneCents - b.realismDetuneCents) < 1.0e-9,
                       where + "detuned " + juce::String (a.realismDetuneCents, 3) + " instead of " + juce::String (b.realismDetuneCents, 3));
            CHECK_MSG (std::abs (a.driftCents - b.driftCents) < 1.0e-9,
                       where + "drifted " + juce::String (a.driftCents, 3) + " instead of " + juce::String (b.driftCents, 3));
        }
    }
}

//==============================================================================
/*  One knob moved while a tab plays, against the same knob with no tab. */
LUTHIER_TEST (TabPlaybackLiveTuning, stopLandsWhereTheKnobsAreNow)
{
    struct Move { const char* id; float during; };

    for (const auto& move : { Move { ParamIDs::concertA, 432.0f }, Move { ParamIDs::intonationErr, 1.2f },
                              Move { ParamIDs::realismDetune, 15.0f }, Move { ParamIDs::realismDetune, 0.0f } })
    {
        Player tab, plain;
        CHECK (tab.startTab());
        tab.set (move.id, move.during);
        tab.session.end();
        tab.block();
        plain.set (move.id, move.during);
        plain.block();
        checkSameTuning (ctx, tab, plain, juce::String (move.id) + " to " + juce::String (move.during, 1));
    }
}

/*  And back at its default afterwards, Concert A is the default again. */
LUTHIER_TEST (TabPlaybackLiveTuning, concertAComesBackAfterTheTab)
{
    Player tab, plain;
    CHECK (tab.startTab());
    tab.set (ParamIDs::concertA, 432.0f);
    tab.session.end();
    tab.set (ParamIDs::concertA, 440.0f);
    CHECK_NEAR (tab.tuning().getConcertA(), 440.0, 1.0e-6);
    checkSameTuning (ctx, tab, plain, "432 and back");
}

/*  Drift switched off under a tab: its last cents may not come back for good. */
LUTHIER_TEST (TabPlaybackLiveTuning, driftSwitchedOffStaysOff)
{
    Player tab;
    tab.set (ParamIDs::tuningDrift, 1.0f);
    tab.tuning().advanceDrift ((int) (kSr * 31.0));
    CHECK (std::abs (tab.tuning().getStringTuning (0).driftCents) > 0.01);

    CHECK (tab.startTab());
    tab.set (ParamIDs::tuningDrift, 0.0f);
    tab.session.end();
    tab.block();

    for (int s = 0; s < 6; ++s)
        CHECK_MSG (tab.tuning().getStringTuning (s).driftCents == 0.0,
                   "string " + juce::String (s) + " is left " + juce::String (tab.tuning().getStringTuning (s).driftCents, 3) + " cents out");
}

/*  With nothing moved, stop restores what was there, imperfections included. */
LUTHIER_TEST (TabPlaybackLiveTuning, anUntouchedKnobKeepsItsSavedValue)
{
    Player tab, plain;
    CHECK (std::abs (plain.tuning().getStringTuning (0).realismDetuneCents) > 0.01);
    CHECK (tab.startTab());
    CHECK (tab.tuning().getStringTuning (0).realismDetuneCents == 0.0);
    tab.block();
    tab.session.end();
    tab.block();
    checkSameTuning (ctx, tab, plain, "nothing moved");
}
