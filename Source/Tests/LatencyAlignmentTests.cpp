/*  Everything blended or swapped with a latent path arrives with it: user IRs
    with the mic and body responses they replace (tone-match 0.4), the wet/dry
    control's DI with the rig, and the normalizer with the limiter-off master. */

#include "TestFramework.h"

#include "../DSP/Amp/CabinetEngine.h"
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
