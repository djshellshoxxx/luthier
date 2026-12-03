// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include "CheckedFileOutputStream.h"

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

    bool flushed = false;
    const juce::TemporaryFile temporary (target);
    auto output = std::make_unique<CheckedFileOutputStream> (temporary.getFile(), flushed);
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
