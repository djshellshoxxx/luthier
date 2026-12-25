#pragma once

/*  The looper and the session recorder (practice-tools.md sections 2 and 8).

    Both record the plugin's own output into a buffer that was allocated before
    the audio thread ever saw it, which is rule 5 of practice-tools 0 and rule 2
    of engine.md section 0. Nothing here allocates once prepare() has run:
    recording writes into a layer that already exists, and a layer that has not
    been used yet is silent rather than absent.

    practice-tools 2 asks for each layer to keep the MIDI alongside the audio, so
    that changing the tone re-renders the loop rather than replaying a recording
    of the old tone. The MIDI is captured here; the re-render is the caller's,
    because only the caller owns an engine to render with.
*/

#include "../DSP/Common/DspCommon.h"
#include "StorageAccessGate.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <atomic>
#include <vector>

namespace luthier
{

struct MidiExportOptions;   // SPEC-SWEEP MX-25

//==============================================================================
/** What a layer does when the loop comes round (practice-tools 2). */
enum class LayerMode
{
    overdub = 0,   ///< Adds to what is there.
    replace,       ///< Overwrites it.
    playOnce,      ///< Plays once, then mutes itself.
    numModes
};

const char* getLayerModeName (LayerMode mode) noexcept;

//==============================================================================
/** One recorded layer. */
class LoopLayer
{
public:
    /** practice-tools 2: undo and redo, per layer. One level each way is enough
        to cover the mistake a player actually makes, which is recording over a
        take they wanted. */
    static constexpr int kUndoDepth = 1;

    void prepare (int maxSamples);
    void reset() noexcept;

    /** As prepare(), without taking the memory: ensureStorage() does, on first use. */
    void reserve (int maxSamples);

    /*  The layer's own memory, cleared and paged in. Message thread: call it before the
        audio thread is told to record here, which never waits for it. False if there is
        no memory to have. */
    bool ensureStorage() noexcept;
    bool hasStorage() const noexcept { return stored.load (std::memory_order_acquire); }

    /** More room, keeping the take and its undo. False leaves the layer as it was.
        Message thread, with the audio thread kept out. */
    bool growTo (int maxSamples) noexcept;

    /** Drops a take that never became a loop; what undo holds stays. Message thread. */
    void discardTake();

    bool hasContent() const noexcept { return recordedSamples.load (std::memory_order_relaxed) > 0; }
    int getRecordedSamples() const noexcept { return recordedSamples.load (std::memory_order_relaxed); }

    //==========================================================================
    void setMode (LayerMode m) noexcept { mode.store ((int) m, std::memory_order_relaxed); }
    LayerMode getMode() const noexcept { return (LayerMode) mode.load (std::memory_order_relaxed); }

    void setLevelDb (double db) noexcept;
    double getLevelDb() const noexcept { return levelDb.load (std::memory_order_relaxed); }

    void setPan (double p) noexcept;
    double getPan() const noexcept { return pan.load (std::memory_order_relaxed); }

    void setMuted (bool m) noexcept { muted.store (m, std::memory_order_relaxed); }
    bool isMuted() const noexcept { return muted.load (std::memory_order_relaxed); }

    /** practice-tools 2: reverse and half-speed are audio-only, because
        re-rendering the MIDI at half speed would change its pitch. */
    void setReversed (bool r) noexcept { reversed.store (r, std::memory_order_relaxed); }
    bool isReversed() const noexcept { return reversed.load (std::memory_order_relaxed); }

    void setHalfSpeed (bool h) noexcept { halfSpeed.store (h, std::memory_order_relaxed); }
    bool isHalfSpeed() const noexcept { return halfSpeed.load (std::memory_order_relaxed); }

    void setLowCutHz (double hz) noexcept;
    void setHighCutHz (double hz) noexcept;

    double getLowCutHz() const noexcept { return lowCutHz.load (std::memory_order_relaxed); }
    double getHighCutHz() const noexcept { return highCutHz.load (std::memory_order_relaxed); }

