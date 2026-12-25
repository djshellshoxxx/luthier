/*  What the legacy rack pedals remember: a tail must not outlive a bypass, and
    must survive a knob that is being turned. */

#include "TestFramework.h"

#include "../DSP/Effects/PedalsMod.h"

using namespace luthier;

namespace luthier::tests { long allocationsOnThisThread() noexcept; }

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 128;

    struct Stereo
    {
        std::vector<double> l, r;
        explicit Stereo (int n) : l ((size_t) n, 0.0), r ((size_t) n, 0.0) {}
        int size() const { return (int) l.size(); }
    };

    /** A loud noisy chord, the same every time. */
    Stereo burst (int n, uint64_t seed = 7)
    {
        Stereo s (n);
        RtRandom rng { seed };

        for (int i = 0; i < n; ++i)
        {
            const double tone = 0.2 * std::sin (constants::kTwoPi * 110.0 * i / kSr)
                                + 0.2 * std::sin (constants::kTwoPi * 392.0 * i / kSr);
            s.l[(size_t) i] = tone + 0.1 * rng.nextBipolar();
            s.r[(size_t) i] = tone + 0.1 * rng.nextBipolar();
        }

        return s;
    }

    /** Runs a buffer through the pedal in blocks, `each` before every one. */
    template <typename Each>
    void run (Pedal& pedal, Stereo& s, Each&& each)
    {
        for (int o = 0; o < s.size(); o += kBlock)
        {
            each (o);
            pedal.processWithBypass (s.l.data() + o, s.r.data() + o, juce::jmin (kBlock, s.size() - o));
        }
    }

    void run (Pedal& pedal, Stereo& s) { run (pedal, s, [] (int) {}); }

    double peakOf (const Stereo& s)
    {
        double m = 0.0;

        for (int i = 0; i < s.size(); ++i)
            m = juce::jmax (m, std::abs (s.l[(size_t) i]), std::abs (s.r[(size_t) i]));

        return m;
    }

    double energy (const Stereo& s, int from, int to)
    {
        double e = 0.0;

        for (int i = from; i < to; ++i)
            e += s.l[(size_t) i] * s.l[(size_t) i] + s.r[(size_t) i] * s.r[(size_t) i];

        return e;
    }

    double largestStep (const Stereo& s, int from, int to)
    {
        double m = 0.0;

        for (int i = juce::jmax (1, from); i < to; ++i)
            m = juce::jmax (m, std::abs (s.l[(size_t) i] - s.l[(size_t) i - 1]),
                               std::abs (s.r[(size_t) i] - s.r[(size_t) i - 1]));

        return m;
    }

    double worstDifference (const Stereo& a, const Stereo& b)
    {
        double m = 0.0;

        for (int i = 0; i < a.size(); ++i)
            m = juce::jmax (m, std::abs (a.l[(size_t) i] - b.l[(size_t) i]),
                               std::abs (a.r[(size_t) i] - b.r[(size_t) i]));

        return m;
    }

    double dB (double gain) { return juce::Decibels::gainToDecibels (gain, -200.0); }

    //==========================================================================
    /** The reverb as the released betas run it, every line exactly as long as
        its delay. Holds ReverbPedal to the same samples at settled settings. */
    struct ReleasedReverb
    {
        std::vector<double> lines[8], pre;
        int index[8] = {}, preIndex = 0, preDelay = 0;
        OnePoleLP damp[8];
        Allpass1 diffL[4], diffR[4];
        DCBlocker dcL, dcR;
        double gain = 0.0, mix = 0.0;

        ReleasedReverb (const ReverbPedal& p, double sr)
        {
            static const int primes[8] = { 1123, 1291, 1483, 1663, 1871, 2053, 2273, 2467 };
            static const double charScale[4] = { 0.55, 1.60, 0.75, 1.05 };
            static const double diffusion[4] = { 0.72, 0.68, 0.61, 0.55 };

            const double scale = (0.45 + p.getParameterValue (0) * 1.10) * charScale[(int) p.getParameterValue (4)] * (sr / 44100.0);
            double average = 0.0;

            for (int i = 0; i < 8; ++i)
            {
                lines[i].assign ((size_t) juce::jlimit (64, (int) (sr * 0.35), (int) (primes[i] * scale)), 0.0);
                average += (double) lines[i].size();
                damp[i].prepare (sr);
                damp[i].setCutoff (juce::jmin (juce::jmap (1.0 - p.getParameterValue (2), 0.0, 1.0, 900.0, 16000.0), sr * 0.47));
            }

            for (int i = 0; i < 4; ++i)
            {
                diffL[i].setCoefficient (diffusion[i]);
                diffR[i].setCoefficient (-diffusion[i]);
            }

            gain = juce::jlimit (0.0, 0.998, std::exp (-6.907755 * (average / 8.0) / (juce::jmax (0.05, p.getParameterValue (1)) * sr)));
            mix = p.getParameterValue (5);
            preDelay = (int) (p.getParameterValue (3) * 0.001 * sr);
            pre.assign ((size_t) preDelay + 1, 0.0);
            dcL.prepare (sr, 12.0);
            dcR.prepare (sr, 12.0);
        }

        void process (Stereo& s)
        {
            for (int n = 0; n < s.size(); ++n)
            {
                pre[(size_t) preIndex] = flushDenormal ((s.l[(size_t) n] + s.r[(size_t) n]) * 0.5);
                preIndex = (preIndex + 1) % (int) pre.size();
                double dl = pre[(size_t) preIndex], dr = dl;

                for (int i = 0; i < 4; ++i)
                {
                    dl = diffL[i].process (dl);
                    dr = diffR[i].process (dr);
                }

                double taps[8], sum = 0.0;

                for (int i = 0; i < 8; ++i)
                {
                    taps[i] = lines[i][(size_t) index[i]];
                    sum += taps[i];
                }

                for (int i = 0; i < 8; ++i)
                {
                    const double v = damp[i].process ((taps[i] - sum * 0.25) * gain) + ((i & 1) ? dr : dl) * 0.30;
                    lines[i][(size_t) index[i]] = flushDenormal (sanitise (v));
                    index[i] = (index[i] + 1) % (int) lines[i].size();
                }

                const double wetL = dcL.process ((taps[0] + taps[2] + taps[4] + taps[6]) * 0.25);
                const double wetR = dcR.process ((taps[1] + taps[3] + taps[5] + taps[7]) * 0.25);
                s.l[(size_t) n] = sanitise (s.l[(size_t) n] * (1.0 - mix * 0.4) + wetL * mix);
                s.r[(size_t) n] = sanitise (s.r[(size_t) n] * (1.0 - mix * 0.4) + wetR * mix);
            }
        }
    };

    //==========================================================================
    constexpr int kPlayed = 24000;          // half a second of chord
    constexpr int kTail = 144000;           // then three of tail
    constexpr int kMoveAt = kPlayed + 4800;

    /** Half a second of chord into the reverb, then its tail alone, with `each`
        free to turn a knob before every block. */
    template <typename Each>
    Stereo reverbTail (double startSize, Each&& each)
    {
        ReverbPedal pedal;
        pedal.prepare (kSr, kBlock);
        pedal.setParameterValue (0, startSize);
        pedal.setParameterValue (1, 6.0);
        pedal.setParameterValue (5, 1.0);

        auto s = burst (kPlayed + kTail);
        std::fill (s.l.begin() + kPlayed, s.l.end(), 0.0);
        std::fill (s.r.begin() + kPlayed, s.r.end(), 0.0);
        run (pedal, s, [&] (int o) { each (pedal, o); });
        return s;
    }
}

