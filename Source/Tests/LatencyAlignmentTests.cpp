/*  Everything blended or swapped with a latent path arrives with it: user IRs
    with the mic and body responses they replace (tone-match 0.4), the wet/dry
    control's DI with the rig, and the normalizer with the limiter-off master. */

#include "TestFramework.h"

#include "../DSP/Amp/CabinetEngine.h"
#include "../DSP/Master/MasterBus.h"
#include "../LuthierEngine.h"
#include "../Support/AudioFileWriter.h"
#include "../ToneMatch/ToneMatch.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;

    std::array<float, 128> unitResponse() { std::array<float, 128> ir {}; ir[0] = 1.0f; return ir; }

    /** A WAV holding a unit impulse, so a slot only scales and never colours. */
    struct ImpulseFile
    {
        ImpulseFile() : file (juce::File::createTempFile (".wav"))
        {
            file.deleteFile();
            juce::AudioBuffer<float> audio (1, 64);
            audio.clear();
            audio.setSample (0, 0, 0.9f);
            juce::WavAudioFormat wav;
            written = writeAudioFile (file, wav, juce::AudioFormatWriterOptions {}.withSampleRate (kSr).withNumChannels (1).withBitsPerSample (24),
                                      audio, audio.getNumSamples()) == AudioFileWriteResult::success;
        }

        ~ImpulseFile() { file.deleteFile(); }

        juce::File file;
        bool written = false;
    };

    void loadUnitSlot (IrSlot& slot, const ImpulseFile& impulse, int block)
    {
        slot.prepare (kSr, block);
        slot.load (impulse.file);
        slot.setMix (1.0);
    }

    struct Arrival { int at = -1, count = 0; float peak = 0.0f; };

    /** Where the largest sample is, and how many come within 5 % of it. */
    Arrival arrivalOf (const std::vector<float>& x)
    {
        Arrival a;

        for (size_t i = 0; i < x.size(); ++i)
            if (std::abs (x[i]) > a.peak) { a.peak = std::abs (x[i]); a.at = (int) i; }

        for (float v : x)
            if (std::abs (v) > a.peak * 0.05f) ++a.count;

        return a;
    }

    std::vector<float> cabinetImpulse (CabinetEngine& cabinet, int block)
    {
        juce::AudioBuffer<float> buffer (2, block);

        for (int n = 0; n < 9600; n += block) { buffer.clear(); cabinet.processBlock (buffer); }

        std::vector<float> out;

        for (int n = 0; n < 4096; n += block)
        {
            buffer.clear();
            if (n == 0) { buffer.setSample (0, 0, 1.0f); buffer.setSample (1, 0, 1.0f); }
            cabinet.processBlock (buffer);
            out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
        }

        return out;
    }

    /** Samples by which b lags a (positive: b is later), at the strongest correlation. */
    int lagBetween (const std::vector<float>& a, const std::vector<float>& b, int reach, double& strength)
    {
        int best = 0;
        strength = 0.0;

        for (int lag = -reach; lag <= reach; ++lag)
        {
            double ab = 0.0, aa = 0.0, bb = 0.0;

            for (int i = reach; i < (int) a.size() - reach; ++i)
            {
                const double x = a[(size_t) i], y = b[(size_t) (i + lag)];
                ab += x * y; aa += x * x; bb += y * y;
            }

            const double r = ab / std::sqrt (juce::jmax (1.0e-30, aa * bb));
            if (r > strength) { strength = r; best = lag; }
        }

        return best;
    }

    /** The engine re-amping `in` (routing-io 5B): the DI is then exactly `in`. */
    template <typename Before>
    std::vector<float> reamp (LuthierEngine& engine, const std::vector<float>& in, int block, Before&& beforeBlock)
    {
        std::vector<float> out (in.size(), 0.0f);
        juce::AudioBuffer<float> buffer (2, block);
        juce::MidiBuffer midi;

        for (int o = 0; o + block <= (int) in.size(); o += block)
        {
            beforeBlock (o);
            const float* channels[2] = { in.data() + o, in.data() + o };
            engine.setSidechainInput (channels, 2, block);
            buffer.clear();
            engine.processBlock (buffer, midi);
            std::copy (buffer.getReadPointer (0), buffer.getReadPointer (0) + block, out.begin() + o);
        }

        return out;
    }

    void makeLinearRig (LuthierEngine& engine, int block, double mix)
    {
        engine.prepare (kSr, block);
        engine.setSidechainToAmp (true);
        engine.getRoomEngine().setEnabled (false);

        auto& amp = engine.getAmpEngine();
        amp.setModel (AmpModel::AcousticDI);
        amp.setGain (0.0);
        amp.setMaster (0.5);

        auto& cabinet = engine.getCabinetEngine();
        const auto ir = unitResponse();
        cabinet.setDualMicEnabled (false);
        cabinet.setPlacementBypassed (0, true);
        cabinet.loadImpulseResponse (0, ir.data(), (int) ir.size(), kSr);

        engine.setOutputMix (mix);
        engine.reset();
    }

    int rigLatency (const LuthierEngine& engine)
    {
        return engine.getLatencySamples() - engine.getLatencySamples (AuxBus::di);
    }

    float largestStep (const std::vector<float>& x, size_t from, size_t to)
    {
        float largest = 0.0f;

        for (size_t i = juce::jmax ((size_t) 1, from); i < juce::jmin (x.size(), to); ++i)
            largest = juce::jmax (largest, std::abs (x[i] - x[i - 1]));

        return largest;
    }
}

