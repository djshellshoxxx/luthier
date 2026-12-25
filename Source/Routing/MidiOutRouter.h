#pragma once

/*  MIDI output (routing-io 6).

    An instrument plugin's MidiBuffer is an in-out parameter: it arrives holding
    what the host sent and it leaves holding what the plugin sends. The engine
    reads it and does not clear it, so by the time the block is over the original
    contents are still there but are no longer what we want to emit.

    So the order is: snapshot the incoming buffer before the engine touches it,
    let the engine play, then rebuild the buffer from the sources the user turned
    on. That also makes pass-through exact - the echoed events are the original
    messages at their original timestamps, not a reconstruction.

    Real-time safety: owned buffers are reserved in prepare(). Production callers
    use emitBounded with a guaranteed destination reservation. The compatibility
    emit overload requires its caller to provide sufficient destination capacity.

    Held notes: every note-on that reaches the output is remembered per source,
    so that switching a source (or MIDI out) off, changing its channel or a
    drain request releases it at sample 0, retrying while the bounded buffer is
    full. The tracker is used only for those releases; the normal stream is not
    altered. Sources are tracked separately, so when two hold the same channel
    and note, draining one sends a note-off although the other still sounds.
*/

#include <juce_audio_basics/juce_audio_basics.h>

#include "RoutingMatrix.h"

#include <array>
#include <atomic>

namespace luthier
{

//==============================================================================
/** One string starting or stopping ringing, at a known sample offset.

    The engine fills these as it fires scheduled events, so a strum spread over
    40 ms produces six events at six different offsets rather than six events
    stacked on sample zero. */
struct StringActivityEvent
{
    int  sampleOffset = 0;
    int  stringIndex = 0;
    int  midiNote = 0;
    float velocity = 0.0f;
    bool isNoteOn = true;

    /** riff-library 5.3: a riff audition note. The fretboard, capture and
        meters see it; live MIDI out does not (a preview is not a performance). */
    bool preview = false;
};

//==============================================================================
/** A fixed-capacity, single-producer queue of string activity for one block. */
class StringActivityQueue
{
public:
    static constexpr int kCapacity = 128;

    void clear() noexcept { count = 0; dropped = 0; }

    void push (const StringActivityEvent& e) noexcept
    {
        if (count < kCapacity)
            events[(size_t) count++] = e;
        else
            ++dropped;
    }

    int size() const noexcept { return count; }
    int getDroppedCount() const noexcept { return dropped; }

    const StringActivityEvent& operator[] (int i) const noexcept
    {
        return events[(size_t) juce::jlimit (0, kCapacity - 1, i)];
    }

private:
    std::array<StringActivityEvent, kCapacity> events {};
    int count = 0;
    int dropped = 0;
};

//==============================================================================
class MidiOutRouter
{
public:
    /** Whose held notes are whose. */
    enum class Source { passThrough = 0, rhythm, stringActivity, tune, jam };

    MidiOutRouter();

    void prepare (double sampleRate, int maxBlockSize);
    void reset() noexcept;

    /** Takes a copy of what the host sent, before the engine consumes it. */
    void captureInput (const juce::MidiBuffer& incoming) noexcept;

    /** The rhythm engine's generated events for this block (the engine writes
        them: LuthierEngine::setRhythmMidiOut, channel = string + 1). Cleared
        each block. */
    juce::MidiBuffer& getRhythmBuffer() noexcept { return rhythm; }

    /** Macro values, 0..1, for the CC broadcast. Only a change is transmitted,
        so a static macro costs no bandwidth. */
    void setMacroValue (int macroIndex, float value) noexcept;

    /** Rebuilds `midiMessages` as the plugin's MIDI output. Call once, after the
        engine has run, at the end of processBlock. */
    void emit (juce::MidiBuffer& midiMessages,
               const MidiOutConfig& cfg,
               const StringActivityQueue& stringActivity,
               int numSamples) noexcept;

    // Known-capacity output path: never grows midiMessages. The caller reserves
    // bytes off audio. The legacy emit overload requires caller-owned capacity.
    void emitBounded (juce::MidiBuffer& midiMessages, const MidiOutConfig&,
                      const StringActivityQueue&, int numSamples, int reservedBytes) noexcept;

    /** A stream generated outside the router (the tune, the Jam band), added
        after emit. Call every block, with `enabled` false while the source is
        off, so that its held notes are released. Returns how many events did
        not fit. */
    int emitExtra (Source, juce::MidiBuffer& midiMessages, const juce::MidiBuffer& events,
                   bool enabled, int numSamples, int reservedBytes) noexcept;

    /** Releases every source's held notes in the next emit, for whatever ends
        notes without reporting note-offs (Panic). Any thread. */
    void requestDrain() noexcept { drainRequested.store (true, std::memory_order_release); }

    /** Events that did not fit this block's reservation. Diagnostics only. */
    int getOverflowCount() const noexcept { return overflow.load (std::memory_order_relaxed); }

private:
    void emitImpl (juce::MidiBuffer&, const MidiOutConfig&, const StringActivityQueue&,
                   int numSamples, int reservedBytes) noexcept;

    /** One source's unreleased note-ons, per channel and note. Only string
        activity counts past one: two strings can sound the same pitch. Each
        string counts once per pitch, since the engine reports no end for a note
        that a hammer-on replaces and the same line may come round for hours. */
    struct HeldNotes
    {
        std::array<std::array<juce::uint8, 128>, 16> count {};
        int total = 0;
        bool drainPending = false;
    };

    static constexpr int kNumSources = 5;

    HeldNotes& heldBy (Source s) noexcept { return held[(size_t) s]; }
    void track (Source, const juce::uint8* data, int numBytes) noexcept;
    void markForDrain (Source) noexcept;
    void drain (Source, juce::MidiBuffer&, int reservedBytes) noexcept;
    bool append (juce::MidiBuffer&, int reservedBytes, const juce::uint8* data, int numBytes, int offset) noexcept;

    juce::MidiBuffer captured;
    juce::MidiBuffer rhythm;
    std::array<HeldNotes, kNumSources> held {};
    std::array<juce::uint16, 128> stringsOn {};   ///< string activity: the strings counted for each pitch
    juce::uint16 sustainHeld = 0;   ///< pass-through channels left with CC 64 above 0
    std::atomic<bool> drainRequested { false };
    int lastChannel = 1, lastJamDrumChannel = 10, lastJamBassChannel = 11;

    std::array<std::atomic<float>, MidiOutConfig::kNumMacroCcs> macroValues;
    std::array<float, MidiOutConfig::kNumMacroCcs> lastSentMacro {};

    std::atomic<int> overflow { 0 };

    double sr = 44100.0;
    int maxBlock = 512;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiOutRouter)
};

} // namespace luthier