    void prepareFilters (double sampleRate) noexcept;

    //==========================================================================
    /** Writes into the layer at `position`, mixing or replacing according to the
        mode. Audio thread. */
    /** Writes a block at `position`. With `wrapLength` > 0 (an overdub on a
        closed loop) the write wraps at the loop's end the way playback does. */
    void record (const float* left, const float* right, int position, int numSamples,
                 int wrapLength = 0) noexcept;

    /** Adds the layer's contribution into a stereo pair. Audio thread. */
    void playInto (float* left, float* right, int position, int numSamples,
                   int loopLength) noexcept;

    //==========================================================================
    /** Copies the layer's audio aside so it can be restored. Message thread. */
    void pushUndo();

    /** Not while the audio thread has the layer: a running looper goes through
        Looper::undoOrRedoLayer(). */
    bool undo();
    bool redo();

    bool canUndo() const noexcept { return undoFilled; }

    /** Sizes undo / redo to the layer on first use. Message thread. */
    void ensureHistoryBuffers();
    /** Empties the layer but keeps its audio in the undo buffer. Message thread. */
    void clearKeepingUndo();
    bool canRedo() const noexcept { return redoFilled; }

    //==========================================================================
    /** The MIDI recorded alongside the audio (practice-tools 2). */
    juce::MidiMessageSequence& getMidi() noexcept { return midi; }
    const juce::MidiMessageSequence& getMidi() const noexcept { return midi; }

    /** Null until the layer has been used. */
    const float* readLeft() const noexcept { return hasStorage() ? audio.getReadPointer (0) : nullptr; }
    const float* readRight() const noexcept { return hasStorage() ? audio.getReadPointer (1) : nullptr; }

    /** The layer's audio, to write into. Message thread. */
    juce::AudioBuffer<float>& getAudio() noexcept { ensureStorage(); return audio; }

    void setRecordedSamples (int samples) noexcept;

    juce::var settingsToVar() const;
    void settingsFromVar (const juce::var& state);

private:
    juce::AudioBuffer<float> audio, undoBuffer, redoBuffer;
    juce::MidiMessageSequence midi;

    int capacity = 0;
    std::atomic<bool> stored { false };   ///< `audio` is there; the audio thread touches it only then.
    std::atomic<int> recordedSamples { 0 };
    int undoSamples = 0, redoSamples = 0;
    bool undoFilled = false, redoFilled = false;

    std::atomic<int> mode { (int) LayerMode::overdub };
    std::atomic<double> levelDb { 0.0 };
    std::atomic<double> pan { 0.0 };
    std::atomic<bool> muted { false };
    std::atomic<bool> reversed { false };
    std::atomic<bool> halfSpeed { false };
    std::atomic<double> lowCutHz { 20.0 };
    std::atomic<double> highCutHz { 20000.0 };

    Biquad lowCutL, lowCutR, highCutL, highCutR;
    double lastLowCut = -1.0, lastHighCut = -1.0;
    double sr = 44100.0;

    /** Position in the layer's own audio, for half-speed playback, which reads
        at a fractional rate. */
    double readPosition = 0.0;

    /** Play-once layers mute themselves after one pass. */
    bool playedOnce = false;

    JUCE_LEAK_DETECTOR (LoopLayer)
};

//==============================================================================
class Looper
{
public:
    /** practice-tools 2: up to eight layers, and up to four minutes. */
    static constexpr int kMaxLayers = 8;
    static constexpr double kMaxLoopSeconds = 240.0;
    static constexpr double kMinLoopSeconds = 1.0;

    enum class State { stopped = 0, recordingFirst, playing, overdubbing };

    Looper();
    ~Looper();

