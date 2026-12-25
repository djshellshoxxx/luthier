// Standby is a switch: it mutes at once. Only the way back warms up slowly.
#include "TestFramework.h"
#include "../DSP/Amp/AmpEngine.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;

    double rmsOver (AmpEngine& amp, double seconds, double& phase)
    {
        double sum = 0.0;
        const int n = (int) (seconds * kSr);

        for (int i = 0; i < n; ++i)
        {
            const double out = amp.processSample (0.3 * std::sin (phase));
            phase += 2.0 * constants::kPi * 220.0 / kSr;
            sum += out * out;
        }

        return std::sqrt (sum / n);
    }
}

LUTHIER_TEST (AmpStandby, goingIntoStandbyMutesWithinAQuarterSecond)
{
    AmpEngine amp;
    amp.prepare (kSr, 512);
    double phase = 0.0;

    rmsOver (amp, 0.5, phase);
    const double playing = rmsOver (amp, 0.1, phase);
    CHECK (playing > 1.0e-4);

    amp.setStandby (true);
    rmsOver (amp, 0.25, phase);
    const double muted = rmsOver (amp, 0.1, phase);

    CHECK_MSG (20.0 * std::log10 (juce::jmax (1.0e-12, muted) / playing) < -60.0,
               "standby still passes " + juce::String (20.0 * std::log10 (juce::jmax (1.0e-12, muted) / playing), 1) + " dB");
}

LUTHIER_TEST (AmpStandby, comingOutWarmsUpAndResendingChangesNothing)
{
    AmpEngine amp;
    amp.prepare (kSr, 512);
    double phase = 0.0;

    amp.setStandby (true);
    rmsOver (amp, 0.3, phase);
    amp.setStandby (false);
    CHECK (amp.isWarmingUp());

    const double early = rmsOver (amp, 0.1, phase);

    // The host bridge sends every control again each block.
    for (int block = 0; block < 400; ++block)
    {
        amp.setStandby (false);
        rmsOver (amp, 0.01, phase);
    }

    const double later = rmsOver (amp, 0.1, phase);
    CHECK_MSG (later > early * 2.0, "no warm-up: " + juce::String (early, 6) + " to " + juce::String (later, 6));
}
