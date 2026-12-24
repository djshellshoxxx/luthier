/*  The guitar circuit while a note rings and a control moves.

    Leaving Volume 10, taking Tone under its last 1 k and switching a treble
    bleed all change the shape of the solved network. What its coil and
    capacitors were holding has to survive that, or the output drops to nothing
    for a sample and rings back up: a click. */

#include "TestFramework.h"

#include "../DSP/Circuit/GuitarCircuit.h"

using namespace luthier;
using namespace luthier::tests;

namespace luthier::tests { long allocationsOnThisThread() noexcept; }

namespace
{
    constexpr double kNoteHz = 110.0;
    constexpr double kRates[] = { 44100.0, 48000.0, 96000.0, 192000.0 };

    CircuitComponents guitar (double volume, double tone, TrebleBleed bleed = TrebleBleed::none, bool active = false)
    {
        CircuitComponents p;   // 500 k audio pots, 22 nF, a 3 m cable
        p.volume = volume;
        p.tone = tone;
        p.bleed = bleed;
        p.active = active;
        return p;
    }

    double note (int i, double sr) { return std::sin (constants::kTwoPi * kNoteHz * i / sr); }

    struct Move { const char* name; CircuitComponents from, to; };

    std::vector<Move> moves()
    {
        return { { "volume 1.0 to 0.98", guitar (1.0, 1.0), guitar (0.98, 1.0) },
                 { "volume 0.98 to 1.0", guitar (0.98, 1.0), guitar (1.0, 1.0) },
                 { "volume 0.05 to 0.0", guitar (0.05, 1.0), guitar (0.0, 1.0) },
                 { "volume 0.0 to 0.05", guitar (0.0, 1.0), guitar (0.05, 1.0) },
                 { "volume 0.5 to 0.0", guitar (0.5, 1.0), guitar (0.0, 1.0) },
                 { "volume 0.0 to 0.5", guitar (0.0, 1.0), guitar (0.5, 1.0) },
                 { "tone 0.05 to 0.03", guitar (0.7, 0.05), guitar (0.7, 0.03) },
                 { "tone 0.03 to 0.05", guitar (0.7, 0.03), guitar (0.7, 0.05) } };
    }

    std::vector<Move> switches()
    {
        return { { "a bleed switched in", guitar (0.5, 1.0), guitar (0.5, 1.0, TrebleBleed::kinman) },
                 { "a bleed switched out", guitar (0.5, 1.0, TrebleBleed::kinman), guitar (0.5, 1.0) },
                 { "the active buffer in", guitar (0.8, 1.0), guitar (0.8, 1.0, TrebleBleed::none, true) },
                 { "the active buffer out", guitar (0.8, 1.0, TrebleBleed::none, true), guitar (0.8, 1.0) } };
    }

    /** The note through one circuit that changes at `changeAt`, and through two that never do. */
    struct Renders { std::vector<double> moved, before, after; };

    Renders renderMove (const Move& m, double sr, int changeAt, int total)
    {
        GuitarCircuit moved, before, after;

        for (auto* c : { &moved, &before })  { c->prepare (sr); c->setComponents (m.from); }
        after.prepare (sr);
        after.setComponents (m.to);

        Renders r;

        for (int i = 0; i < total; ++i)
        {
            if (i == changeAt)
                moved.setComponents (m.to);

            const double x = note (i, sr);
            r.moved.push_back (moved.process (x));
            r.before.push_back (before.process (x));
            r.after.push_back (after.process (x));
        }

        return r;
    }

    double largestStep (const std::vector<double>& x, int from, int to)
    {
        double s = 0.0;
        for (int i = juce::jmax (1, from); i < to; ++i)
            s = juce::jmax (s, std::abs (x[(size_t) i] - x[(size_t) i - 1]));
        return s;
    }

    /** The sample nearest a crest of the note after a second: where a jump in gain steps hardest. */
    int crestAfterASecond (double sr) { return (int) std::lround ((kNoteHz + 0.25) / kNoteHz * sr); }
}

//==============================================================================
/*  Whatever the change, the output never leaves the band between the setting it
    came from and the one it went to. */
LUTHIER_TEST (CircuitContinuity, aChangeOfTopologyKeepsWhatTheNetworkHolds)
{
    auto all = moves();
    for (const auto& s : switches())
        all.push_back (s);

    for (double sr : kRates)
        for (const auto& m : all)
        {
            const int changeAt = crestAfterASecond (sr);
            const int total = changeAt + (int) (sr * 0.05);
            const auto r = renderMove (m, sr, changeAt, total);

            double worst = 0.0;

            for (int i = changeAt; i < total; ++i)
            {
                const double a = r.before[(size_t) i], b = r.after[(size_t) i], y = r.moved[(size_t) i];
                worst = juce::jmax (worst, juce::jmin (a, b) - y, y - juce::jmax (a, b));
            }

            // The note is 1 at its crest. A new load does ring a real coil a
            // little - 2 % of the note - and that much is the circuit's.
            CHECK_MSG (worst < 0.025, juce::String (m.name) + " at " + juce::String (sr, 0) + " Hz: the output left the two settings by "
                                       + juce::String (worst, 4) + " of the note");
        }
}

/*  A knob is a ramp (engine.md rule 4), so a move of a few percent steps no
    harder than twice the note itself does. */
