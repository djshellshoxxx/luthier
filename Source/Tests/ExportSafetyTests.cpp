// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

// Exports and takes: a failed write keeps the old file and says so, and what is
// written matches what was recorded.

#include "TestFramework.h"
#include "../Notation/NotationExport.h"
#include "../Practice/Looper.h"
#include "../Export/MidiProfiles.h"
#include "../Support/AudioExporter.h"
#include "../Support/TuneExport.h"
#include "../UI/PracticePanel.h"
#include "../PluginProcessor.h"
#include "../Parameters.h"

#include "LimitedFileSizeProcess.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    struct Scratch
    {
        juce::File dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                           .getNonexistentChildFile ("luthier-export-safety", "", false);
        Scratch()  { dir.createDirectory(); }
        ~Scratch() { dir.deleteRecursively(); }
        juce::File file (const juce::String& name) const { return dir.getChildFile (name); }
    };

    PerformanceScore shortScore()
    {
        PerformanceScore score;
        score.beginCapture (120.0, 4, 4);

        for (int i = 0; i < 8; ++i)
        {
            score.noteStarted (i % 4, 5, 50 + i, 440.0, 0.8, 0.5 * i);
            score.noteEnded (i % 4, 0.5 * i + 0.5);
        }

        score.endCapture (4.0);
        return score;
    }
}

//==============================================================================
#if JUCE_LINUX || JUCE_MAC
LUTHIER_TEST (ExportSafety, aFailedNotationWriteKeepsTheExistingFile)
{
    constexpr unsigned limit = 64;
    const auto process = runWithFileSizeLimit ("aFailedNotationWriteKeepsTheExistingFile", limit);
    CHECK (process != LimitedFileProcess::failed);
    if (process != LimitedFileProcess::runChecks) return;

    Scratch scratch;
    const auto score = shortScore();
    CHECK (score.getTotalNoteCount() > 0);

    const juce::String previous = "the take that was already here";

    for (auto [format, name] : { std::pair { NotationFormat::midi, "take.mid" },
                                 std::pair { NotationFormat::guitarPro, "take.gp" },
                                 std::pair { NotationFormat::musicXml, "take.musicxml" },
                                 std::pair { NotationFormat::asciiTab, "take.tab" } })
    {
        const auto target = scratch.file (name);
        CHECK (target.replaceWithText (previous));

        NotationExporter exporter;
        CHECK_MSG (! exporter.write (score, format, target), juce::String (name) + " reported success on a full disk");
        CHECK_MSG (exporter.getLastError().isNotEmpty(), name);
        CHECK_MSG (target.loadFileAsString() == previous, juce::String (name) + " lost the old file");
    }
}
#endif

LUTHIER_TEST (ExportSafety, textExportsKeepTheirLineEndings)
{
    Scratch scratch;
    NotationExporter exporter;
    const auto score = shortScore();

    for (auto [format, name] : { std::pair { NotationFormat::musicXml, "a.musicxml" },
                                 std::pair { NotationFormat::asciiTab, "a.tab" } })
    {
        const auto actual = scratch.file (name), expected = scratch.file (juce::String ("expected-") + name);
        CHECK (exporter.write (score, format, actual));
        CHECK (expected.replaceWithText (format == NotationFormat::musicXml ? exporter.renderMusicXml (score)
                                                                            : exporter.renderAsciiTab (score)));
        CHECK_MSG (actual.hasIdenticalContentTo (expected), name);
    }
}

//==============================================================================
namespace
{
    constexpr double kTakeRate = 8000.0;

    /*  Feeds `seconds` of audio to a recorder; at `noteAt` seconds there is a
        note-on and, on the same sample, the first non-zero audio. */
    void feedTake (SessionRecorder& recorder, double seconds, double noteAt, int extraNotes = 0)
    {
        const int total = (int) (seconds * kTakeRate), onset = (int) (noteAt * kTakeRate);
        constexpr int block = 512;
        juce::AudioBuffer<float> audio (2, block);

        for (int start = 0; start < total; start += block)
        {
            const int n = juce::jmin (block, total - start);
            audio.clear();
            juce::MidiBuffer midi;

            for (int i = 0; i < n; ++i)
                if (start + i >= onset)
                    for (int ch = 0; ch < 2; ++ch)
                        audio.setSample (ch, i, 0.5f);

            if (onset >= start && onset < start + n)
                midi.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), onset - start);

