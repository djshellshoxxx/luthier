// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace luthier
{
enum class AudioFileWriteResult { success, cannotCreate, unsupportedFormat, writeFailed, cannotReplace };

// Close the format writer (including its header/trailer) before replacing an existing take.
inline AudioFileWriteResult writeAudioFile (const juce::File& target, juce::AudioFormat& format,
                                           const juce::AudioFormatWriterOptions& options,
                                           const juce::AudioBuffer<float>& audio, int numSamples)
{
    if (target == juce::File() || target.isDirectory() || target.getParentDirectory().createDirectory().failed())
        return AudioFileWriteResult::cannotCreate;

    if (numSamples < 0 || numSamples > audio.getNumSamples())
        return AudioFileWriteResult::writeFailed;

    // The writer owns the stream and may write its final bytes in its destructor.
    // Flush before closing so a buffered write error reaches the caller as well.
    struct CheckedOutput final : juce::FileOutputStream
    {
        CheckedOutput (const juce::File& file, bool& result) : FileOutputStream (file), flushed (result) {}
        ~CheckedOutput() override
        {
            flush();
            flushed = getStatus().wasOk();
        }
        bool& flushed;
    };

    bool flushed = false;
    const juce::TemporaryFile temporary (target);
    auto output = std::make_unique<CheckedOutput> (temporary.getFile(), flushed);
    if (! output->openedOk())
        return AudioFileWriteResult::cannotCreate;

    std::unique_ptr<juce::OutputStream> stream = std::move (output);

    auto writer = format.createWriterFor (stream, options);
    if (! writer)
        return AudioFileWriteResult::unsupportedFormat;

    if (! writer->writeFromAudioSampleBuffer (audio, 0, numSamples))
        return AudioFileWriteResult::writeFailed;

    writer.reset();
    if (! flushed)
        return AudioFileWriteResult::writeFailed;

    return temporary.overwriteTargetFileWithTemporary() ? AudioFileWriteResult::success
                                                        : AudioFileWriteResult::cannotReplace;
}
} // namespace luthier
