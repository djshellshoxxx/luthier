/*  An audition borrows the guitar while the rest of the plugin carries on: the
    host automates the type under it, prepares the plugin again, plays a guitar
    that is not in its own tuning. None of that may be left holding the candidate
    once the audition is over. GuitarOverlayTests has the audition itself. */

#include "TestFramework.h"

#include "../LuthierEngine.h"
#include "../Model/Workshop/PartAcoustics.h"
#include "../PluginProcessor.h"

#include <atomic>
#include <chrono>
#include <optional>
#include <thread>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    struct Rig
    {
        LuthierAudioProcessor processor;
        juce::AudioBuffer<float> buffer;

        explicit Rig (GuitarType type)
        {
            processor.prepareToPlay (kSr, kBlock);
            buffer.setSize (juce::jmax (2, processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels()), kBlock);
            set (ParamIDs::guitarType, (float) (int) type);
            settle();
        }

        void set (const juce::String& id, float plain)
        {
            auto* p = processor.getState().getParameter (id);
            p->setValueNotifyingHost (p->convertTo0to1 (plain));
        }

        float get (const juce::String& id) { return processor.getState().getRawParameterValue (id)->load(); }

        void blocks (int count)
        {
            for (int b = 0; b < count; ++b)
            {
                juce::MidiBuffer midi;
                buffer.clear();
                processor.processBlock (buffer, midi);
            }
        }

        /** The change reaches the audio thread, the message thread does its part, the audio thread takes it. */
        void settle()
        {
            blocks (1);
            processor.getParameterBridge().flushPendingStructuralChange();
            blocks (2);
        }

        PartPtr pickup (const juce::String& family)
        {
            for (const auto& p : processor.getPartLibrary().getParts (PartType::pickup))
                if (p->text ("family") == family)
                    return p;
            return nullptr;
        }

        LuthierEngine& engine() { return processor.getEngine(); }
        WorkshopBench& bench()  { return processor.getBench(); }
        const PickupSpec& bridgePickup() { return engine().getPickupEngine().getPickupSpec (0); }
        const BodyConfig& body()         { return engine().getBodyEngine().getBodyConfig(); }
    };

    /** Runs `body` on this thread while another one renders. */
    template <typename Body>
    void whileRendering (LuthierAudioProcessor& processor, Body body)
    {
        std::atomic<bool> stop { false };
        std::atomic<int> done { 0 };

        std::thread audio ([&]
        {
            juce::AudioBuffer<float> buffer (juce::jmax (2, processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels()), kBlock);

            while (! stop.load())
            {
                juce::MidiBuffer midi;
                buffer.clear();
                processor.processBlock (buffer, midi);
                ++done;
                std::this_thread::sleep_for (std::chrono::microseconds (300));
            }
        });

        while (done.load() < 4)
            std::this_thread::yield();

        body();
        stop.store (true);
        audio.join();
    }
}

//==============================================================================
/*  The type goes to one with no parts guitar under an audition, by the host's
    automation or a program change. The candidate goes with the guitar it was
    tried on, at once, and the controls it spoke for work again. */
LUTHIER_TEST (AuditionOverlay, aTypeWithoutPartsTakesTheCandidateWithIt)
{
    for (bool wholeLoad : { false, true })
    {
        const juce::String how = wholeLoad ? "a load: " : "automation: ";
        Rig rig (GuitarType::LesPaul);
        const auto candidate = rig.pickup ("p90");
        CHECK (candidate != nullptr);
        if (candidate == nullptr)
            return;

        rig.bench().beginAudition (GuitarSlot::pickupBridge, candidate);
        rig.blocks (1);
        CHECK (rig.bridgePickup().type == PickupType::P90);

        rig.set (ParamIDs::guitarType, (float) (int) GuitarType::Custom);

        if (wholeLoad)
        {
            rig.processor.getParameterBridge().applyAllNow();
        }
        else
        {
            rig.blocks (1);
            rig.processor.getParameterBridge().flushPendingStructuralChange();
        }

        CHECK (! rig.processor.hasPartsGuitar());
        CHECK_MSG ((int) rig.bridgePickup().type == (int) rig.get (ParamIDs::pickupType (0)),
                   how + "the candidate's pickup was put on the new guitar");

        rig.blocks (2);
        CHECK_MSG (! rig.processor.getParameterBridge().isStructuralChangePending(), how + "one pass was not enough");

        rig.bench().endAudition();
        rig.blocks (1);

        rig.set (ParamIDs::pickupType (0), (float) (int) PickupType::Humbucker);
        rig.set (ParamIDs::pickupMagnet (0), (float) (int) MagnetType::Ceramic);
        rig.set (ParamIDs::bodyWidth, 1.25f);
        rig.set (ParamIDs::circuitVolumePot, 300.0e3f);
        rig.settle();
        rig.settle();

        CHECK_MSG (rig.bridgePickup().type == PickupType::Humbucker, how + "the pickup type is dead");
        CHECK_MSG (rig.bridgePickup().magnet == MagnetType::Ceramic, how + "the magnet is dead");
        CHECK_MSG (std::abs (rig.body().scaleWidth - 1.25) < 1.0e-6, how + "the body width is dead");
        CHECK_NEAR (rig.engine().getLiveCircuitComponents().volumePot, rig.get (ParamIDs::circuitVolumePot), 1.0);
    }
}

