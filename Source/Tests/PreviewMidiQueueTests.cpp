#include "TestFramework.h"
#include "../Support/PreviewMidiQueue.h"

using namespace luthier;

namespace
{
void fillMidiBytes (juce::MidiBuffer& buffer, int bytes)
{
    std::vector<juce::uint8> sysex ((size_t) (bytes - BoundedMidi::eventCost (0)), 0);
    sysex.front() = 0xf0;
    sysex.back() = 0xf7;
    buffer.addEvent (sysex.data(), (int) sysex.size(), 0);
}
}

LUTHIER_TEST (PreviewMidiQueue, saturationRetainsEveryAddressOnceWithoutGrowingBuffers)
{
    juce::MidiBuffer queue, host, scratch;
    for (auto* buffer : { &queue, &host, &scratch })
        buffer->ensureSize (BoundedMidi::kReserveBytes);
    std::atomic<int> drops { 0 };
    for (int i = 0; i <= PlayEventQueue::kCapacity; ++i)
        PreviewMidiQueue::post (queue, juce::MidiMessage::noteOn (1, 72, 0.8f), drops);
    CHECK (drops.load() == 1);
    for (int repeat = 0; repeat < 2; ++repeat)
        for (int channel = 1; channel <= 16; ++channel)
            for (int note = 0; note < 128; ++note)
                PreviewMidiQueue::post (queue, juce::MidiMessage::noteOff (channel, note), drops);
    CHECK (BoundedMidi::bytesUsed (queue) <= PreviewMidiQueue::maxQueuedBytes);
    CHECK (queue.getNumEvents() == PlayEventQueue::kCapacity + 2048);

    fillMidiBytes (host, BoundedMidi::kReserveBytes);
    CHECK (BoundedMidi::bytesUsed (host) == BoundedMidi::kReserveBytes);
    const auto* first = queue.data.getRawDataPointer();
    const auto* second = scratch.data.getRawDataPointer();
    const auto* hostStorage = host.data.getRawDataPointer();
    CHECK (PreviewMidiQueue::merge (queue, host, scratch) == PlayEventQueue::kCapacity);
    CHECK (queue.getNumEvents() == 2048);
    CHECK (queue.data.getRawDataPointer() == second);
    CHECK (scratch.data.getRawDataPointer() == first);

    // A second saturated block must not multiply retries or grow storage.
    CHECK (PreviewMidiQueue::merge (queue, host, scratch) == 0);
    CHECK (queue.getNumEvents() == 2048);
    CHECK (queue.data.getRawDataPointer() == first);
    host.clear();
    CHECK (PreviewMidiQueue::merge (queue, host, scratch) == 0);
    CHECK (queue.isEmpty());
    CHECK (host.getNumEvents() == 2048);
    CHECK (host.data.getRawDataPointer() == hostStorage);
    int address = 0;
    bool ordered = true;
    for (const auto event : host)
    {
        const auto message = event.getMessage();
        ordered &= message.isNoteOff() && event.samplePosition == 0
                   && message.getChannel() == address / 128 + 1 && message.getNoteNumber() == address % 128;
        ++address;
    }
    CHECK (ordered);
}

LUTHIER_TEST (PreviewMidiQueue, deferredReleasePrecedesRetriggerAndHeadroomProtectsRelease)
{
    juce::MidiBuffer queue, host, scratch;
    for (auto* buffer : { &queue, &host, &scratch })
        buffer->ensureSize (BoundedMidi::kReserveBytes);
    std::atomic<int> drops { 0 };
    PreviewMidiQueue::post (queue, juce::MidiMessage::noteOff (1, 72), drops);
    fillMidiBytes (host, BoundedMidi::kReserveBytes);
    CHECK (PreviewMidiQueue::merge (queue, host, scratch) == 0);
    PreviewMidiQueue::post (queue, juce::MidiMessage::noteOn (1, 72, 0.8f), drops);
    host.clear();
    CHECK (PreviewMidiQueue::merge (queue, host, scratch) == 0);
    CHECK (host.getNumEvents() == 2);
    if (host.getNumEvents() == 2)
    {
        auto event = host.begin();
        CHECK ((*event).getMessage().isNoteOff());
        CHECK ((*(++event)).getMessage().isNoteOn());
    }

    host.clear();
    fillMidiBytes (host, BoundedMidi::kReserveBytes - BoundedMidi::eventCost (3));
    PreviewMidiQueue::post (queue, juce::MidiMessage::noteOn (1, 74, 0.7f), drops);
    PreviewMidiQueue::post (queue, juce::MidiMessage::noteOff (1, 72), drops);
    CHECK (PreviewMidiQueue::merge (queue, host, scratch) == 1);
    CHECK (BoundedMidi::bytesUsed (host) == BoundedMidi::kReserveBytes);
    CHECK (queue.isEmpty());
    CHECK (drops.load() == 0);
}