//==============================================================================
//  Bypass
//==============================================================================
LUTHIER_TEST (RackPedalMemory, noPedalPlaysWhatItHeardBeforeABypass)
{
    for (int t = 1; t < (int) PedalType::NumTypes; ++t)
    {
        const auto type = (PedalType) t;

        // A drive holds milliseconds. What it plays here is its DC blocker
        // settling back to the clipper's bias at rest, not the chord.
        const bool drive = type == PedalType::Overdrive || type == PedalType::Distortion
                             || type == PedalType::Fuzz || type == PedalType::Boost;

        // Switched off in silence, it has nothing to forget and must add no
        // thump of its own by forgetting it.
        for (bool played : { true, false })
        {
            if (played && drive)
                continue;

            const juce::String name (Pedal::getTypeName (type));
            auto pedal = Pedal::create (type);
            pedal->prepare (kSr, kBlock);
            pedal->resetParametersToDefault();
            pedal->reset();
            pedal->resetBase();

            auto before = burst ((int) kSr);

            if (! played)
                before = Stereo ((int) kSr);

            run (*pedal, before);

            pedal->setBypassed (true);
            Stereo away ((int) (2.0 * kSr));
            run (*pedal, away);

            pedal->setBypassed (false);
            Stereo back ((int) (3.0 * kSr));
            const auto allocations = luthier::tests::allocationsOnThisThread();
            run (*pedal, back);
            const auto allocated = luthier::tests::allocationsOnThisThread() - allocations;

            const double level = dB (peakOf (back));
            CHECK_MSG (level < -90.0, name + (played ? " after a chord" : " after silence") + " comes back playing "
                                        + juce::String (level, 1) + " dBFS");
            CHECK_MSG (allocated == 0, name + " allocated " + juce::String (allocated) + " times on the way back");
        }
    }
}

