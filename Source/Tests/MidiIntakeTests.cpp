/*  The processor's MIDI and transport intake: SysEx without the heap, Bank
    Select with Program Change, oversized host blocks on the song's timeline,
    host bypass, and which clock the modulation follows. */

#include "TestFramework.h"

#include "PresetFolderTestSupport.h"
#include "../PluginProcessor.h"
#include "../ReferencePedals/BoardModel.h"
#include "../ReferencePedals/PedalRegistry.h"
#include "../Rhythm/Patterns.h"
#include "../Support/ThreadProbe.h"

#include <cstdlib>
#include <map>
#include <memory>
#include <thread>

/*  CircuitTests.cpp counts operator new. JUCE calls std::malloc directly for a
    MidiMessage longer than a pointer, which that counter cannot see, so this
    one sits underneath it. glibc only, and not under a sanitizer that replaces
    the allocator itself. */
#if defined (__has_feature)
 #if __has_feature (address_sanitizer) || __has_feature (thread_sanitizer) || __has_feature (memory_sanitizer)
  #define LUTHIER_SANITIZER_OWNS_MALLOC 1
 #endif
#endif
#if defined (__SANITIZE_ADDRESS__) || defined (__SANITIZE_THREAD__)
 #define LUTHIER_SANITIZER_OWNS_MALLOC 1
#endif

#if defined (__GLIBC__) && ! defined (LUTHIER_SANITIZER_OWNS_MALLOC)
 #define LUTHIER_MALLOC_COUNTED 1

namespace
{
    thread_local bool countHeapCalls = false;
    thread_local long heapCalls = 0;
}

extern "C"
{
    void* __libc_malloc (std::size_t);
    void* __libc_calloc (std::size_t, std::size_t);
    void* __libc_realloc (void*, std::size_t);

    void* malloc (std::size_t size) noexcept
    {
        if (countHeapCalls)
            ++heapCalls;

        return __libc_malloc (size);
    }

    void* calloc (std::size_t count, std::size_t size) noexcept
    {
        if (countHeapCalls)
            ++heapCalls;

        return __libc_calloc (count, size);
    }

    void* realloc (void* p, std::size_t size) noexcept
    {
        if (countHeapCalls)
            ++heapCalls;

        return __libc_realloc (p, size);
    }
}
#endif

namespace luthier::tests
{
    long allocationsOnThisThread() noexcept;
}

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kSamplesPerBeat = 24000;   // 120 bpm at 48 kHz

    void setPlain (LuthierAudioProcessor& p, const char* id, float value)
    {
        auto* parameter = p.getState().getParameter (id);
        parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
    }

    float gainOf (LuthierAudioProcessor& p) { return p.getState().getParameter (ParamIDs::ampGain)->getValue(); }

    void setGain (LuthierAudioProcessor& p, float normalised)
    {
        p.getState().getParameter (ParamIDs::ampGain)->setValueNotifyingHost (normalised);
    }

    /** A processor whose channel 1 plays string 0, with one host MIDI buffer
        that has a declared capacity, as a wrapper's has. */
    struct Rig
    {
        std::unique_ptr<LuthierAudioProcessor> processor = std::make_unique<LuthierAudioProcessor>();
        juce::AudioBuffer<float> audio;
        juce::MidiBuffer midi;
        float peak = 0.0f;

        explicit Rig (int frames = 256) : audio (2, frames)
        {
            setPlain (*processor, ParamIDs::macroHumanize, 0.0f);
            setPlain (*processor, ParamIDs::playingMode, 2.0f);
            processor->getParameterBridge().applyAllNow();
            processor->prepareToPlay (kSr, frames);
            processor->reserveMidiOutputBuffer (midi);
        }

        ~Rig()
        {
            processor->setPlayHead (nullptr);
            processor->releaseResources();
        }

        void block()
        {
            audio.clear();
            processor->processBlock (audio, midi);
            peak = audio.getMagnitude (0, audio.getNumSamples());
        }

        void run (int blocks)
        {
            for (int i = 0; i < blocks; ++i)
            {
                midi.clear();
                block();
            }
        }

        void bypassed()
        {
            processor->processBlockBypassed (audio, midi);
        }

        int note() const { return processor->getEngine().getStringMidiNote (0); }
    };

    template <typename Fn>
    long allocationsDuring (Fn&& fn)
    {
        const long before = allocationsOnThisThread();
        fn();
        return allocationsOnThisThread() - before;
    }

    /** Holds the engine's structural lock on another thread for the scope. */
    struct EngineLockHeld
    {
        explicit EngineLockHeld (LuthierAudioProcessor& p)
            : owner ([this, &p]
              {
                  const juce::ScopedLock guard (p.getParameterBridge().getEngineLock());
                  locked.signal();
                  unlock.wait (10000);
              })
        {
            acquired = locked.wait (5000);
        }

        ~EngineLockHeld() { unlock.signal(); owner.join(); }

        bool acquired = false;
        juce::WaitableEvent locked, unlock;
        std::thread owner;
    };

    /** The song's position at the host block's first sample, as a host gives it. */
    struct SongHead : juce::AudioPlayHead
    {
        int64_t position = 0;
        bool playing = true, givesTempo = true;

        double ppq() const { return 4.0 + (double) position / kSamplesPerBeat; }

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (playing);
            if (givesTempo)
                info.setBpm (120.0);
            info.setPpqPosition (ppq());
            info.setTimeInSeconds ((double) position / kSr);
            info.setTimeSignature (juce::AudioPlayHead::TimeSignature { 4, 4 });
            return info;
        }
    };

    /** One chord for eight bars at 120 bpm, a note of the melody held over it. */
    Tune oneLongChord()
    {
        Tune tune;
        tune.meta.tempoBpm = 120.0;
        TuneSection section;
        section.lengthBars = 8;
        ChordCell cell;
        ProgressionError error = ProgressionError::none;
        parseChordSymbol ("Am", cell, error);
        cell.durationBeats = 32.0;
        section.chords = { cell };
        MelodyTrack melody;
        melody.notes.push_back (MelodyNote::make (0.0, 32.0, 76, 100));
        section.melody = melody;
        tune.addSection (section);
        return tune;
    }

    /** Down-strums on every beat, exactly in time. */
    void strumQuarters (RhythmEngine& rhythm)
    {
        RhythmPattern pattern;
        pattern.setKind (RhythmPattern::Kind::strum);
        pattern.setSubdivision (Subdivision::sixteenth);
        pattern.setLength (16);
        pattern.setSwing (0.5);

        for (int i = 0; i < 16; ++i)
        {
            StrumStep step;
            step.type = i % 4 == 0 ? StrumType::down : StrumType::rest;
            step.dynamic = 1.0;
            step.stringMask = 0x0fff;
            pattern.setStrumStep (i, step);
        }

        RhythmHumanise exact;
        exact.timingMs = exact.velocityPercent = exact.amount = 0.0;
        rhythm.setHumanise (exact);
        rhythm.setSeed (1);
        rhythm.setPattern (pattern);
        rhythm.setEnabled (true);
    }

    /** Runs the processor's message-thread timer until `done`, for at most 2 s. */
    template <typename Fn>
    bool serviceTimerUntil (Fn&& done)
    {
        for (int i = 0; i < 80; ++i)
        {
            juce::Thread::sleep (25);
            juce::Timer::callPendingTimersSynchronously();

            if (done())
                return true;
        }

        return false;
    }
}

