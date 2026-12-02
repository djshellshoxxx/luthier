// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>

namespace luthier
{
// The message thread may own the engine for a structural edit. A host callback
// must keep moving, so finish the last main-output sample smoothly and blend the
// guitar back in when rendering resumes. Other buses and the backing mix are independent.
class EngineRenderContinuity
{
public:
    void prepare (double sampleRate) noexcept
    {
        fadeLength = juce::jmax (1, juce::roundToInt (0.005 * sampleRate));
        remaining = 0;
        rendering = true;
        last.fill (0.0f);
        anchor.fill (0.0f);
    }

    void process (juce::AudioBuffer<float>& main, bool rendered) noexcept
    {
        const int n = main.getNumSamples();
        if (n == 0) return;

        if (rendering != rendered)
        {
            anchor = last;
            remaining = fadeLength;
            rendering = rendered;
        }
        if (! rendered)
            main.clear();

        const int fading = juce::jmin (remaining, n);
        const int channels = juce::jmin (main.getNumChannels(), (int) last.size());
        for (int ch = 0; ch < channels; ++ch)
        {
            if (fading > 0)
            {
                auto* samples = main.getWritePointer (ch);
                for (int i = 0; i < fading; ++i)
                {
                    const float held = (float) (remaining - i) / (float) fadeLength;
                    samples[i] += held * (anchor[(size_t) ch] - samples[i]);
                }
            }
            last[(size_t) ch] = main.getSample (ch, n - 1);
        }
        remaining -= fading;
    }

private:
    std::array<float, 2> last {}, anchor {};
    int fadeLength = 1, remaining = 0;
    bool rendering = true;
};
} // namespace luthier