/*  Hiding the old audio must not leave a trace of it in the new: a pedal that
    comes back plays exactly what one that never heard the chord would. */
LUTHIER_TEST (RackPedalMemory, aPedalBackFromBypassMatchesAFreshOne)
{
    for (auto type : { PedalType::Delay, PedalType::Reverb, PedalType::SpringReverb })
    {
        const juce::String name (Pedal::getTypeName (type));
        auto used = Pedal::create (type), fresh = Pedal::create (type);

        for (auto* pedal : { used.get(), fresh.get() })
        {
            pedal->prepare (kSr, kBlock);
            pedal->resetParametersToDefault();
        }

        auto chord = burst ((int) kSr);
        run (*used, chord);
        used->setBypassed (true);
        Stereo away ((int) (0.05 * kSr));
        run (*used, away);
        used->setBypassed (false);

        fresh->setBypassed (true);
        fresh->resetBase();
        fresh->setBypassed (false);

        auto a = burst ((int) (2.0 * kSr), 99), b = a;
        run (*used, a);
        run (*fresh, b);

        CHECK_MSG (peakOf (b) > 0.1, name + " made no sound to compare");
        CHECK_MSG (worstDifference (a, b) < 1.0e-12,
                   name + " differs from a fresh one by " + juce::String (dB (worstDifference (a, b)), 1) + " dBFS");
    }
}

LUTHIER_TEST (RackPedalMemory, aTapInsideTheBypassFadeKeepsTheTail)
{
    for (auto type : { PedalType::Delay, PedalType::Reverb, PedalType::SpringReverb })
    {
        const juce::String name (Pedal::getTypeName (type));
        double kept[2] {};

        for (int tapped = 0; tapped < 2; ++tapped)
        {
            auto pedal = Pedal::create (type);
            pedal->prepare (kSr, kBlock);
            pedal->resetParametersToDefault();

            auto chord = burst ((int) kSr);
            run (*pedal, chord);

            // Two blocks are 5.3 ms, and the fade is 10.
            Stereo tail ((int) kSr);
            run (*pedal, tail, [&] (int o) { if (tapped != 0) pedal->setBypassed (o < 2 * kBlock); });
            kept[tapped] = energy (tail, 2400, tail.size());
        }

        CHECK_MSG (kept[0] > 1.0e-3, name + " has no tail to keep");
        CHECK_MSG (std::abs (10.0 * std::log10 (kept[1] / kept[0])) < 0.1,
                   name + " tail changed by " + juce::String (10.0 * std::log10 (kept[1] / kept[0]), 2) + " dB");
    }
}