            for (int i = 0; start == 0 && i < extraNotes; ++i)
                midi.addEvent (juce::MidiMessage::noteOn (1, i % 100, (juce::uint8) 100), 1 + i % 500);

            recorder.captureBlock (audio, midi, n);
            recorder.drainMidi();
        }
    }

    struct SavedTake
    {
        double wavSeconds = 0.0, wavOnset = -1.0;
        juce::MidiMessageSequence midi;   // seconds
    };

    SavedTake readTake (const juce::Array<juce::File>& files)
    {
        SavedTake take;

        for (const auto& file : files)
        {
            if (file.hasFileExtension ("wav"))
            {
                juce::WavAudioFormat format;
                std::unique_ptr<juce::AudioFormatReader> reader (
                    format.createReaderFor (file.createInputStream().release(), true));

                if (reader == nullptr)
                    continue;

                juce::AudioBuffer<float> audio (1, (int) reader->lengthInSamples);
                reader->read (&audio, 0, audio.getNumSamples(), 0, true, false);
                take.wavSeconds = (double) audio.getNumSamples() / reader->sampleRate;

                for (int i = 0; i < audio.getNumSamples(); ++i)
                    if (std::abs (audio.getSample (0, i)) > 0.1f)
                    {
                        take.wavOnset = (double) i / reader->sampleRate;
                        break;
                    }
            }
            else
            {
                juce::FileInputStream in (file);
                juce::MidiFile midi;

                if (midi.readFrom (in))
                {
                    midi.convertTimestampTicksToSeconds();

                    for (int t = 0; t < midi.getNumTracks(); ++t)
                        take.midi.addSequence (*midi.getTrack (t), 0.0);
                }
            }
        }

        return take;
    }

    double firstNoteOn (const juce::MidiMessageSequence& midi, int note)
    {
        for (const auto* e : midi)
            if (e->message.isNoteOn() && e->message.getNoteNumber() == note)
                return e->message.getTimeStamp();

        return -1.0;
    }
}

LUTHIER_TEST (ExportSafety, aWrappedSessionTakeKeepsMidiOnItsAudio)
{
    Scratch scratch;
    const MidiExportOptions profiled;

    for (const MidiExportOptions* options : { (const MidiExportOptions*) nullptr, &profiled })
    {
        SessionRecorder recorder;
        CHECK (recorder.prepare (kTakeRate, 1.0));   // a one-minute ring
        recorder.setEnabled (true);
        feedTake (recorder, 90.0, 75.0);

        // The whole ring (30 s..90 s), then the last 20 s of it.
        for (auto [seconds, expected] : { std::pair { 0.0, 45.0 }, std::pair { 20.0, 5.0 } })
        {
            CHECK (recorder.saveLastTake (scratch.dir, seconds, options));
            const auto take = readTake (recorder.getLastSavedFiles());
            CHECK_NEAR (take.wavOnset, expected, 0.01);
            CHECK_NEAR (firstNoteOn (take.midi, 64), expected, 0.01);
        }
    }
}

