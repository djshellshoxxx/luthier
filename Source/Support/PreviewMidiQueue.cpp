#include "PreviewMidiQueue.h"
#include <array>
#include <bitset>

namespace luthier::PreviewMidiQueue
{
/** Called under the producer lock. */
static void postImpl (juce::MidiBuffer& queue, const juce::MidiMessage& message,
                      std::atomic<int>& drops, const FretOwners* frets)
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
            size_t index = 0;
            for (const auto event : queue)
            {
                const bool tagged = frets != nullptr && frets->fretEvents.test (index);
                ++index;
                if ((event.data[0] & 0x0f) != message.getChannel() - 1
                    || event.data[1] != message.getNoteNumber())
                    continue;

                const bool release = BoundedMidi::isRelease (event.data, event.numBytes);
                // A fret release can resolve to another pitch or to silence if
                // its attack is refused. Only an exact off can discharge a key.
                if (! tagged || ! release)
                    endsWithRelease = release;
            }

            if (endsWithRelease)
                return;
        }
    }

    queue.addEvent (message, 0);
}

void post (juce::MidiBuffer& queue, const juce::MidiMessage& message, std::atomic<int>& drops)
{
    postImpl (queue, message, drops, nullptr);
}

void postKeyboardRelease (juce::MidiBuffer& queue, const FretOwners& frets,
                          int note, std::atomic<int>& drops)
{
    postImpl (queue, juce::MidiMessage::noteOff (1, note), drops, &frets);
}

void pressFret (juce::MidiBuffer& queue, FretOwners& frets,
                const juce::MidiMessage& message, std::atomic<int>& drops)
{
    const int before = BoundedMidi::bytesUsed (queue);
    post (queue, message, drops);
    if (BoundedMidi::bytesUsed (queue) != before)
    {
        frets.fretEvents.set ((size_t) (before / BoundedMidi::eventCost (3)));
        frets.pressed[(size_t) message.getChannel() - 1] = (juce::uint8) (message.getNoteNumber() + 1);
    }
}

void releaseFret (juce::MidiBuffer& queue, FretOwners& frets, int channel)
{
    auto& pitch = frets.pressed[(size_t) channel - 1];
    if (pitch == 0)
        return;

    // Its actual pitch is resolved at admission. A later attack queued by this
    // gesture may yet be dropped, leaving an older fret sounding on the string.
    const int index = BoundedMidi::bytesUsed (queue) / BoundedMidi::eventCost (3);
    queue.addEvent (juce::MidiMessage::noteOff (channel, pitch - 1), 0);
    frets.fretEvents.set ((size_t) index);
    pitch = 0;
}

/** Merge the FIFO at sample zero of a renderable block. Both queue and scratch
    are reserved to kReserveBytes in prepare. Only genuinely lost attacks count. */
int merge (juce::MidiBuffer& queue, juce::MidiBuffer& destination, juce::MidiBuffer& scratch,
           FretOwners* frets) noexcept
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
        std::bitset<16 * 128> mostRecentAttackWasFret;
        unsigned short index = 0;
        for (const auto event : queue)
        {
            const auto address = (size_t) ((event.data[0] & 0x0f) * 128 + event.data[1]);
            const bool fret = frets != nullptr && frets->fretEvents.test (index);
            ++index;
            if (BoundedMidi::isRelease (event.data, event.numBytes))
            {
                // A provisional fret off may belong to a refused attack from
                // an earlier callback. It cannot retire a later keyboard attack.
                if (! fret || mostRecentAttackWasFret.test (address))
                    lastAttack[address] = 0;
            }
            else
            {
                lastAttack[address] = index;
                mostRecentAttackWasFret.set (address, fret);
            }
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
        const auto channelIndex = (size_t) (event.data[0] & 0x0f);
        const bool release = BoundedMidi::isRelease (event.data, event.numBytes);
        const bool fret = frets != nullptr && frets->fretEvents.test (index - 1);
        const auto* data = event.data;
        juce::uint8 exactRelease[3] { event.data[0], event.data[1], 0 };
        if (fret && release)
        {
            const auto admitted = frets->admitted[channelIndex];
            if (admitted == 0)
            {
                byteOffset += size;
                continue;
            }
            exactRelease[1] = (juce::uint8) (admitted - 1);
            data = exactRelease;
        }

        if (BoundedMidi::add (destination, data, event.numBytes, 0))
        {
            if (frets != nullptr)
            {
                auto& admitted = frets->admitted[channelIndex];
                if (fret && ! release)
                    admitted = (juce::uint8) (data[1] + 1);
                else if (admitted == data[1] + 1)
                    admitted = 0;
            }
        }
        else
        {
            if (release)
            {
                // These are complete, already ordered JUCE records, all at sample
                // zero. Copying them verbatim avoids a sorted insertion per retry.
                // After an off fails, even another off cannot fit. No later attack
                // can get through to require a second release for the same key.
                auto& channel = retained[channelIndex];
                const auto note = data[1];
                if (! channel.test (note))
                {
                    if (note == event.data[1])
                        scratch.data.addArray (queue.data.getRawDataPointer() + byteOffset, size);
                    else
                        scratch.addEvent (data, event.numBytes, 0);
                    channel.set (note);
                }
            }
            else
                ++droppedAttacks;
        }
        byteOffset += size;
    }

    // The retry buffer now contains only resolved, exact-pitch releases.
    if (frets != nullptr)
        frets->fretEvents.reset();
    if (scratch.isEmpty())
        queue.clear();
    else
        queue.swapWith (scratch);
    return droppedAttacks;
}

int merge (juce::MidiBuffer& queue, juce::MidiBuffer& destination, juce::MidiBuffer& scratch) noexcept
{
    return merge (queue, destination, scratch, nullptr);
}
}
