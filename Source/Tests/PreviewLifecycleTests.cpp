#include "TestFramework.h"
#include "../PluginProcessor.h"
#include "../Support/BoundedMidi.h"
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

LUTHIER_TEST (PreviewLifecycle, saturatedHostBlocksRetryOnlyTheReleasedPreviewNote)
{
    PreviewRig rig;
    rig.processor->playKeyboardNote (72, 0.8f);
    rig.midi.addEvent (juce::MidiMessage::noteOn (2, 61, 0.8f), 0);
    rig.render();
    CHECK (rig.note() == 72);
    CHECK (rig.processor->getEngine().getStringMidiNote (1) == 61);

    rig.processor->releaseKeyboardNote (72);
    for (int block = 0; block < 2; ++block)
    {
        for (int i = 0; i < BoundedMidi::kReserveBytes / BoundedMidi::eventCost (3); ++i)
            rig.midi.addEvent (juce::MidiMessage::noteOff (3, 0), 0);
        rig.block();
        CHECK (rig.note() == 72);
    }

    rig.render();
    CHECK (rig.note() < 0);
    CHECK (rig.processor->getEngine().getStringMidiNote (1) == 61);

    // A consumed preview release must never stop a subsequent host retrigger.
    rig.midi.addEvent (juce::MidiMessage::noteOn (1, 72, 0.7f), 0);
    rig.render();
    CHECK (rig.note() == 72);
}

LUTHIER_TEST (PreviewLifecycle, producerFloodPreservesFinalReleaseAndCountsDroppedAttacks)
{
    PreviewRig rig;
    rig.processor->playKeyboardNote (72, 0.8f);
    rig.render();
    CHECK (rig.note() == 72);

    const int before = rig.processor->getMidiOverflowDropCount();
    const juce::Array<int> chord { 67, 72 };
    for (int i = 0; i < 4 * PlayEventQueue::kCapacity; ++i)
    {
        rig.processor->playKeyboardChord (chord, 0.8f);
        rig.processor->releaseKeyboardChord (chord);
    }
    CHECK (rig.processor->getMidiOverflowDropCount() > before);

    rig.render();
    CHECK (rig.note() < 0);
    rig.processor->playKeyboardNote (74, 0.7f);
    rig.render();
    CHECK (rig.note() == 74);
}

LUTHIER_TEST (PreviewLifecycle, deferredReleaseLeavesAHostUnisonOnAnotherStringAlone)
{
    PreviewRig rig;
    rig.processor->playKeyboardNote (72, 0.8f);
    rig.midi.addEvent (juce::MidiMessage::noteOn (2, 72, 0.7f), 0);
    rig.render();
    CHECK (rig.note() == 72);
    CHECK (rig.processor->getEngine().getStringMidiNote (1) == 72);

    rig.processor->releaseKeyboardNote (72);
    for (int i = 0; i < BoundedMidi::kReserveBytes / BoundedMidi::eventCost (3); ++i)
        rig.midi.addEvent (juce::MidiMessage::noteOff (3, 0), 0);
    rig.block();
    rig.midi.addEvent (juce::MidiMessage::noteOn (1, 74, 0.7f), 0);
    rig.render();
    CHECK (rig.note() == 74);
    CHECK (rig.processor->getEngine().getStringMidiNote (1) == 72);

    rig.midi.addEvent (juce::MidiMessage::noteOff (2, 72), 0);
    rig.render();
    CHECK (rig.processor->getEngine().getStringMidiNote (1) < 0);
    CHECK (rig.note() == 74);
}
