#include "PreviewMidiQueue.h"
#include <array>
#include <bitset>

namespace luthier::PreviewMidiQueue
{
/** Called under the producer lock. */
void post (juce::MidiBuffer& queue, const juce::MidiMessage& message, std::atomic<int>& drops)
{
    jassert (message.isNoteOnOrOff() && message.getRawDataSize() == 3);

    if (BoundedMidi::bytesUsed (queue) >= orderedBytes)
    {
        if (message.isNoteOn())
        {
            int attacks = 0;
            for (const auto event : queue)
                if (! BoundedMidi::isRelease (event.data, event.numBytes)
                    && ++attacks == PlayEventQueue::kCapacity)
                {
                    drops.fetch_add (1, std::memory_order_relaxed);
                    return;
                }
        }
        else
        {
            // An earlier release before a retrigger cannot discharge this release.
            bool endsWithRelease = false;
            for (const auto event : queue)
                if ((event.data[0] & 0x0f) == message.getChannel() - 1
                    && event.data[1] == message.getNoteNumber())
                    endsWithRelease = BoundedMidi::isRelease (event.data, event.numBytes);

            if (endsWithRelease)
                return;
        }
    }

    queue.addEvent (message, 0);
}

/** Merge the FIFO at sample zero of a renderable block. Both queue and scratch
    are reserved to kReserveBytes in prepare. Only genuinely lost attacks count. */
int merge (juce::MidiBuffer& queue, juce::MidiBuffer& destination, juce::MidiBuffer& scratch) noexcept
{
    scratch.clear();
    std::array<std::bitset<128>, 16> retained {};
    std::array<unsigned short, 16 * 128> lastAttack;
    static_assert (maxQueuedBytes / BoundedMidi::eventCost (3) < 65535);
    const bool overloaded = BoundedMidi::bytesUsed (queue) >= orderedBytes;

    // Under pressure an attack that has already been released never needs to
    // reach the backend scheduler. Keep the final held attack for each address
    // at its original place in the FIFO. Exact releases still reach the engine
    // in case this address was sounding before the UI flood.
    if (overloaded)
    {
        unsigned short index = 0;
        for (const auto event : queue)
        {
            const int address = (event.data[0] & 0x0f) * 128 + event.data[1];
            ++index;
            lastAttack[(size_t) address] = BoundedMidi::isRelease (event.data, event.numBytes) ? 0 : index;
        }
    }

    int droppedAttacks = 0;
    int byteOffset = 0;
    unsigned short index = 0;
    for (const auto event : queue)
    {
        const int size = BoundedMidi::eventCost (event.numBytes);
        const int address = (event.data[0] & 0x0f) * 128 + event.data[1];
        ++index;
        if (overloaded && ! BoundedMidi::isRelease (event.data, event.numBytes)
            && lastAttack[(size_t) address] != index)
        {
            ++droppedAttacks;
            byteOffset += size;
            continue;
        }
        if (! BoundedMidi::add (destination, event.data, event.numBytes, 0))
        {
            if (BoundedMidi::isRelease (event.data, event.numBytes))
            {
                // These are complete, already ordered JUCE records, all at sample
                // zero. Copying them verbatim avoids a sorted insertion per retry.
                // After an off fails, even another off cannot fit. No later attack
                // can get through to require a second release for the same key.
                auto& channel = retained[event.data[0] & 0x0f];
                const auto note = event.data[1];
                if (! channel.test (note))
                {
                    scratch.data.addArray (queue.data.getRawDataPointer() + byteOffset, size);
                    channel.set (note);
                }
            }
            else
                ++droppedAttacks;
        }
        byteOffset += size;
    }

    if (scratch.isEmpty())
        queue.clear();
    else
        queue.swapWith (scratch);
    return droppedAttacks;
}
}
