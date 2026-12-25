/*  The 'main output' and 'pickup' envelope followers, through the processor
    (modulation-matrix.md 1.4).

    Every render here clears the host buffer first, which is what the standalone
    app and the Audio Unit wrapper hand the plugin. The followers used to measure
    that incoming buffer, so they read silence there and the sidechain wherever
    one was connected. */

#include "TestFramework.h"

#include "../PluginProcessor.h"

#include <thread>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    using Source = ModEnvelopeFollower::Source;

    struct FollowerRig
    {
        FollowerRig (bool sidechain, bool aux)
        {
            auto layout = processor.getBusesLayout();

            if (sidechain)
                layout.inputBuses.getReference (0) = juce::AudioChannelSet::stereo();

            if (aux)
                for (int bus = 1; bus <= kNumAuxBuses; ++bus)
                    layout.outputBuses.getReference (bus) = juce::AudioChannelSet::stereo();

            layoutAccepted = processor.setBusesLayout (layout);
            processor.prepareToPlay (kSr, kBlock);

            for (int i = 0; i < 2; ++i)
            {
                auto& follower = processor.getModMatrix().getFollower (i);
                follower.setAttackMs (0.1);
                follower.setReleaseMs (1.0);
            }
        }

        void setSource (int follower, Source source) { processor.getModMatrix().getFollower (follower).setSource (source); }
        double value (int follower) { return processor.getModMatrix().getSourceValue (ModSourceSlots::followerBase + follower); }

        /** One block; returns the main output's peak. */
        float render (juce::MidiBuffer midi = {}, float sidechainNoise = 0.0f, int numSamples = kBlock)
        {
            juce::AudioBuffer<float> buffer (juce::jmax (processor.getTotalNumInputChannels(),
                                                         processor.getTotalNumOutputChannels()), numSamples);
            buffer.clear();

            if (sidechainNoise > 0.0f)
            {
                auto in = processor.getBusBuffer (buffer, true, 0);

                for (int ch = 0; ch < in.getNumChannels(); ++ch)
                    for (int i = 0; i < numSamples; ++i)
                        in.setSample (ch, i, sidechainNoise * (rng.nextFloat() * 2.0f - 1.0f));
            }

            processor.processBlock (buffer, midi);
            auto main = processor.getBusBuffer (buffer, false, 0);
            return numSamples > 0 ? main.getMagnitude (0, numSamples) : 0.0f;
        }

        static juce::MidiBuffer chord (bool on)
        {
            juce::MidiBuffer midi;

            for (const int note : { 40, 47, 52, 56 })
                midi.addEvent (on ? juce::MidiMessage::noteOn (1, note, (juce::uint8) 115)
                                  : juce::MidiMessage::noteOff (1, note), 0);

            return midi;
        }

        /** Holds a chord until the main output is well up, or gives up. */
        float playUntilLoud()
        {
            float peak = render (chord (true));

            for (int i = 0; i < 100 && peak < 0.05f; ++i)
                peak = render();

            return peak;
        }

        LuthierAudioProcessor processor;
        juce::Random rng { 0x5e1f };
        bool layoutAccepted = false;
    };
}

//==============================================================================
LUTHIER_TEST (FollowerSources, mainOutputFollowsWhatLuthierPlays)
{
    FollowerRig rig (false, false);
    CHECK (rig.layoutAccepted);

    float previous = rig.playUntilLoud();
    CHECK_MSG (previous > 0.05f, "the chord never sounded: " + juce::String (previous));

    // One block of lag: this block's follower has seen the last one's output.
    const float next = rig.render();
    CHECK_NEAR (rig.value (0), previous, 0.1 * previous);
    previous = next;

    // A callback with no samples (a parameter flush) says nothing about the level.
    rig.render ({}, 0.0f, 0);
    rig.render();
    CHECK_NEAR (rig.value (0), previous, 0.1 * previous);

    rig.render (FollowerRig::chord (false));

    for (int i = 0; i < 800; ++i)
        rig.render();

    CHECK_MSG (rig.value (0) < 0.02, "still at " + juce::String (rig.value (0), 4) + " long after the note-off");

    // Nothing carries over a stop: the first block after it starts from silence.
    rig.playUntilLoud();
    rig.processor.releaseResources();
    rig.processor.prepareToPlay (kSr, kBlock);
    rig.render();
    CHECK_MSG (rig.value (0) < 0.01, "the follower restarted at " + juce::String (rig.value (0), 4));
}

LUTHIER_TEST (FollowerSources, mainOutputIgnoresTheSidechain)
{
    FollowerRig rig (true, false);
    CHECK (rig.layoutAccepted && rig.processor.hasSidechainInput());

    rig.setSource (0, Source::mainOutput);
    rig.setSource (1, Source::sidechain);

    for (int i = 0; i < 20; ++i)
        rig.render ({}, 0.8f);

    CHECK_MSG (rig.value (1) > 0.5, "the sidechain follower read " + juce::String (rig.value (1), 4));
    CHECK_MSG (rig.value (0) < 0.01, "a silent Luthier's main-output follower read " + juce::String (rig.value (0), 4)
                                       + " from the sidechain");

    rig.setSource (0, Source::pickup);
    rig.render ({}, 0.8f);
    CHECK_MSG (rig.value (0) < 0.01, "a silent Luthier's pickup follower read " + juce::String (rig.value (0), 4)
                                       + " from the sidechain");
}

/*  The kill switch cuts the main output only, so it separates the two sources. */
LUTHIER_TEST (FollowerSources, pickupReadsTheDiWhenItIsRenderedAndTheMainOutputOtherwise)
{
    {
        FollowerRig rig (false, true);
        CHECK (rig.layoutAccepted);
        rig.setSource (0, Source::mainOutput);
        rig.setSource (1, Source::pickup);
        CHECK (rig.playUntilLoud() > 0.05f);

        rig.processor.getKillSwitch().setActive (true);

        for (int i = 0; i < 20; ++i)
            rig.render();

        const double di = rig.value (1);
        CHECK_MSG (rig.value (0) < 0.001, "killed main output: " + juce::String (rig.value (0), 5));
        CHECK_MSG (di > 0.005, "the DI still sounds, but its follower read " + juce::String (di, 5));

        // A block that could not have the engine rendered no DI: the level holds
        // rather than dropping to the (killed) main output.
        juce::WaitableEvent ready, release;
        std::thread edit ([&]
        {
            const juce::ScopedLock ownership (rig.processor.getParameterBridge().getEngineLock());
            ready.signal();
            release.wait (5000);
        });

        CHECK (ready.wait (2000));
        rig.render();
        release.signal();
        edit.join();
        rig.render();
        CHECK_MSG (rig.value (1) > 0.5 * di, "one busy block dropped the pickup follower from "
                                               + juce::String (di, 5) + " to " + juce::String (rig.value (1), 5));
    }

    FollowerRig stereo (false, false);
    stereo.setSource (0, Source::pickup);
    const float previous = stereo.playUntilLoud();
    stereo.render();
    CHECK_NEAR (stereo.value (0), previous, 0.1 * previous);
}