LUTHIER_TEST (ExportSafety, aSessionTakeWindowReopensWhatWasStillHeld)
{
    Scratch scratch;
    SessionRecorder recorder;
    CHECK (recorder.prepare (kTakeRate, 1.0));
    recorder.setEnabled (true);

    juce::AudioBuffer<float> audio (2, 512);
    audio.clear();
    juce::MidiBuffer start;
    start.addEvent (juce::MidiMessage::programChange (1, 7), 0);
    start.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 1);
    start.addEvent (juce::MidiMessage::pitchWheel (1, 9000), 2);
    start.addEvent (juce::MidiMessage::noteOn (1, 40, (juce::uint8) 90), 3);
    start.addEvent (juce::MidiMessage::noteOn (1, 41, (juce::uint8) 90), 4);
    start.addEvent (juce::MidiMessage::noteOff (1, 41), 5);
    recorder.captureBlock (audio, start, 512);
    feedTake (recorder, 10.0, 8.0);

    CHECK (recorder.saveLastTake (scratch.dir, 4.0));
    const auto take = readTake (recorder.getLastSavedFiles());
    CHECK_NEAR (firstNoteOn (take.midi, 40), 0.0, 0.001);
    CHECK (firstNoteOn (take.midi, 41) < 0.0);

    bool program = false, sustain = false, wheel = false;

    for (const auto* e : take.midi)
    {
        program = program || (e->message.isProgramChange() && e->message.getProgramChangeNumber() == 7);
        sustain = sustain || (e->message.isController() && e->message.getControllerNumber() == 64);
        wheel = wheel || (e->message.isPitchWheel() && e->message.getPitchWheelValue() == 9000);
    }

    CHECK (program && sustain && wheel);
}

#if JUCE_LINUX || JUCE_MAC
LUTHIER_TEST (ExportSafety, aHalfSavedSessionTakeSaysWhichHalfFailed)
{
    // A full disk that still has room for the smaller of the two files.
    constexpr unsigned limit = 1000;
    const auto process = runWithFileSizeLimit ("aHalfSavedSessionTakeSaysWhichHalfFailed", limit);
    CHECK (process != LimitedFileProcess::failed);
    if (process != LimitedFileProcess::runChecks) return;

    LuthierAudioProcessor processor;
    processor.prepareToPlay (kTakeRate, 512);
    SessionTab tab (processor);
    auto& recorder = processor.getSessionRecorder();
    juce::Button* save = nullptr;

    for (auto* child : tab.getChildren())
        if (auto* button = dynamic_cast<juce::TextButton*> (child))
            if (button == &tab.getSaveButton())
                save = button;

    CHECK (save != nullptr);

    // 64 frames of audio (under 1 KB) and 2000 notes (several KB).
    CHECK (recorder.prepare (kTakeRate, 1.0));
    recorder.setEnabled (true);
    feedTake (recorder, 64.0 / kTakeRate, 0.0, 400);
    save->onClick();
    CHECK_MSG (tab.getStatusText().containsIgnoreCase ("MIDI")
                 && tab.getStatusText().containsIgnoreCase ("could not"), tab.getStatusText());

    for (const auto& f : recorder.getLastSavedFiles())
        f.deleteFile();

    // A second of audio and one note.
    recorder.reset();
    feedTake (recorder, 1.0, 0.0);
    save->onClick();
    CHECK_MSG (tab.getStatusText().containsIgnoreCase ("WAV")
                 && tab.getStatusText().containsIgnoreCase ("could not"), tab.getStatusText());

    for (const auto& f : recorder.getLastSavedFiles())
        f.deleteFile();
}
#endif

