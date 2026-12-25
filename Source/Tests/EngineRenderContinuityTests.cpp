// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#include "TestFramework.h"
#include "../PluginProcessor.h"
#include <atomic>
#include <functional>
#include <thread>

using namespace luthier;

LUTHIER_TEST (EngineRenderContinuity, busyEngineFadesOutAndBackAcrossTinyHostBlocks)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 512);
    juce::MidiBuffer midi;
    for (const int note : { 40, 47, 52, 56, 59, 64 })
        midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 110), 0);

    juce::AudioBuffer<float> audio (2, 64);
    std::array<float, 2> last {};
    for (int block = 0; block < 1000; ++block)
    {
        audio.clear();
        processor.processBlock (audio, midi);
        midi.clear();
        for (int ch = 0; ch < 2; ++ch)
            last[(size_t) ch] = audio.getSample (ch, 63);
        if (std::abs (last[0]) > 0.01f && std::abs (last[1]) > 0.01f)
            break;
    }
    CHECK (std::abs (last[0]) > 0.01f && std::abs (last[1]) > 0.01f);

    juce::WaitableEvent ready, release;
    std::atomic<bool> locked { false };
    std::thread edit ([&]
    {
        const juce::ScopedTryLock ownership (processor.getParameterBridge().getEngineLock());
        locked.store (ownership.isLocked());
        ready.signal();
        if (ownership.isLocked())
            release.wait (5000);
    });
    if (! ready.wait (2000) || ! locked.load())
    {
        release.signal();
        edit.join();
        CHECK_MSG (false, "Could not hold the structural edit lock.");
        return;
    }
    audio.setSize (2, 1);
    audio.clear();
    processor.processBlock (audio, midi);
    for (int ch = 0; ch < 2; ++ch)
        CHECK_NEAR (audio.getSample (ch, 0), last[(size_t) ch], 1.0e-5f);

    audio.setSize (2, 512);
    audio.clear();
    processor.processBlock (audio, midi);
    for (int ch = 0; ch < 2; ++ch)
        CHECK_NEAR (audio.getSample (ch, 511), 0.0f, 1.0e-5f);
    release.signal();
    edit.join();

    audio.setSize (2, 1);
    audio.clear();
    processor.processBlock (audio, midi);
    for (int ch = 0; ch < 2; ++ch)
        CHECK_NEAR (audio.getSample (ch, 0), 0.0f, 1.0e-5f);
    audio.setSize (2, 512);
    audio.clear();
    processor.processBlock (audio, midi);
    CHECK (audio.getMagnitude (0, 256, 256) > 1.0e-3f);
    processor.releaseResources();
}

//==============================================================================
/*  A structural change swaps the sound at the head of the engine, but the delay
    lines behind it (the limiter's look-ahead, a convolver's partition) still hold
    the old one: the seam only reaches the output one engine latency later. Every
    fade back in has to stay silent until that seam has passed, or it is heard as
    a click part of the way up the ramp. */
namespace
{
    const juce::Array<int> kRingingChord { 40, 47, 52, 56, 59, 64 };

    juce::MidiBuffer chordNoteOns()
    {
        juce::MidiBuffer midi;
        for (const int note : kRingingChord)
            midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 110), 0);
        return midi;
    }

    /** Renders `render` on this thread for as long as `edit` runs on another one,
        the way a host callback runs beside the message thread. */
    void renderWhile (const std::function<void()>& render, const std::function<void()>& edit)
    {
        std::atomic<bool> finished { false };
        std::thread editor ([&] { edit(); finished.store (true); });
        while (! finished.load())
            render();
        editor.join();
    }
}

LUTHIER_TEST (EngineRenderContinuity, aRebuiltEngineStaysSilentUntilItsSeamHasPassed)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 512);
    juce::MidiBuffer midi = chordNoteOns();
    juce::AudioBuffer<float> audio (2, 512);
    for (int block = 0; block < 20; ++block)
    {
        audio.clear();
        processor.processBlock (audio, midi);
        midi.clear();
    }
    CHECK (audio.getMagnitude (0, 512) > 1.0e-2f);

    juce::WaitableEvent ready, release;
    std::thread edit ([&]
    {
        const juce::ScopedLock ownership (processor.getParameterBridge().getEngineLock());
        ready.signal();
        release.wait (30000);
    });
    CHECK (ready.wait (30000));
    for (int block = 0; block < 2; ++block)
    {
        audio.clear();
        processor.processBlock (audio, midi);
    }
    CHECK_NEAR (audio.getMagnitude (0, 512), 0.0f, 1.0e-6f);
    release.signal();
    edit.join();
    processor.getParameterBridge().applyAllNow();   // the rebuild the block above made way for

    const int seam = processor.getEngine().getSeamDelaySamples();
    CHECK (seam > 0);
    audio.setSize (2, seam + 512);
    audio.clear();
    midi = chordNoteOns();
    processor.processBlock (audio, midi);
    CHECK_NEAR (audio.getMagnitude (0, seam), 0.0f, 1.0e-6f);
    CHECK (audio.getMagnitude (seam, 512) > 1.0e-3f);
    processor.releaseResources();
}

