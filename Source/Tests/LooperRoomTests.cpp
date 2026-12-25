/*  practice-tools.md 2: a loop is 1 to 240 seconds long, and what was recorded stays
    until the player clears it. */

#include "TestFramework.h"

#include "../PluginProcessor.h"
#include "../Practice/Looper.h"
#include "../Practice/PracticeRoutineSetup.h"

#include <juce_events/juce_events.h>

#include <atomic>
#include <thread>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;

    /** Runs `seconds` of a 100 Hz sine through the looper and returns the peak of the
        last cycle out. Every whole tenth of a second starts the sine again, so layers
        and loops line up. */
    float feed (Looper& looper, double seconds, float level)
    {
        juce::AudioBuffer<float> block (2, 480);
        float last = 0.0f;

        for (int done = 0; done < (int) std::round (seconds * looper.getSampleRate()); done += block.getNumSamples())
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < block.getNumSamples(); ++i)
                    block.setSample (ch, i, level * (float) std::sin (juce::MathConstants<double>::twoPi * i / 480.0));

            looper.processBlock (block, block.getNumSamples());
            last = block.getMagnitude (0, 0, block.getNumSamples());
        }

        return last;
    }

    int layersWithMemory (const Looper& looper)
    {
        int n = 0;

        for (int i = 0; i < Looper::kMaxLayers; ++i)
            n += looper.getLayer (i).hasStorage() ? 1 : 0;

        return n;
    }

    void setDefaultLength (Looper& looper, double seconds)
    {
        PracticeDefaults defaults;
        defaults.loopLengthSeconds = seconds;
        PracticeTargets targets;
        targets.looper = &looper;
        defaults.applyTo (targets);
    }
}

LUTHIER_TEST (LooperRoom, theLoopIsStillThereAfterTheHostStopsRendering)
{
    juce::ScopedJuceInitialiser_GUI gui;
    LuthierAudioProcessor processor;
    processor.prepareToPlay (kSr, 480);
    auto& looper = processor.getLooper();

    looper.press();
    feed (looper, 2.0, 0.25f);
    looper.press();
    feed (looper, 0.01, 0.0f);
    const int length = looper.getLoopLengthSamples();
    CHECK (length > 0);

    for (int blockSize : { 480, 256 })
    {
        processor.releaseResources();
        CHECK (looper.getState() == Looper::State::stopped);
        processor.prepareToPlay (kSr, blockSize);
        CHECK (looper.getLoopLengthSamples() == length);
        looper.press();
        CHECK (looper.getState() == Looper::State::playing);
        CHECK_NEAR (feed (looper, 0.1, 0.0f), 0.25, 1.0e-3);
        looper.stop();
    }
}

LUTHIER_TEST (LooperRoom, aTakeStoppedBeforeItClosedIsNotInTheNextOne)
{
    Looper looper;
    looper.prepare (kSr, 10.0);

    looper.press();
    feed (looper, 3.0, 0.5f);
    looper.stop();

    looper.press();
    feed (looper, 1.0, 0.25f);
    looper.press();
    feed (looper, 0.01, 0.25f);

    CHECK (looper.getState() == Looper::State::playing);
    CHECK_NEAR (feed (looper, 0.2, 0.0f), 0.25, 1.0e-3);
    CHECK (looper.getNumRecordedLayers() == 1);

    // The same when the first one went into another layer.
    looper.clear();
    looper.setActiveLayer (3);
    looper.press();
    feed (looper, 1.0, 0.5f);
    looper.stop();
    looper.setActiveLayer (0);
    looper.press();
    feed (looper, 1.0, 0.25f);
    looper.press();
    feed (looper, 0.01, 0.25f);
    CHECK_NEAR (feed (looper, 0.2, 0.0f), 0.25, 1.0e-3);
}

LUTHIER_TEST (LooperRoom, aDefaultLengthPastTheUsualRoomIsKept)
{
    Looper looper;
    looper.prepare (kSr, 5.0);
    setDefaultLength (looper, 12.0);

    looper.press();
    feed (looper, 11.9, 0.25f);
    CHECK (looper.getState() == Looper::State::recordingFirst);
    feed (looper, 0.2, 0.25f);
    CHECK (looper.getState() == Looper::State::playing);
    CHECK (looper.getLoopLengthSamples() == (int) (12.0 * kSr));

    // The host prepares again: the long take and its audio stay.
    looper.prepare (kSr, 5.0);
    CHECK (looper.getLoopLengthSamples() == (int) (12.0 * kSr));
    looper.press();
    CHECK_NEAR (feed (looper, 11.5, 0.0f), 0.25, 1.0e-3);

    // An overdub reaches the loop's end too.
    looper.press();
    feed (looper, 12.0, 0.125f);
    looper.press();
    CHECK (looper.getLayer (1).getRecordedSamples() == (int) (12.0 * kSr));

    // Seconds, not samples: another rate keeps the length the player asked for.
    looper.prepare (kSr * 2.0, 5.0);
    CHECK_NEAR (looper.getDefaultLengthSamples() / looper.getSampleRate(), 12.0, 1.0e-3);
}