//==============================================================================
LUTHIER_TEST (ExportSafety, theDraggedTakeIsOneTakeThroughout)
{
    constexpr double sr = 48000.0;
    constexpr int block = 512;
    LuthierAudioProcessor processor;
    processor.prepareToPlay (sr, block);

    auto& recorder = processor.getSessionRecorder();
    CHECK (recorder.prepare (sr, 1.0));
    recorder.setEnabled (true);

    juce::AudioBuffer<float> buffer (juce::jmax (processor.getTotalNumOutputChannels(), 2), block);
    auto play = [&] (int blocks, int note)
    {
        for (int b = 0; b < blocks; ++b)
        {
            buffer.clear();
            juce::MidiBuffer midi;
            if (note > 0 && b == 1)  midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
            if (note > 0 && b == 10) midi.addEvent (juce::MidiMessage::noteOff (1, note), 0);
            processor.processBlock (buffer, midi);
        }
    };

    auto wavOf = [] (const juce::StringArray& paths)
    {
        for (const auto& p : paths)
            if (p.endsWithIgnoreCase (".wav"))
                return juce::File (p);
        return juce::File();
    };

    auto notesIn = [] (const juce::StringArray& paths)
    {
        juce::Array<int> notes;
        juce::FileInputStream in { juce::File (paths[0]) };
        juce::MidiFile file;

        if (file.readFrom (in))
            for (int t = 0; t < file.getNumTracks(); ++t)
                for (const auto* e : *file.getTrack (t))
                    if (e->message.isNoteOn())
                        notes.addIfNotAlreadyThere (e->message.getNoteNumber());

        return notes;
    };

    const auto notOurs = SessionRecorder::getSessionDirectory().findChildFiles (juce::File::findFiles, false, "session-*");
    processor.setPracticePanelOpen (true);   // the recorder runs with the practice tools
    SessionTab tab (processor);
    play (20, 52);
    tab.getSaveButton().onClick();
    const auto first = wavOf (tab.getSaveButton().filesToDrag());
    CHECK (first.existsAsFile());

    // Played on, but nothing new reaches the recorder's MIDI: the saved take is
    // reused, and its MIDI must still be its own.
    recorder.setRecordMidi (false);
    play (20, 55);
    auto dragged = tab.getSaveButton().filesToDrag();
    CHECK (wavOf (dragged) == first);
    CHECK (notesIn (dragged).contains (52));
    CHECK_MSG (! notesIn (dragged).contains (55), "the old WAV was dragged with newer MIDI");

    // New MIDI in the recorder: a fresh take, both halves.
    recorder.setRecordMidi (true);
    play (20, 57);
    dragged = tab.getSaveButton().filesToDrag();
    const auto second = wavOf (dragged);
    CHECK (second.existsAsFile() && second != first);
    CHECK (notesIn (dragged).contains (57));

    // After a reset the old take is not what the recorder holds.
    recorder.reset();
    play (20, 0);
    const auto third = wavOf (tab.getSaveButton().filesToDrag());
    CHECK (third.existsAsFile() && third != second);

    // Only this test's own: the folder is where the player's saved sessions are.
    for (const auto& f : SessionRecorder::getSessionDirectory().findChildFiles (juce::File::findFiles, false, "session-*"))
        if (! notOurs.contains (f))
            f.deleteFile();
}

//==============================================================================
namespace
{
    juce::AudioBuffer<float> constantAudio (int samples, float value)
    {
        juce::AudioBuffer<float> audio (2, samples);

        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill (audio.getWritePointer (ch), value, samples);

        return audio;
    }
}

LUTHIER_TEST (ExportSafety, aFailedReSaveLeavesThePreviousLoopWhole)
{
    Scratch scratch;
    const auto target = scratch.file ("My Loop.luthierloop");
    const auto folder = scratch.file ("My Loop");

    Looper first;
    first.prepare (48000.0, 1.0);
    CHECK (first.importLayer (0, constantAudio (64, 0.25f)) == 64);
    CHECK (first.save (target));

    Looper second;
    second.prepare (48000.0, 1.0);
    CHECK (second.importLayer (0, constantAudio (64, 0.5f)) == 64);
    CHECK (second.importLayer (1, constantAudio (64, 0.75f)) == 64);

    const auto blocked = folder.getChildFile ("layer2.wav");
    CHECK (blocked.createDirectory().wasOk());
    CHECK (! second.save (target));

    Looper restored;
    restored.prepare (48000.0, 1.0);
    CHECK (restored.load (target));
    CHECK_NEAR (restored.getLayer (0).readLeft()[0], 0.25f, 1.0e-5f);
    CHECK (! restored.getLayer (1).hasContent());
    CHECK_MSG (folder.findChildFiles (juce::File::findFiles, false, "*.wav").size() == 1,
               "the failed save left audio behind");

    // With room again, the save replaces the loop and keeps nothing stale.
    CHECK (blocked.deleteRecursively());

    for (float value : { 0.5f, 0.6f })
    {
        CHECK (second.importLayer (0, constantAudio (64, value)) == 64);
        CHECK (second.save (target));
        CHECK (restored.load (target));
        CHECK_NEAR (restored.getLayer (0).readLeft()[0], value, 1.0e-5f);
        CHECK_NEAR (restored.getLayer (1).readLeft()[0], 0.75f, 1.0e-5f);
        CHECK (folder.findChildFiles (juce::File::findFiles, false, "*.wav").size() == 2);
    }
}