LUTHIER_TEST (EngineRenderContinuity, aBlockMissedDuringTheHoldDoesNotEndIt)
{
    // 1.0 is the old sound still in the delay lines, -1.0 the new one behind the seam.
    constexpr int seam = 100;
    EngineRenderContinuity continuity;
    continuity.prepare (48000.0);
    juce::AudioBuffer<float> audio (1, 512);
    const auto fill = [&] (int from, int oldSamples)
    {
        for (int i = 0; i < audio.getNumSamples(); ++i)
            audio.setSample (0, i, from + i < oldSamples ? 1.0f : -1.0f);
    };

    continuity.process (audio, false, 0);
    audio.setSize (1, 40);
    fill (0, seam);
    continuity.process (audio, true, seam);
    CHECK_NEAR (audio.getMagnitude (0, 40), 0.0f, 1.0e-6f);
    continuity.process (audio, false, 0);
    CHECK_NEAR (audio.getMagnitude (0, 40), 0.0f, 1.0e-6f);

    audio.setSize (1, 400);
    fill (40, seam);
    continuity.process (audio, true, 0);
    CHECK_NEAR (audio.getMagnitude (0, seam - 40), 0.0f, 1.0e-6f);
    float steepest = 0.0f;
    for (int i = 1; i < 400; ++i)
        steepest = juce::jmax (steepest, std::abs (audio.getSample (0, i) - audio.getSample (0, i - 1)));
    CHECK (steepest < 0.02f);
    CHECK_NEAR (audio.getSample (0, 399), -1.0f, 1.0e-6f);
}

LUTHIER_TEST (EngineRenderContinuity, theFadeAfterAStructuralChangeWaitsForTheSeam)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 512);
    juce::MidiBuffer midi = chordNoteOns();
    juce::AudioBuffer<float> audio (2, 512);
    const auto render = [&]
    {
        audio.clear();
        processor.processBlock (audio, midi);
        midi.clear();
    };
    for (int block = 0; block < 20; ++block)
        render();
    CHECK (audio.getMagnitude (0, 512) > 1.0e-2f);

    // The wait for the fade out is bounded, so a descheduled thread can run it out
    // of time: the two blocks after it finish the fade. One that saw no callback for
    // 250 ms does not fade at all, as in a stopped host; that is tried again.
    auto& bridge = processor.getParameterBridge();
    bool silent = false;
    for (int attempt = 0; attempt < 5 && ! silent; ++attempt)
    {
        if (attempt > 0)
            bridge.afterStructuralChange();
        renderWhile (render, [&] { bridge.beforeStructuralChange(); });
        render();
        render();
        silent = juce::approximatelyEqual (audio.getMagnitude (0, 512), 0.0f);
    }
    CHECK_MSG (silent, "the output never faded out");
    bridge.afterStructuralChange();

    const int seam = processor.getEngine().getSeamDelaySamples();
    CHECK (seam > 0);
    audio.setSize (2, seam + 512);
    midi = chordNoteOns();
    render();
    CHECK_NEAR (audio.getMagnitude (0, seam), 0.0f, 1.0e-6f);
    CHECK (audio.getMagnitude (seam, 512) > 1.0e-3f);
    processor.releaseResources();
}

/*  The wait for the fade out is 60 ms, shorter than one 4096-sample callback at 44.1 kHz.
    A change that goes ahead without its fade must still not step the output. */
LUTHIER_TEST (EngineRenderContinuity, aChangeWithoutItsFadeOutDoesNotStepTheOutput)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 512);
    juce::MidiBuffer midi = chordNoteOns();
    juce::AudioBuffer<float> audio (2, 512);
    const auto render = [&]
    {
        audio.clear();
        processor.processBlock (audio, midi);
        midi.clear();
    };
    auto& bridge = processor.getParameterBridge();

    // The next block comes while the change is still being made, or once it is done.
    for (const bool changeDone : { false, true })
    {
        for (int block = 0; block < 20; ++block)
            render();
        for (int block = 0; block < 200 && std::abs (audio.getSample (0, 511)) < 0.02f; ++block)
            render();
        const float last = audio.getSample (0, 511);
        CHECK_MSG (std::abs (last) >= 0.02f, "the chord is too quiet to test with");

        std::thread message ([&]
        {
            bridge.beforeStructuralChange();   // no callback comes: the wait runs out
            processor.getEngine().reset();
            if (changeDone)
                bridge.afterStructuralChange();
        });
        message.join();

        render();
        CHECK_NEAR (audio.getSample (0, 0), last, 0.02f * std::abs (last));
        float steepest = 0.0f;
        for (int i = 1; i < 512; ++i)
            steepest = juce::jmax (steepest, std::abs (audio.getSample (0, i) - audio.getSample (0, i - 1)));
        CHECK (steepest <= 0.02f * std::abs (last));

        if (! changeDone)
        {
            render();
            CHECK_NEAR (audio.getMagnitude (0, 512), 0.0f, 1.0e-6f);
            bridge.afterStructuralChange();
        }

        midi = chordNoteOns();   // and the guitar comes back
        for (int block = 0; block < 20; ++block)
            render();
        CHECK (audio.getMagnitude (0, 512) > 1.0e-2f);
    }
    processor.releaseResources();
}

