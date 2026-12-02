#pragma once

#include "BoundedMidi.h"
#include "../Model/Playing/PlayingEvents.h"
#include <atomic>

namespace luthier::PreviewMidiQueue
{
// Small batches never need a scan. Larger batches admit up to one engine block
// of attacks and coalesce releases that have no intervening retrigger.
constexpr int orderedBytes = PlayEventQueue::kCapacity * BoundedMidi::eventCost (3);
// A small prefix may repeat releases. Each further attack adds at most one
// extra release beyond the one outstanding for each of the 2048 addresses.
constexpr int maxQueuedBytes = 3 * orderedBytes + 16 * 128 * BoundedMidi::eventCost (3);
static_assert (maxQueuedBytes <= BoundedMidi::kReserveBytes);

/** Called under the producer lock. */
void post (juce::MidiBuffer&, const juce::MidiMessage&, std::atomic<int>& drops);

/** Merge at sample zero of a renderable block. Both the queue and its scratch
    must reserve BoundedMidi::kReserveBytes before rendering starts. */
int merge (juce::MidiBuffer& queue, juce::MidiBuffer& destination, juce::MidiBuffer& scratch) noexcept;
}