//==============================================================================
#if LUTHIER_MALLOC_COUNTED
/*  A SysEx longer than a pointer is a malloc in juce::MidiMessage, and every
    audio-thread loop over the raw stream used to build one. */
LUTHIER_TEST (MidiIntake, longSysExNeverReachesTheHeapOnTheAudioThread)
{
    // The counter itself, on the call the audio thread must not make.
    {
        juce::MidiBuffer one;
        std::vector<juce::uint8> bytes (64, 1);
        bytes.front() = 0xf0;
        bytes.back() = 0xf7;
        one.addEvent (bytes.data(), (int) bytes.size(), 0);

        const long before = heapCalls;
        countHeapCalls = true;
        for (const auto metadata : one)
            juce::ignoreUnused (metadata.getMessage().getRawDataSize());
        countHeapCalls = false;
        CHECK_MSG (heapCalls > before, "the malloc counter is not in the link, so this proves nothing");
    }

    Rig rig;
    auto& p = *rig.processor;

    // Every reader of the stream: the band, the drawer's trainers, the rhythm
    // engine, the MIDI capture and the MIDI-out echo.
    setPlain (p, ParamIDs::jamEnabled, 1.0f);
    p.setPracticePanelOpen (true);
    p.getEngine().getRhythmEngine().setEnabled (true);
    p.getMidiCapture().setEnabled (true);
    MidiOutConfig config;
    config.enabled = config.passThrough = true;
    p.getRouting().setMidiOutConfig (config);

    rig.midi.addEvent (juce::MidiMessage::noteOn (1, 45, (juce::uint8) 100), 0);
    rig.block();
    rig.run (20);

    for (const int size : { 15, 64, 512, 1024 })
    {
        std::vector<juce::uint8> sysEx ((size_t) size, 0x11);
        sysEx.front() = 0xf0;
        sysEx[1] = 0x7d;
        sysEx.back() = 0xf7;

        const long before = heapCalls;

        for (int b = 0; b < 12; ++b)
        {
            rig.midi.clear();
            rig.midi.addEvent (juce::MidiMessage::noteOff (1, 45 + (b + 11) % 12), 7);
            rig.midi.addEvent (sysEx.data(), size, 7);
            rig.midi.addEvent (juce::MidiMessage::noteOn (1, 45 + b, (juce::uint8) 100), 7);
            rig.midi.addEvent (sysEx.data(), size, 90);
            rig.audio.clear();

            countHeapCalls = true;
            p.processBlock (rig.audio, rig.midi);
            countHeapCalls = false;
        }

        CHECK_MSG (heapCalls == before, juce::String (heapCalls - before) + " heap calls for 24 SysEx events of "
                                          + juce::String (size) + " bytes");
    }
}
#endif

/*  The capture keeps short channel messages. A long SysEx leaves nothing, not
    even a two-byte stand-in. */
LUTHIER_TEST (MidiIntake, captureKeepsShortMessagesAndNoTraceOfALongSysEx)
{
    MidiCapture capture;
    capture.prepare (kSr, 60.0);
    capture.setEnabled (true);

    const juce::uint8 sysEx[] = { 0xf0, 0x7d, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0xf7 };
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (3, 61, (juce::uint8) 90), 5);
    midi.addEvent (sysEx, (int) sizeof (sysEx), 6);
    midi.addEvent (juce::MidiMessage::programChange (3, 9), 7);
    capture.capture (midi, 1000);

    CHECK_MSG (capture.getEventCount() == 2, juce::String (capture.getEventCount()) + " events captured");

    const auto file = capture.buildMidiFile (120.0);
    bool sawNote = false, sawProgram = false, sawSysEx = false;

    for (int t = 0; t < file.getNumTracks(); ++t)
        for (const auto* holder : *file.getTrack (t))
        {
            const auto& m = holder->message;
            sawNote = sawNote || (m.isNoteOn() && m.getChannel() == 3 && m.getNoteNumber() == 61 && m.getVelocity() == 90);
            sawProgram = sawProgram || (m.isProgramChange() && m.getProgramChangeNumber() == 9);
            sawSysEx = sawSysEx || m.isSysEx();
        }

    CHECK (sawNote);
    CHECK (sawProgram);
    CHECK (! sawSysEx);
}

