#include "Pedal.h"
#include "PedalsDrive.h"
#include "PedalsMod.h"

namespace luthier
{

//==============================================================================
void Pedal::prepareBase (double sampleRate, int maxBlockSize)
{
    sr = sampleRate;
    maxBlock = juce::jmax (1, maxBlockSize);

    bypassFade.prepare (sr, 0.010);

    mixSmooth.prepare (sr, constants::kParamSmoothSeconds);
    mixSmooth.snapTo (mixTarget);

    dryL.assign ((size_t) (kMaxLatency + maxBlock), 0.0);
    dryR.assign ((size_t) (kMaxLatency + maxBlock), 0.0);

    mixSmooth.snapToTarget();

    lastBypassState = bypassed;
}

//==============================================================================
void Pedal::processWithBypass (double* left, double* right, int numSamples) noexcept
{
    if (left == nullptr || right == nullptr || numSamples <= 0)
        return;

    // The dry copy used for the bypass crossfade and the wet/dry mix is sized from
    // maxBlockSize. If a host sends more than it promised, split rather than
    // silently skipping the blend - which would leave a "bypassed" pedal audible.
    if (numSamples > maxBlock)
    {
        for (int offset = 0; offset < numSamples;)
        {
            const int count = juce::jmin (maxBlock, numSamples - offset);
            processWithBypass (left + offset, right + offset, count);
            offset += count;
        }

        return;
    }

    // Also while the mix is still travelling to its target: skipping the blend as
    // soon as the target reached 1 jumped straight to fully wet (a click), and
    // left the smoother at the old value for the next move to jump from.
    const bool mixMoving = std::abs (mixSmooth.getCurrent() - mixTarget) > 1.0e-4;
    const bool needsDry = (mixTarget < 0.999) || mixMoving || bypassFade.isActive()
                            || (bypassed != lastBypassState);

    // A pedal that never called prepareBase() has no dry path to blend.
    const bool hasDry = (int) dryL.size() >= kMaxLatency + numSamples;
    const int latency = hasDry ? juce::jlimit (0, kMaxLatency, getLatencySamples()) : 0;

    /*  Kept up on every block, wanted or not: the samples the dry path still
        holds have to be the ones that came in, whenever it is heard next. */
    struct DryHistory
    {
        ~DryHistory()
        {
            if (count > 0)
                for (auto* line : { l, r })
                    std::memmove (line, line + count, sizeof (double) * (size_t) kMaxLatency);
        }

        double* l;
        double* r;
        int count;
    };

    const DryHistory history { dryL.data(), dryR.data(), hasDry ? numSamples : 0 };

    if (hasDry)
    {
        std::copy (left, left + numSamples, dryL.begin() + kMaxLatency);
        std::copy (right, right + numSamples, dryR.begin() + kMaxLatency);
    }

    const double* const lateL = dryL.data() + (kMaxLatency - latency);
    const double* const lateR = dryR.data() + (kMaxLatency - latency);

    if (bypassed && ! bypassFade.isActive())
    {
        // Fully bypassed: the pedal stands still and goes stale. See resumeFromBypass().
        lastBypassState = bypassed;
        stoodStill = true;

        if (latency > 0)
        {
            std::copy (lateL, lateL + numSamples, left);
            std::copy (lateR, lateR + numSamples, right);
        }

        return;
    }

    if (stoodStill)
    {
        stoodStill = false;
        resumeFromBypass();
    }

    process (left, right, numSamples);

    if (! needsDry || ! hasDry)
    {
        lastBypassState = bypassed;
        return;
    }

    for (int i = 0; i < numSamples; ++i)
    {
        mixSmooth.setTarget (mixTarget);
        const double mix = mixSmooth.next();

        // Crossfade the bypass switch over 10 ms so a footswitch never clicks.
        double blend = mix;

        if (bypassFade.isActive())
        {
            const double fade = bypassFade.next();
            blend = bypassed ? mix * (1.0 - fade) : mix * fade;
        }
        else if (bypassed)
        {
            blend = 0.0;
        }

        left[i]  = sanitise (lateL[i] * (1.0 - blend) + left[i]  * blend);
        right[i] = sanitise (lateR[i] * (1.0 - blend) + right[i] * blend);
    }

    lastBypassState = bypassed;
}

//==============================================================================
juce::String Pedal::getParameterText (int index) const
{
    if (! juce::isPositiveAndBelow (index, getNumParameters()))
        return {};

    const auto& d = getParameterDescriptor (index);
    const double v = getParameterValue (index);

    if (d.isDiscrete)
    {
        const int step = juce::jlimit (0, juce::jmax (0, d.numSteps - 1), (int) std::round (v));

        if (d.choices != nullptr)
            return d.choices[step];

        return juce::String (step + 1);
    }

    const juce::String unit (d.unit);

    if (unit == "Hz")
    {
        if (v >= 1000.0)
            return juce::String (v / 1000.0, 2) + " kHz";

        return juce::String (v, v < 100.0 ? 1 : 0) + " Hz";
    }

    if (unit == "ms")
        return juce::String (v, v < 10.0 ? 2 : 1) + " ms";

    if (unit == "dB")
        return (v > 0.0 ? "+" : "") + juce::String (v, 1) + " dB";

    if (unit == "s")
        return juce::String (v, 2) + " s";

    if (unit == ":1")
        return juce::String (v, 1) + ":1";

    if (unit == "st")
        return (v > 0.0 ? "+" : "") + juce::String (v, 1) + " st";

    if (unit == "cent")
        return (v > 0.0 ? "+" : "") + juce::String (v, 0) + " c";

    if (unit == "oct")
        return juce::String (v, 1) + " oct";

    if (unit == "deg")
        return juce::String (v, 0) + juce::String::fromUTF8 ("\xc2\xb0");

    // Unitless controls read as a percentage, which is what a player expects from
    // a knob with no markings.
    if (d.minValue >= 0.0 && d.maxValue <= 2.0)
        return juce::String (juce::roundToInt (v * 100.0)) + "%";

    return juce::String (v, 2);
}

//==============================================================================
const char* Pedal::getTypeName (PedalType t) noexcept
{
    switch (t)
    {
        case PedalType::None:           return "Empty";
        case PedalType::Compressor:     return "Compressor";
        case PedalType::NoiseGate:      return "Noise Gate";
        case PedalType::Wah:            return "Wah";
        case PedalType::EnvelopeFilter: return "Envelope Filter";
        case PedalType::Octaver:        return "Octaver";
        case PedalType::PitchShifter:   return "Pitch Shifter";
        case PedalType::Overdrive:      return "Overdrive";
        case PedalType::Distortion:     return "Distortion";
        case PedalType::Fuzz:           return "Fuzz";
        case PedalType::Boost:          return "Boost";
        case PedalType::VolumePedal:    return "Volume Pedal";
        case PedalType::Chorus:         return "Chorus";
        case PedalType::Phaser:         return "Phaser";
        case PedalType::Flanger:        return "Flanger";
        case PedalType::Tremolo:        return "Tremolo";
        case PedalType::RotarySpeaker:  return "Rotary";
        case PedalType::Delay:          return "Delay";
        case PedalType::Reverb:         return "Reverb";
        case PedalType::SpringReverb:   return "Spring Reverb";
        case PedalType::GraphicEQ:      return "Graphic EQ";
        case PedalType::ParametricEQ:   return "Parametric EQ";
        case PedalType::Doubler:        return "Doubler";
        case PedalType::Gater:          return "Gater";
        case PedalType::NumTypes:
        default:                        return "Empty";
    }
}

bool Pedal::isPreAmpPedal (PedalType t) noexcept
{
    switch (t)
    {
        case PedalType::Compressor:
        case PedalType::NoiseGate:
        case PedalType::Wah:
        case PedalType::EnvelopeFilter:
        case PedalType::Octaver:
        case PedalType::PitchShifter:
        case PedalType::Overdrive:
        case PedalType::Distortion:
        case PedalType::Fuzz:
        case PedalType::Boost:
        case PedalType::VolumePedal:
        case PedalType::Chorus:
        case PedalType::GraphicEQ:
        case PedalType::ParametricEQ:
            return true;

        default:
            return false;
    }
}

bool Pedal::isPostAmpPedal (PedalType t) noexcept
{
    switch (t)
    {
        case PedalType::Doubler:        // ambiguity-resolutions 3: post-amp, pre-cab
        case PedalType::Gater:          // a rhythmic gate sits in the loop, like the tremolo
        case PedalType::Chorus:
        case PedalType::Phaser:
        case PedalType::Flanger:
        case PedalType::Tremolo:
        case PedalType::RotarySpeaker:
        case PedalType::Delay:
        case PedalType::Reverb:
        case PedalType::SpringReverb:
        case PedalType::GraphicEQ:
        case PedalType::ParametricEQ:
        case PedalType::Compressor:
        case PedalType::NoiseGate:
            return true;

        default:
            return false;
    }
}

//==============================================================================
std::unique_ptr<Pedal> Pedal::create (PedalType t)
{
    switch (t)
    {
        case PedalType::Compressor:     return std::make_unique<CompressorPedal>();
        case PedalType::NoiseGate:      return std::make_unique<NoiseGatePedal>();
        case PedalType::Wah:            return std::make_unique<WahPedal>();
        case PedalType::EnvelopeFilter: return std::make_unique<EnvelopeFilterPedal>();
        case PedalType::Octaver:        return std::make_unique<OctaverPedal>();
        case PedalType::PitchShifter:   return std::make_unique<PitchShifterPedal>();
        case PedalType::Overdrive:      return std::make_unique<OverdrivePedal>();
        case PedalType::Distortion:     return std::make_unique<DistortionPedal>();
        case PedalType::Fuzz:           return std::make_unique<FuzzPedal>();
        case PedalType::Boost:          return std::make_unique<BoostPedal>();
        case PedalType::VolumePedal:    return std::make_unique<VolumePedal>();
        case PedalType::Chorus:         return std::make_unique<ChorusPedal>();
        case PedalType::Phaser:         return std::make_unique<PhaserPedal>();
        case PedalType::Flanger:        return std::make_unique<FlangerPedal>();
        case PedalType::Tremolo:        return std::make_unique<TremoloPedal>();
        case PedalType::RotarySpeaker:  return std::make_unique<RotaryPedal>();
        case PedalType::Delay:          return std::make_unique<DelayPedal>();
        case PedalType::Reverb:         return std::make_unique<ReverbPedal>();
        case PedalType::SpringReverb:   return std::make_unique<SpringReverbPedal>();
        case PedalType::GraphicEQ:      return std::make_unique<GraphicEqPedal>();
        case PedalType::ParametricEQ:   return std::make_unique<ParametricEqPedal>();
        case PedalType::Doubler:        return std::make_unique<DoublerPedal>();
        case PedalType::Gater:          return std::make_unique<GaterPedal>();

        case PedalType::None:
        case PedalType::NumTypes:
        default:
            return nullptr;
    }
}

} // namespace luthier