LUTHIER_TEST (PreviewMidiQueue, producerFloodRetiresCompletedGesturesAndKeepsHeldKeysInOrder)
{
    juce::MidiBuffer queue, host, scratch;
    for (auto* buffer : { &queue, &host, &scratch })
        buffer->ensureSize (BoundedMidi::kReserveBytes);
    std::atomic<int> drops { 0 };
    PreviewMidiQueue::post (queue, juce::MidiMessage::noteOn (2, 74, 0.8f), drops);
    PreviewMidiQueue::post (queue, juce::MidiMessage::noteOn (1, 72, 0.8f), drops);
    PreviewMidiQueue::post (queue, juce::MidiMessage::noteOff (1, 72), drops);
    PreviewMidiQueue::post (queue, juce::MidiMessage::noteOn (1, 72, 0.8f), drops);
    for (int i = 0; i < 2 * PlayEventQueue::kCapacity; ++i)
    {
        PreviewMidiQueue::post (queue, juce::MidiMessage::noteOn (1, 67, 0.8f), drops);
        PreviewMidiQueue::post (queue, juce::MidiMessage::noteOff (1, 67), drops);
    }

    const int droppedInMerge = PreviewMidiQueue::merge (queue, host, scratch);
    CHECK (droppedInMerge > 0);
    CHECK (queue.isEmpty());
    std::vector<int> notes;
    for (const auto event : host)
    {
        const auto message = event.getMessage();
        if (message.isNoteOn() || message.getNoteNumber() == 72)
            notes.push_back (message.isNoteOn() ? message.getNoteNumber() : -message.getNoteNumber());
    }
    const std::vector<int> expected { 74, -72, 72 };
    CHECK (notes == expected);
}

LUTHIER_TEST (PreviewMidiQueue, provisionalFretReleaseCannotDischargeAnExplicitKeyboardRelease)
{
    juce::MidiBuffer queue, host, scratch;
    for (auto* buffer : { &queue, &host, &scratch })
        buffer->ensureSize (BoundedMidi::kReserveBytes);
    PreviewMidiQueue::FretOwners frets;
    std::atomic<int> drops { 0 };
    PreviewMidiQueue::pressFret (queue, frets, juce::MidiMessage::noteOn (1, 72, 0.7f), drops);
    fillMidiBytes (host, BoundedMidi::kReserveBytes);
    CHECK (PreviewMidiQueue::merge (queue, host, scratch, &frets) == 1);

    // Fret 72 was refused. The pressure path must still deliver the explicit
    // keyboard release for a note already playing at that same address.
    for (int i = 0; i < PlayEventQueue::kCapacity; ++i)
        PreviewMidiQueue::post (queue, juce::MidiMessage::noteOn (2, 60, 0.7f), drops);
    PreviewMidiQueue::releaseFret (queue, frets, 1);
    PreviewMidiQueue::postKeyboardRelease (queue, frets, 72, drops);
    host.clear();
    CHECK (PreviewMidiQueue::merge (queue, host, scratch, &frets) == PlayEventQueue::kCapacity - 1);
    int exactReleases = 0;
    for (const auto event : host)
    {
        const auto message = event.getMessage();
        if (message.isNoteOff() && message.getChannel() == 1 && message.getNoteNumber() == 72)
            ++exactReleases;
    }
    CHECK (exactReleases == 1);
    CHECK (queue.isEmpty());
}

LUTHIER_TEST (PreviewMidiQueue, provisionalFretReleaseCannotRetireANewerKeyboardAttack)
{
    juce::MidiBuffer queue, host, scratch;
    PreviewMidiQueue::FretOwners frets;
    std::atomic<int> drops { 0 };
    for (auto* buffer : { &queue, &host, &scratch })
        buffer->ensureSize (BoundedMidi::kReserveBytes);

    PreviewMidiQueue::pressFret (queue, frets, juce::MidiMessage::noteOn (1, 72, 0.7f), drops);
    fillMidiBytes (host, BoundedMidi::kReserveBytes);
    CHECK (PreviewMidiQueue::merge (queue, host, scratch, &frets) == 1);

    for (int i = 1; i < PlayEventQueue::kCapacity; ++i)
        PreviewMidiQueue::post (queue, juce::MidiMessage::noteOn (2, 60, 0.7f), drops);
    PreviewMidiQueue::post (queue, juce::MidiMessage::noteOn (1, 72, 0.8f), drops);
    PreviewMidiQueue::releaseFret (queue, frets, 1);
    host.clear();
    CHECK (PreviewMidiQueue::merge (queue, host, scratch, &frets) == PlayEventQueue::kCapacity - 2);
    CHECK (host.getNumEvents() == 2);
    if (host.getNumEvents() == 2)
    {
        auto event = host.begin();
        CHECK ((*event).getMessage().getNoteNumber() == 60);
        const auto last = (*++event).getMessage();
        CHECK (last.isNoteOn() && last.getChannel() == 1 && last.getNoteNumber() == 72);
    }
}