//==============================================================================
namespace
{
    /** A user preset with four snapshots, gains 0.1 to 0.4, saved at 0.9 with
        snapshot 1 current - and named so that it sorts into Bank Select's reach. */
    void savePresetWithSnapshots (const juce::String& name)
    {
        LuthierAudioProcessor author;
        author.prepareToPlay (kSr, 256);
        author.getSnapshots().setCrossfadeMs (0.0);

        for (int i = 0; i < 4; ++i)
        {
            setGain (author, 0.1f * (float) (i + 1));
            author.captureSnapshot (i, "S" + juce::String (i));
        }

        author.recallSnapshot (1);
        setGain (author, 0.9f);
        author.getPresetManager().saveAs (name, "0 Bank");
        author.releaseResources();
    }

    /** A processor whose own four snapshots have gains 0.5 to 0.65. */
    struct BankRig
    {
        Rig rig;
        LuthierAudioProcessor& p = *rig.processor;

        BankRig()
        {
            p.getSnapshots().setCrossfadeMs (0.0);

            for (int i = 0; i < 4; ++i)
            {
                setGain (p, 0.5f + 0.05f * (float) i);
                p.captureSnapshot (i, "Old " + juce::String (i));
            }
        }

        void send (std::initializer_list<juce::MidiMessage> messages)
        {
            rig.midi.clear();
            int at = 0;
            for (const auto& m : messages)
                rig.midi.addEvent (m, at++);
            rig.block();
        }
    };

    struct UserPresets
    {
        juce::TemporaryFile place { "luthier-bank-presets" };
        ScopedUserPresetFolderForTesting folder { place.getFile() };
        ~UserPresets() { place.getFile().deleteRecursively(); }
    };
}

/*  A CLAP host never asks for the program list, so nothing has scanned the
    library when the first Bank Select arrives. It used to be dropped. */
LUTHIER_TEST (MidiIntake, bankSelectLoadsAPresetFromALibraryNobodyHasScanned)
{
    UserPresets user;
    savePresetWithSnapshots ("Bank Target");

    Rig rig;
    auto& p = *rig.processor;
    CHECK (! p.getPresetManager().isScanned());

    rig.midi.addEvent (juce::MidiMessage::controllerEvent (1, 0, 0), 0);
    rig.block();
    CHECK_MSG (! p.getPresetManager().isScanned(), "the audio thread scanned the library");

    // Reading the preset list would scan it, so only the result is polled.
    serviceTimerUntil ([&p] { return p.getPresetManager().isScanned(); });
    CHECK (p.getPresetManager().getCurrentPresetIndex() == 0);
    CHECK_NEAR (gainOf (p), 0.9f, 0.01f);
}

/*  live-performance 2: CC 0 selects the preset, Program Change the snapshot, in
    that order in one burst - so the snapshot is the new preset's. */
LUTHIER_TEST (MidiIntake, programChangeAfterBankSelectRecallsTheNewPresetsSnapshot)
{
    UserPresets user;
    savePresetWithSnapshots ("Bank Target");

    BankRig bank;
    auto& presets = bank.p.getPresetManager();
    presets.refresh();
    const int target = presets.indexOfPreset ("Bank Target");
    CHECK_MSG (target >= 0 && target < 128, "the preset is at " + juce::String (target));

    bank.send ({ juce::MidiMessage::controllerEvent (1, 0, target), juce::MidiMessage::programChange (1, 3) });
    CHECK (serviceTimerUntil ([&] { return presets.getCurrentPresetIndex() == target; }));
    CHECK_MSG (bank.p.getSnapshots().getCurrentSnapshot() == 3,
               "snapshot " + juce::String (bank.p.getSnapshots().getCurrentSnapshot()) + " is current");
    CHECK_NEAR (gainOf (bank.p), 0.4f, 0.01f);
}

/*  The other order: the Program Change was for the preset it was sent to, so
    the new preset comes up as saved. */
LUTHIER_TEST (MidiIntake, programChangeBeforeBankSelectLeavesTheNewPresetAsSaved)
{
    UserPresets user;
    savePresetWithSnapshots ("Bank Target");

    BankRig bank;
    auto& presets = bank.p.getPresetManager();
    presets.refresh();
    const int target = presets.indexOfPreset ("Bank Target");

    bank.send ({ juce::MidiMessage::programChange (1, 3), juce::MidiMessage::controllerEvent (1, 0, target) });
    CHECK (serviceTimerUntil ([&] { return presets.getCurrentPresetIndex() == target; }));
    CHECK (bank.p.getSnapshots().getCurrentSnapshot() == 1);
    CHECK_NEAR (gainOf (bank.p), 0.9f, 0.01f);
}

/*  A bank that cannot load leaves the preset alone, and the Program Change
    still finds its snapshot there, whichever came first. */