LUTHIER_TEST (LooperRoom, aLongLoopLoadsWhole)
{
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("luthier-loop-room-" + juce::Uuid().toString());
    dir.createDirectory();
    const auto file = dir.getChildFile ("long.luthierloop");

    Looper source;
    source.prepare (kSr, 5.0);
    juce::AudioBuffer<float> take (2, (int) (9.0 * kSr));

    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (take.getWritePointer (ch), 0.25f, take.getNumSamples());

    CHECK (source.importLayer (0, take) == take.getNumSamples());
    CHECK (source.save (file));

    Looper loaded;
    loaded.prepare (kSr, 5.0);
    loaded.press();
    feed (loaded, 1.0, 0.5f);
    loaded.press();
    feed (loaded, 0.01, 0.5f);   // the loop the file replaces

    CHECK (loaded.load (file));
    CHECK (! loaded.wasLastLoadTruncated());
    CHECK (loaded.getLoopLengthSamples() == take.getNumSamples());
    CHECK (loaded.getLayer (0).getRecordedSamples() == take.getNumSamples());
    CHECK_NEAR (loaded.getLayer (0).readLeft()[take.getNumSamples() - 1], 0.25, 1.0e-3);

    // Undo still holds the take from before the room grew.
    CHECK (loaded.getLayer (0).undo());
    CHECK_NEAR (loaded.getLayer (0).readLeft()[1080], 0.5, 1.0e-3);   // a crest of feed()'s sine

    dir.deleteRecursively();
}

/*  The panel's per-layer Undo, pressed while the loop plays: it trades the two takes with
    the audio thread kept out. (A race here is ThreadSanitizer's to find; this gives it the
    case.) */
LUTHIER_TEST (LooperRoom, undoingALayerWhileItPlaysTradesTheTakes)
{
    Looper looper;
    looper.prepare (kSr);
    const int length = (int) (kSr * 2.0);
    juce::AudioBuffer<float> take (2, length);
    auto& layer = looper.getLayer (0);

    const auto fill = [&take] (float value)
    {
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill (take.getWritePointer (ch), value, take.getNumSamples());
    };

    CHECK (! looper.undoOrRedoLayer (0));   // nothing to take back yet
    fill (0.25f);
    CHECK (looper.importLayer (0, take) == length);
    layer.pushUndo();
    fill (0.5f);
    CHECK (looper.importLayer (0, take) == length);
    looper.press();
    CHECK (looper.getState() == Looper::State::playing);

    std::atomic<bool> stop { false };
    std::atomic<int> blocks { 0 };

    std::thread audio ([&]
    {
        juce::AudioBuffer<float> block (2, 480);

        while (! stop.load())
        {
            block.clear();
            looper.processBlock (block, 480);
            ++blocks;
            std::this_thread::yield();
        }
    });

    while (blocks.load() < 10)
        std::this_thread::yield();

    for (int i = 0; i < 100; ++i)
    {
        CHECK (looper.undoOrRedoLayer (0));
        const float expected = i % 2 == 0 ? 0.25f : 0.5f;
        CHECK (layer.readLeft()[0] == expected && layer.readRight()[length - 1] == expected && layer.getRecordedSamples() == length);
        std::this_thread::yield();
    }

    stop = true;
    audio.join();
    CHECK (looper.getState() == Looper::State::playing);
}

/*  Clear, then Undo on the layer's strip: the take came back without its loop, so the
    button said Record and pressing it threw the take away for good. */
LUTHIER_TEST (LooperRoom, aClearedLayerComesBackPlayable)
{
    Looper looper;
    looper.prepare (kSr);
    juce::AudioBuffer<float> take (2, (int) kSr);

    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (take.getWritePointer (ch), 0.25f, take.getNumSamples());

    CHECK (looper.importLayer (0, take) == (int) kSr);
    looper.clear();
    CHECK (looper.getLoopLengthSamples() == 0);

    // Back, away and back again on the same button.
    CHECK (looper.undoOrRedoLayer (0));
    CHECK (looper.getLoopLengthSamples() == (int) kSr);
    CHECK (looper.undoOrRedoLayer (0));
    CHECK (looper.getLoopLengthSamples() == 0);
    CHECK (looper.undoOrRedoLayer (0));

    looper.press();
    CHECK (looper.getState() == Looper::State::playing);
    CHECK (looper.getLayer (0).getRecordedSamples() == (int) kSr);
    CHECK_NEAR (feed (looper, 0.5, 0.0f), 0.25, 1.0e-3);
}

LUTHIER_TEST (LooperRoom, onlyLayersInUseTakeMemory)
{
    Looper looper;
    looper.prepare (kSr, 5.0);
    CHECK (layersWithMemory (looper) == 1);   // the first, ready for the first take

    looper.press();
    feed (looper, 1.0, 0.25f);
    looper.press();
    feed (looper, 0.01, 0.25f);
    CHECK (layersWithMemory (looper) == 1);

    looper.press();   // overdub
    feed (looper, 1.0, 0.25f);
    CHECK (layersWithMemory (looper) == 2);

    // Switched to an empty layer mid-take, the take goes on there.
    looper.setActiveLayer (6);
    feed (looper, 0.5, 0.25f);
    CHECK (looper.getLayer (6).hasContent());
    CHECK (layersWithMemory (looper) == 3);

    // A layer whose audio is missing says it is empty, and saving it does not fail.
    auto settings = looper.getLayer (0).settingsToVar();
    looper.getLayer (5).settingsFromVar (settings);
    CHECK (! looper.getLayer (5).hasContent());
}
