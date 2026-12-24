// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#pragma once

#include <juce_core/juce_core.h>
#include <algorithm>
#include <cstdint>
#include <vector>

namespace luthier
{
/*  The attack of the master limiter: a sliding minimum of the gain each incoming
    sample needs, then a box average of that minimum. When the window outlasts the
    box, the average has fully reached what a sample needs by the time it leaves the
    look-ahead line, whatever the transient. */
class LookaheadAttack
{
public:
    void prepare (int windowSamples, int boxSamples)
    {
        window = juce::jmax (1, windowSamples);
        boxLength = juce::jmax (1, boxSamples);

        const auto size = (size_t) juce::nextPowerOfTwo (window + 2);
        values.assign (size, 1.0);
        indices.assign (size, 0);
        ring.assign ((size_t) boxLength, 1.0);
        reset (1.0);
    }

    void reset (double gain) noexcept
    {
        head = tail = boxIndex = 0;
        counter = 0;
        std::fill (ring.begin(), ring.end(), gain);
        sum = gain * boxLength;
    }

    /** Samples until a requirement has left the window and the box. */
    int getLength() const noexcept { return window + boxLength; }

    double next (double required) noexcept
    {
        const int mask = (int) values.size() - 1;

        while (tail != head && values[(size_t) ((tail - 1) & mask)] >= required)
            tail = (tail - 1) & mask;

        values[(size_t) tail] = required;
        indices[(size_t) tail] = counter;
        tail = (tail + 1) & mask;

        while (indices[(size_t) head] <= counter - window)
            head = (head + 1) & mask;

        ++counter;

        const double windowMin = values[(size_t) head];
        sum += windowMin - ring[(size_t) boxIndex];
        ring[(size_t) boxIndex] = windowMin;

        if (++boxIndex >= boxLength)
        {
            boxIndex = 0;
            sum = 0.0;   // re-summed once per box, so rounding never accumulates

            for (const double value : ring)
                sum += value;
        }

        return juce::jlimit (0.0, 1.0, sum / boxLength);
    }

private:
    std::vector<double> values, ring;
    std::vector<std::int64_t> indices;
    int window = 1, boxLength = 1;
    int head = 0, tail = 0, boxIndex = 0;
    std::int64_t counter = 0;
    double sum = 1.0;
};
} // namespace luthier