LUTHIER_TEST (MidiIntake, programChangeStillRecallsWhenTheBankCannotLoad)
{
    UserPresets user;
    savePresetWithSnapshots ("Bank Target");

    BankRig bank;
    auto& presets = bank.p.getPresetManager();
    presets.refresh();
    const int target = presets.indexOfPreset ("Bank Target");
    CHECK (target >= 0 && presets.getPreset (target)->file.deleteFile());

    const auto select = juce::MidiMessage::controllerEvent (1, 0, target);

    bank.send ({ select, juce::MidiMessage::programChange (1, 2) });
    CHECK (serviceTimerUntil ([&] { return bank.p.getSnapshots().getCurrentSnapshot() == 2; }));
    CHECK_NEAR (gainOf (bank.p), 0.6f, 0.01f);

    bank.send ({ juce::MidiMessage::programChange (1, 1), select });
    CHECK (serviceTimerUntil ([&] { return bank.p.getSnapshots().getCurrentSnapshot() == 1; }));
    CHECK_NEAR (gainOf (bank.p), 0.55f, 0.01f);
}

//==============================================================================
namespace
{
    struct Rendered
    {
        std::vector<float> left;
        std::vector<std::array<int, 4>> midi;   // time, status, data 1, data 2
        int noteOns = 0;
    };

    /** Four beats of quarter down-strums with the practice click on the host's
        beat, prepared at 512 and rendered in host blocks of `hostBlock`. */
    Rendered renderSong (int hostBlock, bool tempoOnlyAtTheStart)
    {
        constexpr int kPrepared = 512;
        constexpr int kLength = 1536 * 64;

        Rig rig (kPrepared);
        auto& p = *rig.processor;
        SongHead head;
        p.setPlayHead (&head);
        p.setNonRealtime (true);   // one quality level, whatever the machine's load

        MidiOutConfig config;
        config.enabled = config.rhythmEngine = true;
        config.passThrough = false;
        p.getRouting().setMidiOutConfig (config);
        p.getEngine().getCharacterEngine().setSeed (1);

        strumQuarters (p.getEngine().getRhythmEngine());

        p.setPracticePanelOpen (true);
        p.getMetronome().setEnabled (true);
        p.setClickToMain (true);

        juce::AudioBuffer<float> buffer (2, hostBlock);
        Rendered out;

        for (int position = 0; position < kLength; position += hostBlock)
        {
            rig.midi.clear();

            if (position == 0)
                for (int note : { 40, 47, 52, 56, 59, 64 })
                    rig.midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.8f), 0);

            head.position = position;
            head.givesTempo = position == 0 || ! tempoOnlyAtTheStart;
            buffer.clear();
            p.processBlock (buffer, rig.midi);

            for (const auto m : rig.midi)
            {
                if (m.numBytes != 3)
                    continue;

                out.midi.push_back ({ position + m.samplePosition, m.data[0], m.data[1], m.data[2] });
                out.noteOns += (m.data[0] & 0xf0) == 0x90 && m.data[2] > 0 ? 1 : 0;
            }

            for (int i = 0; i < hostBlock; ++i)
                out.left.push_back (buffer.getSample (0, i));
        }

        return out;
    }

    double largestDifference (const std::vector<float>& a, const std::vector<float>& b)
    {
        double worst = 0.0;
        for (size_t i = 0; i < juce::jmin (a.size(), b.size()); ++i)
            worst = juce::jmax (worst, (double) std::abs (a[i] - b[i]));
        return worst;
    }
}

/*  A host block over the prepared size is rendered in slices, and each slice
    is later in the song than the one before: a strum or a click in the first
    must not play again in the rest. */
LUTHIER_TEST (MidiIntake, anOversizedBlockMovesThroughTheSongSliceBySlice)
{
    for (const bool tempoOnlyAtTheStart : { false, true })
    {
        const auto reference = renderSong (512, tempoOnlyAtTheStart);
        CHECK_MSG (reference.noteOns >= 16, "only " + juce::String (reference.noteOns) + " strummed notes");

        for (const int hostBlock : { 1024, 1536 })
        {
            const auto big = renderSong (hostBlock, tempoOnlyAtTheStart);
            const auto tag = "[" + juce::String (hostBlock) + (tempoOnlyAtTheStart ? ", no tempo] " : "] ");

            CHECK_MSG (big.noteOns == reference.noteOns, tag + juce::String (big.noteOns) + " strummed notes, not "
                                                           + juce::String (reference.noteOns));
            CHECK_MSG (big.midi == reference.midi, tag + "the strums are not at the same times");

            const double difference = largestDifference (big.left, reference.left);
            CHECK_MSG (difference < 1.0e-4, tag + "the audio differs by " + juce::String (difference));
        }
    }
}

namespace
{
    using namespace luthier::reference;

    std::vector<double> boardSliceStarts;   // audio thread of the test below, which is the test's own

    const ParamDesc clockProbeParams[] {
        { "clock_probe_gain", "Gain", "", ParamKind::Continuous, Taper::Linear, 0, 1, 1.0f, 1, 0, nullptr, PF_Automatable, 0, -1 }
    };
    const PedalDesc clockProbeDesc { "test.clock-probe", "clock_probe_", 1, "Clock probe", "Test", nullptr,
        ChannelMode::Stereo, BypassMode::DSP, 1, clockProbeParams, 0, false, false, false, 1 };

    class ClockProbe final : public IPedal
    {
    public:
        const PedalDesc& desc() const noexcept override { return clockProbeDesc; }
        void prepare (double, int, int) override {}
        uint64_t getPreparedMemoryBytes() const noexcept override { return sizeof (*this); }
        void reset() noexcept override {}
        void setTime (const TimeInfo& time) noexcept override
        {
            if (boardSliceStarts.size() < boardSliceStarts.capacity())
                boardSliceStarts.push_back (time.ppq);
        }
        void setParam (int, float value) noexcept override { gain = value; }
        float getParam (int) const noexcept override { return gain; }
        void process (double*, double*, int) noexcept override {}