//==============================================================================
//  Reverb Size, Character and Pre-Delay
//==============================================================================
LUTHIER_TEST (RackPedalMemory, aReverbLeftAloneMatchesTheReleasedOne)
{
    struct Settings { double sr, size, decay, damping, preDelay; int character; };

    for (const auto& c : { Settings { 48000.0, 0.50,  2.0, 0.5,  20.0, 0 },
                           Settings { 44100.0, 0.00,  0.2, 0.0,   0.0, 2 },
                           Settings { 48000.0, 1.00, 15.0, 1.0, 200.0, 1 },
                           Settings { 96000.0, 0.37,  4.0, 0.3,  55.0, 3 } })
    {
        ReverbPedal pedal;
        pedal.prepare (c.sr, kBlock);

        const auto send = [&]
        {
            pedal.setParameterValue (0, c.size);
            pedal.setParameterValue (1, c.decay);
            pedal.setParameterValue (2, c.damping);
            pedal.setParameterValue (3, c.preDelay);
            pedal.setParameterValue (4, (double) c.character);
            pedal.setParameterValue (5, 1.0);
        };

        // The plugin runs before the first preset arrives, and re-sends every
        // value with every block after it. The first move out of silence is
        // where a crossfade would show up in every existing render.
        Stereo idle (4 * kBlock);
        run (pedal, idle);
        send();

        ReleasedReverb released (pedal, c.sr);
        auto a = burst ((int) (1.5 * c.sr));
        std::fill (a.l.begin() + (int) (0.5 * c.sr), a.l.end(), 0.0);
        std::fill (a.r.begin() + (int) (0.5 * c.sr), a.r.end(), 0.0);
        auto b = a;

        run (pedal, a, [&] (int) { send(); });
        released.process (b);

        CHECK (energy (b, (int) (0.55 * c.sr), b.size()) > 1.0e-6);
        CHECK_MSG (worstDifference (a, b) < 1.0e-12,
                   "character " + juce::String (c.character) + " is off by " + juce::String (dB (worstDifference (a, b)), 1) + " dBFS");
    }
}

LUTHIER_TEST (RackPedalMemory, aReverbTailSurvivesASizeSweep)
{
    const auto still = reverbTail (0.4, [] (ReverbPedal&, int) {});
    const auto swept = reverbTail (0.4, [] (ReverbPedal& pedal, int o)
    {
        pedal.setParameterValue (0, 0.4 + 0.2 * juce::jlimit (0.0, 1.0, (o - kMoveAt) / (2.0 * kSr)));
    });

    const int window = 4800;

    for (int o = kMoveAt; o + window <= still.size(); o += window)
    {
        const double change = 10.0 * std::log10 ((energy (swept, o, o + window) + 1.0e-30) / energy (still, o, o + window));
        CHECK_MSG (change > -3.0 && change < 3.0,
                   juce::String ((o - kMoveAt) / kSr, 1) + " s into the sweep the tail is "
                     + juce::String (change, 1) + " dB from where it would be");
    }

    CHECK_MSG (largestStep (swept, kMoveAt, still.size()) < 2.0 * largestStep (still, kMoveAt - window, still.size()),
               "the sweep steps " + juce::String (largestStep (swept, kMoveAt, still.size()), 5));
}

/*  One jump of a knob, up and down. Going up, the network reads further back
    than it has before, into louder and already repeated audio. */
