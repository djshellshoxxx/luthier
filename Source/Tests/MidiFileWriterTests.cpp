// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#include "TestFramework.h"
#include "../Export/MidiFileWriter.h"
#include "../Export/MidiProfiles.h"

using namespace luthier;

LUTHIER_TEST (MidiFileWriter, failingAfterTheHeaderPreservesTheExistingTake)
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
        .getNonexistentChildFile ("luthier-midi-writer", "", false);
    CHECK (folder.createDirectory().wasOk());
    const auto take = folder.getChildFile ("take.mid");
    CHECK (take.replaceWithText ("previous recording"));
    CHECK (! MidiFileWriter::replaceWith (take, [] (juce::OutputStream& out)
    {
        out.write ("MThd", 4);
        return false;
    }));
    CHECK (take.loadFileAsString() == "previous recording");
    // Report a successful serialization ending past the bytes on disk.
    CHECK (! MidiFileWriter::replaceWith (take, [] (juce::OutputStream& out)
    {
        return out.write ("MThd", 4) && out.setPosition (64);
    }));
    CHECK (take.loadFileAsString() == "previous recording");
    CHECK (folder.getNumberOfChildFiles (juce::File::findFiles) == 1);
    CHECK (! MidiFileWriter::write (folder, juce::MidiFile()));
    CHECK (folder.isDirectory());
    CHECK (folder.deleteRecursively());
}

LUTHIER_TEST (MidiFileWriter, savedProfilesMatchTheCompleteInMemoryMidi)
{
    MidiPerformance performance (48000.0);
    performance.addMessage (0, juce::MidiMessage::noteOn (1, 64, (juce::uint8) 110));
    performance.addMessage (24000, juce::MidiMessage::noteOff (1, 64));
    juce::TemporaryFile take (".mid");
    for (const auto profile : { MidiProfile::generic, MidiProfile::luthier })
    {
        MidiExportOptions options;
        options.profile = profile;
        const auto expected = MidiProfiles::exportToMemory (performance, options);
        CHECK (expected.getSize() > 14);
        CHECK (MidiProfiles::exportToFile (performance, options, take.getFile()));
        juce::MemoryBlock saved;
        CHECK (take.getFile().loadFileAsData (saved));
        CHECK (saved == expected);
    }
}

#if JUCE_LINUX || JUCE_MAC
#include "LimitedFileSizeProcess.h"

LUTHIER_TEST (MidiFileWriter, aShortTrackPayloadPreservesTheCompleteEarlierMidi)
{
    constexpr unsigned limit = 24 * 1024;
    const auto process = tests::runWithFileSizeLimit ("aShortTrackPayloadPreservesTheCompleteEarlierMidi", limit);
    CHECK (process != tests::LimitedFileProcess::failed);
    if (process != tests::LimitedFileProcess::runChecks) return;

    juce::MidiMessageSequence track;
    for (int i = 0; i < 20000; ++i)
        track.addEvent (juce::MidiMessage::noteOn (1, 60 + i % 12, (juce::uint8) 90), (double) i);
    juce::MidiFile file;
    file.setTicksPerQuarterNote (960);
    file.addTrack (track);
    juce::MemoryOutputStream encoded;
    CHECK (file.writeTo (encoded, 1));
    CHECK (encoded.getDataSize() > 2 * limit);

    juce::TemporaryFile take (".mid");
    const auto previous = MidiProfiles::exportToMemory (MidiPerformance(), {});
    CHECK (take.getFile().replaceWithData (previous.getData(), previous.getSize()));
    CHECK (! MidiFileWriter::write (take.getFile(), file));
    juce::MemoryBlock kept;
    CHECK (take.getFile().loadFileAsData (kept));
    CHECK (previous == kept);
}
#endif
