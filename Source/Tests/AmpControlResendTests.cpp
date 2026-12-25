/*  The parameter bridge re-sends every amp control on every block. A value that
    has not moved must not redesign the filters, and skipping the design must not
    leave stale coefficients behind after a rate, model or quality change.
*/

#include "TestFramework.h"
#include "../DSP/Amp/AmpEngine.h"

#include <array>
#include <cmath>
#include <cstring>

namespace
{
using namespace luthier;

struct Controls
{
    double gain = 0.35, bass = 0.5, mid = 0.5, treble = 0.5, presence = 0.4, master = 0.7;
    bool bright = false, midBoost = false;
};

void send (AmpEngine& amp, const Controls& c)
{
    amp.setGain (c.gain);
    amp.setBass (c.bass);
    amp.setMid (c.mid);
    amp.setTreble (c.treble);
    amp.setPresence (c.presence);
    amp.setMaster (c.master);
    amp.setBrightSwitch (c.bright);
    amp.setMidBoost (c.midBoost);
}

/** Moves every control away and back, so each filter is designed afresh. */
void sendForcingDesign (AmpEngine& amp, const Controls& c)
{
    Controls away;
    away.gain = c.gain > 1.0 ? 0.1 : 1.9;
    away.bass = c.bass > 0.5 ? 0.0 : 1.0;
    away.mid = c.mid > 0.5 ? 0.0 : 1.0;
    away.treble = c.treble > 0.5 ? 0.0 : 1.0;
    away.presence = c.presence > 1.0 ? 0.1 : 1.9;
    away.bright = ! c.bright;
    away.midBoost = ! c.midBoost;
    send (amp, away);
    send (amp, c);
}
}

LUTHIER_TEST (AmpControlResend, unchangedControlsDoNotRedesignFilters)
{
    AmpEngine amp;
    amp.prepare (48000.0, 64);
    Controls c;
    c.gain = 0.6; c.bass = 1.2; c.bright = true;
    send (amp, c);

    const auto settled = amp.getFilterDesignCount();
    for (int block = 0; block < 100; ++block)
        send (amp, c);
    CHECK_MSG (amp.getFilterDesignCount() == settled,
               juce::String ((int) (amp.getFilterDesignCount() - settled)) + " filter designs in 100 idle blocks");

    // Out-of-range values clamp to the same setting.
    amp.setGain (5.0);
    const auto clamped = amp.getFilterDesignCount();
    amp.setGain (9.0);
    CHECK (amp.getFilterDesignCount() == clamped);

    // Every control that shapes a filter still reaches it.
    auto moves = [&amp] (auto&& change)
    {
        const auto before = amp.getFilterDesignCount();
        change();
        return amp.getFilterDesignCount() > before;
    };
    CHECK (moves ([&] { amp.setGain (0.2); }));
    CHECK (moves ([&] { amp.setBass (0.3); }));
    CHECK (moves ([&] { amp.setMid (0.3); }));
    CHECK (moves ([&] { amp.setTreble (0.3); }));
    CHECK (moves ([&] { amp.setPresence (0.9); }));
    CHECK (moves ([&] { amp.setBrightSwitch (false); }));
    CHECK (moves ([&] { amp.setMidBoost (true); }));
    CHECK (moves ([&] { amp.setModel (AmpModel::VoxAC30); }));
    CHECK (moves ([&] { amp.prepare (96000.0, 64); }));
    CHECK (moves ([&] { amp.setOversamplingFactor (2, 4, true); }));
    CHECK (moves ([&] { amp.setOversamplingFactor (4); }));
}

LUTHIER_TEST (AmpControlResend, outputIsBitExactAcrossRateModelAndQualityChanges)
{
    constexpr int blockSize = 64;

    for (int m = 0; m < (int) AmpModel::NumModels; ++m)
    {
        // once: a control is sent only when it changes. resent: every block.
        // forced: every block, with a full redesign, as the setters used to do.
        std::array<AmpEngine, 3> amps;
        auto& once = amps[0];
        auto& resent = amps[1];
        auto& forced = amps[2];

        for (auto& amp : amps)
        {
            amp.prepare (48000.0, blockSize);
            amp.setModel ((AmpModel) m);
        }

        Controls c;
        juce::Random random (4243 + m);
        int differing = 0;
        bool finite = true;

        for (int block = 0; block < 72; ++block)
        {
            const Controls before = c;
            if (block == 6)  c.gain = 0.8;
            if (block == 10) c.bright = true;
            if (block == 14) { c.bass = -0.3; c.mid = 1.4; }
            if (block == 18) { c.treble = 1.3; c.presence = 1.6; }
            if (block == 22) c.midBoost = true;

            for (auto& amp : amps)
            {
                if (block == 26) amp.setOversamplingFactor (2, 4, true);   // quality step, crossfaded
                if (block == 34) amp.setOversamplingFactor (4, 4, true);
                if (block == 42) amp.setOversamplingFactor (2);            // hard switch
                if (block == 46) amp.prepare (96000.0, blockSize);         // same controls, new rate
                if (block == 52) amp.setModel ((AmpModel) ((m + 5) % (int) AmpModel::NumModels));
                if (block == 56) amp.setModel (AmpModel::Custom);
                if (block == 58) amp.setCustomStages (5);
                if (block == 60) amp.setCustomPowerTube (PowerTube::EL84);
                if (block == 62) amp.setCustomToneStackStyle (3);
                if (block == 66) { amp.prepare (44100.0, blockSize); amp.setOversamplingFactor (8, 8, false); }
            }

            if (std::memcmp (&before, &c, sizeof (double) * 6) != 0
                || before.bright != c.bright || before.midBoost != c.midBoost)
                send (once, c);
            send (resent, c);
            sendForcingDesign (forced, c);

            std::array<std::array<double, blockSize>, 3> audio;
            for (int i = 0; i < blockSize; ++i)
                audio[0][(size_t) i] = 0.3 * (2.0 * random.nextDouble() - 1.0);
            audio[1] = audio[2] = audio[0];

            for (size_t a = 0; a < amps.size(); ++a)
                amps[a].processMono (audio[a].data(), blockSize);

            for (const double x : audio[0])
                finite = finite && std::isfinite (x);
            if (std::memcmp (audio[0].data(), audio[1].data(), sizeof (audio[0])) != 0
                || std::memcmp (audio[0].data(), audio[2].data(), sizeof (audio[0])) != 0)
                ++differing;
        }

        CHECK_MSG (differing == 0, juce::String (AmpEngine::getModelName ((AmpModel) m)) + ": "
                                       + juce::String (differing) + " of 72 blocks differ");
        CHECK (finite);
    }
}
