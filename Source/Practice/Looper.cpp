#include "Looper.h"
#include "../Support/AudioFileWriter.h"
#include "../Export/MidiFileWriter.h"
#include "../Support/UntrustedText.h"
#include "../Export/MidiProfiles.h"   // SPEC-SWEEP MX-25

#include <algorithm>
#include <cstring>

namespace luthier
{

const char* const Looper::kFileExtension = ".luthierloop";

//==============================================================================
const char* getLayerModeName (LayerMode mode) noexcept
{
    switch (mode)
    {
        case LayerMode::overdub:  return "Overdub";
        case LayerMode::replace:  return "Replace";
        case LayerMode::playOnce: return "Play Once";
        case LayerMode::numModes:
        default:                  return "Overdub";
    }
}

//==============================================================================
namespace
{
    /*  A cleared stereo buffer, written once so that its pages are there: the audio
        thread must not be the one to fault them in. Throws if there is no memory. */
    juce::AudioBuffer<float> loopStorage (int samples, const juce::AudioBuffer<float>* keep = nullptr)
    {
        juce::AudioBuffer<float> fresh (2, samples);
        fresh.clear();

        if (keep != nullptr)
            for (int ch = 0; ch < juce::jmin (2, keep->getNumChannels()); ++ch)
                fresh.copyFrom (ch, 0, *keep, ch, 0, juce::jmin (samples, keep->getNumSamples()));

        return fresh;
    }
}

void LoopLayer::prepare (int maxSamples)
{
    reserve (maxSamples);
    ensureStorage();
}

void LoopLayer::reserve (int maxSamples)
{
    capacity = juce::jmax (1, maxSamples);
    stored.store (false, std::memory_order_release);
    audio = {};

    // Undo and redo hold a whole layer each - three times the memory per layer.
    // performance-budget.md 3 / 5.1: they are sized on first use instead of
    // here (pushUndo, undo and redo are message-thread calls), so an instance
    // that never undoes a loop take does not pay 2 x 8 layers of it at boot.
    undoBuffer.setSize (0, 0);
    redoBuffer.setSize (0, 0);

    reset();
}

bool LoopLayer::ensureStorage() noexcept
{
    if (hasStorage())
        return true;

    if (capacity <= 0)
        return false;

    try
    {
        audio = loopStorage (capacity);
    }
    catch (const std::bad_alloc&)
    {
        return false;
    }

    stored.store (true, std::memory_order_release);
    return true;
}

bool LoopLayer::growTo (int maxSamples) noexcept
{
    if (maxSamples <= capacity)
        return true;

    try
    {
        // An empty layer gives its memory back and takes the larger one when it is used.
        juce::AudioBuffer<float> take, undoTake, redoTake;
        const bool keepTake = hasStorage() && hasContent();

        if (keepTake)
            take = loopStorage (maxSamples, &audio);

        if (undoFilled)
            undoTake = loopStorage (maxSamples, &undoBuffer);

        if (redoFilled)
            redoTake = loopStorage (maxSamples, &redoBuffer);

        audio = std::move (take);
        undoBuffer = std::move (undoTake);
        redoBuffer = std::move (redoTake);
        stored.store (keepTake, std::memory_order_release);
    }
    catch (const std::bad_alloc&)
    {
        return false;
    }

    capacity = maxSamples;
    return true;
}

void LoopLayer::discardTake()
{
    if (hasContent())
        audio.clear();

    midi.clear();
    recordedSamples = 0;
    readPosition = 0.0;
    playedOnce = false;
}

void LoopLayer::reset() noexcept
{
    audio.clear();
    midi.clear();

    recordedSamples = 0;
    undoSamples = 0;
    redoSamples = 0;
    undoFilled = false;
    redoFilled = false;
    readPosition = 0.0;
    playedOnce = false;

    lowCutL.reset();  lowCutR.reset();
    highCutL.reset(); highCutR.reset();
}

void LoopLayer::clearKeepingUndo()
{
    const bool had = recordedSamples > 0;

    if (had)
        pushUndo();

    audio.clear();
    midi.clear();
    recordedSamples = 0;
    readPosition = 0.0;
    playedOnce = false;

    if (! had)
    {
        undoFilled = false;
        redoFilled = false;
    }
}

void LoopLayer::setRecordedSamples (int samples) noexcept
{
    recordedSamples = juce::jlimit (0, hasStorage() ? capacity : 0, samples);
}

//==============================================================================
void LoopLayer::setLevelDb (double db) noexcept
{
    levelDb.store (juce::jlimit (-60.0, 12.0, db), std::memory_order_relaxed);
}

void LoopLayer::setPan (double p) noexcept
{
    pan.store (juce::jlimit (-1.0, 1.0, p), std::memory_order_relaxed);
}

void LoopLayer::setLowCutHz (double hz) noexcept
{
    lowCutHz.store (juce::jlimit (20.0, 2000.0, hz), std::memory_order_relaxed);
}

void LoopLayer::setHighCutHz (double hz) noexcept
{
    highCutHz.store (juce::jlimit (200.0, 20000.0, hz), std::memory_order_relaxed);
}

void LoopLayer::prepareFilters (double sampleRate) noexcept
{
    sr = juce::jmax (1.0, sampleRate);
    lastLowCut = -1.0;
    lastHighCut = -1.0;
    lowCutL.reset(); lowCutR.reset();
    highCutL.reset(); highCutR.reset();
    readPosition = 0.0;
    playedOnce = false;
}

//==============================================================================
void LoopLayer::record (const float* left, const float* right,
                        int position, int numSamples, int wrapLength) noexcept
{
    if (! hasStorage() || left == nullptr)
        return;

    auto* destL = audio.getWritePointer (0);
    auto* destR = audio.getWritePointer (1);

    const bool replacing = getMode() == LayerMode::replace;

    for (int i = 0; i < numSamples; ++i)
    {
        const int index = wrapLength > 0 ? (position + i) % wrapLength : position + i;

        if (! juce::isPositiveAndBelow (index, capacity))
            break;

        const double l = (double) left[i];
        const double r = (right != nullptr) ? (double) right[i] : l;

        if (replacing)
        {
            destL[index] = (float) sanitise (l);
            destR[index] = (float) sanitise (r);
        }
        else
        {
            destL[index] = (float) sanitise ((double) destL[index] + l);
            destR[index] = (float) sanitise ((double) destR[index] + r);
        }
    }

    const int currentRecorded = recordedSamples.load (std::memory_order_relaxed);
    const int newRecorded = juce::jmin (wrapLength > 0 ? juce::jmin (capacity, wrapLength) : capacity,
                                        position + numSamples);
    recordedSamples.store (juce::jmax (currentRecorded, newRecorded), std::memory_order_relaxed);
}

void LoopLayer::playInto (float* left, float* right, int position, int numSamples,
                          int loopLength) noexcept
{
    if (! hasStorage() || recordedSamples <= 0 || left == nullptr || right == nullptr)
        return;

    if (isMuted())
        return;

    const auto layerMode = getMode();

    if (layerMode == LayerMode::playOnce)
    {
        if (position == 0)
            playedOnce = false;
        else if (playedOnce)
            return;
    }

    const double low = lowCutHz.load (std::memory_order_relaxed);
    const double high = highCutHz.load (std::memory_order_relaxed);

    if (low != lastLowCut)
    {
        lowCutL.setHighpass (sr, low, 0.707);
        lowCutR.setHighpass (sr, low, 0.707);
        lastLowCut = low;
    }

    if (high != lastHighCut)
    {
        highCutL.setLowpass (sr, high, 0.707);
        highCutR.setLowpass (sr, high, 0.707);
        lastHighCut = high;
    }

    const double gain = dbToGain (getLevelDb());

    const double panPosition = (getPan() + 1.0) * 0.25 * juce::MathConstants<double>::pi;
    const double panL = std::cos (panPosition) * juce::MathConstants<double>::sqrt2;
    const double panR = std::sin (panPosition) * juce::MathConstants<double>::sqrt2;

    const bool reverse = isReversed();
    const double rate = isHalfSpeed() ? 0.5 : 1.0;

    const auto* srcL = audio.getReadPointer (0);
    const auto* srcR = audio.getReadPointer (1);

    const int recorded = recordedSamples.load (std::memory_order_relaxed);
    const int length = juce::jmax (1, juce::jmin (recorded,
                                                  loopLength > 0 ? loopLength : recorded));

    for (int i = 0; i < numSamples; ++i)
    {
        double source;

        if (rate == 1.0)
        {
            source = (double) ((position + i) % length);
        }
        else
        {
            source = readPosition;
            readPosition += rate;

            if (readPosition >= (double) length)
                readPosition -= (double) length;
        }

        if (reverse)
            source = (double) (length - 1) - source;

        const int index0 = juce::jlimit (0, length - 1, (int) source);
        const int index1 = juce::jlimit (0, length - 1, index0 + 1);
        const double fraction = source - (double) index0;

        double l = (double) srcL[index0] + ((double) srcL[index1] - (double) srcL[index0]) * fraction;
        double r = (double) srcR[index0] + ((double) srcR[index1] - (double) srcR[index0]) * fraction;

        l = lowCutL.process (l);
        l = highCutL.process (l);
        r = lowCutR.process (r);
        r = highCutR.process (r);

        left[i] = (float) sanitise ((double) left[i] + l * gain * panL);
        right[i] = (float) sanitise ((double) right[i] + r * gain * panR);
    }

    if (layerMode == LayerMode::playOnce && position + numSamples >= length)
        playedOnce = true;
}

//==============================================================================
void LoopLayer::ensureHistoryBuffers()
{
    for (auto* history : { &undoBuffer, &redoBuffer })
        if (history->getNumSamples() != capacity || history->getNumChannels() != 2)
            history->setSize (2, capacity, false, true, false);
}

void LoopLayer::pushUndo()
{
    if (! ensureStorage())
        return;

    ensureHistoryBuffers();

    for (int channel = 0; channel < 2; ++channel)
        undoBuffer.copyFrom (channel, 0, audio, channel, 0, capacity);

    undoSamples = recordedSamples;
    undoFilled = true;
    redoFilled = false;
}

bool LoopLayer::undo()
{
    if (! undoFilled || ! ensureStorage())
        return false;

    ensureHistoryBuffers();

    // Traded, not copied: a loop can be four minutes long and the audio thread waits
    // outside meanwhile.
    std::swap (redoBuffer, audio);
    std::swap (audio, undoBuffer);
    redoSamples = recordedSamples;
    redoFilled = true;
    recordedSamples = undoSamples;
    undoFilled = false;

    return true;
}

bool LoopLayer::redo()
{
    if (! redoFilled || ! ensureStorage())
        return false;

    ensureHistoryBuffers();
    std::swap (undoBuffer, audio);
    std::swap (audio, redoBuffer);
    undoSamples = recordedSamples;
    undoFilled = true;
    recordedSamples = redoSamples;
    redoFilled = false;

    return true;
}

//==============================================================================
juce::var LoopLayer::settingsToVar() const
{
    auto* object = new juce::DynamicObject();

    object->setProperty ("mode", (int) getMode());
    object->setProperty ("levelDb", getLevelDb());
    object->setProperty ("pan", getPan());
    object->setProperty ("muted", isMuted());
    object->setProperty ("reversed", isReversed());
    object->setProperty ("halfSpeed", isHalfSpeed());
    object->setProperty ("lowCutHz", getLowCutHz());
    object->setProperty ("highCutHz", getHighCutHz());
    object->setProperty ("recordedSamples", recordedSamples.load (std::memory_order_relaxed));

    return { object };
}

void LoopLayer::settingsFromVar (const juce::var& state)
{
    auto* object = state.getDynamicObject();

    if (object == nullptr)
        return;

    setMode ((LayerMode) juce::jlimit (0, (int) LayerMode::numModes - 1,
                                       (int) object->getProperty ("mode")));

    setLevelDb ((double) object->getProperty ("levelDb"));
    setPan ((double) object->getProperty ("pan"));
    setMuted ((bool) object->getProperty ("muted"));
    setReversed ((bool) object->getProperty ("reversed"));
    setHalfSpeed ((bool) object->getProperty ("halfSpeed"));

    if (object->hasProperty ("lowCutHz"))
        setLowCutHz ((double) object->getProperty ("lowCutHz"));

    if (object->hasProperty ("highCutHz"))
        setHighCutHz ((double) object->getProperty ("highCutHz"));

    setRecordedSamples ((int) object->getProperty ("recordedSamples"));
}

//==============================================================================
Looper::Looper() = default;
Looper::~Looper() = default;

void Looper::prepare (double sampleRate, double maxSeconds)
{
    const double newSampleRate = juce::jmax (1.0, sampleRate);
    const double seconds = juce::jlimit (kMinLoopSeconds, kMaxLoopSeconds, maxSeconds);
    const bool preserveTake = (sr == newSampleRate && preparedSeconds == seconds && capacity > 0);
    const int preservedLoopLength = preserveTake ? loopLength.load (std::memory_order_relaxed) : 0;

    if (! preserveTake)
    {
        // The default length is so many seconds of music, whatever the rate.
        defaultLengthSamples.store ((int) std::round (defaultLengthSamples.load (std::memory_order_relaxed)
                                                        * (newSampleRate / sr)),
                                    std::memory_order_relaxed);
        sr = newSampleRate;
        preparedSeconds = seconds;
        capacity = (int) (seconds * newSampleRate);
    }

    for (auto& layer : layers)
    {
        if (! preserveTake)
            layer.reserve (capacity);

        layer.prepareFilters (sr);
    }

    // The first take always starts in the first layer; the others wait to be used.
    layers.front().ensureStorage();

    reset();
    if (preserveTake)
        loopLength.store (preservedLoopLength, std::memory_order_relaxed);
}

void Looper::reset() noexcept
{
    state.store ((int) State::stopped, std::memory_order_relaxed);
    loopLength.store (0, std::memory_order_relaxed);
    playPosition.store (0, std::memory_order_relaxed);
    activeLayer.store (0, std::memory_order_relaxed);
    pendingClose.store (false, std::memory_order_relaxed);
}

void Looper::clearStorageWhileLocked (int previousLength)
{
    drainPendingMidi();

    for (auto& layer : layers)
        layer.clearKeepingUndo();

    if (previousLength > 0)
        clearedLoopLength = previousLength;
}

void Looper::growWhileLocked (double samples) noexcept
{
    const int wanted = (int) juce::jmin (samples, kMaxLoopSeconds * sr);

    if (wanted <= capacity)
        return;

    for (auto& layer : layers)
        if (! layer.growTo (wanted))
            return;

    capacity = wanted;
}

void Looper::clear()
{
    AudioStorageGuard storageAccess (*this);
    const int length = loopLength.load (std::memory_order_relaxed);

    reset();
    clearStorageWhileLocked (length);
}

bool Looper::restoreCleared()
{
    stop();
    AudioStorageGuard storageAccess (*this);

    bool restored = false;

    for (auto& layer : layers)
        if (layer.canUndo())
            restored = layer.undo() || restored;

    if (clearedLoopLength > 0)
        loopLength.store (clearedLoopLength, std::memory_order_relaxed);

    clearedLoopLength = 0;
    storageAccess.release();
    return restored;
}

bool Looper::undoOrRedoLayer (int index)
{
    AudioStorageGuard storageAccess (*this);
    auto& layer = getLayer (index);

    // A take that Clear had removed needs its loop back, or it cannot be played and the
    // next Record would throw it away.
    if (layer.undo())
    {
        if (layer.hasContent() && clearedLoopLength > 0 && loopLength.load (std::memory_order_relaxed) <= 0)
            loopLength.store (clearedLoopLength, std::memory_order_relaxed);

        return true;
    }

    if (! layer.redo())
        return false;

    // And the same button takes it away again: only redoing a Clear leaves no take at all.
    if (std::none_of (layers.begin(), layers.end(), [] (const LoopLayer& l) { return l.hasContent(); }))
    {
        clearedLoopLength = loopLength.load (std::memory_order_relaxed);
        reset();
    }

    return true;
}

LoopLayer& Looper::getLayer (int index) noexcept
{
    return layers[(size_t) juce::jlimit (0, kMaxLayers - 1, index)];
}

const LoopLayer& Looper::getLayer (int index) const noexcept
{
    return layers[(size_t) juce::jlimit (0, kMaxLayers - 1, index)];
}

void Looper::setActiveLayer (int index) noexcept
{
    index = juce::jlimit (0, kMaxLayers - 1, index);
    const auto now = getState();

    // A take that is running goes on in the new layer, which needs its memory first.
    if ((now == State::recordingFirst || now == State::overdubbing) && ! layers[(size_t) index].ensureStorage())
        return;

    activeLayer.store (index, std::memory_order_relaxed);
}

int Looper::getNumRecordedLayers() const noexcept
{
    int count = 0;

    for (const auto& layer : layers)
        if (layer.hasContent())
            ++count;

    return count;
}

//==============================================================================
void Looper::press() noexcept
{
    switch (getState())
    {
        case State::stopped:
            // First press: start recording the loop that defines the length.
            if (getLoopLengthSamples() > 0)
            {
                // A loop already exists, so this is a play command.
                playPosition.store (0, std::memory_order_relaxed);
                state.store ((int) State::playing, std::memory_order_relaxed);
            }
            else
            {
                {
                    // With no loop there is nothing to add to: a take stopped before it was
                    // closed must not sound under this one.
                    AudioStorageGuard storageAccess (*this);
                    drainPendingMidi();

                    for (auto& layer : layers)
                        layer.discardTake();

                    growWhileLocked (defaultLengthSamples.load (std::memory_order_relaxed));

                    if (! layers[(size_t) getActiveLayer()].ensureStorage())
                        break;
                }

                playPosition.store (0, std::memory_order_relaxed);
                state.store ((int) State::recordingFirst, std::memory_order_relaxed);
            }
            break;

        case State::recordingFirst:
            // Second press closes the loop. The audio thread does it at the next
            // bar line when the metronome is running, so it lands on the beat.
            pendingClose.store (true, std::memory_order_relaxed);
            break;

        case State::playing:
        {
            // Third press overdubs onto the next free layer.
            int next = getActiveLayer();

            for (int i = 0; i < kMaxLayers; ++i)
            {
                const int candidate = (getActiveLayer() + 1 + i) % kMaxLayers;

                if (! layers[(size_t) candidate].hasContent())
                {
                    next = candidate;
                    break;
                }
            }

            if (! layers[(size_t) next].ensureStorage())
                break;

            setActiveLayer (next);
            state.store ((int) State::overdubbing, std::memory_order_relaxed);
            break;
        }

        case State::overdubbing:
            state.store ((int) State::playing, std::memory_order_relaxed);
            break;

        default:
            break;
    }
}

void Looper::stop() noexcept
{
    state.store ((int) State::stopped, std::memory_order_relaxed);
    playPosition.store (0, std::memory_order_relaxed);
    pendingClose.store (false, std::memory_order_relaxed);
}

//==============================================================================
void Looper::processBlock (juce::AudioBuffer<float>& buffer, int numSamples) noexcept
{
    if (buffer.getNumChannels() < 2 || numSamples <= 0)
        return;

    detail::StorageAccessGate::CallbackAccess callbackAccess (storageGate);

    if (! callbackAccess || capacity <= 0)
        return;

    const auto currentState = getState();

    if (currentState == State::stopped)
        return;

    auto* left = buffer.getWritePointer (0);
    auto* right = buffer.getWritePointer (1);

    if (currentState == State::recordingFirst && recordStartDelay > 0)
    {
        const int skip = juce::jmin (recordStartDelay, numSamples);
        recordStartDelay -= skip;

        if (skip == numSamples)
            return;

        left += skip;
        right += skip;
        numSamples -= skip;
    }

    const int position = getPlayPosition();
    const int length = getLoopLengthSamples();

    if (currentState == State::overdubbing && length > 0)
    {
        auto& active = layers[(size_t) getActiveLayer()];

        for (int offset = 0; offset < numSamples; offset += kOverdubChunk)
        {
            const int n = juce::jmin (kOverdubChunk, numSamples - offset);
            const int at = (position + offset) % length;

            std::copy (left + offset, left + offset + n, overdubL.begin());
            std::copy (right + offset, right + offset + n, overdubR.begin());

            for (auto& layer : layers)
                layer.playInto (left + offset, right + offset, at, n, length);

            active.record (overdubL.data(), overdubR.data(), at, n, length);
        }
    }
    else
    {
        if (currentState == State::recordingFirst)
            layers[(size_t) getActiveLayer()].record (left, right, position, numSamples);

        if (currentState != State::recordingFirst && length > 0)
            for (auto& layer : layers)
                layer.playInto (left, right, position, numSamples, length);
    }

    int next = position + numSamples;

    if (currentState == State::recordingFirst)
    {
        const int fixedLength = defaultLengthSamples.load (std::memory_order_relaxed);

        if (fixedLength > 0 && next >= juce::jmin (fixedLength, capacity))
        {
            const int closeAt = juce::jlimit (1, capacity, fixedLength);

            loopLength.store (closeAt, std::memory_order_relaxed);
            layers[(size_t) getActiveLayer()].setRecordedSamples (closeAt);
            pendingClose.store (false, std::memory_order_relaxed);
            state.store ((int) State::playing, std::memory_order_relaxed);
            next -= closeAt;
        }
        else if (pendingClose.load (std::memory_order_relaxed))
        {
            const int bar = barLengthSamples.load (std::memory_order_relaxed);

            int closeAt = next;

            if (bar > 0)
            {
                const int bars = juce::jmax (1, (int) std::round ((double) next / (double) bar));
                closeAt = bars * bar;
            }

            closeAt = juce::jlimit (1, capacity, closeAt);

            loopLength.store (closeAt, std::memory_order_relaxed);
            layers[(size_t) getActiveLayer()].setRecordedSamples (closeAt);

            pendingClose.store (false, std::memory_order_relaxed);
            state.store ((int) State::playing, std::memory_order_relaxed);

            next = 0;
        }
        else if (next >= capacity)
        {
            loopLength.store (capacity, std::memory_order_relaxed);
            layers[(size_t) getActiveLayer()].setRecordedSamples (capacity);
            state.store ((int) State::playing, std::memory_order_relaxed);
            next = 0;
        }
    }
    else if (length > 0 && next >= length)
    {
        next -= length;
    }

    playPosition.store (juce::jlimit (0, juce::jmax (1, capacity) - 1, next),
                        std::memory_order_relaxed);

}

void Looper::renderPlaybackMidi (juce::MidiBuffer& out, int numSamples) const noexcept
{
    if (numSamples <= 0)
        return;

    detail::StorageAccessGate::CallbackAccess callbackAccess (storageGate);

    if (! callbackAccess)
        return;

    const auto currentState = getState();
    const int length = getLoopLengthSamples();

    if ((currentState != State::playing && currentState != State::overdubbing) || length <= 0)
        return;

    const int position = getPlayPosition();

    for (const auto& layer : layers)
    {
        if (! layer.hasContent() || layer.isMuted()
              || pendingPerLayer[(size_t) (&layer - layers.data())].load (std::memory_order_acquire) != 0
              || (currentState == State::overdubbing && (int) (&layer - layers.data()) == getActiveLayer()))
            continue;

        const auto& sequence = layer.getMidi();

        for (int piece = 0; piece < 2; ++piece)
        {
            const int from = piece == 0 ? position : 0;
            const int to = piece == 0 ? juce::jmin (length, position + numSamples) : position + numSamples - length;
            const int shift = piece == 0 ? -position : length - position;

            if (to <= from)
                continue;

            for (int i = sequence.getNextIndexAtTime ((double) from); i < sequence.getNumEvents(); ++i)
            {
                const auto* e = sequence.getEventPointer (i);
                const double t = e->message.getTimeStamp();

                if (t >= (double) to)
                    break;

                if (e->message.isNoteOnOrOff())
                    out.addEvent (e->message, juce::jlimit (0, numSamples - 1, (int) t + shift));
            }
        }
    }

}

void Looper::captureMidi (const juce::MidiBuffer& midi, int numSamples) noexcept
{
    juce::ignoreUnused (numSamples);

    detail::StorageAccessGate::CallbackAccess callbackAccess (storageGate);

    if (! callbackAccess)
        return;

    const auto currentState = getState();

    if (currentState != State::recordingFirst && currentState != State::overdubbing)
        return;

    const int layer = getActiveLayer();
    const int position = getPlayPosition();

    for (const auto metadata : midi)
    {
        if (metadata.numBytes <= 0 || metadata.numBytes > 3)
            continue;

        const auto scope = midiFifo.write (1);

        if (scope.blockSize1 + scope.blockSize2 == 0)
            break;

        auto& e = pendingMidi[(size_t) (scope.blockSize1 > 0 ? scope.startIndex1 : scope.startIndex2)];
        e.layer = layer;
        e.position = position + metadata.samplePosition;
        e.size = metadata.numBytes;
        std::memcpy (e.bytes, metadata.data, (size_t) metadata.numBytes);
        pendingPerLayer[(size_t) juce::jlimit (0, kMaxLayers - 1, layer)].fetch_add (1, std::memory_order_relaxed);
    }

}

void Looper::drainPendingMidi()
{
    const auto scope = midiFifo.read (midiFifo.getNumReady());

    auto take = [this] (int start, int count)
    {
        for (int i = start; i < start + count; ++i)
        {
            const auto& e = pendingMidi[(size_t) i];

            if (juce::isPositiveAndBelow (e.layer, kMaxLayers))
                layers[(size_t) e.layer].getMidi().addEvent (juce::MidiMessage (e.bytes, e.size),
                                                             (double) e.position);

            // FEAT-JAM: the audio thread reads this layer again once its events are in.
            pendingPerLayer[(size_t) juce::jlimit (0, kMaxLayers - 1, e.layer)].fetch_sub (1, std::memory_order_release);
        }
    };

    take (scope.startIndex1, scope.blockSize1);
    take (scope.startIndex2, scope.blockSize2);
}

//==============================================================================
namespace
{
    // The layer audio a saved loop's manifest names, plain file names only.
    juce::StringArray layerFilesNamedBy (const juce::File& manifest)
    {
        juce::StringArray names;

        if (! manifest.existsAsFile())
            return names;

        const auto parsed = juce::JSON::parse (UntrustedText::loadFile (manifest));

        if (const auto* layers = parsed.getProperty ("layers", {}).getArray())
            for (const auto& layer : *layers)
            {
                const auto name = layer.getProperty ("audio", {}).toString();

                if (name.startsWithIgnoreCase ("layer") && name.endsWithIgnoreCase (".wav")
                    && ! name.containsAnyOf ("/\\"))
                    names.add (name);
            }

        return names;
    }