//==============================================================================
LUTHIER_TEST (LatencyAlignment, aCabinetSlotArrivesWithTheMicItReplaces)
{
    const ImpulseFile impulse;
    CHECK (impulse.written);

    for (int block : { 64, 128, 512, 1024 })
        for (double mix : { 0.0, 0.5, 1.0 })
        {
            IrSlot slot;
            loadUnitSlot (slot, impulse, block);
            slot.setMix (mix);
            slot.setEngaged (true);
            CHECK (slot.isEngaged());

            CabinetEngine cabinet;
            cabinet.prepare (kSr, block);
            cabinet.setPlacementBypassed (0, true);
            const auto ir = unitResponse();
            cabinet.loadImpulseResponse (0, ir.data(), (int) ir.size(), kSr);
            cabinet.setUserIrSlots (&slot, nullptr);

            const auto a = arrivalOf (cabinetImpulse (cabinet, block));
            const auto where = "block " + juce::String (block) + ", mix " + juce::String (mix) + ": ";

            CHECK_MSG (a.at == cabinet.getLatencySamples(), where + "arrived after " + juce::String (a.at)
                                                              + " samples, reported " + juce::String (cabinet.getLatencySamples()));
            CHECK_MSG (a.count == 1, where + juce::String (a.count) + " arrivals of one impulse");

            slot.unload();
        }
}

LUTHIER_TEST (LatencyAlignment, aCabinetSlotOnTheAnalyticMicAddsNothing)
{
    // No response loaded: the mic answers at once and no latency is reported.
    const ImpulseFile impulse;
    IrSlot slot;
    loadUnitSlot (slot, impulse, 512);
    slot.setEngaged (true);

    CabinetEngine cabinet;
    cabinet.prepare (kSr, 512);
    cabinet.setPlacementBypassed (0, true);
    cabinet.setUserIrSlots (&slot, nullptr);

    CHECK (cabinet.getLatencySamples() == 0);
    CHECK (arrivalOf (cabinetImpulse (cabinet, 512)).at == 0);
    slot.unload();
}