LUTHIER_TEST (EngineRenderContinuity, theEngineSwapFadeWaitsForTheSeam)
{
    LuthierEngine engine;
    engine.prepare (48000.0, 512);
    juce::MidiBuffer midi = chordNoteOns();
    juce::AudioBuffer<float> audio (2, 512);
    const auto render = [&]
    {
        audio.clear();
        engine.processBlock (audio, midi);
        midi.clear();
    };
    for (int block = 0; block < 20; ++block)
        render();
    CHECK (audio.getMagnitude (0, 512) > 1.0e-2f);

    bool silent = false;
    for (int attempt = 0; attempt < 5 && ! silent; ++attempt)
    {
        std::atomic<bool> parked { false };
        juce::WaitableEvent release;
        std::thread edit ([&]
        {
            const LuthierEngine::ScopedStructuralChange change (engine);
            parked.store (true);
            release.wait (30000);
        });
        while (! parked.load())
            render();
        render();
        render();
        silent = juce::approximatelyEqual (audio.getMagnitude (0, 512), 0.0f);
        release.signal();
        edit.join();
    }
    CHECK_MSG (silent, "the engine was never parked");

    const int seam = engine.getSeamDelaySamples();
    CHECK (seam > 0);
    audio.setSize (2, seam + 512);
    midi = chordNoteOns();
    render();
    CHECK_NEAR (audio.getMagnitude (0, seam), 0.0f, 1.0e-6f);
    CHECK (audio.getMagnitude (seam, 512) > 1.0e-3f);
}

LUTHIER_TEST (EngineRenderContinuity, anOfflineBounceWaitsForAStructuralEdit)
{
    LuthierAudioProcessor processor;
    processor.setNonRealtime (true);
    processor.prepareToPlay (48000.0, 512);
    juce::MidiBuffer midi;
    for (const int note : { 40, 47, 52, 56, 59, 64 })
        midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 110), 0);

    juce::AudioBuffer<float> audio (2, 512);
    for (int block = 0; block < 20; ++block)
    {
        audio.clear();
        processor.processBlock (audio, midi);
        midi.clear();
    }
    CHECK (audio.getMagnitude (0, 512) > 1.0e-3f);

    juce::WaitableEvent ready;
    std::atomic<bool> locked { false }, released { false };
    std::thread edit ([&]
    {
        const juce::ScopedTryLock ownership (processor.getParameterBridge().getEngineLock());
        locked.store (ownership.isLocked());
        ready.signal();
        juce::Thread::sleep (60);
        released.store (true);
    });
    const bool started = ready.wait (2000);
    audio.clear();
    processor.processBlock (audio, midi);
    const bool waited = released.load();
    edit.join();

    CHECK (started && locked.load());
    CHECK (waited);
    // A real-time block fades to silence here; the bounce keeps the chord whole.
    CHECK (audio.getMagnitude (0, 256, 256) > 1.0e-3f);
    processor.releaseResources();
}

LUTHIER_TEST (EngineRenderContinuity, anOfflineBlockPostsItsStructuralChangeAtOnce)
{
    for (const bool offline : { false, true })
    {
        LuthierAudioProcessor processor;
        processor.setNonRealtime (offline);
        processor.prepareToPlay (48000.0, 256);
        auto& bridge = processor.getParameterBridge();
        bridge.applyAllNow();

        auto* tuning = processor.getState().getParameter (ParamIDs::tuningPreset);
        CHECK (tuning != nullptr);
        if (tuning == nullptr)
            return;
        tuning->setValueNotifyingHost (tuning->getValue() > 0.5f ? 0.0f : 1.0f);

        juce::AudioBuffer<float> audio (2, 256);
        juce::MidiBuffer midi;
        audio.clear();
        processor.processBlock (audio, midi);

        // No message has been dispatched since, so the timer has not run: a live
        // block leaves the posting to it, an offline block has already posted.
        CHECK (bridge.isStructuralChangePending());
        CHECK (bridge.isStructuralUpdatePosted() == offline);
        bridge.flushPendingStructuralChange();
        CHECK (! bridge.isStructuralChangePending());
        processor.releaseResources();
    }
}