    /*  `outputCount` samples of a loop at another rate. `ratio` is input
        samples per output sample; the source low-passes when reducing. */
    juce::AudioBuffer<float> resampleLoop (juce::AudioBuffer<float>& input, double ratio, int outputCount)
    {
        juce::AudioBuffer<float> output (2, juce::jmax (0, outputCount));

        if (outputCount <= 0)
            return output;

        juce::MemoryAudioSource source (input, false, true);
        juce::ResamplingAudioSource resampler (&source, false, 2);
        resampler.setResamplingRatio (ratio);
        resampler.prepareToPlay (512, 1.0);

        // Run the filter in on the loop's own tail, so the seam has no fade-in.
        const int preroll = 1024;
        const auto lead = (juce::int64) std::llround (preroll * ratio) % input.getNumSamples();
        source.setNextReadPosition ((input.getNumSamples() - lead) % input.getNumSamples());

        juce::AudioBuffer<float> discarded (2, preroll);
        resampler.getNextAudioBlock (juce::AudioSourceChannelInfo (discarded));
        resampler.getNextAudioBlock (juce::AudioSourceChannelInfo (output));
        return output;
    }

    /*  The events from `start` on, re-timed to it. What was held or set
        before it (notes, controllers, pitch wheel, program) is restated at 0. */
    juce::MidiMessageSequence midiFrom (const juce::MidiMessageSequence& all, double start)
    {
        if (start <= 0.0)
            return all;

        std::vector<std::pair<int, juce::MidiMessage>> state;   // in the order last set

        auto forget = [&state] (int key)
        {
            state.erase (std::remove_if (state.begin(), state.end(),
                                         [key] (const auto& s) { return s.first == key; }),
                         state.end());
        };

        juce::MidiMessageSequence out;
        int i = 0;

        for (; i < all.getNumEvents() && all.getEventTime (i) < start; ++i)
        {
            const auto& m = all.getEventPointer (i)->message;
            const int channel = m.getChannel() << 8;
            int key = -1;

            if (m.isNoteOnOrOff())                                  key = 0x10000 | channel | m.getNoteNumber();
            else if (m.isController() && m.getControllerNumber() < 120) key = 0x20000 | channel | m.getControllerNumber();
            else if (m.isProgramChange())                           key = 0x30000 | channel;
            else if (m.isPitchWheel())                              key = 0x40000 | channel;
            else if (m.isAllNotesOff() || m.isAllSoundOff())
                for (int note = 0; note < 128; ++note)
                    forget (0x10000 | channel | note);

            if (key < 0)
                continue;

            forget (key);

            if (! m.isNoteOff())
                state.emplace_back (key, m);
        }

        // Settings first, so the held notes sound with them.
        for (const bool notes : { false, true })
            for (const auto& s : state)
                if (s.second.isNoteOn() == notes)
                    out.addEvent (s.second, -s.second.getTimeStamp());

        for (; i < all.getNumEvents(); ++i)
            out.addEvent (all.getEventPointer (i)->message, -start);

        return out;
    }