    private:
        float gain = 1.0f;
    };

    std::unique_ptr<IPedal> makeClockProbe() { return std::make_unique<ClockProbe>(); }
}

/*  The pedalboard already knew its place in an oversized block; it must not be
    moved along twice now that every reader does. */
LUTHIER_TEST (MidiIntake, thePedalboardClockIsAdvancedOncePerSlice)
{
    PedalRegistry::TestScope scope;
    CHECK (PedalRegistry::add (clockProbeDesc, makeClockProbe, fixedPreparedMemory<ClockProbe>));

    auto p = std::make_unique<LuthierAudioProcessor>();
    auto& model = p->getEngine().getReferencePedals().model();
    CHECK (model.apply (cmd::Add { "test.clock-probe" }));
    CHECK (model.apply (cmd::SetBoardEnabled { true }));

    SongHead head;
    p->setPlayHead (&head);
    p->prepareToPlay (kSr, 512);

    juce::AudioBuffer<float> audio (2, 1536);
    juce::MidiBuffer midi;
    audio.clear();
    p->processBlock (audio, midi);

    head.position = 1536;
    boardSliceStarts.clear();
    boardSliceStarts.reserve (4096);
    audio.clear();
    p->processBlock (audio, midi);

    CHECK (! boardSliceStarts.empty());

    // The last thing the board was told falls inside the third slice.
    const double last = boardSliceStarts.empty() ? 0.0 : boardSliceStarts.back();
    const double third = head.ppq() + 1024.0 / kSamplesPerBeat;
    CHECK_MSG (last >= third - 1.0e-9 && last < head.ppq() + 1536.0 / kSamplesPerBeat,
               "the board ended the block at beat " + juce::String (last, 6) + "; its last slice starts at " + juce::String (third, 6));
    CHECK_NEAR (p->getEngine().getTransportPpq(), third, 1.0e-9);

    p->setPlayHead (nullptr);
    p->releaseResources();
    boardSliceStarts = {};
}

//==============================================================================
/*  Host bypass: the keys that come up while Luthier is bypassed never reach it,
    so nothing held before may still be held after. */
LUTHIER_TEST (MidiIntake, aChordReleasedDuringBypassDoesNotComeBack)
{
    Rig rig;
    rig.midi.addEvent (juce::MidiMessage::noteOn (1, 45, (juce::uint8) 110), 0);
    rig.block();
    rig.run (8);
    CHECK_MSG (rig.note() == 45 && rig.peak > 1.0e-3f, "nothing was sounding to begin with");

    rig.midi.clear();
    rig.midi.addEvent (juce::MidiMessage::noteOff (1, 45), 3);
    long allocations = allocationsDuring ([&] { rig.bypassed(); });
    CHECK_MSG (rig.midi.isEmpty(), "the host's own note-off came out of a bypassed block");
    CHECK (rig.audio.getMagnitude (0, rig.audio.getNumSamples()) == 0.0f);

    rig.midi.addEvent (juce::MidiMessage::noteOn (1, 50, (juce::uint8) 100), 3);
    allocations += allocationsDuring ([&] { rig.bypassed(); });
    CHECK_MSG (rig.midi.isEmpty(), "the host's own note-on came out of a bypassed block");

    rig.midi.clear();
    allocations += allocationsDuring ([&] { rig.block(); });
    CHECK_MSG (allocations == 0, juce::String (allocations) + " allocations going through bypass");

    CHECK_MSG (rig.note() < 0, "string 0 still holds " + juce::String (rig.note()));
    rig.run (8);
    CHECK_MSG (rig.note() < 0, "string 0 took " + juce::String (rig.note()) + " back");

    // Silence here is the instrument's own noise floor, as when nobody has played.
    Rig untouched;
    untouched.run (18);
    CHECK_MSG (rig.peak <= 2.0f * untouched.peak + 1.0e-6f, "the chord came back at " + juce::String (rig.peak)
                                                              + " over a floor of " + juce::String (untouched.peak));

    // The modulation matrix counts held notes too.
    CHECK_NEAR (rig.processor->getModMatrix().getSourceValue (ModSourceSlots::notesHeld), 0.0f, 1.0e-6f);
}

LUTHIER_TEST (MidiIntake, aNoteInTheFirstBlockAfterBypassSounds)
{
    Rig rig;
    rig.midi.addEvent (juce::MidiMessage::noteOn (1, 45, (juce::uint8) 110), 0);
    rig.block();
    rig.run (4);

    rig.midi.clear();
    rig.bypassed();
    rig.bypassed();

    rig.midi.addEvent (juce::MidiMessage::noteOn (1, 52, (juce::uint8) 110), 5);
    rig.block();
    rig.run (4);
    CHECK_MSG (rig.note() == 52, "string 0 holds " + juce::String (rig.note()));
    CHECK (rig.peak > 1.0e-3f);
    CHECK (rig.processor->getModMatrix().getSourceValue (ModSourceSlots::notesHeld) > 0.0f);
}

/*  The first block back can find the engine being rebuilt. The clean-up waits
    for it, and the note played meanwhile is not cleaned up with the old one. */
