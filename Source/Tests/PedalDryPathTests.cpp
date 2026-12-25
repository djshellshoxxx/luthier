/*  PB-07 (spec/design/v2/pedalboard/01-latency-defect-pb07.md): switching a pedal must
    not move the plug-in's latency, and what a pedal lets through dry is as late as what
    it processes, or the two comb when they are heard together. */

#include "TestFramework.h"

#include "../DSP/Effects/EffectsChain.h"
#include "../DSP/Effects/Pedal.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 64;

    /** Where an impulse comes out, through processWithBypass; -1 for none. */
    int peakOf (Pedal& pedal, int at, int total)
    {
        std::vector<double> l ((size_t) total, 0.0), r;
        l[(size_t) at] = 0.5;
        r = l;

        for (int o = 0; o < total; o += kBlock)
            pedal.processWithBypass (l.data() + o, r.data() + o, juce::jmin (kBlock, total - o));

        int peak = -1;
        double best = 1.0e-6;

        for (int i = 0; i < total; ++i)
            if (std::abs (l[(size_t) i]) > best)
            {
                best = std::abs (l[(size_t) i]);
                peak = i;
            }

        return peak < 0 ? -1 : peak - at;
    }
}

LUTHIER_TEST (PedalDryPath, theDrySignalIsAsLateAsThePedal)
{
    int late = 0;

    for (int t = 1; t < (int) PedalType::NumTypes; ++t)
        for (int factor : { 1, 2, 4, 8 })
        {
            auto pedal = Pedal::create ((PedalType) t);
            pedal->prepare (kSr, kBlock);
            pedal->resetParametersToDefault();
            pedal->setOversamplingFactor (factor);
            const juce::String what = juce::String (Pedal::getTypeName ((PedalType) t)) + " at " + juce::String (factor) + "x";
            const int latency = pedal->getLatencySamples();
            late += latency > 0 ? 1 : 0;

            // Bypassed. Off a block's edge, so the delay has to carry over it.
            pedal->setBypassed (true);
            pedal->resetBase();
            CHECK_MSG (peakOf (*pedal, kBlock - 2, 6 * kBlock) == latency, what + ": bypassed, the dry signal is not where the pedal says");

            // Dry by the mix.
            pedal->setBypassed (false);
            pedal->setMix (0.0);
            pedal->resetBase();
            CHECK_MSG (peakOf (*pedal, kBlock - 2, 6 * kBlock) == latency, what + ": at mix 0, the dry signal is not where the pedal says");
        }

    CHECK_MSG (late >= 3, "no pedal here has a latency: this proves nothing");
}

/*  The sound of the defect: a clean pass at half mix through a pedal that is late lost
    everything around the comb's first notch. Boost at unity is as good as a wire. */
LUTHIER_TEST (PedalDryPath, aFadeIntoBypassKeepsTheDrySignalWhole)
{
    for (int t = 1; t < (int) PedalType::NumTypes; ++t)
    {
        auto pedal = Pedal::create ((PedalType) t);
        pedal->prepare (kSr, kBlock);
        pedal->resetParametersToDefault();
        pedal->setOversamplingFactor (4);
        pedal->setMix (0.0);
        pedal->resetBase();

        // Mix 0 throughout: whatever the switch does, only the dry path is heard.
        const int latency = pedal->getLatencySamples(), n = 96 * kBlock;
        std::vector<double> in ((size_t) n), l, r;

        for (int i = 0; i < n; ++i)
            in[(size_t) i] = 0.3 * std::sin (constants::kTwoPi * 4800.0 * i / kSr);

        l = in;
        r = in;

        for (int b = 0; b < 96; ++b)
        {
            if (b == 24 || b == 48 || b == 50)
                pedal->setBypassed (! pedal->isBypassed());

            pedal->processWithBypass (l.data() + b * kBlock, r.data() + b * kBlock, kBlock);
        }

        double worst = 0.0;

        for (int i = latency; i < n; ++i)
            worst = juce::jmax (worst, std::abs (l[(size_t) i] - in[(size_t) (i - latency)]), std::abs (r[(size_t) i] - in[(size_t) (i - latency)]));

        CHECK_MSG (worst < 1.0e-9, juce::String (Pedal::getTypeName ((PedalType) t)) + ": the dry path moved by " + juce::String (worst, 6));
    }
}

LUTHIER_TEST (PedalDryPath, switchingAPedalDoesNotMoveTheChainsLatency)
{
    EffectsChain chain;
    chain.prepare (kSr, kBlock);
    chain.setSlotType (0, PedalType::Overdrive);
    chain.setSlotType (1, PedalType::Fuzz);
    chain.setSlotType (2, PedalType::Chorus);
    chain.setOversamplingFactor (4);

    std::vector<double> l ((size_t) kBlock, 0.0), r ((size_t) kBlock, 0.0);
    chain.processStereo (l.data(), r.data(), kBlock);
    const int latency = chain.getLatencySamples();
    CHECK (latency > 0);

    juce::Random random (7);

    for (int b = 0; b < 200; ++b)
    {
        const int slot = random.nextInt (3);
        chain.setSlotBypassed (slot, ! chain.isSlotBypassed (slot));
        chain.processStereo (l.data(), r.data(), kBlock);
        CHECK (chain.getLatencySamples() == latency);
    }

    // And it is what an impulse through the bypassed chain takes.
    for (int slot = 0; slot < 3; ++slot)
        chain.setSlotBypassed (slot, true);

    for (int b = 0; b < 40; ++b)
    {
        std::fill (l.begin(), l.end(), 0.0);
        std::fill (r.begin(), r.end(), 0.0);
        chain.processStereo (l.data(), r.data(), kBlock);
    }

    std::fill (l.begin(), l.end(), 0.0);
    std::fill (r.begin(), r.end(), 0.0);
    l[0] = r[0] = 0.25;
    chain.processStereo (l.data(), r.data(), kBlock);
    CHECK (std::max_element (l.begin(), l.end()) - l.begin() == latency);
}