    bool writeWav (const juce::File& file, const juce::AudioBuffer<float>& buffer,
                   int numSamples, double sampleRate)
    {
        if (numSamples <= 0)
            return false;

        juce::WavAudioFormat format;
        const auto options = juce::AudioFormatWriterOptions {}
                                 .withSampleRate (sampleRate)
                                 .withNumChannels (buffer.getNumChannels())
                                 .withBitsPerSample (24);
        return writeAudioFile (file, format, options, buffer, numSamples) == AudioFileWriteResult::success;
    }
}

bool Looper::writeLayersToFile (const juce::File& file,
                                const juce::Array<int>& layerIndices) const
{
    const int length = getLoopLengthSamples();

    if (length <= 0 || layerIndices.isEmpty())
        return false;

    AudioStorageGuard storageAccess (*this);

    juce::AudioBuffer<float> mix (2, length);
    mix.clear();

    for (int index : layerIndices)
    {
        const auto& layer = getLayer (index);

        if (! layer.hasContent())
            continue;

        const int count = juce::jmin (length, layer.getRecordedSamples());

        const double gain = dbToGain (layer.getLevelDb());
        const double panPosition = (layer.getPan() + 1.0) * 0.25 * juce::MathConstants<double>::pi;

        const double panL = std::cos (panPosition) * juce::MathConstants<double>::sqrt2;
        const double panR = std::sin (panPosition) * juce::MathConstants<double>::sqrt2;

        mix.addFrom (0, 0, layer.readLeft(), count, (float) (gain * panL));
        mix.addFrom (1, 0, layer.readRight(), count, (float) (gain * panR));
    }

    storageAccess.release();
    return writeWav (file, mix, length, sr);
}

bool Looper::exportMixdown (const juce::File& file) const
{
    juce::Array<int> all;

    for (int i = 0; i < kMaxLayers; ++i)
        if (getLayer (i).hasContent() && ! getLayer (i).isMuted())
            all.add (i);

    return writeLayersToFile (file, all);
}

bool Looper::exportStems (const juce::File& directory) const
{
    if (getLoopLengthSamples() <= 0)
        return false;

    directory.createDirectory();

    bool wroteAny = false, failed = false;

    for (int i = 0; i < kMaxLayers; ++i)
    {
        if (! getLayer (i).hasContent())
            continue;

        juce::Array<int> one;
        one.add (i);

        if (writeLayersToFile (directory.getChildFile ("Layer " + juce::String (i + 1) + ".wav"), one))
            wroteAny = true;
        else
            failed = true;
    }

    return wroteAny && ! failed;
}

//==============================================================================
juce::File Looper::getUserDirectory()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
             .getChildFile ("Luthier")
             .getChildFile ("Loops");
}

