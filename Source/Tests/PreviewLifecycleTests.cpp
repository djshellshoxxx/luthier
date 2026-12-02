#include "TestFramework.h"
#include "../PluginProcessor.h"
#include <memory>

using namespace luthier;

namespace
{
struct PreviewRig
{
    std::unique_ptr<LuthierAudioProcessor> processor = std::make_unique<LuthierAudioProcessor>();
    juce::AudioBuffer<float> audio { 2, 64 };
    juce::MidiBuffer midi;

    PreviewRig()
    {
        auto set = [this] (const char* id, float value)
        {
            auto* parameter = processor->getState().getParameter (id);
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
        };
        set (ParamIDs::macroHumanize, 0.0f);
        set (ParamIDs::playingMode, 2.0f); // Per-string MIDI puts channel 1 on string 0.
        processor->getParameterBridge().applyAllNow();
        processor->prepareToPlay (48000.0, 64);
        processor->reserveMidiOutputBuffer (midi);
    }

    ~PreviewRig() { processor->releaseResources(); }

    void render()
    {
        for (int block = 0; block < 16; ++block)
        {
            audio.clear();
            processor->processBlock (audio, midi);
            midi.clear();
        }
    }

    void emptyCallback()
    {
        juce::AudioBuffer<float> empty { 2, 0 };
        processor->processBlock (empty, midi);
        midi.clear();
    }

    int note() const { return processor->getEngine().getStringMidiNote (0); }
};
}

LUTHIER_TEST (PreviewLifecycle, reprepareDiscardsNotesFromThePreviousSession)
{
    PreviewRig rig;
    rig.processor->playKeyboardChord ({ 67, 72 }, 0.8f);
    rig.processor->prepareToPlay (96000.0, 64);
    rig.render();
    CHECK (rig.note() < 0);

    rig.processor->playKeyboardNote (72, 0.8f);
    rig.render();
    CHECK (rig.note() == 72);
}

LUTHIER_TEST (PreviewLifecycle, restartDiscardsInputQueuedBeforeAndDuringStop)
{
    PreviewRig rig;
    rig.processor->playKeyboardNote (72, 0.8f);
    rig.processor->releaseResources();
    rig.processor->playKeyboardNote (74, 0.8f);
    rig.processor->prepareToPlay (96000.0, 64);
    rig.render();
    CHECK (rig.note() < 0);

    rig.processor->playKeyboardNote (76, 0.8f);
    rig.render();
    CHECK (rig.note() == 76);
    rig.processor->releaseKeyboardNote (76);
    rig.render();
    CHECK (rig.note() < 0);
}

LUTHIER_TEST (PreviewLifecycle, emptyCallbackPreservesQueuedAttack)
{
    PreviewRig rig;
    rig.processor->playKeyboardNote (72, 0.8f);
    rig.emptyCallback();
    rig.render();
    CHECK (rig.note() == 72);
}

LUTHIER_TEST (PreviewLifecycle, emptyCallbackPreservesQueuedRelease)
{
    PreviewRig rig;
    rig.processor->playKeyboardNote (72, 0.8f);
    rig.render();
    CHECK (rig.note() == 72);

    rig.processor->releaseKeyboardNote (72);
    rig.emptyCallback();
    rig.render();
    CHECK (rig.note() < 0);
}
