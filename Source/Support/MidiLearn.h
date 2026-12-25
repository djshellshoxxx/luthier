#pragma once

/*  MIDI Learn (build spec: right-click any control -> MIDI Learn -> move a CC).

    Holds the CC-to-parameter map, the "armed" state while the user is teaching a
    control, and the application of incoming CCs to parameters. The map is stored
    with the plugin state, not with the preset, so a controller setup survives
    changing sounds - with an option to store it per-preset for users who want it.
*/

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <bitset>
#include <memory>
#include <vector>

namespace luthier
{

class MidiLearnManager : public juce::ChangeBroadcaster,
                         private juce::AsyncUpdater,
                         private juce::Timer   // performance-budget.md 0.5: polled, never posted from the audio thread
{
public:
    struct Mapping
    {
        juce::String parameterId;
        int    ccNumber = -1;
        int    channel = 0;        ///< 0 = omni.
        double rangeMin = 0.0;
        double rangeMax = 1.0;
        bool   inverted = false;
        bool   global = false;     ///< SPEC-SWEEP UW-29: kept across presets, in the user's settings
    };

    /*  SPEC-SWEEP (UW-29, ui-wiring 8): a mapping can be global - saved in the
        user's settings rather than the session or preset, and merged under
        whatever a loaded preset maps (a preset's own mapping for the same
        parameter or source wins). */
    void setMappingGlobal (const juce::String& parameterId, bool isGlobal);
    bool isMappingGlobal (const juce::String& parameterId) const;

    /** The entry of the user's file that removing the parameter's mapping takes
        with it, which the mapping here need not be flagged for: it was learned
        again, or another instance made it global. False if there is none. */
    bool findGlobalCopy (const juce::String& parameterId, Mapping& copy);

    /** Puts such an entry back in the user's file, as it was. */
    void restoreGlobalCopy (const Mapping& copy);
    static juce::File getGlobalMappingsFile();
    static void setGlobalMappingsFileForTesting (const juce::File& file);

    /*  SPEC-SWEEP (IR-4, input-routing 1.1 step 2): what a mapping listens to.
        `Mapping::ccNumber` is a source key: 0-127 are CCs (as they always were,
        so saved maps keep their meaning), then program changes, channel
        pressure, poly aftertouch per note, and notes. */
    static constexpr int kProgramBase     = 128;   ///< + program number
    static constexpr int kChannelPressure = 256;
    static constexpr int kPolyBase        = 257;   ///< + note
    static constexpr int kNoteBase        = 385;   ///< + note
    static constexpr int kNumSources      = 513;

    /** The source key a message maps to (value 0..1 in @p value), or -1. Notes
        count only when @p includeNotes; a note-off is value 0. */
    static int sourceKeyFor (const juce::MidiMessage& message, double& value, bool includeNotes) noexcept;

    /** "CC 7", "Program 12", "Pressure", "Poly AT C3", "Note C3". */
    static juce::String describeSource (int key);

    /** Options > MIDI "Learn notes too": whether a note can be learned (and a
        note mapping plays its parameter). Off by default: notes play. */
    void setLearnNotes (bool shouldLearnNotes) noexcept { learnNotes.store (shouldLearnNotes); }
    bool getLearnNotes() const noexcept { return learnNotes.load(); }

    explicit MidiLearnManager (juce::AudioProcessorValueTreeState& state);
    ~MidiLearnManager() override;

    //==========================================================================
    /** Arms learning for a parameter. The next CC received is mapped to it. */
    void startLearning (const juce::String& parameterId);
    void cancelLearning();

    /** action-and-undo.md 3.12: called on the message thread just before a
        learned mapping is added, so the processor can push an undo entry. */
    std::function<void (const juce::String& parameterId, int cc)> onBeforeLearn;

    /** Maps a CC the audio thread caught while learning (the async update's
        work, public for tests, which run no dispatch loop). */
    void servicePendingLearn() { handleAsyncUpdate(); }
    bool isLearning() const noexcept { return learning.load(); }
    juce::String getLearningParameterId() const;

    /*  Global arm (gui-integration.md section 19, and its ground rule 4: nothing
        may be reachable only by right-click).

        Armed, the next control the user touches becomes the learn target, which
        is what the header button and Ctrl+L drive. Arming does not pick a
        parameter - a control does that by calling claimArmedLearn() when it is
        clicked - so this is a separate state from `learning`. */
    void setArmed (bool shouldBeArmed);
    bool isArmed() const noexcept { return armed.load(); }

    /** Called by a control when it is clicked. If armed, starts learning for this
        parameter, disarms, and returns true so the control swallows the click. */
    bool claimArmedLearn (const juce::String& parameterId);

    /*  SPEC-SWEEP: ER-38, error-recovery 6: an arm or a learn that has waited
        kArmTimeoutMs without catching a CC is cancelled. The window calls this
        from its timer with the millisecond counter; returns true when it
        cancelled, so the window can say so. */
    static constexpr juce::uint32 kArmTimeoutMs = 30000;
    bool expireIfIdle (juce::uint32 nowMs);

    //==========================================================================
    /*  midi-learn.md 0.4, LEARN-08: a parameter has one source, a source may
        drive several parameters. A source that already drives
        kMaxTargetsPerSource takes no more: addMapping returns false and changes
        nothing. A loaded file may hold more; they are kept and listed, and
        only the first kMaxTargetsPerSource are driven. */
    static constexpr int kMaxTargetsPerSource = 16;
    bool addMapping (const juce::String& parameterId, int ccNumber, int channel = 0);

    /** The source the last learn was refused for because it was full, or -1. */
    int getRefusedSource() const noexcept { return refusedSource.load(); }
    void removeMappingForParameter (const juce::String& parameterId);
    void removeMappingForCc (int ccNumber);

    /*  Removing a mapping that is global takes it out of the user's file too,
        or it would be merged back by the next restore. */

    /** Drops the session's mappings; the user's global ones stay (Reset). */
    void clearAllMappings();

    /** Drops every mapping, the global file's included (Options > MIDI). */
    void forgetAllMappings();

    /** Mappings in the user's global file, whether or not one is masked. */
    int getNumGlobalMappings() const;

    /** The CC mapped to a parameter, or -1. */
    int getCcForParameter (const juce::String& parameterId) const;

    /** The first (oldest) parameter mapped to a CC, or an empty string. */
    juce::String getParameterForCc (int ccNumber) const;

    int getNumMappings() const;
    Mapping getMapping (int index) const;

    void setMappingRange (const juce::String& parameterId, double min, double max, bool inverted);

    //==========================================================================
    /** Called from processBlock with the block's MIDI. Applies mapped CCs to
        parameters and captures a CC while learning. Real-time safe: parameter
        writes use setValueNotifyingHost, which is designed for this. */
    void processMidi (const juce::MidiBuffer& midi) noexcept;

    /** SPEC-SWEEP (IR-3, input-routing 5): as above, and while learning the CC
        that is learned is taken out of @p midi, so the gesture that assigns a
        control does not also play the instrument. @p scratch must be pre-sized
        (ensureSize) by the caller; nothing allocates. */
    void processMidi (juce::MidiBuffer& midi, juce::MidiBuffer& scratch) noexcept;

    /** Message thread: finishes a learn the audio thread caught now, rather than
        when the async update arrives (tests, and anything that cannot wait). */
    // The audio thread no longer posts an update (it only stores learnedCc), so
    // handleUpdateNowIfNeeded had nothing pending: finish the learn directly.
    void dispatchPendingLearn() { handleAsyncUpdate(); }

    //==========================================================================
    juce::var toVar() const;
    void fromVar (const juce::var& data);

private:
    juce::AudioProcessorValueTreeState& apvts;

    mutable juce::CriticalSection lock;
    juce::Array<Mapping> mappings;

    std::atomic<bool> learning { false };
    std::atomic<bool> armed { false };
    juce::uint32 waitingSinceMs = 0;   // SPEC-SWEEP: ER-38, message thread
    juce::String learningParameter;

    /*  What the audio thread reads: the plain entries of each source in one
        run, built on the message thread and swapped in under tableLock, which
        the audio thread only try-locks.
        It used to index `mappings` itself without the lock, while the message
        thread cleared or reallocated it (a crash on a CC during a state reload
        or a mapping edit), and to look the parameter up by its String id. */
    struct LookupEntry
    {
        juce::AudioProcessorParameter* parameter = nullptr;
        int    channel = 0;
        double rangeMin = 0.0;
        double rangeMax = 1.0;
        bool   inverted = false;
    };

    struct LookupTable
    {
        /** Source key k's entries are [first[k], first[k + 1]). */
        std::array<int, kNumSources + 1> first {};   // SPEC-SWEEP IR-4: every source kind
        std::vector<LookupEntry> entries;
    };

    juce::SpinLock tableLock;
    std::unique_ptr<LookupTable> lookup;
    std::atomic<int> refusedSource { -1 };
    std::atomic<bool> learnNotes { false };

    juce::Array<Mapping> globalMappings;   // SPEC-SWEEP UW-29, under `lock`
    void loadGlobalMappings();
    void saveGlobalMappings() const;
    /** @p claimed: the sources the loaded state maps itself, which mask the
        global mappings on them. */
    void mergeGlobalMappings (const std::bitset<kNumSources>& claimed = {});   // under `lock`
    bool hasRoomFor (const juce::String& parameterId, int ccNumber) const;
    bool isStoredGlobally (const Mapping& m) const;   // under `lock`
    static bool isGlobalCopyOf (const Mapping& g, const Mapping& m) noexcept;
    bool eraseGlobalCopies (const Mapping& m);        // under `lock`; true if the file must be saved

    /** A CC caught while learning, handed to the message thread (-1 = none). */
    std::atomic<int> learnedCc { -1 };

    void rebuildLookup() noexcept;
    void handleAsyncUpdate() override;
    void timerCallback() override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiLearnManager)
};

} // namespace luthier