bool Looper::save (const juce::File& file) const
{
    struct LayerSnapshot
    {
        juce::var settings;
        juce::AudioBuffer<float> audio;
        juce::MidiMessageSequence midi;
        bool hasContent = false;
    };

    const auto folder = file.getParentDirectory()
                          .getChildFile (file.getFileNameWithoutExtension());
    if (folder.createDirectory().failed())
        return false;

    std::array<LayerSnapshot, kMaxLayers> snapshots;
    int length = 0;
    bool snapshotOk = true;

    AudioStorageGuard storageAccess (*this);

    try
    {
        const_cast<Looper*> (this)->drainPendingMidi();
        length = getLoopLengthSamples();

        if (length > 0)
        {
            for (int i = 0; i < kMaxLayers; ++i)
            {
                const auto& layer = getLayer (i);
                auto& snapshot = snapshots[(size_t) i];

                snapshot.settings = layer.settingsToVar();
                snapshot.hasContent = layer.hasContent();

                if (! snapshot.hasContent)
                    continue;

                const int count = juce::jmin (length, layer.getRecordedSamples());
                snapshot.audio.setSize (2, count, false, true, false);
                snapshot.audio.copyFrom (0, 0, layer.readLeft(), count);
                snapshot.audio.copyFrom (1, 0, layer.readRight(), count);
                snapshot.midi = layer.getMidi();
            }
        }
    }
    catch (...)
    {
        snapshotOk = false;
    }

    storageAccess.release();

    if (! snapshotOk || length <= 0)
        return false;

    juce::var document (new juce::DynamicObject());
    auto* root = document.getDynamicObject();

    root->setProperty ("format", "luthierloop");
    root->setProperty ("sampleRate", sr);
    root->setProperty ("loopLength", length);

    juce::Array<juce::var> layerArray;

    /*  A loop already saved here stays whole until the new manifest is
        published: its audio is never written over, only replaced by name. */
    const auto manifest = folder.getChildFile ("loop.json");
    const auto previous = layerFilesNamedBy (manifest);
    juce::StringArray superseded;
    juce::Array<juce::File> created;

    auto abandon = [&created]
    {
        for (const auto& added : created)
            added.deleteFile();

        return false;
    };

    for (int i = 0; i < kMaxLayers; ++i)
    {
        auto& snapshot = snapshots[(size_t) i];
        auto* entry = snapshot.settings.getDynamicObject();

        if (entry == nullptr)
            continue;

        if (snapshot.hasContent)
        {
            const auto stem = "layer" + juce::String (i + 1);
            auto audioName = stem + ".wav";
            auto target = folder.getChildFile (audioName);

            if (target.exists() && ! target.existsAsFile())
                return abandon();

            if (target.existsAsFile() && previous.contains (audioName, true))
                for (int n = 2; target.exists(); ++n)
                {
                    audioName = stem + "-" + juce::String (n) + ".wav";
                    target = folder.getChildFile (audioName);
                }

            const bool isNew = ! target.existsAsFile();

            if (! writeWav (target, snapshot.audio, snapshot.audio.getNumSamples(), sr))
                return abandon();

            if (isNew)
                created.add (target);

            // Only a file this layer now replaces is deleted.
            for (const auto& old : previous)
                if (old.equalsIgnoreCase (stem + ".wav") || old.startsWithIgnoreCase (stem + "-"))
                    if (! old.equalsIgnoreCase (audioName))
                        superseded.add (old);

            entry->setProperty ("audio", audioName);

            juce::Array<juce::var> events;

            for (int e = 0; e < snapshot.midi.getNumEvents(); ++e)
            {
                const auto* event = snapshot.midi.getEventPointer (e);

                if (event == nullptr)
                    continue;

                auto* midiEntry = new juce::DynamicObject();
                midiEntry->setProperty ("t", event->message.getTimeStamp());
                midiEntry->setProperty ("b", juce::String::toHexString (
                    event->message.getRawData(), event->message.getRawDataSize(), 0));

                events.add (juce::var (midiEntry));
            }

            entry->setProperty ("midi", events);
        }

        layerArray.add (snapshot.settings);
    }

    root->setProperty ("layers", layerArray);

    const auto text = juce::JSON::toString (document, false);

    if (! MidiFileWriter::replaceWith (manifest, [&text] (juce::OutputStream& out)
                                       {
                                           return out.writeText (text, false, false, "\r\n");
                                       }))
        return abandon();

    for (const auto& old : superseded)
        folder.getChildFile (old).deleteFile();

    return true;
}

