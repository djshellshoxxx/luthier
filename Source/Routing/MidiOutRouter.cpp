#include "MidiOutRouter.h"
#include "../Support/BoundedMidi.h"
#include <algorithm>

namespace luthier
{

namespace
{
    /** Bytes reserved per block. A MidiBuffer stores three bytes of message plus
        a small header per event, so this covers well over a thousand events -
        far past anything a host will hand us in one block, and cheap enough that
        reserving it costs nothing. */
    constexpr int kReservedBytes = luthier::BoundedMidi::kReserveBytes;   // RT-SAFETY P1: was 16 KB
}

//==============================================================================
MidiOutRouter::MidiOutRouter()
{
    for (auto& m : macroValues)
        m.store (0.0f);

    lastSentMacro.fill (-1.0f);
}

void MidiOutRouter::prepare (double sampleRate, int maxBlockSize)
{
    sr = sampleRate;
    maxBlock = juce::jmax (1, maxBlockSize);

    // Reserve now so that clear() leaves capacity behind and the audio thread
    // never has to grow either buffer.
    captured.ensureSize (kReservedBytes);
    rhythm.ensureSize (kReservedBytes);

    captured.clear();
    rhythm.clear();

    reset();
}

void MidiOutRouter::reset() noexcept
{
    captured.clear();
    rhythm.clear();

    // -1 forces every assigned macro to transmit once after a reset, so the
    // receiving device is never left showing a value we think we already sent.
    lastSentMacro.fill (-1.0f);
    held = {};
    stringsOn.fill (0);
    sustainHeld = 0;
    drainRequested.store (false, std::memory_order_relaxed);

    overflow.store (0, std::memory_order_relaxed);
}

//==============================================================================
void MidiOutRouter::captureInput (const juce::MidiBuffer& incoming) noexcept
{
    captured.clear();

    // RT-SAFETY P1: never grows the reserved buffer; a burst beyond it keeps
    // its note-offs and the rest is dropped and counted.
    for (const auto metadata : incoming)
        if (! BoundedMidi::add (captured, metadata.data, metadata.numBytes, metadata.samplePosition))
            overflow.fetch_add (1, std::memory_order_relaxed);
}

void MidiOutRouter::setMacroValue (int macroIndex, float value) noexcept
{
    if (juce::isPositiveAndBelow (macroIndex, (int) macroValues.size()))
        macroValues[(size_t) macroIndex].store (juce::jlimit (0.0f, 1.0f, value),
                                                std::memory_order_relaxed);
}

//==============================================================================
void MidiOutRouter::emit (juce::MidiBuffer& dest, const MidiOutConfig& config,
                          const StringActivityQueue& activity, int n) noexcept
{ emitImpl (dest, config, activity, n, -1); }
void MidiOutRouter::emitBounded (juce::MidiBuffer& dest, const MidiOutConfig& config,
                                 const StringActivityQueue& activity, int n, int bytes) noexcept
{ emitImpl (dest, config, activity, n, std::max (0, bytes)); }
bool MidiOutRouter::append (juce::MidiBuffer& dest, int reservedBytes,
                            const juce::uint8* bytes, int size, int offset) noexcept
{
    if (reservedBytes < 0)
        return dest.addEvent (bytes, size, offset);
    if (BoundedMidi::add (dest, reservedBytes, bytes, size, offset))
        return true;
    overflow.fetch_add (1, std::memory_order_relaxed);
    return false;
}

void MidiOutRouter::track (Source source, const juce::uint8* d, int numBytes) noexcept
{
    if (numBytes != 3 || d[1] >= 128)
        return;

    const int status = d[0] & 0xf0;
    const auto ch = (size_t) (d[0] & 0x0f);
    auto& notes = heldBy (source);
    auto& count = notes.count[ch][d[1]];

    if (status == 0x90 && d[2] > 0)
    {
        if (count < (source == Source::stringActivity ? 255 : 1))
        {
            ++count;
            ++notes.total;
        }
    }
    else if (status == 0x80 || status == 0x90)
    {
        if (count > 0)
        {
            --count;
            --notes.total;
        }
    }
    else if (status == 0xb0 && source == Source::passThrough)
    {
        const auto bit = (juce::uint16) (1u << ch);

        if (d[1] == 64)
            sustainHeld = (juce::uint16) (d[2] > 0 ? (sustainHeld | bit) : (sustainHeld & ~bit));
        else if (d[1] == 121)
            sustainHeld = (juce::uint16) (sustainHeld & ~bit);
        else if (d[1] == 120 || d[1] == 123)
            for (auto& c : notes.count[ch])
            {
                notes.total -= c;
                c = 0;
            }
    }
}

void MidiOutRouter::markForDrain (Source source) noexcept
{
    if (heldBy (source).total > 0 || (source == Source::passThrough && sustainHeld != 0))
        heldBy (source).drainPending = true;
}

void MidiOutRouter::drain (Source source, juce::MidiBuffer& dest, int reservedBytes) noexcept
{
    auto& notes = heldBy (source);
    bool remaining = false;

    for (size_t ch = 0; ch < notes.count.size() && notes.total > 0; ++ch)
        for (size_t note = 0; note < 128; ++note)
            while (notes.count[ch][note] > 0)
            {
                const juce::uint8 bytes[] { (juce::uint8) (0x80 | ch), (juce::uint8) note, 0 };

                if (! append (dest, reservedBytes, bytes, 3, 0))
                {
                    remaining = true;
                    break;
                }

                --notes.count[ch][note];
                --notes.total;
            }

    if (source == Source::passThrough)
        for (int ch = 0; ch < 16; ++ch)
            if ((sustainHeld & (1u << ch)) != 0)
            {
                const juce::uint8 bytes[] { (juce::uint8) (0xb0 | ch), 64, 0 };

                if (append (dest, reservedBytes, bytes, 3, 0))
                    sustainHeld = (juce::uint16) (sustainHeld & ~(1u << ch));
                else
                    remaining = true;
            }

    notes.drainPending = remaining;

    if (source == Source::stringActivity && ! remaining)
        stringsOn.fill (0);
}

int MidiOutRouter::emitExtra (Source source, juce::MidiBuffer& dest, const juce::MidiBuffer& events,
                              bool enabled, int numSamples, int reservedBytes) noexcept
{
    if (! enabled)
        markForDrain (source);
    if (numSamples <= 0)
        return 0;
    if (heldBy (source).drainPending)
        drain (source, dest, reservedBytes);
    if (! enabled || heldBy (source).drainPending)
        return 0;

    const int dropped = BoundedMidi::addEvents (dest, reservedBytes, events, 0, numSamples, 0);

    // Which events were dropped is not reported: after a drop, keep every note
    // tracked, since a spare release later is harmless and a missing one is not.
    for (const auto metadata : events)
        if (metadata.samplePosition >= 0 && metadata.samplePosition < numSamples
            && (dropped == 0 || ! BoundedMidi::isRelease (metadata.data, metadata.numBytes)))
            track (source, metadata.data, metadata.numBytes);

    return dropped;
}

//==============================================================================
void MidiOutRouter::emitImpl (juce::MidiBuffer& midiMessages, const MidiOutConfig& cfg,
                              const StringActivityQueue& stringActivity, int numSamples, int reservedBytes) noexcept
{
    midiMessages.clear();

    const int channel = juce::jlimit (1, 16, cfg.channel);
    const bool all = drainRequested.exchange (false, std::memory_order_acq_rel) || ! cfg.enabled;

    if (all || ! cfg.passThrough)      markForDrain (Source::passThrough);
    if (all || ! cfg.rhythmEngine)     markForDrain (Source::rhythm);
    if (all || ! cfg.stringActivity || channel != lastChannel)
        markForDrain (Source::stringActivity);
    if (all || ! cfg.tunePlayback)     markForDrain (Source::tune);
    if (all || ! cfg.jamParts || cfg.jamDrumChannel != lastJamDrumChannel
        || cfg.jamBassChannel != lastJamBassChannel)
        markForDrain (Source::jam);

    lastChannel = channel;
    lastJamDrumChannel = cfg.jamDrumChannel;
    lastJamBassChannel = cfg.jamBassChannel;

    if (numSamples <= 0)
    {
        rhythm.clear();
        return;
    }

    // Releases owed from a switch come first. Whatever does not fit is retained,
    // even if the source is switched back on meanwhile.
    for (int s = 0; s < kNumSources; ++s)
        if (held[(size_t) s].drainPending)
            drain ((Source) s, midiMessages, reservedBytes);

    if (! cfg.enabled)
    {
        rhythm.clear();
        return; // Only outstanding releases, never accidental input echo.
    }
    const int lastSample = juce::jmax (0, numSamples - 1);

    // ---- pass-through ---------------------------------------------------------
    // The original messages at their original timestamps: byte-identical, which
    // is what makes the timestamps exact rather than merely close.
    if (cfg.passThrough && ! heldBy (Source::passThrough).drainPending)
        for (const auto metadata : captured)
            if (append (midiMessages, reservedBytes, metadata.data, metadata.numBytes,
                        juce::jlimit (0, lastSample, metadata.samplePosition)))
                track (Source::passThrough, metadata.data, metadata.numBytes);

    // ---- rhythm engine --------------------------------------------------------
    if (cfg.rhythmEngine && ! heldBy (Source::rhythm).drainPending)
        for (const auto metadata : rhythm)
        {
            if (! append (midiMessages, reservedBytes, metadata.data, metadata.numBytes,
                          juce::jlimit (0, lastSample, metadata.samplePosition)))
            {
                if (BoundedMidi::isRelease (metadata.data, metadata.numBytes))
                {
                    heldBy (Source::rhythm).drainPending = true;
                    break; // Retry releases before any source writes next block.
                }
                continue;
            }
            track (Source::rhythm, metadata.data, metadata.numBytes);
        }

    // ---- string activity ------------------------------------------------------
    if (cfg.stringActivity && ! heldBy (Source::stringActivity).drainPending)
    {
        const int n = stringActivity.size();

        for (int i = 0; i < n; ++i)
        {
            const auto& e = stringActivity[i];

            if (e.preview)
                continue;   // riff-library 5.3

            const int note = juce::jlimit (0, 127, e.midiNote);
            const int offset = juce::jlimit (0, lastSample, e.sampleOffset);

            const auto message = e.isNoteOn
                                   ? juce::MidiMessage::noteOn (channel, note, e.velocity)
                                   : juce::MidiMessage::noteOff (channel, note);

            if (append (midiMessages, reservedBytes, message.getRawData(), message.getRawDataSize(), offset))
            {
                auto& strings = stringsOn[(size_t) note];
                const auto bit = (juce::uint16) (1u << juce::jlimit (0, 15, e.stringIndex));

                if (((strings & bit) != 0) != e.isNoteOn)
                {
                    strings = (juce::uint16) (strings ^ bit);
                    track (Source::stringActivity, message.getRawData(), message.getRawDataSize());
                }
            }
        }

        if (stringActivity.getDroppedCount() > 0)
            overflow.fetch_add (stringActivity.getDroppedCount(), std::memory_order_relaxed);
    }

    // ---- CC broadcast ---------------------------------------------------------
    if (cfg.ccBroadcast)
    {
        for (size_t m = 0; m < macroValues.size(); ++m)
        {
            const int cc = cfg.macroCc[m];

            if (! juce::isPositiveAndBelow (cc, 128))
                continue;

            const float value = macroValues[m].load (std::memory_order_relaxed);
            const int coarse = juce::jlimit (0, 127, juce::roundToInt (value * 127.0f));
            const int lastCoarse = (lastSentMacro[m] < 0.0f)
                                     ? -1
                                     : juce::jlimit (0, 127, juce::roundToInt (lastSentMacro[m] * 127.0f));

            // Only a change in the transmitted seven-bit value is worth a
            // message. Sending an unchanged CC every block would flood the wire
            // and tell the receiver nothing.
            if (coarse == lastCoarse)
                continue;

            const auto message = juce::MidiMessage::controllerEvent (channel, cc, coarse);
            append (midiMessages, reservedBytes, message.getRawData(), message.getRawDataSize(), 0);
            lastSentMacro[m] = value;
        }
    }

    rhythm.clear();
}

} // namespace luthier
