#include "TestFramework.h"
#include "../PluginProcessor.h"
#include "../Support/BoundedMidi.h"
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

    void fillHostWithReleases()
    {
        for (int i = 0; i < BoundedMidi::kReserveBytes / BoundedMidi::eventCost (3); ++i)
            midi.addEvent (juce::MidiMessage::noteOff (3, 0), 0);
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
        rig.fillHostWithReleases();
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
    rig.fillHostWithReleases();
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

LUTHIER_TEST (AuditionPlayback, finalReleaseSurvivesSaturationPastTheEndOfThePhrase)
{
    PreviewRig rig (2048);
    const auto type = AuditionPhrase::Type::SingleNote;
    const auto phrase = AuditionPhrase::build (type, rig.processor->getHostTempo());
    const int note = phrase.getEventPointer (0)->message.getNoteNumber();
    const double releaseTime = phrase.getEventPointer (phrase.getNumEvents() - 1)->message.getTimeStamp();
    const int blocksBeforeRelease = (int) (releaseTime * 48000 / rig.audio.getNumSamples());
    rig.processor->startAudition (type);
    for (int block = 0; block < blocksBeforeRelease; ++block)
        rig.block();
    CHECK (rig.note() == note);

    for (int block = 0; block < 8; ++block)
    {
        rig.fillHostWithReleases();
        rig.block();
    }
    CHECK (rig.note() == note);
    rig.render();
    CHECK (rig.note() < 0);
    CHECK (! rig.processor->isAuditioning());
}

LUTHIER_TEST (AuditionPlayback, stoppingLeavesADifferentHostNoteOnTheSameStringAlone)
{
    PreviewRig rig;
    rig.processor->startAudition (AuditionPhrase::Type::SingleNote);
    rig.render();
    CHECK (rig.note() >= 0 && rig.note() != 73);
    rig.midi.addEvent (juce::MidiMessage::noteOn (1, 73, 0.7f), 0);
    rig.render();
    CHECK (rig.note() == 73);

    rig.processor->stopAudition();
    rig.render();
    CHECK (rig.note() == 73);
}

LUTHIER_TEST (AuditionPlayback, replacementWaitsForOldReleases)
{
    PreviewRig rig;
    const auto oldType = AuditionPhrase::Type::SingleNote;
    const auto newType = AuditionPhrase::Type::BendAndVibrato;
    const auto tempo = rig.processor->getHostTempo();
    const int oldNote = AuditionPhrase::build (oldType, tempo).getEventPointer (0)->message.getNoteNumber();
    const int newNote = AuditionPhrase::build (newType, tempo).getEventPointer (0)->message.getNoteNumber();
    CHECK (oldNote != newNote);

    rig.processor->startAudition (oldType);
    rig.render();
    CHECK (rig.note() == oldNote);
    rig.processor->startAudition (newType);
    rig.fillHostWithReleases();
    rig.block();
    CHECK (rig.note() == oldNote);
    rig.render();
    CHECK (rig.note() == newNote);

    // A third selection can reclaim the retired phrase on the control thread
    // without needing a GUI timer tick between changes.
    rig.processor->startAudition (oldType);
    rig.render();
    CHECK (rig.note() == oldNote);
    rig.processor->stopAudition();
    rig.render();
    CHECK (rig.note() < 0);
}

LUTHIER_TEST (AuditionPlayback, aRejectedAttackDoesNotOwnAHostNoteAtTheSameAddress)
{
    PreviewRig rig;
    const auto type = AuditionPhrase::Type::SingleNote;
    const int note = AuditionPhrase::build (type, rig.processor->getHostTempo())
                         .getEventPointer (0)->message.getNoteNumber();
    rig.midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.7f), 0);
    rig.render();
    CHECK (rig.note() == note);
    const int before = rig.processor->getMidiOverflowDropCount();
    rig.processor->startAudition (type);
    rig.fillHostWithReleases();
    rig.block();
    CHECK (rig.processor->getMidiOverflowDropCount() > before);
    rig.processor->stopAudition();
    rig.render();
    CHECK (rig.note() == note);
}

LUTHIER_TEST (FretAndPanicOwnership, releaseBeforeFirstRenderEndsTheFretGesture)
{
    PreviewRig rig;
    rig.processor->triggerPreviewNote (0, 5.5, 0.8);
    rig.processor->releasePreviewNote (0);
    rig.render();
    CHECK (rig.note() < 0);
}

LUTHIER_TEST (FretAndPanicOwnership, releasingAnOldFretLeavesTheNewHostPitchOnItsString)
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