LUTHIER_TEST (ExportSafety, stemsThatOnlyPartlyWriteReportFailure)
{
    Scratch scratch;
    Looper looper;
    looper.prepare (48000.0, 1.0);
    CHECK (looper.importLayer (0, constantAudio (64, 0.25f)) == 64);
    CHECK (looper.importLayer (1, constantAudio (64, 0.5f)) == 64);
    CHECK (scratch.file ("Layer 2.wav").createDirectory().wasOk());
    CHECK (! looper.exportStems (scratch.dir));
}

LUTHIER_TEST (ExportSafety, aLoopLoadsAtItsOwnSpeedAtAnotherRate)
{
    Scratch scratch;
    const auto target = scratch.file ("rate.luthierloop");

    Looper source;
    source.prepare (48000.0, 2.0);
    juce::AudioBuffer<float> tone (2, 48000);

    for (int i = 0; i < tone.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
            tone.setSample (ch, i, (float) (0.5 * std::sin (juce::MathConstants<double>::twoPi * 1000.0 * i / 48000.0)));

    CHECK (source.importLayer (0, tone) == 48000);
    source.getLayer (0).getMidi().addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 90), 12000.0);
    CHECK (source.save (target));

    for (double rate : { 96000.0, 44100.0 })
    {
        Looper loaded;
        loaded.prepare (rate, 2.0);
        CHECK (loaded.load (target));
        CHECK (loaded.getLoopLengthSamples() == (int) rate);
        CHECK (loaded.getLayer (0).getRecordedSamples() == (int) rate);

        const auto* audio = loaded.getLayer (0).readLeft();
        int crossings = 0;

        for (int i = 1; i < (int) rate; ++i)
            crossings += audio[i - 1] <= 0.0f && audio[i] > 0.0f ? 1 : 0;

        CHECK_MSG (std::abs (crossings - 1000) <= 2, "1 kHz came back as " + juce::String (crossings) + " Hz");
        CHECK_NEAR (loaded.getLayer (0).getMidi().getStartTime(), 0.25 * rate, 1.0);
    }
}

//==============================================================================
namespace
{
    struct PlayHeadSeen
    {
        double bpm = 0.0;
        bool hadPpq = false, playing = false;
    };

    struct PlayHeadProbe final : juce::AudioProcessor
    {
        explicit PlayHeadProbe (PlayHeadSeen& s)
            : juce::AudioProcessor (BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo())), seen (s) {}

        void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override
        {
            if (auto* head = getPlayHead())
                if (const auto position = head->getPosition())
                {
                    seen.bpm = position->getBpm().orFallback (0.0);
                    seen.hadPpq = position->getPpqPosition().hasValue();
                    seen.playing = position->getIsPlaying();
                }
        }

        const juce::String getName() const override { return "probe"; }
        void prepareToPlay (double, int) override {}
        void releaseResources() override {}
        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return true; }
        bool producesMidi() const override { return false; }
        juce::AudioProcessorEditor* createEditor() override { return nullptr; }
        bool hasEditor() const override { return false; }
        int getNumPrograms() override { return 1; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram (int) override {}
        const juce::String getProgramName (int) override { return {}; }
        void changeProgramName (int, const juce::String&) override {}
        void getStateInformation (juce::MemoryBlock&) override {}
        void setStateInformation (const void*, int) override {}

        PlayHeadSeen& seen;
    };
}

LUTHIER_TEST (ExportSafety, anExportRendersAtTheTempoItWasGiven)
{
    Scratch scratch;
    PlayHeadSeen seen;
    AudioExporter exporter;
    AudioExporter::Options options;
    options.outputFile = scratch.file ("tempo.wav");
    options.tailSeconds = 0.0;
    options.tempoBpm = 90.0;

    juce::MidiMessageSequence sequence;
    sequence.addEvent (juce::MidiMessage::noteOn (1, 52, (juce::uint8) 90), 0.0);
    sequence.addEvent (juce::MidiMessage::noteOff (1, 52), 0.1);

    CHECK (exporter.startExport (options, sequence, {},
                                 [&seen] { return std::make_unique<PlayHeadProbe> (seen); }, {}));

    for (int i = 0; i < 1000 && exporter.isExporting(); ++i)
        juce::Thread::sleep (10);

    CHECK (! exporter.isExporting());
    CHECK_NEAR (seen.bpm, 90.0, 1.0e-9);
    CHECK (! seen.playing && ! seen.hadPpq);   // tempo only: nothing host-locked starts
}