int Looper::importLayer (int layerIndex, const juce::AudioBuffer<float>& source)
{
    if (! juce::isPositiveAndBelow (layerIndex, kMaxLayers) || source.getNumChannels() == 0)
        return 0;

    stop();
    AudioStorageGuard storageAccess (*this);

    growWhileLocked (source.getNumSamples());

    auto& layer = getLayer (layerIndex);
    const int count = juce::jmin (capacity, source.getNumSamples(), layer.getAudio().getNumSamples());

    layer.getAudio().clear();

    for (int ch = 0; ch < juce::jmin (2, layer.getAudio().getNumChannels()); ++ch)
        layer.getAudio().copyFrom (ch, 0, source, juce::jmin (ch, source.getNumChannels() - 1), 0, count);

    layer.setRecordedSamples (count);

    bool others = false;

    for (int i = 0; i < kMaxLayers; ++i)
        others = others || (i != layerIndex && getLayer (i).hasContent());

    if (! others || loopLength.load (std::memory_order_relaxed) <= 0)
        loopLength.store (count, std::memory_order_relaxed);

    storageAccess.release();
    return count;
}

bool Looper::load (const juce::File& file)
try
{
    const auto folder = file.isDirectory()
                          ? file
                          : file.getParentDirectory().getChildFile (
                                file.getFileNameWithoutExtension());

    const auto json = folder.getChildFile ("loop.json");

    if (! json.existsAsFile())
        return false;

    const auto parsed = juce::JSON::parse (UntrustedText::loadFile (json));
    auto* root = parsed.getDynamicObject();

    if (root == nullptr)
        return false;

    // A loop keeps its pitch and length in seconds at any session rate.
    double storedRate = (double) root->getProperty ("sampleRate");

    if (! std::isfinite (storedRate) || storedRate <= 0.0)
        storedRate = sr;

    const bool retime = std::abs (storedRate - sr) >= 0.5;
    const double timeScale = retime ? sr / storedRate : 1.0;
    const double wantedLength = juce::jmax (0, (int) root->getProperty ("loopLength")) * timeScale;

    const auto* layerArray = root->getProperty ("layers").getArray();
    const int numEntries = layerArray != nullptr ? juce::jmin (kMaxLayers, layerArray->size()) : 0;

    // Decoded and resampled before the current loop is touched.
    AudioStorageGuard storageAccess (*this);
    growWhileLocked (std::round (wantedLength));

    const int length = (int) juce::jmin ((double) capacity, std::round (wantedLength));
    bool truncated = wantedLength > (double) capacity + 0.5;
    std::array<juce::AudioBuffer<float>, kMaxLayers> decoded;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    for (int i = 0; i < numEntries; ++i)
    {
        const auto audioName = (*layerArray)[i].getProperty ("audio", {}).toString();

        if (audioName.isEmpty())
            continue;

        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (folder.getChildFile (audioName)));

        if (reader == nullptr)
            continue;

        const double fileRate = reader->sampleRate > 0.0 ? reader->sampleRate : storedRate;
        const double scaled = (double) reader->lengthInSamples * sr / fileRate;
        truncated = truncated || scaled > (double) capacity + 0.5;

        if (std::abs (fileRate - sr) < 0.5)
        {
            const int count = (int) juce::jmin ((juce::int64) capacity, reader->lengthInSamples);
            decoded[(size_t) i].setSize (2, count);
            reader->read (&decoded[(size_t) i], 0, count, 0, true, true);
            continue;
        }

        const int inputCount = (int) juce::jmin ((double) reader->lengthInSamples,
                                                 std::ceil (capacity * fileRate / sr) + 1.0);
        if (inputCount <= 0)
            continue;

        juce::AudioBuffer<float> input (2, inputCount);
        reader->read (&input, 0, inputCount, 0, true, true);

        // A layer that spans the loop gets exactly the loop's new length,
        // so rounding leaves no gap at the seam.
        const bool wholeLoop = length > 0 && scaled + 1.5 >= wantedLength;
        const int outputCount = wholeLoop ? length : (int) juce::jmin ((double) capacity, std::round (scaled));
        decoded[(size_t) i] = resampleLoop (input, fileRate / sr, outputCount);
    }

    const int previousLength = loopLength.load (std::memory_order_relaxed);
    reset();
    clearStorageWhileLocked (previousLength);

    loopLength.store (length, std::memory_order_relaxed);
    lastLoadTruncated = truncated;

    if (layerArray == nullptr)
        return length > 0;

    for (int i = 0; i < numEntries; ++i)
    {
        auto& layer = getLayer (i);

        layer.settingsFromVar ((*layerArray)[i]);

        auto* entry = (*layerArray)[i].getDynamicObject();

        if (entry == nullptr)
            continue;

        const auto& audio = decoded[(size_t) i];

        if (audio.getNumSamples() > 0)
        {
            const int count = juce::jmin (audio.getNumSamples(), layer.getAudio().getNumSamples());

            for (int ch = 0; ch < juce::jmin (2, layer.getAudio().getNumChannels()); ++ch)
                layer.getAudio().copyFrom (ch, 0, audio, ch, 0, count);

            layer.setRecordedSamples (count);
        }

        if (const auto* events = entry->getProperty ("midi").getArray())
        {
            for (const auto& event : *events)
            {
                auto* midiEntry = event.getDynamicObject();

                if (midiEntry == nullptr)
                    continue;

                juce::MemoryBlock bytes;
                bytes.loadFromHexString (midiEntry->getProperty ("b").toString());

                if (bytes.getSize() == 0)
                    continue;

                double time = (double) midiEntry->getProperty ("t");

                if (retime)
                    time = juce::jlimit (0.0, (double) juce::jmax (0, length - 1), std::round (time * timeScale));

                layer.getMidi().addEvent (
                    juce::MidiMessage (bytes.getData(), (int) bytes.getSize(), time));
            }
        }
    }

    return true;
}
catch (const std::bad_alloc&)
{
    return false;
}

