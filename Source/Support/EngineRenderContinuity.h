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
//
// What a rebuilt engine renders first is not yet the new sound: its delay lines (the
// limiter's look-ahead, a convolver's partition) still hold the old one, and the seam
// between them comes out one latency later. The way back in waits that long: seamDelay.
class EngineRenderContinuity
{
public:
    /** The fade in once the seam has passed. Short: a note kept while the engine
        was busy starts right behind the seam, and this must not blunt its attack. */
    static constexpr double kFadeAfterSeamSeconds = 0.002;

    void prepare (double sampleRate) noexcept
    {
        fadeLength = juce::jmax (1, juce::roundToInt (0.005 * sampleRate));
        attackLength = juce::jmax (1, juce::roundToInt (kFadeAfterSeamSeconds * sampleRate));
        rampLength = fadeLength;
        tail = hold = ramp = 0;
        rendering = true;
        last.fill (0.0f);
        anchor.fill (0.0f);
    }

    void process (juce::AudioBuffer<float>& main, bool rendered, int seamDelay) noexcept
    {
        const int n = main.getNumSamples();
        if (n == 0) return;

        if (rendering != rendered)
        {
            anchor = last;
            tail = fadeLength;
            if (rendered)
                hold = juce::jmax (hold, seamDelay);   // a block missed during the hold does not end it
            ramp = rampLength = hold > 0 ? attackLength : fadeLength;
            rendering = rendered;
        }
        if (! rendered)
            main.clear();

        const int fading = juce::jmin (juce::jmax (tail, rendered ? hold + ramp : 0), n);
        const int channels = juce::jmin (main.getNumChannels(), (int) last.size());
        for (int ch = 0; ch < channels; ++ch)
        {
            if (fading > 0)
            {
                auto* samples = main.getWritePointer (ch);
                for (int i = 0; i < fading; ++i)
                {
                    const float held = (float) juce::jmax (0, tail - i) / (float) fadeLength;
                    const float muted = (float) juce::jlimit (0, rampLength, hold + ramp - i) / (float) rampLength;
                    samples[i] = held * anchor[(size_t) ch] + (1.0f - muted) * samples[i];
                }
            }
            last[(size_t) ch] = main.getSample (ch, n - 1);
        }
        tail = juce::jmax (0, tail - fading);
        if (rendered)
        {
            const int held = juce::jmin (hold, fading);
            hold -= held;
            ramp = juce::jmax (0, ramp - (fading - held));
        }
    }

    /** False while the last block was one the engine missed. */
    bool isRendering() const noexcept { return rendering; }

private:
    std::array<float, 2> last {}, anchor {};
    int fadeLength = 1, attackLength = 1, rampLength = 1;
    int tail = 0;   // samples left of the old output's fade to silence
    int hold = 0;   // samples the engine's own delay lines still carry the old sound
    int ramp = 0;   // samples left of the engine's fade back in, after the hold
    bool rendering = true;
};
} // namespace luthier
