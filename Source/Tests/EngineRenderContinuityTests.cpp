// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#include "TestFramework.h"
#include "../PluginProcessor.h"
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