LUTHIER_TEST (FretAndPanicOwnership, panicSeparatesEarlierAndLaterExcludedCallbacks)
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

LUTHIER_TEST (FretAndPanicOwnership, rejectedFretLeavesAnExistingHostUnisonAlone)
{
    PreviewRig rig;
    const auto& tuning = rig.processor->getEngine().getTuningEngine();
    const int note = (int) std::round (hzToMidi (tuning.computeFrequency (0, 5.5), tuning.getConcertA()));
    rig.midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.7f), 0);
    rig.render();
    CHECK (rig.note() == note);

    const int before = rig.processor->getMidiOverflowDropCount();
    rig.processor->triggerPreviewNote (0, 5.5, 0.8);
    rig.fillHostWithReleases();
    rig.block();
    CHECK (rig.processor->getMidiOverflowDropCount() > before);
    rig.processor->releasePreviewNote (0);
    rig.render();
    CHECK (rig.note() == note);
}

LUTHIER_TEST (FretAndPanicOwnership, droppedFretRetriggerStillReleasesItsEarlierPitch)
{
    PreviewRig rig;
    rig.processor->triggerPreviewNote (0, 5.5, 0.8);
    rig.render();
    const int first = rig.note();
    CHECK (first >= 0);

    rig.processor->triggerPreviewNote (0, 7.5, 0.8);
    rig.processor->releasePreviewNote (0);
    rig.fillHostWithReleases();
    rig.block();
    CHECK (rig.note() == first);
    rig.render();
    CHECK (rig.note() < 0);
}

LUTHIER_TEST (FretAndPanicOwnership, panicSurvivesFullCommandQueueAndEmptyMidiCallback)
{
    PreviewRig rig;
    rig.processor->playKeyboardNote (72, 0.8f);
    rig.render();
    CHECK (rig.note() == 72);

    const auto command = EngineCommand::make (EngineCommand::Type::stringDetune, 1, 0.0f);
    int filled = 0;
    while (rig.processor->postEngineCommand (command))
        ++filled;
    CHECK (filled > 0);
    rig.processor->panic();
    CHECK (rig.processor->getNumPendingEngineCommands() == filled + 1);
    rig.processor->playKeyboardNote (74, 0.7f);
    rig.emptyCallback();
    rig.render();
    CHECK (rig.note() == 74);
    CHECK (rig.processor->getNumPendingEngineCommands() == 0);
}

LUTHIER_TEST (FretAndPanicOwnership, panicPreservesItsPlaceAmongAcceptedEngineCommands)
{
    PreviewRig rig;
    auto& string = rig.processor->getEngine().getString (0);
    rig.processor->panic();
    rig.processor->setStringMuted (0, false);
    CHECK (rig.processor->getNumPendingEngineCommands() == 2);
    rig.block();
    CHECK (string.getDamping() == StringEngine::Damping::Open);

    rig.processor->setStringMuted (0, false);
    rig.processor->panic();
    rig.block();
    CHECK (string.getDamping() == StringEngine::Damping::Choked);
}

LUTHIER_TEST (FretAndPanicOwnership, repeatedPanicKeepsOnlyInputAfterTheLastBoundary)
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
        rig.processor->panic();
        rig.midi.addEvent (juce::MidiMessage::noteOn (2, 61, 0.7f), 0);
        rig.block();
        rig.processor->panic();
        rig.midi.addEvent (juce::MidiMessage::noteOn (3, 55, 0.7f), 0);
        rig.block();
    }
    unlock.signal();
    owner.join();
    rig.render();
    CHECK (rig.note() < 0);
    CHECK (rig.processor->getEngine().getStringMidiNote (1) < 0);
    CHECK (rig.processor->getEngine().getStringMidiNote (2) == 55);
}

LUTHIER_TEST (FretAndPanicOwnership, futurePanicLeavesFollowingCommandsQueuedAcrossRingWrap)
{
    CommandQueue<int, 4> queue;
    CHECK (queue.push (1) && queue.push (2));
    CHECK (queue.drain ([] (int) {}) == 2);
    CHECK (queue.push (3) && queue.push (4) && queue.push (5));
    std::vector<int> accepted;
    CHECK (queue.drainWhile ([&accepted] (int command)
    {
        if (command == 4) return false;
        accepted.push_back (command);
        return true;
    }) == 1);
    CHECK (queue.getNumPending() == 2);
    CHECK (queue.drain ([&accepted] (int command) { accepted.push_back (command); }) == 2);
    CHECK ((accepted == std::vector<int> { 3, 4, 5 }));
}