//==============================================================================
SessionRecorder::SessionRecorder() = default;
SessionRecorder::~SessionRecorder() = default;

void SessionRecorder::prepareForHost (double sampleRate)
{
    if (! std::isfinite (sampleRate) || sampleRate <= 0.0 || sampleRate == sr)
        return;

    const double minutes = getCapacityMinutes();
    if (capacity > 0)
    {
        // prepare() clears both audio and MIDI: never label old-rate samples
        // with the new rate, even when growing the ring cannot allocate.
        if (! prepare (sampleRate, minutes))
            reset();
    }
    else
    {
        detail::StorageAccessGate::ExclusiveAccess storageAccess (storageGate);
        sr = sampleRate;
        resetWhileExclusive();
    }
}

bool SessionRecorder::prepare (double sampleRate, double minutes)
{
    if (! std::isfinite (sampleRate) || sampleRate <= 0.0 || ! std::isfinite (minutes))
        return false;

    detail::StorageAccessGate::ExclusiveAccess storageAccess (storageGate);
    sr = juce::jmax (1.0, sampleRate);
    const double clamped = juce::jlimit (1.0, 240.0, minutes);
    constexpr int kMaxSamples = 1 << 26; // 64 M frames: about 23 minutes at 48 kHz.
    // Clamp in floating point before conversion, including extreme input rates.
    const int wanted = (int) juce::jmin (clamped * 60.0 * sr, (double) kMaxSamples);
    try
    {
        ring.setSize (2, wanted, false, true, false);
        capacity = wanted;
        ring.clear();
    }
    catch (...)
    {
        capacity = 0;
        resetWhileExclusive();
        return false;
    }
    resetWhileExclusive();
    return true;
}