    /*  Every layer's room, without its memory: a layer takes that on the message thread
        when it is first recorded or loaded into, so an instance whose looper is never
        used pays for none of the eight. `maxSeconds` is how long a loop the player closes
        may get; a longer default length, or a longer loop from a file, makes the room it
        needs. The same call again keeps the take. Audio stopped. */
    void prepare (double sampleRate, double maxSeconds = kMaxLoopSeconds);

    void reset() noexcept;

    //==========================================================================
    State getState() const noexcept { return (State) state.load (std::memory_order_relaxed); }

    /** The transport: one button, which is how a looper pedal works. First press
        records, second closes the loop and plays, third overdubs. Message thread:
        the layer it is about to record into gets its memory here. */
    void press() noexcept;

    void stop() noexcept;

    /*  Empties every layer, keeping each one's audio in its undo buffer so a
        clear can be taken back (action-and-undo.md 3.14: deleting a layer is
        restorable, recording one is not). Message thread. */
    void clear();

    /** Puts back what the last clear() removed. False if nothing to restore. */
    bool restoreCleared();

    /** Undoes a layer's last change or, with nothing to undo, puts it back. After a
        Clear that brings the loop's length back too, and takes it away again. False if
        there is neither. Message thread; safe while the loop plays. */
    bool undoOrRedoLayer (int index);

    /** practice-tools 2: a loop is quantised to bars when the metronome is
        running. The caller supplies the bar length; zero means free. */
    void setBarLengthSamples (int samples) noexcept
    {
        barLengthSamples.store (juce::jmax (0, samples), std::memory_order_relaxed);
    }

    /*  The PRACTICE tab's default loop length (practice-tools 11.2, MODEL-GAPS
        worklist item 11): the first recording closes itself at this many samples, on
        the sample. 0 lets the player close it. */
    void setDefaultLengthSamples (int samples) noexcept
    {
        defaultLengthSamples.store (juce::jmax (0, samples), std::memory_order_relaxed);
    }

    int getDefaultLengthSamples() const noexcept { return defaultLengthSamples.load (std::memory_order_relaxed); }
    double getSampleRate() const noexcept { return sr; }

    int getLoopLengthSamples() const noexcept { return loopLength.load (std::memory_order_relaxed); }
    int getPlayPosition() const noexcept { return playPosition.load (std::memory_order_relaxed); }

    double getLoopSeconds() const noexcept
    {
        return (double) getLoopLengthSamples() / juce::jmax (1.0, sr);
    }

    //==========================================================================
    int getNumLayers() const noexcept { return kMaxLayers; }
    LoopLayer& getLayer (int index) noexcept;
    const LoopLayer& getLayer (int index) const noexcept;

    int getActiveLayer() const noexcept { return activeLayer.load (std::memory_order_relaxed); }
    void setActiveLayer (int index) noexcept;

    /** How many layers hold anything. */
    int getNumRecordedLayers() const noexcept;

    //==========================================================================
    /** Records the block into the active layer if recording, and mixes every
        layer's playback into the buffer. Audio thread. */
    void processBlock (juce::AudioBuffer<float>& buffer, int numSamples) noexcept;

    /** Feeds the looper the MIDI to store alongside the audio. Audio thread:
        the events go into a pre-sized lock-free FIFO (performance-budget.md
        0.4 - a MidiMessageSequence allocates), and drainPendingMidi moves them
        into the layers. Events past the FIFO's capacity between drains are
        dropped rather than allocated for. */
    void captureMidi (const juce::MidiBuffer& midi, int numSamples) noexcept;

    /*  jam-mode.md 11 (FEAT-JAM): the playing layers' stored MIDI for this
        block, so the Jam band keeps following a looped rhythm part. Call
        before processBlock advances the position. Audio thread; no
        allocation beyond `out`'s own capacity. */
    void renderPlaybackMidi (juce::MidiBuffer& out, int numSamples) const noexcept;