LUTHIER_TEST (LatencyAlignment, oneSlotOfTwoMicsStaysWithTheOtherMic)
{
    const ImpulseFile impulse;

    for (int engagedSlot : { 0, 1 })
    {
        IrSlot slot;
        loadUnitSlot (slot, impulse, 512);
        slot.setEngaged (true);

        CabinetEngine cabinet;
        cabinet.prepare (kSr, 512);
        const auto ir = unitResponse();

        for (int mic : { 0, 1 })
        {
            cabinet.setPlacementBypassed (mic, true);
            cabinet.loadImpulseResponse (mic, ir.data(), (int) ir.size(), kSr);
        }

        cabinet.setDualMicEnabled (true);
        cabinet.setMicBlend (0.5);
        cabinet.setStereoWidth (1.0);   // both mics equally on each side
        cabinet.setUserIrSlots (engagedSlot == 0 ? &slot : nullptr, engagedSlot == 1 ? &slot : nullptr);

        const auto a = arrivalOf (cabinetImpulse (cabinet, 512));
        CHECK_MSG (a.count == 1 && a.at == cabinet.getLatencySamples(),
                   "slot " + juce::String (engagedSlot + 1) + ": " + juce::String (a.count) + " arrivals, the strongest after "
                     + juce::String (a.at) + " samples");
        slot.unload();
    }
}

