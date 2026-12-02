// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#include "TestFramework.h"
#include "../Practice/Looper.h"

using namespace luthier;

LUTHIER_TEST (SessionRecorder, manualAndAutoSavesKeepEachInstancesAudioAndMidi)
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
        .getNonexistentChildFile ("luthier-session-takes", "", false);
    juce::Array<juce::File> saved;
    for (int take = 0; take < 3; ++take)
    {
        SessionRecorder recorder;
        CHECK (recorder.prepare (8000.0, 0.01));
        recorder.setEnabled (true);
        recorder.setAutoSaveOnStop (true);
        juce::AudioBuffer<float> audio (2, 64);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 64; ++i)
                audio.setSample (ch, i, 0.125f * (float) (take + 1));
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60 + take, (juce::uint8) 90), 0);
        recorder.captureBlock (audio, midi, 64);
        CHECK (take == 1 ? recorder.stop (folder) : recorder.saveLastTake (folder));
        const auto files = recorder.getLastSavedFiles();
        CHECK (files.size() == 2);
        if (files.size() == 2)
        {
            CHECK (files[0].getFileNameWithoutExtension() == files[1].getFileNameWithoutExtension());
            for (const auto& file : files)
            {
                CHECK (! saved.contains (file));
                saved.add (file);
            }
        }
    }
    CHECK (folder.getNumberOfChildFiles (juce::File::findFiles) == 6);
    juce::WavAudioFormat format;
    for (int take = 0; take < saved.size() / 2; ++take)
    {
        std::unique_ptr<juce::AudioFormatReader> wav (format.createReaderFor (saved[2 * take].createInputStream().release(), true));
        CHECK (wav != nullptr);
        if (wav != nullptr)
        {
            juce::AudioBuffer<float> block (1, 1);
            CHECK (wav->read (&block, 0, 1, 0, true, false));
            CHECK_NEAR (block.getSample (0, 0), 0.125f * (float) (take + 1), 0.001f);
        }
        juce::MidiFile file;
        juce::FileInputStream input (saved[2 * take + 1]);
        CHECK (file.readFrom (input));
        CHECK (file.getNumTracks() == 1);
        if (file.getNumTracks() == 1)
        {
            const auto* note = file.getTrack (0)->getEventPointer (0);
            CHECK (note != nullptr && note->message.isNoteOn() && note->message.getNoteNumber() == 60 + take);
        }
    }
    CHECK (folder.deleteRecursively());
}