//==============================================================================
LUTHIER_TEST (ExportSafety, aLongTuneExportKeepsTheBandFromBarOne)
{
    if (! edition::has (edition::Feature::midiExport))
        return;

    constexpr int sections = 16, barsEach = 32;
    Tune tune;
    tune.meta.title = "Long";
    tune.meta.tempoBpm = 240.0;

    for (int i = 0; i < sections; ++i)
    {
        TuneSection section;
        section.name = "S" + juce::String (i + 1);
        section.lengthBars = barsEach;
        section.bass.mode = BassMode::root;

        for (const char* symbol : { "Am", "F", "C", "G" })
        {
            ChordCell chord;
            ProgressionError parsed = ProgressionError::none;
            parseChordSymbol (symbol, chord, parsed);
            chord.durationBeats = barsEach;   // four of them fill the section
            section.chords.push_back (chord);
        }

        tune.addSection (section);
    }

    auto processor = std::make_unique<LuthierAudioProcessor>();
    processor->prepareToPlay (48000.0, 512);
    processor->getState().getParameter (ParamIDs::jamEnabled)->setValueNotifyingHost (1.0f);
    processor->getTuneSession().newTune (tune);
    const auto state = processor->captureStateBlock();

    juce::TemporaryFile temp (".mid");
    juce::String error;
    TuneExport::MidiOptions options;
    CHECK_MSG (TuneExport::exportMidi (tune, temp.getFile(), options, error), error);
    CHECK_MSG (TuneExport::appendJamTracks (state, temp.getFile(), error, 11025.0), error);

    juce::FileInputStream in (temp.getFile());
    juce::MidiFile file;
    CHECK (file.readFrom (in));
    const double ticks = file.getTimeFormat();
    std::vector<int> drumBars ((size_t) (sections * barsEach), 0);
    double first = 1.0e12;
    int events = 0;

    for (int t = file.getNumTracks() - 2; t < file.getNumTracks(); ++t)
        for (const auto* e : *file.getTrack (t))
            if (e->message.isNoteOnOrOff())
            {
                ++events;

                if (e->message.isNoteOn())
                {
                    first = juce::jmin (first, e->message.getTimeStamp() / ticks);
                    const int bar = (int) std::floor (e->message.getTimeStamp() / ticks / 4.0 + 1.0e-6);

                    if (t == file.getNumTracks() - 2 && juce::isPositiveAndBelow (bar, (int) drumBars.size()))
                        ++drumBars[(size_t) bar];
                }
            }

    CHECK_MSG (events > JamCapture::kCapacity, "the tune is too short to overflow the ring: " + juce::String (events));
    CHECK_MSG (first < 1.0, "the band starts at beat " + juce::String (first));

    int empty = 0;

    for (int count : drumBars)
        empty += count == 0 ? 1 : 0;

    CHECK_MSG (empty == 0, juce::String (empty) + " bars of the tune have no drums");
}

//==============================================================================
namespace
{
    // The built LuthierRender beside the test runner; absent skips, as CliConvert does.
    juce::File renderTool()
    {
        const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
        const auto config = exe.getParentDirectory();
        return config.getParentDirectory().getParentDirectory()
                 .getChildFile ("LuthierRender_artefacts").getChildFile (config.getFileName())
                #if JUCE_WINDOWS
                 .getChildFile ("LuthierRender.exe");
                #else
                 .getChildFile ("LuthierRender");
                #endif
    }

