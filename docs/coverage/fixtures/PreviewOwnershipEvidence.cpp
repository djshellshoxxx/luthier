#include "TestFramework.h"
#include "../PluginProcessor.h"
#include <memory>
#include <thread>

using namespace luthier;

namespace
{
struct PreviewRig
{
    std::unique_ptr<LuthierAudioProcessor> processor = std::make_unique<LuthierAudioProcessor>();
    juce::AudioBuffer<float> audio;
    juce::MidiBuffer midi;

    explicit PreviewRig (int frames = 64) : audio (2, frames)
    {
        auto set = [this] (const char* id, float value)
        {
            auto* parameter = processor->getState().getParameter (id);
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
        };
        set (ParamIDs::macroHumanize, 0.0f);
        set (ParamIDs::playingMode, 2.0f); // Per-string MIDI puts channel 1 on string 0.
        processor->getParameterBridge().applyAllNow();
        processor->prepareToPlay (48000.0, frames);
        processor->reserveMidiOutputBuffer (midi);
    }

    ~PreviewRig() { processor->releaseResources(); }

    void block()
    {
        audio.clear();
        processor->processBlock (audio, midi);
        midi.clear();
    }

    void render()
    {
        for (int i = 0; i < 16; ++i)
            block();
    }

    int note() const { return processor->getEngine().getStringMidiNote (0); }
};
}

LUTHIER_TEST (PreviewOwnershipEvidence, releaseBeforeFirstRenderEndsTheFretGesture)
{
    PreviewRig rig;
    rig.processor->triggerPreviewNote (0, 5.5, 0.8);
    rig.processor->releasePreviewNote (0);
    rig.render();
    CHECK (rig.note() < 0);
}

LUTHIER_TEST (PreviewOwnershipEvidence, releasingAnOldFretLeavesTheNewHostPitchOnItsString)
{
    PreviewRig rig;
    rig.processor->triggerPreviewNote (0, 5.5, 0.8);
    rig.render();
    CHECK (rig.note() >= 0 && rig.note() != 73);
    rig.midi.addEvent (juce::MidiMessage::noteOn (1, 73, 0.7f), 0);
    rig.render();
    CHECK (rig.note() == 73);
    rig.processor->releasePreviewNote (0);
    rig.render();
    CHECK (rig.note() == 73);
}

LUTHIER_TEST (PreviewOwnershipEvidence, panicSeparatesEarlierAndLaterExcludedCallbacks)
{
    PreviewRig rig;
    juce::WaitableEvent locked, unlock;
    std::thread owner ([&]
    {
        const juce::ScopedLock guard (rig.processor->getParameterBridge().getEngineLock());
        locked.signal();
        unlock.wait (10000);
    });
    const bool acquired = locked.wait (3000);
    CHECK (acquired);
    if (acquired)
    {
        rig.processor->playKeyboardNote (72, 0.8f);
        rig.block();
        CHECK (rig.note() < 0);
        rig.processor->panic();
        rig.midi.addEvent (juce::MidiMessage::noteOn (2, 61, 0.7f), 0);
        rig.block();
    }
    unlock.signal();
    owner.join();
    rig.render();
    CHECK (rig.note() < 0);
    CHECK (rig.processor->getEngine().getStringMidiNote (1) == 61);
}
