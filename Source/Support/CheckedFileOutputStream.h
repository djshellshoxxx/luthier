// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#pragma once

#include <juce_core/juce_core.h>
#include <array>

namespace luthier
{
// Some format writers ignore errors from their final header or track writes.
// JUCE's buffered flush can also hide a positive short write. Record each OS
// write's result and publish the complete status after the encoder closes.
class CheckedFileOutputStream final : public juce::FileOutputStream
{
public:
    CheckedFileOutputStream (const juce::File& file, bool& result) : FileOutputStream (file, 0), flushed (result) {}
    bool write (const void* bytes, size_t count) override
    {
        complete = complete && FileOutputStream::write (bytes, count);
        return complete;
    }
    bool writeRepeatedByte (juce::uint8 byte, size_t count) override
    {
        std::array<juce::uint8, 256> padding;
        padding.fill (byte);
        while (count > 0)
        {
            const auto n = juce::jmin (count, padding.size());
            if (! write (padding.data(), n)) return false;
            count -= n;
        }
        return complete;
    }
    bool setPosition (juce::int64 position) override
    {
        complete = complete && position >= 0 && FileOutputStream::setPosition (position);
        return complete;
    }
    ~CheckedFileOutputStream() override
    {
        flush();
        flushed = complete && getStatus().wasOk();
    }

private:
    bool& flushed;
    bool complete = true;
};
} // namespace luthier
