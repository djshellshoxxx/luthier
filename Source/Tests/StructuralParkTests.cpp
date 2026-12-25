/*  guitar-workshop.md 10: a structural change owns the engine for as long as it
    lasts - without waiting for an audio thread that cannot come, and without
    letting one in that was not running when it began. */

#include "TestFramework.h"

#include "../LuthierEngine.h"
#include "../PluginProcessor.h"

#include <thread>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    juce::MidiBuffer noteOn()
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 57, 0.9f), 0);
        return midi;
    }

    /** Renders on a thread of its own, as a host does, into buffers that start full. */
    std::vector<float> renderElsewhere (LuthierEngine& engine, int blocks, juce::MidiBuffer first)
    {
        std::vector<float> out;

        std::thread ([&]
        {
            juce::AudioBuffer<float> buffer (2, kBlock);

            for (int b = 0; b < blocks; ++b)
            {
                for (int ch = 0; ch < 2; ++ch)
                    juce::FloatVectorOperations::fill (buffer.getWritePointer (ch), 1.0f, kBlock);

                juce::MidiBuffer midi;
                if (b == 0) midi = first;
                engine.processBlock (buffer, midi);
                out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + kBlock);
            }
        }).join();

        return out;
    }

    float peakOf (const std::vector<float>& x, size_t from = 0)
    {
        float peak = 0.0f;
        for (size_t i = from; i < x.size(); ++i) peak = juce::jmax (peak, std::abs (x[i]));
        return peak;
    }
}

LUTHIER_TEST (StructuralPark, aChangeUnderTheEngineLockDoesNotWaitForAudio)
{
    // The bridge rebuilds while holding the lock the audio thread needs to
    // reach the engine, so that thread can never park for it.
    LuthierAudioProcessor processor;
    processor.prepareToPlay (kSr, kBlock);
    auto& engine = processor.getEngine();

    std::atomic<bool> stop { false };
    std::atomic<int> blocks { 0 };

    std::thread audio ([&]
    {
        juce::AudioBuffer<float> buffer (processor.getTotalNumOutputChannels(), kBlock);
        juce::MidiBuffer midi;

        while (! stop.load())
        {
            buffer.clear();
            midi.clear();
            processor.processBlock (buffer, midi);
            ++blocks;
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
    });

    for (auto type : { GuitarType::Telecaster, GuitarType::LesPaul, GuitarType::SevenString, GuitarType::Dreadnought })
    {
        const int from = blocks.load();
        while (blocks.load() < from + 20) std::this_thread::yield();

        auto* parameter = processor.getState().getParameter (ParamIDs::guitarType);
        parameter->setValueNotifyingHost (parameter->convertTo0to1 ((float) (int) type));

        const int before = engine.getStructuralWaitCount();
        processor.getParameterBridge().applyAllNow();
        const int waits = engine.getStructuralWaitCount() - before;

        CHECK (engine.getGuitarType() == type);
        CHECK_MSG (waits == 0, "guitar " + juce::String ((int) type) + " slept " + juce::String (waits)
                                 + " times on an audio thread it was holding out");
    }

    stop = true;
    audio.join();
}

LUTHIER_TEST (StructuralPark, aBlockThatStartsDuringAnIdleChangeIsSilentAndKeepsItsNote)
{
    LuthierEngine engine;
    engine.prepare (kSr, kBlock);
    std::vector<float> during;

    {
        const LuthierEngine::ScopedStructuralChange change (engine);
        during = renderElsewhere (engine, 40, noteOn());
    }

    CHECK_MSG (peakOf (during) == 0.0f, "an engine under rebuild was rendered: peak " + juce::String (peakOf (during), 4));

    const auto after = renderElsewhere (engine, 60, {});
    CHECK_MSG (peakOf (after) > 1.0e-3f, "the note played meanwhile never sounded");
}

LUTHIER_TEST (StructuralPark, audioThatStopsAndReturnsDuringAChangeIsStillKeptOut)
{
    // The host stopped a moment ago, so the change waits for a park that does
    // not come and then goes ahead; playback restarting inside it stays out.
    LuthierEngine engine;
    engine.prepare (kSr, kBlock);
    CHECK (peakOf (renderElsewhere (engine, 60, noteOn())) > 1.0e-3f);

    std::vector<float> during;

    {
        const LuthierEngine::ScopedStructuralChange change (engine);
        during = renderElsewhere (engine, 8, {});
    }

    CHECK_MSG (peakOf (during) == 0.0f, "an engine under rebuild was rendered: peak " + juce::String (peakOf (during), 4));

    // The ringing note comes back under the usual 5 ms fade, not at full level.
    const auto after = renderElsewhere (engine, 40, {});
    CHECK (peakOf (after, 480) > 1.0e-3f);
    CHECK_MSG (peakOf ({ after.begin(), after.begin() + 8 }) < peakOf (after, 480) * 0.02f, "the sound returned with a click");
}

LUTHIER_TEST (StructuralPark, anIdleChangeFadesBackInOnlyIfABlockWasKeptOut)
{
    auto render = [] (bool change, bool blockInside)
    {
        LuthierEngine engine;
        engine.prepare (kSr, kBlock);
        renderElsewhere (engine, 60, noteOn());
        juce::Thread::sleep (260);   // idle

        if (change)
        {
            const LuthierEngine::ScopedStructuralChange scope (engine);
            if (blockInside) renderElsewhere (engine, 1, {});
        }

        return renderElsewhere (engine, 20, {});
    };

    const auto untouched = render (false, false), nothingInside = render (true, false), kept = render (true, true);

    CHECK (peakOf (untouched) > 1.0e-3f);
    CHECK_MSG (untouched == nothingInside, "an idle change that changed nothing altered the next render");
    CHECK_MSG (peakOf ({ kept.begin(), kept.begin() + 8 }) < peakOf (kept, 480) * 0.02f, "the sound returned with a click");
}