bool Looper::loadLayerAudio (int layerIndex, const juce::AudioBuffer<float>& source)
{
    if (capacity <= 0 || source.getNumSamples() <= 0 || getState() != State::stopped
        || ! juce::isPositiveAndBelow (layerIndex, kMaxLayers))
        return false;

    AudioStorageGuard storageAccess (*this);

    int length = loopLength.load (std::memory_order_relaxed);

    if (length <= 0)
    {
        growWhileLocked (source.getNumSamples());
        length = juce::jmin (capacity, source.getNumSamples());
    }

    auto& layer = layers[(size_t) layerIndex];

    if (! layer.ensureStorage())
        return false;

    loopLength.store (length, std::memory_order_relaxed);

    const auto mode = layer.getMode();
    layer.setMode (LayerMode::replace);

    juce::AudioBuffer<float> fitted (2, length);
    fitted.clear();

    for (int c = 0; c < 2; ++c)
        fitted.copyFrom (c, 0, source, juce::jmin (c, source.getNumChannels() - 1), 0,
                         juce::jmin (length, source.getNumSamples()));

    layer.record (fitted.getReadPointer (0), fitted.getReadPointer (1), 0, length);
    layer.setRecordedSamples (length);
    layer.setMode (mode);

    storageAccess.release();
    return true;
}

void SessionRecorder::reset() noexcept
{
    detail::StorageAccessGate::ExclusiveAccess storageAccess (storageGate);
    resetWhileExclusive();
}

void SessionRecorder::resetWhileExclusive() noexcept
{
    resetCount.fetch_add (1);
    writePosition.store (0, std::memory_order_relaxed);
    recorded.store (0, std::memory_order_relaxed);
    samplesSeen.store (0, std::memory_order_relaxed);

    const juce::ScopedLock sl (midiLock);
    midiFifo.reset();
    midi.clear();
}

void SessionRecorder::captureBlock (const juce::AudioBuffer<float>& audio,
                                    const juce::MidiBuffer& incoming, int numSamples) noexcept
{
    detail::StorageAccessGate::CallbackAccess callbackAccess (storageGate);
    if (! callbackAccess)
        return;
    numSamples = juce::jlimit (0, audio.getNumSamples(), numSamples);
    captureMidiWhileAdmitted (incoming, numSamples);
    processAudioWhileAdmitted (audio, numSamples);
}

void SessionRecorder::processBlock (const juce::AudioBuffer<float>& buffer, int numSamples) noexcept
{
    detail::StorageAccessGate::CallbackAccess callbackAccess (storageGate);
    if (callbackAccess)
        processAudioWhileAdmitted (buffer, juce::jlimit (0, buffer.getNumSamples(), numSamples));
}

void SessionRecorder::processAudioWhileAdmitted (const juce::AudioBuffer<float>& buffer,
                                                int numSamples) noexcept
{
    // MODEL-GAPS: MIDI only - the clock runs, so the MIDI keeps its place.
    if (isEnabled() && ! isRecordingAudio())
    {
        samplesSeen.fetch_add (numSamples, std::memory_order_relaxed);
        return;
    }

    if (! isEnabled() || buffer.getNumChannels() < 1)
        return;

    if (capacity <= 0)
        return;

    // Nothing here allocates: the ring exists, and this is a copy into it.
    int position = juce::jlimit (0, capacity - 1, writePosition.load (std::memory_order_relaxed));

    const auto* srcL = buffer.getReadPointer (0);
    const auto* srcR = buffer.getNumChannels() > 1 ? buffer.getReadPointer (1) : srcL;

    auto* destL = ring.getWritePointer (0);
    auto* destR = ring.getWritePointer (1);

    for (int i = 0; i < numSamples; ++i)
    {
        destL[position] = srcL[i];
        destR[position] = srcR[i];

        if (++position >= capacity)
            position = 0;
    }

    writePosition.store (position, std::memory_order_relaxed);
    recorded.store (juce::jmin (capacity.load (std::memory_order_relaxed), recorded.load (std::memory_order_relaxed) + numSamples),
                    std::memory_order_relaxed);

    samplesSeen.fetch_add (numSamples, std::memory_order_relaxed);
}

void SessionRecorder::captureMidi (const juce::MidiBuffer& incoming, int numSamples) noexcept
{
    detail::StorageAccessGate::CallbackAccess callbackAccess (storageGate);
    if (callbackAccess)
        captureMidiWhileAdmitted (incoming, numSamples);
}

void SessionRecorder::captureMidiWhileAdmitted (const juce::MidiBuffer& incoming,
                                               int numSamples) noexcept
{
    if (! isEnabled() || ! isRecordingMidi())
        return;

    // MODEL-GAPS: into the fixed FIFO; the sequence (which allocates) is the
    // message thread's.
    for (const auto metadata : incoming)
    {
        if (metadata.numBytes <= 0 || metadata.numBytes > 3
            || metadata.samplePosition < 0 || metadata.samplePosition >= numSamples)
            continue;

        const auto scope = midiFifo.write (1);

        if (scope.blockSize1 + scope.blockSize2 == 0)
            return;   // full: the drain is late; dropping is better than blocking

        auto& q = midiQueue[(size_t) (scope.blockSize1 > 0 ? scope.startIndex1 : scope.startIndex2)];
        q.sample = samplesSeen.load (std::memory_order_relaxed) + metadata.samplePosition;
        q.size = metadata.numBytes;
        std::memcpy (q.bytes, metadata.data, (size_t) metadata.numBytes);
    }
}