    int render (juce::StringArray args, juce::String* output = nullptr)
    {
        args.insert (0, renderTool().getFullPathName());
        juce::ChildProcess process;

        if (! process.start (args, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
            return -999;

        const auto text = process.readAllProcessOutput();
        process.waitForProcessToFinish (60000);

        if (output != nullptr)
            *output = text;

        return (int) process.getExitCode();
    }
}

LUTHIER_TEST (ExportSafety, theRendererRefusesArgumentsItCannotRead)
{
    if (! renderTool().existsAsFile())
        return;

    Scratch scratch;
    const auto out = scratch.file ("a.wav").getFullPathName();
    const juce::StringArray base { "--audition", "Open Chords", "--rate", "22050", "--tail", "0", "--out", out };

    for (const auto& bad : { juce::StringArray { "--rate", "abc" }, juce::StringArray { "--tail", "2s" },
                             juce::StringArray { "--depth", "x" }, juce::StringArray { "--tempo", "fast" },
                             juce::StringArray { "--transpose", "up" }, juce::StringArray { "--preset" },
                             juce::StringArray { "--guitar" }, juce::StringArray { "--rate" } })
    {
        auto args = base;
        args.addArray (bad);
        CHECK_MSG (render (args) == 1, bad.joinIntoString (" "));
        CHECK_MSG (! juce::File (out).existsAsFile(), bad.joinIntoString (" "));
        juce::File (out).deleteFile();
    }

    // A negative target, which is the whole useful range.
    auto args = base;
    args.addArray ({ "--normalise", "-6" });
    juce::String text;
    CHECK_MSG (render (args, &text) == 0, text);
    CHECK_MSG (text.contains ("peak -6.00 dBFS"), text);
}

LUTHIER_TEST (ExportSafety, aConversionNeverOverwritesItsInputsOrItsOwnOutputs)
{
    if (! renderTool().existsAsFile())
        return;

    Scratch scratch;

    // Two inputs with one stem.
    const auto in = scratch.file ("in"), out = scratch.file ("out");
    CHECK (in.createDirectory().wasOk());
    NotationExporter exporter;
    CHECK (exporter.write (shortScore(), NotationFormat::asciiTab, in.getChildFile ("song.tab")));
    CHECK (render ({ "--convert", in.getChildFile ("song.tab").getFullPathName(), "--to", "musicxml",
                     "--out", in.getFullPathName() }) == 0);
    CHECK (render ({ "--convert-batch", in.getFullPathName(), "--to", "midi", "--out", out.getFullPathName() }) == 0);
    CHECK (out.findChildFiles (juce::File::findFiles, false, "*.mid").size() == 2);

    // Converting a folder onto itself leaves the sources alone.
    const auto same = scratch.file ("same");
    CHECK (same.createDirectory().wasOk());
    CHECK (out.getChildFile ("song.mid").copyFileTo (same.getChildFile ("song.mid")));
    juce::MemoryBlock before, after;
    CHECK (same.getChildFile ("song.mid").loadFileAsData (before));

    CHECK (render ({ "--convert-batch", same.getFullPathName(), "--to", "midi", "--transpose", "2",
                     "--out", same.getFullPathName() }) == 0);
    CHECK (same.getChildFile ("song.mid").loadFileAsData (after));
    CHECK_MSG (before == after, "the batch rewrote its source");

    CHECK (render ({ "--convert", same.getChildFile ("song.mid").getFullPathName(), "--to", "midi",
                     "--transpose", "2", "--out", same.getFullPathName() }) == 0);
    after.reset();   // loadFileAsData appends
    CHECK (same.getChildFile ("song.mid").loadFileAsData (after));
    CHECK_MSG (before == after, "the single conversion rewrote its source");
}

LUTHIER_TEST (ExportSafety, anImportedFileBringsItsOwnTempo)
{
    juce::MidiFile file;
    file.setTicksPerQuarterNote (960);
    juce::MidiMessageSequence track;
    CHECK_NEAR (AudioExporter::tempoFromMidiFile (file, 100.0), 100.0, 1.0e-9);
    track.addEvent (juce::MidiMessage::tempoMetaEvent (750000), 0.0);
    file.addTrack (track);
    CHECK_NEAR (AudioExporter::tempoFromMidiFile (file, 100.0), 80.0, 1.0e-9);
}