LUTHIER_TEST (MidiIntake, bypassCleanUpWaitsForTheEngineAndKeepsNewNotes)
{
    Rig rig;
    auto secondString = [&rig] { return rig.processor->getEngine().getStringMidiNote (1); };
    rig.midi.addEvent (juce::MidiMessage::noteOn (1, 45, (juce::uint8) 110), 0);
    rig.midi.addEvent (juce::MidiMessage::noteOn (2, 50, (juce::uint8) 110), 0);
    rig.block();
    rig.run (4);
    CHECK (rig.note() == 45 && secondString() == 50);

    rig.midi.clear();
    rig.bypassed();

    {
        EngineLockHeld held (*rig.processor);
        CHECK (held.acquired);
        rig.midi.addEvent (juce::MidiMessage::noteOn (1, 52, (juce::uint8) 110), 5);
        rig.block();
    }

    rig.run (4);
    CHECK_MSG (rig.note() == 52, "string 0 holds " + juce::String (rig.note()));
    CHECK_MSG (secondString() < 0, "string 1 still holds " + juce::String (secondString()));
}

/*  The band keeps its own table of held notes. */
LUTHIER_TEST (MidiIntake, theBandDoesNotHearAChordReleasedDuringBypass)
{
    auto chordAfter = [] (bool holdAnotherThroughBypass)
    {
        Rig rig;
        setPlain (*rig.processor, ParamIDs::jamEnabled, 1.0f);

        auto play = [&rig] (std::initializer_list<int> notes)
        {
            rig.midi.clear();
            for (const int note : notes)
                rig.midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
            rig.block();
            rig.run (200);
        };

        if (holdAnotherThroughBypass)
        {
            play ({ 60, 64, 67 });
            rig.midi.clear();
            rig.bypassed();
        }

        play ({ 57, 61, 64 });

        JamStatus status;
        rig.processor->getJam().getStatusChannel().read (status);
        return status.currentChord;
    };

    const auto expected = chordAfter (false);
    const auto heard = chordAfter (true);
    CHECK_MSG (JamChordFollower::isChord (expected), "the band heard no chord at all, so this proves nothing");
    CHECK_MSG (heard == expected, "the band hears " + heard.toString() + ", not " + expected.toString());
}

/*  What a downstream instrument was given it must also be told to let go of,
    once, when the plugin that feeds it is bypassed. */
LUTHIER_TEST (MidiIntake, bypassReleasesTheNotesItSentToMidiOut)
{
    for (const bool passThrough : { true, false })
    {
        Rig rig (512);
        auto& p = *rig.processor;
        SongHead head;
        p.setPlayHead (&head);

        MidiOutConfig config;
        config.enabled = config.rhythmEngine = config.stringActivity = true;
        config.passThrough = passThrough;
        config.channel = 9;
        p.getRouting().setMidiOutConfig (config);
        strumQuarters (p.getEngine().getRhythmEngine());

        std::map<std::pair<int, int>, bool> held;   // channel, note
        std::array<bool, 17> quiet {};

        auto follow = [&]
        {
            for (const auto metadata : rig.midi)
            {
                const auto m = metadata.getMessage();

                if (m.isNoteOn())            held[{ m.getChannel(), m.getNoteNumber() }] = true;
                else if (m.isNoteOff())      held[{ m.getChannel(), m.getNoteNumber() }] = false;
                else if (m.isAllNotesOff())
                {
                    quiet[(size_t) m.getChannel()] = true;
                    for (auto& [key, on] : held)
                        if (key.first == m.getChannel())
                            on = false;
                }
            }
        };

        auto numHeld = [&] { int n = 0; for (const auto& [key, on] : held) n += on ? 1 : 0; return n; };

        rig.midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 0);
        for (int note : { 40, 47, 52, 56, 59, 64 })
            rig.midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.8f), 0);
        rig.block();
        follow();

        for (int b = 1; b < 6; ++b)
        {
            head.position = b * 512;
            rig.midi.clear();
            rig.block();
            follow();
        }

        const int before = numHeld();
        CHECK_MSG (before >= 6, "only " + juce::String (before) + " notes were out");

        // An empty callback has no sample to send them on.
        rig.midi.clear();
        juce::AudioBuffer<float> empty (2, 0);
        p.processBlockBypassed (empty, rig.midi);
        CHECK (rig.midi.isEmpty());

        rig.midi.addEvent (juce::MidiMessage::noteOn (4, 71, 0.8f), 0);
        CHECK (allocationsDuring ([&] { rig.bypassed(); }) == 0);
        follow();
        CHECK_MSG (numHeld() == 0, juce::String (numHeld()) + " notes left on downstream");
        CHECK_MSG (quiet[9], "the string activity channel was not told");
        CHECK_MSG (quiet[16] == passThrough, "an unused channel was told, or an echoed one was not");

        rig.midi.clear();
        rig.midi.addEvent (juce::MidiMessage::noteOn (4, 71, 0.8f), 0);
        rig.bypassed();
        CHECK_MSG (rig.midi.isEmpty(), "a later bypassed block still sent MIDI");
    }
}

/*  The engine's panic after bypass also drops the notes a tune is holding. They
    are written once for a whole chord, so the tune has to send them again. */