void SessionRecorder::drainMidiLocked() const
{
    const auto scope = midiFifo.read (midiFifo.getNumReady());

    auto take = [this] (int start, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            const auto& q = midiQueue[(size_t) (start + i)];
            midi.addEvent (juce::MidiMessage (q.bytes, q.size, (double) q.sample));
        }
    };

    take (scope.startIndex1, scope.blockSize1);
    take (scope.startIndex2, scope.blockSize2);
}

int SessionRecorder::importMidi (const juce::MidiMessageSequence& sequence)
{
    const juce::ScopedLock sl (midiLock);
    drainMidiLocked();

    const double after = juce::jmax ((double) samplesSeen.load (std::memory_order_relaxed),
                                     midi.getNumEvents() > 0 ? midi.getEndTime() + 1.0 : 0.0);
    int added = 0;

    for (int i = 0; i < sequence.getNumEvents(); ++i)
        if (const auto* e = sequence.getEventPointer (i))
        {
            midi.addEvent (e->message, after);
            ++added;
        }

    midi.updateMatchedPairs();
    return added;
}

void SessionRecorder::drainMidi()
{
    const juce::ScopedLock sl (midiLock);
    drainMidiLocked();
}

int SessionRecorder::getNumMidiEvents() const
{
    const juce::ScopedLock sl (midiLock);
    drainMidiLocked();
    return midi.getNumEvents();
}

bool SessionRecorder::stop (const juce::File& directory)
{
    const bool wasOn = isEnabled();
    setEnabled (false);

    if (! wasOn || ! autoSaveOnStop)
        return false;

    return saveLastTake (directory);
}

bool SessionRecorder::saveLastTake (const juce::File& directory, double seconds,
                                    const MidiExportOptions* midiOptions) const
{
    lastSaved.clear();
    missedAudio = missedMidi = false;
    ++saveSerial;

    // Snapshot audio and MIDI under the same admission barrier. File writing
    // happens after release, so slow storage never suspends capture for disk I/O.
    juce::AudioBuffer<float> take;
    juce::MidiMessageSequence midiTake;
    double takeRate = 44100.0;
    int wanted = 0;
    {
        detail::StorageAccessGate::ExclusiveAccess storageAccess (storageGate);
        const juce::ScopedLock sl (midiLock);
        drainMidiLocked();
        takeRate = sr;
        const int available = recorded.load (std::memory_order_relaxed);
        if (isRecordingAudio() && available > 0 && capacity > 0)
        {
            wanted = available;
            if (std::isfinite (seconds) && seconds > 0.0)
                wanted = (int) juce::jmin ((double) available, seconds * takeRate);
            take.setSize (2, wanted);
            int readAt = writePosition.load (std::memory_order_relaxed) - wanted;
            if (readAt < 0)
                readAt += capacity;
            for (int i = 0; i < wanted; ++i)
            {
                take.setSample (0, i, ring.getSample (0, readAt));
                take.setSample (1, i, ring.getSample (1, readAt));
                if (++readAt >= capacity)
                    readAt = 0;
            }
        }
        savedMidiCount = midi.getNumEvents();
        savedResetCount = resetCount.load();
        // The MIDI is cut to the span of the audio beside it, on its clock.
        if (isRecordingMidi())
            midiTake = wanted > 0 ? midiFrom (midi, (double) (samplesSeen.load (std::memory_order_relaxed) - wanted))
                                  : midi;
    }
    const bool haveAudio = wanted > 0;
    const bool haveMidi = midiTake.getNumEvents() > 0;
    if (! haveAudio && ! haveMidi)
        return false;
    if (directory.createDirectory().failed())
    {
        missedAudio = haveAudio;
        missedMidi = haveMidi;
        return false;
    }
    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S");

    // Each instance can save into the same folder during the same clock tick.
    const auto stem = "session-" + stamp + "-" + juce::Uuid().toString();
    const auto wavTarget = directory.getChildFile (stem + ".wav");
    const auto midiTarget = directory.getChildFile (stem + ".mid");
    const bool wroteAudio = haveAudio && writeWav (wavTarget, take, wanted, takeRate);

    if (wroteAudio)
        lastSaved.add (wavTarget);

    // And the MIDI beside it.
    bool wroteMidi = false;

    {
        if (haveMidi && midiOptions != nullptr)
        {
            // SPEC-SWEEP MX-25: the take's events are on its own sample clock,
            // at the 120 bpm the bare file below assumes too.
            MidiPerformance performance (takeRate);
            performance.setTempo (120.0);

            for (int i = 0; i < midiTake.getNumEvents(); ++i)
                if (const auto* event = midiTake.getEventPointer (i))
                    performance.addMessage ((juce::int64) event->message.getTimeStamp(), event->message);

            juce::String error;
            wroteMidi = MidiProfiles::exportToFile (performance, *midiOptions, midiTarget, &error);
        }
        else if (haveMidi)
        {
            juce::MidiFile midiFile;
            juce::MidiMessageSequence sequence (midiTake);

            // A MIDI file's timebase is ticks, not samples.
            constexpr int ticksPerQuarter = 960;
            const double ticksPerSample = (double) ticksPerQuarter * 2.0 / takeRate;

            juce::MidiMessageSequence scaled;

            for (int i = 0; i < sequence.getNumEvents(); ++i)
                if (const auto* event = sequence.getEventPointer (i))
                    scaled.addEvent (event->message,
                                     event->message.getTimeStamp() * ticksPerSample
                                       - event->message.getTimeStamp());

            midiFile.setTicksPerQuarterNote (ticksPerQuarter);
            midiFile.addTrack (scaled);

            wroteMidi = MidiFileWriter::write (midiTarget, midiFile);
        }
    }

    if (wroteMidi)
        lastSaved.add (midiTarget);

    missedAudio = haveAudio && ! wroteAudio;
    missedMidi = haveMidi && ! wroteMidi;

    return wroteAudio || wroteMidi;
}

void SessionRecorder::cleanUpOldTempFiles (const juce::File& directory, double olderThanHours)
{
    if (! directory.isDirectory())
        return;

    const auto cutoff = juce::Time::getCurrentTime()
                          - juce::RelativeTime::hours (olderThanHours);

    for (const auto& entry : juce::RangedDirectoryIterator (directory, false, "*"))
    {
        const auto file = entry.getFile();

        if (file.getLastModificationTime() < cutoff)
            file.deleteFile();
    }
}

juce::File SessionRecorder::getSessionDirectory()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
             .getChildFile ("Luthier")
             .getChildFile ("Sessions");
}

juce::File SessionRecorder::getTempDirectory()
{
    return getSessionDirectory().getChildFile ("tmp");
}

} // namespace luthier