    /*  jam-mode 11 (FEAT-JAM): while the band plays, a first recording starts
        on the next downbeat, this many samples on. Audio thread. */
    void setRecordStartDelay (int samples) noexcept { recordStartDelay = juce::jmax (0, samples); }
    int getRecordStartDelay() const noexcept       { return recordStartDelay; }
    /** Moves captured MIDI into the layers' sequences. Message thread; the
        processor's timer calls it, and save() does before writing. */
    void drainPendingMidi();

    static constexpr int kMidiFifoSize = 8192;

    //==========================================================================
    /** practice-tools 2: bounce all layers to one file, or each to its own. */
    bool exportMixdown (const juce::File& file) const;
    bool exportStems (const juce::File& directory) const;

    /*  midi-export 5 (MODEL-GAPS, worklist item 10): an imported MIDI file, rendered,
        loaded as a layer. Replaces `layer`'s audio; on an empty looper the
        audio sets the loop length (capped at the capacity), otherwise it is
        fitted to the loop. The looper must be stopped. Message thread. */
    bool loadLayerAudio (int layer, const juce::AudioBuffer<float>& audio);
    /** tune-builder 14 (TUNE-HELP-ONBOARDING): "the looper can capture a whole
        Tune render into a loop layer". Stops the looper, writes `audio` (stereo,
        at the looper's rate) into the layer, truncated to the capacity, and makes
        it the loop's length when no other layer holds anything. Message thread.
        Returns the samples taken. */
    int importLayer (int layerIndex, const juce::AudioBuffer<float>& audio);

    /** The `.luthierloop` file: settings, MIDI and the audio of every layer. */
    bool save (const juce::File& file) const;
    bool load (const juce::File& file);

    /** The last load() cut the loop to fit the looper's capacity. */
    bool wasLastLoadTruncated() const noexcept { return lastLoadTruncated; }

    static const char* const kFileExtension;
    static juce::File getUserDirectory();

private:
    class AudioStorageGuard
    {
    public:
        explicit AudioStorageGuard (const Looper& ownerIn) noexcept
            : access (ownerIn.storageGate) {}

        void release() noexcept { access.release(); }

    private:
        detail::StorageAccessGate::ExclusiveAccess access;
    };

    void clearStorageWhileLocked (int previousLength);

    /** Room for `samples`, up to the longest loop. Without the memory for it the looper
        stays as long as it was. */
    void growWhileLocked (double samples) noexcept;

    bool writeLayersToFile (const juce::File& file,
                            const juce::Array<int>& layerIndices) const;

    double sr = 44100.0;
    int capacity = 0;                 // written with the audio thread kept out
    double preparedSeconds = 0.0;     // message thread
    bool lastLoadTruncated = false;   // message thread

    std::array<LoopLayer, kMaxLayers> layers;

    std::atomic<int> state { (int) State::stopped };
    mutable detail::StorageAccessGate storageGate;

    /** The live input of an overdub, kept while the layers play into the
        buffer, so the active layer's old take is heard and only the live
        signal is recorded over it. */
    static constexpr int kOverdubChunk = 256;
    std::array<float, kOverdubChunk> overdubL {}, overdubR {};
    std::atomic<int> loopLength { 0 };
    int clearedLoopLength = 0;   // action-and-undo.md 3.14
    std::atomic<int> playPosition { 0 };
    std::atomic<int> activeLayer { 0 };
    std::atomic<int> barLengthSamples { 0 };
    std::atomic<int> defaultLengthSamples { 0 };

    // performance-budget.md 0.4: captureMidi's lock-free hand-over.
    struct PendingMidi
    {
        int layer = 0;
        int position = 0;
        int size = 0;
        juce::uint8 bytes[3] {};
    };

    juce::AbstractFifo midiFifo { kMidiFifoSize };
    std::array<PendingMidi, kMidiFifoSize> pendingMidi {};
    std::array<std::atomic<int>, kMaxLayers> pendingPerLayer {};   // FEAT-JAM: renderPlaybackMidi skips a layer still being drained

