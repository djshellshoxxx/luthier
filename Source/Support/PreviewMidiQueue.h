#pragma once

#include "BoundedMidi.h"
#include "../Model/Playing/PlayingEvents.h"
#include <atomic>
#include <array>
#include <bitset>

namespace luthier::PreviewMidiQueue
{
// Small batches never need a scan. Larger batches admit up to one engine block
// of attacks and coalesce releases that have no intervening retrigger.
constexpr int orderedBytes = PlayEventQueue::kCapacity * BoundedMidi::eventCost (3);
// Allow a prefix, a block of attacks and ordinary and fret releases for those
// attacks, plus one release for each MIDI address and previously held string.
constexpr int maxQueuedBytes = 4 * orderedBytes + (16 * 128 + 16) * BoundedMidi::eventCost (3);
static_assert (maxQueuedBytes <= BoundedMidi::kReserveBytes);

/** Called under the producer lock. */
void post (juce::MidiBuffer&, const juce::MidiMessage&, std::atomic<int>& drops);

// Both sides access these values under the same preview lock. All queued
// records are three-byte notes at time zero, appended in producer order.
struct FretOwners
{
    std::array<juce::uint8, 16> pressed {}, admitted {}; // MIDI pitch + 1, zero when up
    std::bitset<maxQueuedBytes / BoundedMidi::eventCost (3)> fretEvents;
};
void postKeyboardRelease (juce::MidiBuffer&, const FretOwners&, int note, std::atomic<int>& drops);
void pressFret (juce::MidiBuffer&, FretOwners&, const juce::MidiMessage&, std::atomic<int>& drops);
void releaseFret (juce::MidiBuffer&, FretOwners&, int channel);

/** Merge at sample zero of a renderable block. Both the queue and its scratch
    must reserve BoundedMidi::kReserveBytes before rendering starts. */
int merge (juce::MidiBuffer& queue, juce::MidiBuffer& destination, juce::MidiBuffer& scratch,
           FretOwners* frets) noexcept;
int merge (juce::MidiBuffer& queue, juce::MidiBuffer& destination, juce::MidiBuffer& scratch) noexcept;
}