/*  A prepare builds the committed guitar, so it may not lay the candidate's
    values over it. */
LUTHIER_TEST (AuditionOverlay, aPrepareUnderAnAuditionBuildsOneGuitar)
{
    Rig rig (GuitarType::LesPaul);
    const auto candidate = rig.pickup ("p90");
    CHECK (candidate != nullptr);
    if (candidate == nullptr)
        return;

    const auto committed = rig.bridgePickup();
    rig.bench().beginAudition (GuitarSlot::pickupBridge, candidate);
    CHECK (rig.bridgePickup().type != committed.type);

    rig.processor.prepareToPlay (kSr, kBlock);
    rig.blocks (2);

    const auto& part = rig.engine().getPartsPickup (0);
    CHECK_MSG (rig.bridgePickup().type == part.type, "the committed guitar's pickup became the candidate's type");
    CHECK_NEAR (rig.bridgePickup().inductanceHenries, part.inductanceHenries, 1.0e-12);

    rig.bench().endAudition();
    rig.blocks (2);
    CHECK (rig.bridgePickup().type == committed.type);
    CHECK_NEAR (rig.bridgePickup().inductanceHenries, committed.inductanceHenries, 1.0e-12);
}

//==============================================================================
/*  tuning-stability.md 2.3, 2.4: only a string that is really retuned pulls on
    the others. Building a guitar passes through its own tuning on the way back to
    the player's, and nobody touched a tuner. */
LUTHIER_TEST (AuditionOverlay, tryingAPartIsNotARetune)
{
    Rig rig (GuitarType::Stratocaster);
    auto& model = rig.engine().getStabilityModel();

    rig.set (ParamIDs::stabilityAmount, 1.0f);
    rig.set (ParamIDs::stabilityAutoRetune, 0.0f);
    rig.set (ParamIDs::bridgeType, (float) (int) WhammyEngine::BridgeType::VintageTrem);
    rig.settle();
    rig.set (ParamIDs::tuningPreset, (float) (int) TuningPreset::DropD);
    rig.settle();
    rig.blocks (4);

    // The player's own retune is one, and the five other strings hear it.
    CHECK_MSG (std::abs (model.getTotalCents (0)) > 1.0, "the bridge did not feel Drop D: " + juce::String (model.getTotalCents (0), 2));

    // On a floating bridge one pass leaves a residual; pressing again converges (3).
    for (int pass = 0; pass < 12; ++pass)
    {
        model.requestRetuneAll();
        rig.blocks (2);
    }

    const auto check = [&] (const juce::String& after)
    {
        for (int s = 0; s < 6; ++s)
        {
            CHECK_MSG (std::abs (model.getTotalCents (s)) < 0.01,
                       after + " left string " + juce::String (s) + " at " + juce::String (model.getTotalCents (s), 2) + " cents");
            CHECK_MSG (model.getCreepTarget (s) == 0.0, after + " left string " + juce::String (s) + " creeping");
            CHECK_MSG (! model.isBacklashArmed (s), after + " loaded the tuner of string " + juce::String (s));
        }
    };

    check ("the retune");

    const auto candidate = rig.pickup ("p90");
    CHECK (candidate != nullptr);
    rig.bench().beginAudition (GuitarSlot::pickupBridge, candidate);
    rig.blocks (4);
    check ("an audition's start");
    rig.bench().endAudition();
    rig.blocks (4);
    check ("an audition");

    // With no audio thread to take a live swap, a fit rebuilds the guitar.
    auto guitar = rig.processor.getCurrentGuitar();
    guitar.parts[(size_t) GuitarSlot::pickupBridge] = candidate;
    rig.processor.applyEditedGuitar (guitar);
    rig.settle();
    check ("a fit");
    CHECK (rig.engine().getTuningEngine().getTuningPreset() == TuningPreset::DropD);

    // And a real one after all that still is.
    rig.set (ParamIDs::tuningPreset, (float) (int) TuningPreset::Standard);
    rig.settle();
    rig.blocks (4);
    CHECK_MSG (std::abs (model.getTotalCents (0)) > 1.0, "a real retune is no longer heard");
}

//==============================================================================
/*  A live swap stages the body the knobs will hold: a 16 mm cap clamps to the
    Top Thickness range and a guitar without a top has the stock one. Staged raw,
    any swap played another body until the message thread's next tick. */
