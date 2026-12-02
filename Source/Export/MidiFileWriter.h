// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "../Support/CheckedFileOutputStream.h"

namespace luthier::MidiFileWriter
{
// A buffered writer can accept the entire MIDI file and fail when it flushes.
// Close the checked sibling first, so replacement also works on Windows.
template <typename Write>
bool replaceWith (const juce::File& target, Write write)
{
    if (target == juce::File() || target.isDirectory() || target.getParentDirectory().createDirectory().failed())
        return false;

    const juce::TemporaryFile temporary (target);
    juce::int64 expectedSize = 0;
    bool complete = false;
    {
        CheckedFileOutputStream output (temporary.getFile(), complete);
        if (! output.openedOk() || ! write (output))
            return false;
        expectedSize = output.getPosition();
    }
    // A valid sequential serialization must also reach its final position.
    return complete && expectedSize > 0 && temporary.getFile().getSize() == expectedSize
           && temporary.overwriteTargetFileWithTemporary();
}

inline bool write (const juce::File& target, const juce::MidiFile& midi)
{
    return replaceWith (target, [&midi] (juce::OutputStream& out) { return midi.writeTo (out, 1); });
}
} // namespace luthier::MidiFileWriter