LUTHIER_TEST (CircuitContinuity, aKnobMoveStepsNoHarderThanTwiceTheNote)
{
    for (double sr : kRates)
        for (const auto& m : moves())
        {
            const int changeAt = crestAfterASecond (sr);
            const int total = changeAt + (int) (sr * 0.05);
            const auto r = renderMove (m, sr, changeAt, total);

            const double steady = juce::jmax (largestStep (r.before, changeAt, total), largestStep (r.after, changeAt, total));
            const double step = largestStep (r.moved, changeAt, total);

            // The network calls anything under 1 k a wire, so a 500 k pot meets
            // ground from 0.2 % of the note (-54 dB): one step, that size at any rate.
            const bool meetsGround = m.from.volume == 0.0 || m.to.volume == 0.0;
            const double allowed = juce::jmax (2.0 * steady, meetsGround ? 0.0025 : 0.0);

            CHECK_MSG (step <= allowed, juce::String (m.name) + " at " + juce::String (sr, 0) + " Hz: stepped "
                                               + juce::String (step / steady, 2) + " times the note's own step");
        }
}

/*  The ramp ends on the value asked for, bit for bit, and an idle network does
    not ramp at all: a render starts at its settings. */
LUTHIER_TEST (CircuitContinuity, aMoveSettlesExactlyOnItsTarget)
{
    for (double sr : kRates)
        for (const auto& m : moves())
        {
            GuitarCircuit circuit;
            circuit.prepare (sr);
            circuit.setComponents (m.from);
            CHECK (circuit.getComponents() == m.from);

            for (int i = 0; i < 2000; ++i)
                circuit.process (note (i, sr));

            // Set again every block, as the engine does.
            for (int i = 0; i < (int) (sr * 0.03); ++i)
            {
                if (i % 64 == 0)
                    circuit.setComponents (m.to);

                circuit.process (note (2000 + i, sr));
            }

            CHECK_MSG (circuit.getComponents() == m.to, juce::String (m.name) + " did not settle at " + juce::String (sr, 0) + " Hz");
        }
}

/*  A different value in the same place (a longer cable, another tone cap): the
    capacitor keeps its voltage. */
LUTHIER_TEST (CircuitContinuity, aNewComponentValueKeepsTheVoltage)
{
    auto from = guitar (0.6, 0.02), to = from;
    to.cableLength = 12.0;
    to.toneCap = 47.0e-9;

    for (double sr : kRates)
    {
        const int changeAt = crestAfterASecond (sr);
        const int total = changeAt + (int) (sr * 0.02);
        const auto r = renderMove ({ "a longer cable", from, to }, sr, changeAt, total);

        // The coil and the bigger cap settle to their new balance in a few
        // milliseconds, so this is about the first samples: no jump.
        const double jump = std::abs (r.moved[(size_t) changeAt] - r.moved[(size_t) changeAt - 1]);
        const double steady = juce::jmax (largestStep (r.before, changeAt, total), largestStep (r.after, changeAt, total));

        CHECK_MSG (jump <= 3.0 * steady, "a new cable and cap jumped " + juce::String (jump / steady, 2)
                                           + " times the note's own step at " + juce::String (sr, 0) + " Hz");
    }
}

/*  An active guitar's tone filter follows the signal while the control is out
    of circuit, so easing it off 10 does not start it from silence. */
LUTHIER_TEST (CircuitContinuity, theActiveToneLeavesBypassWithoutAStep)
{
    for (double sr : kRates)
    {
        const Move m { "active tone 1.0 to 0.9", guitar (1.0, 1.0, TrebleBleed::none, true), guitar (1.0, 0.9, TrebleBleed::none, true) };
        const int changeAt = crestAfterASecond (sr);
        const int total = changeAt + (int) (sr * 0.05);
        const auto r = renderMove (m, sr, changeAt, total);

        const double steady = largestStep (r.before, changeAt, total);
        const double step = largestStep (r.moved, changeAt, total);
        CHECK_MSG (step <= 2.0 * steady, "at " + juce::String (sr, 0) + " Hz the active tone stepped "
                                           + juce::String (step / steady, 2) + " times the note's own step");
    }
}

/*  Fast automation over the topology changes stays finite and bounded, and
    never allocates. */
LUTHIER_TEST (CircuitContinuity, automatingAcrossTheTopologiesIsBoundedAndDoesNotAllocate)
{
    GuitarCircuit circuit;
    circuit.prepare (48000.0);
    circuit.setComponents (guitar (1.0, 1.0));

    juce::Random random (0x51de);
    const long before = allocationsOnThisThread();
    double peak = 0.0;

    for (int block = 0; block < 4000; ++block)
    {
        auto p = guitar (random.nextInt (5) / 4.0, random.nextInt (5) / 4.0, (TrebleBleed) random.nextInt (4), random.nextInt (8) == 0);
        p.bleedSeries = random.nextBool();
        p.taper = (PotTaper) random.nextInt (3);
        p.hasCoil = random.nextInt (10) != 0;
        p.cableOn = random.nextInt (4) != 0;
        circuit.setComponents (p);

        for (int i = 0; i < 37; ++i)
            peak = juce::jmax (peak, std::abs (circuit.process (note (block * 37 + i, 48000.0))));
    }

    CHECK_MSG (allocationsOnThisThread() == before, "the circuit allocated");
    CHECK_MSG (std::isfinite (peak) && peak < 2.0, "the output reached " + juce::String (peak, 3) + " from a note of 1");
}