LUTHIER_TEST (LatencyAlignment, engagingASlotStartsOnTheAudioPlayingNow)
{
    const ImpulseFile impulse;
    constexpr int block = 512;

    IrSlot slot;
    loadUnitSlot (slot, impulse, block);

    CabinetEngine cabinet;
    cabinet.prepare (kSr, block);
    cabinet.setPlacementBypassed (0, true);
    const auto ir = unitResponse();
    cabinet.loadImpulseResponse (0, ir.data(), (int) ir.size(), kSr);
    cabinet.setUserIrSlots (&slot, nullptr);
    const int latency = cabinet.getLatencySamples();

    auto toneAt = [] (int n) { return 0.4 * std::sin (juce::MathConstants<double>::twoPi * 1000.0 * n / kSr); };
    juce::AudioBuffer<float> buffer (2, block);
    int position = 0;

    auto run = [&] (int blocks, bool playing, std::vector<float>* keep)
    {
        for (int b = 0; b < blocks; ++b, position += block)
        {
            for (int i = 0; i < block; ++i)
                for (int ch = 0; ch < 2; ++ch)
                    buffer.setSample (ch, i, playing ? (float) toneAt (position + i) : 0.0f);

            cabinet.processBlock (buffer);

            if (keep != nullptr)
                keep->insert (keep->end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
        }
    };

    // A slot's first blocks after a load are juce::dsp::Convolution's own 50 ms
    // fade from its placeholder response. Let that pass before measuring.
    slot.setEngaged (true);
    run (40, true, nullptr);
    slot.setEngaged (false);
    run (40, true, nullptr);

    // From the first sample the slot plays what the mic was about to: no gap
    // while a line fills, and nothing early.
    slot.setEngaged (true);
    const int engagedAt = position;
    std::vector<float> engaged;
    run (4, true, &engaged);

    float worst = 0.0f;
    for (size_t i = 0; i < engaged.size(); ++i)
        worst = juce::jmax (worst, (float) std::abs (engaged[i] - 0.9886 * toneAt (engagedAt + (int) i - latency)));

    CHECK_MSG (worst < 0.02f, "off the delayed tone by up to " + juce::String (worst, 3));

    // Left and come back to in silence: nothing from the last time is replayed.
    slot.setEngaged (false);
    run (40, false, nullptr);
    slot.setEngaged (true);
    std::vector<float> after;
    run (4, false, &after);

    float heard = 0.0f;
    for (float v : after) heard = juce::jmax (heard, std::abs (v));
    CHECK_MSG (heard < 1.0e-4f, "re-engaging replayed " + juce::String (heard, 4));
    slot.unload();
}

//==============================================================================
LUTHIER_TEST (LatencyAlignment, theBodySlotArrivesWithTheBody)
{
    const ImpulseFile impulse;
    constexpr int block = 512;
    int bodyLatency = 0;

    auto render = [&] (BodyEngine::Mode mode, bool useSlot)
    {
        IrSlot slot;
        loadUnitSlot (slot, impulse, block);
        slot.setEngaged (useSlot);

        LuthierEngine engine;
        engine.prepare (kSr, block);
        engine.setGuitarType (GuitarType::Dreadnought);
        engine.setBodyIrSlot (&slot);

        const auto ir = unitResponse();
        engine.getBodyEngine().loadImpulseResponse (ir.data(), (int) ir.size(), kSr);
        engine.getBodyEngine().setMode (mode);
        engine.setBodyAmount (1.0);
        engine.getPickupEngine().setPiezoMicBlend (1.0);   // the internal mic alone: only the body is heard
        engine.setOutputMix (0.0);                         // and straight from the guitar
        engine.reset();
        bodyLatency = juce::jmax (bodyLatency, engine.getBodyEngine().getLatencySamples());

        NoteOnEvent note;
        note.stringIndex = 4;
        note.fretPosition = 2.0;
        note.velocity = 0.8;
        note.pitchHz = engine.getTuningEngine().computeFrequency (4, 2.0);
        engine.triggerNoteNow (note);

        std::vector<float> out;
        juce::AudioBuffer<float> buffer (2, block);
        juce::MidiBuffer midi;

        for (int b = 0; b < 24; ++b)
        {
            buffer.clear();
            engine.processBlock (buffer, midi);
            out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
        }

        slot.unload();
        return out;
    };

    const auto model = render (BodyEngine::Mode::Convolution, false);
    const auto convolved = render (BodyEngine::Mode::Convolution, true);
    const auto modal = render (BodyEngine::Mode::Modal, true);
    CHECK (bodyLatency == 512);

    // Within one: the body's DC block and air resonance, which the slot does not
    // pass through, move the correlation's peak by a sample.
    double strength = 0.0;
    int lag = lagBetween (model, convolved, 700, strength);
    CHECK_MSG (strength > 0.9 && std::abs (lag) <= 1, "the body IR is " + juce::String (lag) + " samples from the body (r "
                                             + juce::String (strength, 3) + ")");

    // The modal body answers at once, so the slot does too. Slot against slot
    // there is no filter between them, and the difference is exact.
    lag = lagBetween (convolved, modal, 700, strength);
    CHECK_MSG (strength > 0.99 && lag == -bodyLatency, "in Modal mode the body IR is " + juce::String (lag)
                                                         + " samples from where it is in Convolution mode (r " + juce::String (strength, 3) + ")");
}

//==============================================================================
LUTHIER_TEST (LatencyAlignment, theDrySideArrivesWithTheRig)
{
    for (int block : { 64, 512, 1024 })
    {
        std::vector<float> in (16384, 0.0f);
        in[8192] = 0.05f;

        for (double mix : { 0.0, 1.0 })
        {
            LuthierEngine engine;
            makeLinearRig (engine, block, mix);

            // With no oversampling the wet path is a whole number of samples late.
            engine.getAmpEngine().setOversamplingFactor (1);
            CHECK (rigLatency (engine) >= juce::jmax (block, 128));

            auto out = reamp (engine, in, block, [] (int) {});
            const int measured = arrivalOf (out).at - 8192;

            CHECK_MSG (std::abs (measured - rigLatency (engine)) <= (mix > 0.0 ? 1 : 0),
                       "block " + juce::String (block) + ", mix " + juce::String (mix) + ": arrived after "
                         + juce::String (measured) + ", reported " + juce::String (rigLatency (engine)));
        }

        // The usual 4x amp, and a pedal that is late too.
        LuthierEngine engine;
        makeLinearRig (engine, block, 0.0);
        engine.getAmpEngine().setOversamplingFactor (4);
        engine.getPreEffects().setSlotType (0, PedalType::Boost);
        const int late = rigLatency (engine);
        CHECK (late >= juce::jmax (block, 128) + 72 + 10);   // cabinet, look-ahead, amp and pedal oversampling

        const int measured = arrivalOf (reamp (engine, in, block, [] (int) {})).at - 8192;
        CHECK_MSG (measured == late, "with a latent pedal the DI arrived after " + juce::String (measured)
                                       + ", reported " + juce::String (late));
    }
}

LUTHIER_TEST (LatencyAlignment, theDrySideFollowsALatentPedalWithoutAStep)
{
    constexpr int block = 256, total = 72 * 1024;
    std::vector<float> in ((size_t) total);

    for (int i = 0; i < total; ++i)
        in[(size_t) i] = 0.2f * (float) std::sin (juce::MathConstants<double>::twoPi * 1000.0 * i / kSr);

    LuthierEngine engine;
    makeLinearRig (engine, block, 0.0);
    const int without = rigLatency (engine);
    int with = 0;

    const auto out = reamp (engine, in, block, [&] (int o)
    {
        if (o == 24 * 1024) engine.getPreEffects().setSlotType (0, PedalType::Boost);
        if (o == 25 * 1024) with = rigLatency (engine);
        if (o == 48 * 1024) engine.getPreEffects().setSlotType (0, PedalType::None);
    });

    CHECK (with > without);
    const float natural = largestStep (in, 0, in.size());
    CHECK_MSG (largestStep (out, 12 * 1024, out.size()) < natural * 1.1f,
               "the DI stepped by " + juce::String (largestStep (out, 12 * 1024, out.size()), 5)
                 + " against the tone's own " + juce::String (natural, 5));

    // Before, with and after the pedal, the DI is as late as the rig says. One
    // sample would be 0.026 here; the master's 5 Hz DC block is 0.001.
    for (auto [from, late] : { std::pair<int, int> { 18 * 1024, without }, { 40 * 1024, with }, { 64 * 1024, without } })
    {
        float worst = 0.0f;

        for (int i = from; i < from + 4096; ++i)
            worst = juce::jmax (worst, std::abs (out[(size_t) i] - in[(size_t) (i - late)]));

        CHECK_MSG (worst < 0.004f, "from " + juce::String (from) + " the DI is " + juce::String (worst, 4) + " off the tone "
                                     + juce::String (late) + " samples ago");
    }
}

LUTHIER_TEST (LatencyAlignment, panicSilencesTheDelayedDrySide)
{
    constexpr int block = 512;
    std::vector<float> in (64 * block, 0.0f);

    for (int i = 0; i < 32 * block; ++i)
        in[(size_t) i] = 0.2f * (float) std::sin (juce::MathConstants<double>::twoPi * 200.0 * i / kSr);

    LuthierEngine engine;
    makeLinearRig (engine, block, 0.0);

    const auto out = reamp (engine, in, block, [&] (int o)
    {
        if (o == 32 * block) engine.panic();
    });

    CHECK (arrivalOf ({ out.begin(), out.begin() + 32 * block }).peak > 0.1f);
    const float left = arrivalOf ({ out.begin() + 32 * block, out.end() }).peak;
    CHECK_MSG (left < 1.0e-4f, "the DI went on for its delay after a panic: " + juce::String (left, 4));
}

//==============================================================================
namespace
{
    /** A tone through the master bus with the limiter off; `at` runs before each block. */
    template <typename At>
    std::vector<float> throughMaster (double level, int block, int total, At&& at)
    {
        MasterBus master;
        master.prepare (kSr, block);
        master.setLimiterEnabled (false);
        master.reset();

        std::vector<float> out;
        juce::AudioBuffer<float> buffer (2, block);

        for (int o = 0; o + block <= total; o += block)
        {
            at (master, o);

            for (int i = 0; i < block; ++i)
                for (int ch = 0; ch < 2; ++ch)
                    buffer.setSample (ch, i, (float) (level * std::sin (juce::MathConstants<double>::twoPi * 997.0 * (o + i) / kSr)));

            master.processBlock (buffer);
            out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
        }

        return out;
    }
}

LUTHIER_TEST (LatencyAlignment, normalizationKeepsTheLimiterOffDelay)
{
    constexpr int total = 96000;

    for (int block : { 32, 100, 480, 2048 })
    {
        const int on = 24000 / block * block, off = 48000 / block * block;
        auto toggled = [on, off] (MasterBus& master, int o)
        {
            if (o == on) master.getNormalizer().setEnabled (true);    // calibrated to 0 dB
            if (o == off) master.getNormalizer().setEnabled (false);
        };
        auto untouched = [] (MasterBus&, int) {};
        const auto where = "block " + juce::String (block) + ": ";

        // Below the ceiling, a 0 dB normalizer is not there at all.
        {
            const auto plain = throughMaster (0.5, block, total, untouched);
            const auto normalized = throughMaster (0.5, block, total, toggled);
            float worst = 0.0f;
            for (size_t i = 0; i < plain.size(); ++i) worst = juce::jmax (worst, std::abs (plain[i] - normalized[i]));
            CHECK_MSG (worst < 1.0e-5f, where + "a 0 dB normalizer changed the output by " + juce::String (worst, 4));
        }

        // Above it, it limits while it is on, and neither edge steps.
        {
            const auto plain = throughMaster (1.5, block, total, untouched);
            const auto normalized = throughMaster (1.5, block, total, toggled);
            const float natural = largestStep (plain, 12000, plain.size());

            CHECK_MSG (largestStep (normalized, 12000, normalized.size()) <= natural * 1.001f,
                       where + "a step of " + juce::String (largestStep (normalized, 12000, normalized.size()), 4)
                         + " against the tone's own " + juce::String (natural, 4));

            float limited = 0.0f, before = 0.0f, after = 0.0f;
            // Once the ceiling's 300 ms glide to -1 dBTP is over.
            for (int i = on + 19200; i < off; ++i) limited = juce::jmax (limited, std::abs (normalized[(size_t) i]));
            for (int i = 0; i < on; ++i) before = juce::jmax (before, std::abs (normalized[(size_t) i] - plain[(size_t) i]));
            for (size_t i = (size_t) off + 24000; i < plain.size(); ++i) after = juce::jmax (after, std::abs (normalized[i] - plain[i]));

            CHECK_MSG (limited < 0.9f, where + "not limited: " + juce::String (limited, 3));
            CHECK_MSG (before == 0.0f && after == 0.0f, where + "the output differs with the normalizer off");
        }
    }
}

LUTHIER_TEST (LatencyAlignment, normalizationBackOnDuringItsExitFadeStillLimits)
{
    constexpr int block = 16;

    // The exit fade runs for 2 x 72 samples; come back at each block of it.
    for (int later = 0; later < 10; ++later)
    {
        int leaving = -1, backAt = -1;

        const auto out = throughMaster (1.5, block, 96000, [&] (MasterBus& master, int o)
        {
            auto& normalizer = master.getNormalizer();

            if (o == 4800) normalizer.setEnabled (true);
            if (o == 24000) normalizer.setEnabled (false);

            if (o > 24000 && leaving < 0 && master.isNormalizationPathActive() && master.getCeilingDb() == -0.3)
                leaving = 0;

            if (leaving >= 0 && leaving++ == later)
            {
                normalizer.setEnabled (true);
                backAt = o;
            }
        });

        CHECK (backAt > 24000);
        float peak = 0.0f;
        for (size_t i = out.size() - 24000; i < out.size(); ++i) peak = juce::jmax (peak, std::abs (out[i]));
        CHECK_MSG (peak < 0.9f, "back on " + juce::String (later) + " blocks into the fade, the output peaks at " + juce::String (peak, 3));

        const float natural = 1.5f * (float) (juce::MathConstants<double>::twoPi * 997.0 / kSr);
        CHECK_MSG (largestStep (out, 2400, out.size()) <= natural * 1.001f,
                   "back on " + juce::String (later) + " blocks into the fade stepped by " + juce::String (largestStep (out, 2400, out.size()), 4));
    }
}
