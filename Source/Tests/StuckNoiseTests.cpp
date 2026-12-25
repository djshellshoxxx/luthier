/*  A noise that never ends. Bursts used to mean "held until released", so a
    slap's clack, which has bursts and no owner, buzzed until the pool stole it.
    Only an event that asks to be sustained is held, and only while its owner
    keeps calling. */
#include "TestFramework.h"
#include "../DSP/Noise/NoiseEngine.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;

    NoiseEvent buzz (bool sustained)
    {
        NoiseEvent e;
        e.noiseClass = NoiseClass::fretBuzz;
        e.level = 0.2;
        e.burstHz = 82.0;
        e.sustained = sustained;
        return e;
    }

    double run (NoiseEngine& engine, double seconds)
    {
        std::array<double, NoiseEngine::kMaxStringsHere> excitation {}, surface {};
        double peak = 0.0;

        for (int i = 0; i < (int) (seconds * kSr); ++i)
            peak = juce::jmax (peak, std::abs (engine.processSample (excitation.data(), surface.data(), 6)));

        return peak;
    }
}

LUTHIER_TEST (StuckNoise, aClackWithBurstsEndsByItself)
{
    NoiseEngine engine;
    engine.prepare (kSr);

    CHECK (engine.trigger (buzz (false)) >= 0);
    CHECK (run (engine, 0.05) > 0.0);
    run (engine, 0.2);
    CHECK (engine.getActiveCount (NoiseClass::fretBuzz) == 0);
    CHECK (engine.isIdle());
}

LUTHIER_TEST (StuckNoise, aHeldBuzzLastsUntilItsOwnerLetsGo)
{
    NoiseEngine engine;
    engine.prepare (kSr);
    const int index = engine.trigger (buzz (true));
    CHECK (index >= 0);

    // Two seconds of blocks, each updated.
    for (int block = 0; block < 200; ++block)
    {
        engine.getGenerator (NoiseClass::fretBuzz, index)->setSustainLevel (0.2);
        run (engine, 0.01);
    }

    CHECK (engine.getActiveCount (NoiseClass::fretBuzz) == 1);

    engine.getGenerator (NoiseClass::fretBuzz, index)->release();
    run (engine, 0.2);
    CHECK (engine.isIdle());
}

LUTHIER_TEST (StuckNoise, aBuzzWhoseOwnerHasGoneIsReleased)
{
    NoiseEngine engine;
    engine.prepare (kSr);
    CHECK (engine.trigger (buzz (true)) >= 0);

    run (engine, NoiseGenerator::kOrphanSeconds * 0.9);
    CHECK (engine.getActiveCount (NoiseClass::fretBuzz) == 1);

    run (engine, 0.3);
    CHECK (engine.isIdle());
}

LUTHIER_TEST (StuckNoise, halvingThePoolsLeavesNoBuzzOutOfReach)
{
    NoiseEngine engine;
    engine.prepare (kSr);

    const int size = NoiseEngine::kPoolSizes[(size_t) NoiseClass::fretBuzz];
    std::vector<int> indices;

    for (int i = 0; i < size; ++i)
        indices.push_back (engine.trigger (buzz (true)));

    engine.setDegraded (true);

    for (const int index : indices)
    {
        auto* generator = engine.getGenerator (NoiseClass::fretBuzz, index);
        CHECK_MSG (generator != nullptr, "generator " + juce::String (index) + " cannot be released");

        if (generator != nullptr)
            generator->release();
    }

    run (engine, 0.2);
    CHECK (engine.isIdle());
}