LUTHIER_TEST (RackPedalMemory, aReverbTailSurvivesASuddenChange)
{
    struct Move { const char* name; double from; int parameter; double to; };

    for (const auto& move : { Move { "Size up",         0.0, 0, 1.0 },
                              Move { "Size down",       1.0, 0, 0.0 },
                              Move { "Plate to hall",   0.5, 4, 1.0 },
                              Move { "Pre-Delay up",    0.5, 3, 180.0 } })
    {
        const auto still = reverbTail (move.from, [] (ReverbPedal&, int) {});
        const auto moved = reverbTail (move.from, [&] (ReverbPedal& pedal, int o)
        {
            if (o >= kMoveAt)
                pedal.setParameterValue (move.parameter, move.to);
        });

        const int window = 2400;
        const double before = energy (still, kMoveAt - window, kMoveAt);

        // Until the longest line has come round once, whatever is heard was
        // already in the network when the knob moved.
        for (int o = kMoveAt; o < kMoveAt + 4 * window; o += window)
        {
            const double change = 10.0 * std::log10 ((energy (moved, o, o + window) + 1.0e-30) / before);
            CHECK_MSG (change > -9.0 && change < 3.0,
                       juce::String (move.name) + ": " + juce::String (juce::roundToInt ((o - kMoveAt) * 1000 / kSr))
                         + " ms on, the tail has changed by " + juce::String (change, 1) + " dB");
        }

        CHECK_MSG (largestStep (moved, kMoveAt, still.size()) < 2.0 * largestStep (still, kMoveAt - window, still.size()),
                   juce::String (move.name) + " steps " + juce::String (largestStep (moved, kMoveAt, still.size()), 5));
    }
}

/*  While the chord is still sounding a jump in Pre-Delay used to click. */
LUTHIER_TEST (RackPedalMemory, aPreDelayMoveDoesNotClick)
{
    Stereo out[2] { Stereo (0), Stereo (0) };

    for (int moving = 0; moving < 2; ++moving)
    {
        ReverbPedal pedal;
        pedal.prepare (kSr, kBlock);
        pedal.setParameterValue (5, 1.0);

        out[moving] = Stereo ((int) kSr);

        for (int i = 0; i < out[moving].size(); ++i)
            out[moving].l[(size_t) i] = out[moving].r[(size_t) i] = 0.5 * std::sin (constants::kTwoPi * 110.0 * i / kSr);

        run (pedal, out[moving], [&] (int o)
        {
            if (moving != 0 && o >= (int) kSr / 2)
                pedal.setParameterValue (3, 24.5);   // half a cycle on from 20
        });
    }

    const double steady = largestStep (out[0], (int) kSr / 4, (int) kSr);
    const double across = largestStep (out[1], (int) kSr / 2, (int) kSr);
    CHECK_MSG (across < 2.0 * steady, "steps " + juce::String (across, 5) + " against a steady " + juce::String (steady, 5));
}

//==============================================================================
//  Filter Q
//==============================================================================
LUTHIER_TEST (RackPedalMemory, aFilterQTurnIsHeardWithTheSweepStandingStill)
{
    struct Filter { PedalType type; int q; double from, to; };

    for (const auto& f : { Filter { PedalType::Wah, 2, 1.0, 12.0 }, Filter { PedalType::EnvelopeFilter, 3, 1.0, 10.0 } })
    {
        // A square wave holds the envelope filter's follower still.
        for (double hz : { 480.0, 960.0, 1920.0 })
        {
            double level[2] {};

            for (int turned = 0; turned < 2; ++turned)
            {
                auto pedal = Pedal::create (f.type);
                pedal->prepare (kSr, kBlock);
                pedal->setExpression (0.5);
                pedal->setParameterValue (f.q, turned != 0 ? f.from : f.to);
                pedal->reset();

                Stereo s ((int) (2.0 * kSr));

                for (int i = 0; i < s.size(); ++i)
                    s.l[(size_t) i] = s.r[(size_t) i] = std::fmod (i * hz / kSr, 1.0) < 0.5 ? 0.02 : -0.02;

                run (*pedal, s, [&] (int o)
                {
                    if (o >= (int) kSr)
                        pedal->setParameterValue (f.q, f.to);
                });

                level[turned] = energy (s, (int) (1.5 * kSr), s.size());
            }

            const double off = 10.0 * std::log10 (level[1] / level[0]);
            CHECK_MSG (std::abs (off) < 0.1, juce::String (Pedal::getTypeName (f.type)) + " at " + juce::String (hz, 0)
                         + " Hz is " + juce::String (off, 2) + " dB from the Q it was turned to");
        }
    }
}