LUTHIER_TEST (MidiIntake, aTuneTakesItsHeldNotesUpAgainAfterBypass)
{
    for (const bool hostPlays : { false, true })
    {
        const juce::String clock = hostPlays ? "on the host's clock: " : "on its own clock: ";
        Rig rig;
        auto& p = *rig.processor;
        SongHead head;
        head.playing = hostPlays;
        p.setPlayHead (&head);

        MidiOutConfig config;
        config.enabled = config.stringActivity = config.tunePlayback = true;
        config.passThrough = false;
        config.channel = 9;   // the strings struck; the tune's own notes are on 1 and 2
        p.getRouting().setMidiOutConfig (config);

        p.getTuneSession().newTune (oneLongChord());
        strumQuarters (p.getEngine().getRhythmEngine());

        std::map<std::pair<int, int>, bool> held;   // channel, note
        int blocks = 0, struck = 0;

        auto follow = [&]
        {
            for (const auto metadata : rig.midi)
            {
                const auto m = metadata.getMessage();

                if (m.getChannel() == 9)
                    struck += m.isNoteOn() ? 1 : 0;
                else if (m.isNoteOnOrOff())
                    held[{ m.getChannel(), m.getNoteNumber() }] = m.isNoteOn();
                else if (m.isAllNotesOff())
                    for (auto& [key, on] : held)
                        on = on && key.first != m.getChannel();
            }
        };

        auto step = [&] (bool inBypass)
        {
            head.position = (int64_t) blocks++ * 256;
            rig.midi.clear();
            if (inBypass) rig.bypassed(); else rig.block();
            follow();
        };

        auto struckOver = [&] (double beats)
        {
            struck = 0;
            for (int b = 0; b < (int) (beats * kSamplesPerBeat / 256.0); ++b)
            {
                if (b % 6 == 0)
                    p.serviceTune();
                step (false);
            }
            return struck;
        };

        p.getTunePlayer().play();
        struckOver (1.0);
        const int before = struckOver (4.0);
        const auto heldBefore = held;
        CHECK_MSG (before >= 12 && heldBefore.size() >= 4, clock + juce::String (before) + " strings struck in four beats, "
                                                             + juce::String ((int) heldBefore.size()) + " notes sent on");

        step (true);
        for (const auto& [key, on] : held)
            CHECK_MSG (! on, clock + "note " + juce::String (key.second) + " was left on downstream");

        CHECK (allocationsDuring ([&] { step (false); }) == 0);
        CHECK_MSG (held == heldBefore, clock + "the tune's held notes did not come back downstream");

        const int after = struckOver (4.0);
        CHECK_MSG (after >= before / 2, clock + juce::String (after) + " strings struck in the four beats after bypass, "
                                          + juce::String (before) + " before it");
    }
}

/*  In a count-in the tune holds nothing yet, wherever it is about to start. */
LUTHIER_TEST (MidiIntake, bypassDuringACountInDoesNotStartTheTuneEarly)
{
    Rig rig;
    auto& p = *rig.processor;

    MidiOutConfig config;
    config.enabled = config.tunePlayback = true;
    config.passThrough = false;
    p.getRouting().setMidiOutConfig (config);

    p.getTuneSession().newTune (oneLongChord());
    rig.run (1);
    p.getTunePlayer().seek (8.0);
    p.getTunePlayer().setCountInBars (1);
    p.getTunePlayer().play();

    auto notesOver = [&] (double beats)
    {
        int notes = 0;
        for (int b = 0; b < (int) (beats * kSamplesPerBeat / 256.0); ++b)
        {
            rig.run (1);
            for (const auto metadata : rig.midi)
                notes += metadata.getMessage().isNoteOn() ? 1 : 0;
        }
        return notes;
    };

    CHECK (notesOver (1.0) == 0);
    CHECK (p.getTunePlayer().isCountingIn());
    rig.midi.clear();
    rig.bypassed();
    CHECK_MSG (notesOver (2.5) == 0, "the tune came in during its count-in");
    CHECK (p.getTunePlayer().isCountingIn());
    CHECK_MSG (notesOver (1.0) >= 4, "the tune did not come in after its count-in");
}

/*  A tap and a technique's pedal or keyswitch are held in tables of their own.
    A note-off lost to bypass, or lost for good and cleared with Panic, must not
    leave them down. */
LUTHIER_TEST (MidiIntake, aTapWhoseNoteOffWasLostIsLetGo)
{
    for (const bool withPanic : { false, true })
    {
        const juce::String how = withPanic ? "after Panic: " : "after bypass: ";
        Rig rig;
        auto& p = *rig.processor;
        auto& engine = p.getEngine();
        const auto& tap = engine.getTechniqueLayer().tap;
        setPlain (p, ParamIDs::tapArmed, 1.0f);
        setPlain (p, ParamIDs::tapSource, 0.0f);   // a MIDI channel of its own
        setPlain (p, ParamIDs::tapChannel, 2.0f);
        rig.run (2);

        // Fret 5 of channel 1's string, the high E, tapped at fret 12.
        rig.midi.addEvent (juce::MidiMessage::noteOn (1, 69, (juce::uint8) 100), 0);
        rig.block();
        rig.run (8);
        rig.midi.addEvent (juce::MidiMessage::noteOn (2, 76, (juce::uint8) 100), 0);
        rig.block();
        rig.run (8);
        CHECK_MSG (tap.isTapping (0), how + "nothing was tapped to begin with");

        if (withPanic)
        {
            p.panic();
        }
        else
        {
            rig.midi.addEvent (juce::MidiMessage::noteOff (2, 76), 0);
            rig.midi.addEvent (juce::MidiMessage::noteOff (1, 69), 0);
            rig.bypassed();
        }

        rig.run (2);
        for (int s = 0; s < engine.getNumStrings(); ++s)
            CHECK_MSG (! tap.isTapping (s), how + "string " + juce::String (s) + " is still tapped");

        rig.midi.addEvent (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 100), 0);
        rig.block();
        rig.run (8);
        const double expected = engine.getTuningEngine().computeFrequency (0, 3.0, 0.0);
        const double cents = 1200.0 * std::log2 (engine.getStringFrequency (0) / expected);
        CHECK_MSG (std::abs (cents) < 10.0, how + "fret 3 sounds " + juce::String (cents, 0) + " cents away");
    }
}