    /** Set by press() and acted on by the audio thread at the loop boundary, so
        that closing a loop lands on the beat rather than on the key press. */
    std::atomic<bool> pendingClose { false };

    int recordStartDelay = 0;   ///< FEAT-JAM: samples before a first recording begins

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Looper)
};

//==============================================================================
/** The session recorder (practice-tools.md section 8).

    A ring buffer that is always a fixed number of minutes long, so that the
    player can decide a take was worth keeping after they have played it. The
    whole point is that it never allocates while running: the buffer is sized
    once, and writing into it is a copy into memory that already exists.

    Disabled by default, which is what the spec asks for - a recorder that is on
    without being asked is a surprise nobody wants. */
class SessionRecorder
{
public:
    static constexpr double kDefaultMinutes = 60.0;

    // Declared rather than defaulted in-class: JUCE_DECLARE_NON_COPYABLE below
    // declares a deleted copy constructor, and declaring any constructor
    // suppresses the implicit default one.
    SessionRecorder();
    ~SessionRecorder();

    /** Allocates the ring buffer. Message thread: it is the only call here that
        touches memory. Sixty minutes of 48 kHz stereo float is about 1.4 GB, so
        the size is checked against what is actually available first. */
    bool prepare (double sampleRate, double minutes = kDefaultMinutes);

    /** Called by prepareToPlay while audio is stopped. A changed rate discards
        the old take and preserves the ring duration; an unused recorder stays
        unallocated. Same-rate host restarts preserve the take. */
    void prepareForHost (double sampleRate);
    double getSampleRate() const noexcept { return sr.load (std::memory_order_relaxed); }

    /** Clears the take on the message thread, after active capture finishes. */
    void reset() noexcept;

    void setEnabled (bool shouldRecord) noexcept
    {
        enabled.store (shouldRecord, std::memory_order_relaxed);
    }

    bool isEnabled() const noexcept { return enabled.load (std::memory_order_relaxed); }

    double getCapacityMinutes() const noexcept
    {
        return (double) capacity.load (std::memory_order_relaxed)
             / juce::jmax (1.0, sr.load (std::memory_order_relaxed)) / 60.0;
    }

    /** How much of the buffer holds audio. */
    int getRecordedSamples() const noexcept { return recorded.load (std::memory_order_relaxed); }

    /** Captures audio and MIDI on one clock under one nonblocking admission.
        A reset or resize cannot split the two parts of this host block. */
    void captureBlock (const juce::AudioBuffer<float>& audio, const juce::MidiBuffer& midi,
                       int numSamples) noexcept;

    /** Writes the block into the ring. Audio thread; never allocates. */
    void processBlock (const juce::AudioBuffer<float>& buffer, int numSamples) noexcept;

    /*  Audio thread; never allocates (MODEL-GAPS, worklist item 11): the events go into
        a fixed FIFO that the message thread moves into the take (drainMidi,
        and saveLastTake itself). SysEx and anything longer than three bytes
        is not kept. */
    void captureMidi (const juce::MidiBuffer& midi, int numSamples) noexcept;

    /** Message thread: moves what captureMidi queued into the take. */
    void drainMidi();

    /*  midi-export 5 (MODEL-GAPS, worklist item 10): an imported MIDI file added to the
        session, after what it already holds. Timestamps in samples. Message
        thread. Returns the number of events added. */
    int importMidi (const juce::MidiMessageSequence& sequence);

    int getNumMidiEvents() const;

    //==========================================================================
    /*  practice-tools 8 / the PRACTICE tab's session setup (MODEL-GAPS, worklist item 11):
        whether the take records audio, MIDI, or both, and whether stopping the
        recorder saves the take. */
    void setRecordAudio (bool shouldRecord) noexcept { recordAudio.store (shouldRecord, std::memory_order_relaxed); }
    void setRecordMidi (bool shouldRecord) noexcept  { recordMidi.store (shouldRecord, std::memory_order_relaxed); }
    void setAutoSaveOnStop (bool shouldSave) noexcept { autoSaveOnStop = shouldSave; }
    bool isRecordingAudio() const noexcept { return recordAudio.load (std::memory_order_relaxed); }
    bool isRecordingMidi() const noexcept  { return recordMidi.load (std::memory_order_relaxed); }
    bool isAutoSavingOnStop() const noexcept { return autoSaveOnStop; }