LUTHIER_TEST (AuditionOverlay, aLiveSwapStagesTheBodyThatStays)
{
    for (auto type : { GuitarType::LesPaul, GuitarType::Stratocaster })
    {
        Rig rig (type);
        const double played = rig.body().topThicknessMm;
        const int before = rig.engine().getLivePartSwapCount();
        auto guitar = rig.processor.getCurrentGuitar();

        for (const auto& p : rig.processor.getPartLibrary().getParts (PartType::pickup))
            if (p->name != guitar.get (GuitarSlot::pickupBridge)->name && p->text ("family") == guitar.get (GuitarSlot::pickupBridge)->text ("family"))
                { guitar.parts[(size_t) GuitarSlot::pickupBridge] = p; break; }

        whileRendering (rig.processor, [&] { rig.processor.applyEditedGuitar (guitar); });

        CHECK_MSG (rig.engine().getLivePartSwapCount() == before + 1, "the swap was not taken live");
        CHECK_NEAR (rig.body().topThicknessMm, played, 1.0e-6);
        CHECK_NEAR (rig.get (ParamIDs::bodyTopThick), played, 1.0e-6);
    }
}

//==============================================================================
/*  ui-wiring 6.3, with an audio thread to fade: the park, the engine lock and the
    30 ms return, held against the same playing with no audition. */
LUTHIER_TEST (AuditionOverlay, anAuditionFadesBothWaysUnderARunningAudioThread)
{
    constexpr int kStrikeEvery = 150, kLength = 2 * kStrikeEvery;
    struct Take { std::vector<float> out; int begun = 0, returned = 0, fade = 0; };

    const auto play = [&ctx] (bool audition)
    {
        Take take;
        LuthierAudioProcessor processor;
        processor.prepareToPlay (kSr, kBlock);
        take.out.reserve ((size_t) (kLength * kBlock));
        std::atomic<int> done { 0 };

        std::thread audio ([&]
        {
            juce::AudioBuffer<float> buffer (juce::jmax (2, processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels()), kBlock);

            for (int block = 0; block < kLength; ++block)
            {
                juce::MidiBuffer midi;

                if (block % kStrikeEvery == 0)
                    for (int note : { 45, 52, 57 })
                        midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.9f), 0);

                buffer.clear();
                processor.processBlock (buffer, midi);
                take.out.insert (take.out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + kBlock);
                done.store (block + 1);
                std::this_thread::sleep_for (std::chrono::microseconds (500));
            }
        });

        const auto waitFor = [&done] (int block) { while (done.load() < block) std::this_thread::sleep_for (std::chrono::milliseconds (1)); };

        if (audition)
        {
            const auto current = processor.getCurrentGuitar().get (GuitarSlot::pickupBridge);
            PartPtr candidate;

            for (const auto& p : processor.getPartLibrary().getParts (PartType::pickup))
                if (current == nullptr || p->name != current->name)
                    { candidate = p; break; }

            CHECK (candidate != nullptr);
            waitFor (50);
            take.begun = done.load();
            processor.getBench().beginAudition (GuitarSlot::pickupBridge, candidate);
            waitFor (200);
            take.returned = done.load();
            processor.getBench().endAudition();
        }

        audio.join();
        take.fade = processor.getEngine().getLastSwapFadeInSamples();
        return take;
    };

    const auto plain = play (false), tried = play (true);
    CHECK (plain.out.size() == tried.out.size());
    CHECK_MSG (tried.returned < kLength - 20, "the machine was too slow for the audition to end inside the take");
    CHECK_MSG (std::abs (tried.fade - 1440) <= 64, "the return faded in over " + juce::String (tried.fade) + " samples");

    const auto steepest = [] (const std::vector<float>& x, int fromBlock, int toBlock)
    {
        std::pair<float, size_t> s { 0.0f, 0 };
        for (size_t i = juce::jmax ((size_t) 1, (size_t) (fromBlock * kBlock)); i < juce::jmin (x.size(), (size_t) (toBlock * kBlock)); ++i)
            s = juce::jmax (s, std::make_pair (std::abs (x[i] - x[i - 1]), i));
        return s;
    };

    // Under the audition, across the strike inside it, and past its end.
    for (auto range : { std::make_pair (40, 150), std::make_pair (150, 190), std::make_pair (190, 300) })
    {
        const auto was = steepest (plain.out, range.first, range.second), is = steepest (tried.out, range.first, range.second);
        CHECK_MSG (is.first <= was.first * 1.1f, "blocks " + juce::String (range.first) + " to " + juce::String (range.second)
                                                   + ": stepped by " + juce::String (is.first, 4) + " at sample " + juce::String ((int) is.second)
                                                   + " against the guitar's own " + juce::String (was.first, 4));
    }
}