LUTHIER_TEST (MidiIntake, aTechniqueSwitchReleasedDuringBypassIsUp)
{
    auto send = [] (Rig& rig, const juce::MidiMessage& message)
    {
        rig.midi.clear();
        rig.midi.addEvent (message, 0);
        rig.block();
        rig.run (40);
    };

    auto releaseInBypass = [] (Rig& rig, const juce::MidiMessage& message)
    {
        rig.midi.clear();
        rig.midi.addEvent (message, 0);
        rig.bypassed();
        rig.run (40);
    };

    {   // the tap keyswitch, which takes the notes played under it
        Rig rig;
        setPlain (*rig.processor, ParamIDs::tapArmed, 1.0f);
        setPlain (*rig.processor, ParamIDs::tapSource, 1.0f);
        rig.run (2);
        send (rig, juce::MidiMessage::noteOn (1, TechniqueKeyswitch::tap, (juce::uint8) 100));
        releaseInBypass (rig, juce::MidiMessage::noteOff (1, TechniqueKeyswitch::tap));
        send (rig, juce::MidiMessage::noteOn (1, 45, (juce::uint8) 100));
        CHECK_MSG (rig.note() == 45, "the note was taken as a tap");
    }

    {   // the slap pedal: only its edges count, so a stale "down" swallows the next press
        Rig rig;
        auto& p = *rig.processor;
        const auto& slap = p.getEngine().getSlapEngine();
        setPlain (p, ParamIDs::slapArmed, 1.0f);
        setPlain (p, ParamIDs::slapTrigger, 1.0f);
        rig.run (2);
        const int cc = slap.getSettings().triggerCc;
        send (rig, juce::MidiMessage::controllerEvent (1, cc, 127));
        CHECK (slap.isModifierHeld());
        releaseInBypass (rig, juce::MidiMessage::controllerEvent (1, cc, 0));
        CHECK (! slap.isModifierHeld());
        send (rig, juce::MidiMessage::controllerEvent (1, cc, 127));
        CHECK_MSG (slap.isModifierHeld(), "the first press of the slap pedal after bypass did nothing");
    }

    {   // the scrape pedal, likewise
        Rig rig;
        auto& p = *rig.processor;
        const auto& scrape = p.getEngine().getScrapeEngine();
        setPlain (p, ParamIDs::scrapeArmed, 1.0f);
        setPlain (p, ParamIDs::scrapeTrigger, 1.0f);
        rig.run (2);
        const int cc = scrape.getSettings().triggerCc;
        send (rig, juce::MidiMessage::controllerEvent (1, cc, 127));
        const auto fired = scrape.getFiredCount();
        CHECK (fired > 0);
        releaseInBypass (rig, juce::MidiMessage::controllerEvent (1, cc, 0));
        CHECK (scrape.getFiredCount() == fired);
        send (rig, juce::MidiMessage::controllerEvent (1, cc, 127));
        CHECK_MSG (scrape.getFiredCount() > fired, "the first press of the scrape pedal after bypass did nothing");
    }
}

//==============================================================================
/*  A tap is measured on the message thread; the tempo the audio thread renders
    with is the audio thread's to write. */
LUTHIER_TEST (MidiIntake, aTapLeavesTheEngineTempoToTheAudioThread)
{
    Rig rig;
    auto& p = *rig.processor;
    rig.run (1);
    const double before = p.getEngine().getTempoBpm();

    for (int i = 0; i < 5; ++i)
        p.tapTempoAt (100.0 + i * (60.0 / 90.0));

    CHECK_NEAR (p.getEffectiveTempo(), 90.0, 0.5);
    CHECK_NEAR (p.getEngine().getTempoBpm(), before, 1.0e-9);

    rig.run (1);
    CHECK_NEAR (p.getEngine().getTempoBpm(), 90.0, 0.5);
}

/*  A tune on its own clock drives the rhythm engine and the synced effects; a
    synced LFO belongs on the same beat. */
LUTHIER_TEST (MidiIntake, syncedModulationFollowsTheTunesOwnClock)
{
    Rig rig;
    auto& p = *rig.processor;

    Tune tune;
    tune.meta.tempoBpm = 180.0;
    TuneSection section;
    section.lengthBars = 8;
    ChordCell cell;
    ProgressionError error = ProgressionError::none;
    parseChordSymbol ("Am", cell, error);
    cell.durationBeats = 32.0;
    section.chords = { cell };
    tune.addSection (section);
    p.getTuneSession().newTune (tune);

    auto& lfo = p.getModMatrix().getLfo (0);
    lfo.setSynced (true);
    lfo.setSyncDivision (ModSyncDivision::quarter);

    auto cyclesOver = [&] (double seconds)
    {
        int cycles = 0;
        float previous = p.getModMatrix().getSourceValue (ModSourceSlots::lfoBase);

        for (int b = 0; b < (int) (seconds * kSr / 256.0); ++b)
        {
            if (b % 6 == 0)
                p.serviceTune();

            rig.run (1);
            const float now = p.getModMatrix().getSourceValue (ModSourceSlots::lfoBase);
            cycles += previous < 0.0f && now >= 0.0f ? 1 : 0;
            previous = now;
        }

        return cycles;
    };

    // Stopped, the plugin's own 120 bpm: two cycles a second.
    const int stopped = cyclesOver (3.0);
    CHECK_MSG (stopped >= 5 && stopped <= 7, juce::String (stopped) + " cycles in 3 s at 120 bpm");

    p.getTunePlayer().play();
    cyclesOver (0.5);
    CHECK_NEAR (p.getEngine().getTempoBpm(), 180.0, 1.0e-6);

    const int playing = cyclesOver (3.0);
    CHECK_MSG (playing >= 8 && playing <= 10, juce::String (playing) + " cycles in 3 s at the tune's 180 bpm");
}
