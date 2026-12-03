// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#include "TestFramework.h"
#include "../Support/AudioFileWriter.h"

using namespace luthier;

LUTHIER_TEST (AudioFileWriter, preservesAnExistingTakeOnFailureAndFinalizesTheReplacement)
{
    juce::TemporaryFile take (".wav");
    const auto& file = take.getFile();
    CHECK (file.replaceWithText ("previous take"));

    juce::WavAudioFormat wav;
    juce::AudioBuffer<float> audio (2, 64);
    audio.clear();
    audio.setSample (0, 12, 1.25f);
    const auto options = juce::AudioFormatWriterOptions {}.withSampleRate (48000)
                                                          .withNumChannels (2)
                                                          .withBitsPerSample (32);
    CHECK (writeAudioFile (file, wav, options.withBitsPerSample (7), audio, 64)
           == AudioFileWriteResult::unsupportedFormat);
    CHECK (writeAudioFile (file, wav, options, audio, 65) == AudioFileWriteResult::writeFailed);
    CHECK (writeAudioFile (file, wav, options, audio, -1) == AudioFileWriteResult::writeFailed);
    CHECK (file.loadFileAsString() == "previous take");
    CHECK (writeAudioFile (file, wav, options, audio, 40) == AudioFileWriteResult::success);

    auto input = file.createInputStream();
    CHECK (input != nullptr);
    if (! input) return;

    std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (input.release(), true));
    CHECK (reader != nullptr);
    if (! reader) return;

    CHECK (reader->sampleRate == 48000 && reader->numChannels == 2 && reader->lengthInSamples == 40);
    CHECK (reader->bitsPerSample == 32 && reader->usesFloatingPointData);
    audio.clear();
    CHECK (reader->read (&audio, 0, 40, 0, true, true));
    CHECK (audio.getSample (0, 12) == 1.25f && audio.getSample (1, 12) == 0.0f);
    CHECK (writeAudioFile (file.getParentDirectory(), wav, options, audio, 40) == AudioFileWriteResult::cannotCreate);
}

LUTHIER_TEST (AudioFileWriter, finalizesAiffAndFlacWithTheRequestedEncoding)
{
    juce::AiffAudioFormat aiff;
    juce::FlacAudioFormat flac;
    const auto options = juce::AudioFormatWriterOptions {}.withSampleRate (44100)
                                                          .withNumChannels (1)
                                                          .withBitsPerSample (24);
    juce::AudioBuffer<float> audio (1, 37);
    for (juce::AudioFormat* format : std::array<juce::AudioFormat*, 2> { &aiff, &flac })
    {
        juce::TemporaryFile take (format->getFileExtensions()[0]);
        audio.clear();
        audio.setSample (0, 5, 0.25f);
        CHECK (writeAudioFile (take.getFile(), *format, options, audio, 37) == AudioFileWriteResult::success);
        auto input = take.getFile().createInputStream();
        CHECK (input != nullptr);
        if (! input) continue;

        std::unique_ptr<juce::AudioFormatReader> reader (format->createReaderFor (input.release(), true));
        CHECK (reader != nullptr);
        if (! reader) continue;

        CHECK (reader->sampleRate == 44100 && reader->numChannels == 1 && reader->lengthInSamples == 37);
        CHECK (reader->bitsPerSample == 24);
        audio.clear();
        CHECK (reader->read (&audio, 0, 37, 0, true, true));
        CHECK (std::abs (audio.getSample (0, 5) - 0.25f) < 1.0e-6f);
    }
}

#if JUCE_LINUX || JUCE_MAC
#include "LimitedFileSizeProcess.h"

LUTHIER_TEST (AudioFileWriter, aPositiveShortWritePreservesThePreviousRecording)
{
    const auto process = tests::runWithFileSizeLimit ("aPositiveShortWritePreservesThePreviousRecording", 6);
    CHECK (process != tests::LimitedFileProcess::failed);
    if (process != tests::LimitedFileProcess::runChecks) return;

    juce::WavAudioFormat wav;
    juce::AiffAudioFormat aiff;
    juce::FlacAudioFormat flac;
    const auto options = juce::AudioFormatWriterOptions {}.withSampleRate (48000).withNumChannels (2).withBitsPerSample (24);
    juce::AudioBuffer<float> audio (2, 64);
    audio.clear();
    for (juce::AudioFormat* format : std::array<juce::AudioFormat*, 3> { &wav, &aiff, &flac })
    {
        juce::TemporaryFile take (format->getFileExtensions()[0]);
        CHECK (take.getFile().replaceWithText ("prior"));
        CHECK (writeAudioFile (take.getFile(), *format, options, audio, 64) != AudioFileWriteResult::success);
        CHECK (take.getFile().loadFileAsString() == "prior");
    }
}
#endif