    /*  The SESSION stop: turns the recorder off and, with auto-save on, saves
        what it holds into `directory`. Returns true when a take was saved.
        Message thread. */
    bool stop (const juce::File& directory);

    /** practice-tools 8: freezes the buffer to a WAV and a MIDI file, named by
        timestamp - each only when that part is recorded. True if anything was
        written. Message thread. */
    /*  SPEC-SWEEP MX-25 (midi-export 8): with `midiOptions`, the MIDI is
        written as every other export is - in the chosen profile, PPQ and
        split, through MidiProfiles - instead of a bare 960-PPQ file. */
    bool saveLastTake (const juce::File& directory, double seconds = 0.0,
                       const MidiExportOptions* midiOptions = nullptr) const;

    /** What the last save wrote (the WAV, the MIDI, or both), for the drag-out. */
    juce::Array<juce::File> getLastSavedFiles() const { return lastSaved; }

    /** A part the last save should have written and could not. */
    bool lastSaveMissedAudio() const noexcept { return missedAudio; }
    bool lastSaveMissedMidi() const noexcept  { return missedMidi; }

    /** Counts saves, so a holder of a take can tell it is still the latest. */
    int getSaveSerial() const noexcept { return saveSerial; }

    /** MIDI has arrived, or the recorder was reset, since the last save. */
    bool hasChangedSinceSave() const
    {
        return resetCount.load() != savedResetCount || getNumMidiEvents() != savedMidiCount;
    }

    /** practice-tools 8: temp files older than a day go, unless they were saved. */
    static void cleanUpOldTempFiles (const juce::File& directory, double olderThanHours = 24.0);

    static juce::File getSessionDirectory();
    static juce::File getTempDirectory();

private:
    juce::AudioBuffer<float> ring;
    mutable juce::MidiMessageSequence midi;
    juce::CriticalSection midiLock;

    // Message-thread storage changes exclude both audio and MIDI capture.
    // Callbacks skip capture during an exclusive operation; they never wait.
    mutable detail::StorageAccessGate storageGate;
    void resetWhileExclusive() noexcept;
    void processAudioWhileAdmitted (const juce::AudioBuffer<float>&, int) noexcept;
    void captureMidiWhileAdmitted (const juce::MidiBuffer&, int) noexcept;

    std::atomic<double> sr { 44100.0 };
    std::atomic<int> capacity { 0 };

    std::atomic<bool> enabled { false };
    std::atomic<bool> recordAudio { true }, recordMidi { true };
    bool autoSaveOnStop = false;
    mutable juce::Array<juce::File> lastSaved;
    mutable bool missedAudio = false, missedMidi = false;
    mutable int saveSerial = 0, savedMidiCount = 0, savedResetCount = 0;
    std::atomic<int> resetCount { 0 };   // a host re-prepare may reset off the message thread

    // MODEL-GAPS: the audio thread's MIDI, until the message thread takes it.
    struct QueuedMidi { int64_t sample = 0; juce::uint8 bytes[3] {}; int size = 0; };
    static constexpr int kMidiFifoSize = 8192;
    std::vector<QueuedMidi> midiQueue = std::vector<QueuedMidi> ((size_t) kMidiFifoSize);
    mutable juce::AbstractFifo midiFifo { kMidiFifoSize };
    void drainMidiLocked() const;

    std::atomic<int> writePosition { 0 };
    std::atomic<int> recorded { 0 };

    std::atomic<int64_t> samplesSeen { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SessionRecorder)
};

} // namespace luthier
