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
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

LUTHIER_TEST (AudioFileWriter, aPositiveShortWritePreservesThePreviousRecording)
{
    struct rlimit limit {};
    const bool haveLimit = getrlimit (RLIMIT_FSIZE, &limit) == 0;
    CHECK (haveLimit);
    if (! haveLimit) return;
    constexpr rlim_t maxBytes = 6;
    if (limit.rlim_cur != maxBytes)
    {
        // Apply the small write limit to a fresh copy of this test only.
        const auto binary = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName().toStdString();
        const auto pid = fork();
        if (pid == 0)
        {
            limit.rlim_cur = maxBytes;
            struct sigaction ignore {};
            ignore.sa_handler = SIG_IGN;
            sigemptyset (&ignore.sa_mask);
            if (sigaction (SIGXFSZ, &ignore, nullptr) != 0 || setrlimit (RLIMIT_FSIZE, &limit) != 0) _exit (126);
            // The shard counts the parent runner's summary and manifest only.
            const int sink = open ("/dev/null", O_WRONLY);
            if (sink < 0 || dup2 (sink, STDOUT_FILENO) < 0) _exit (126);
            if (sink != STDOUT_FILENO) close (sink);
            execl ("/usr/bin/env", "env", "LUTHIER_TEST_MANIFEST=", binary.c_str(),
                   "aPositiveShortWritePreservesThePreviousRecording", (char*) nullptr);
            _exit (127);
        }
        CHECK (pid > 0);
        if (pid <= 0) return;
        int status = 0;
        pid_t completed;
        do { completed = waitpid (pid, &status, 0); } while (completed == -1 && errno == EINTR);
        CHECK (completed == pid && WIFEXITED (status) && WEXITSTATUS (status) == 0);
        return;
    }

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
