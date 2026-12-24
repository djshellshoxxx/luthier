/*  The guitar the engine plays follows the controls that describe it.

    A parts guitar is built from its parts, and the parameters that overlap them
    (coil tap, body dimensions, wiring, magnets) lie on top. These hold the
    overlay to the parameters through everything that rebuilds the guitar
    underneath it: a control moving on its own, a pickup drag, a live part swap,
    an audition, a change of guitar. */

#include "TestFramework.h"

#include "../LuthierEngine.h"
#include "../Model/Workshop/PartAcoustics.h"
#include "../PluginProcessor.h"
#include "../Workshop/SpectrumDelta.h"

#include <atomic>
#include <chrono>
#include <thread>

using namespace luthier;
using namespace luthier::tests;

namespace luthier::tests { long allocationsOnThisThread() noexcept; }

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    /** A prepared processor on one of the factory guitars, driven one block at a time. */
    struct Rig
    {
        LuthierAudioProcessor processor;
        juce::AudioBuffer<float> buffer;

        explicit Rig (GuitarType type = GuitarType::LesPaul)
        {
            processor.prepareToPlay (kSr, kBlock);
            buffer.setSize (juce::jmax (2, processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels()), kBlock);
            pickGuitar (type);
            blocks (4);
        }

        /** As the header's selector writes it: inside a gesture. */
        void pickGuitar (GuitarType type)
        {
            auto* p = processor.getState().getParameter (ParamIDs::guitarType);
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 ((float) type));
            p->endChangeGesture();
            bridge().applyAllNow();
        }

        void set (const juce::String& id, float plain)
        {
            auto* p = processor.getState().getParameter (id);
            p->setValueNotifyingHost (p->convertTo0to1 (plain));
        }

        float get (const juce::String& id) { return processor.getState().getRawParameterValue (id)->load(); }

        std::vector<float> blocks (int count, std::initializer_list<int> notes = {})
        {
            std::vector<float> out;

            for (int b = 0; b < count; ++b)
            {
                juce::MidiBuffer midi;

                if (b == 0)
                    for (int n : notes)
                        midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.9f), 0);

                buffer.clear();
                processor.processBlock (buffer, midi);
                out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + kBlock);
            }

            return out;
        }

        /** The change reaches the audio thread, the message thread does its part, the audio thread takes it. */
        void settle()
        {
            blocks (1);
            bridge().flushPendingStructuralChange();
            blocks (2);
        }

        ParameterBridge& bridge() { return processor.getParameterBridge(); }
        LuthierEngine& engine()   { return processor.getEngine(); }
        WorkshopBench& bench()    { return processor.getBench(); }

        std::vector<float> parameterValues()
        {
            std::vector<float> v;
            for (auto* p : processor.getParameters())
                v.push_back (p->getValue());
            return v;
        }

        PartPtr part (PartType type, const juce::String& name)
        {
            for (const auto& p : processor.getPartLibrary().getParts (type))
                if (p->name == name)
                    return p;
            return nullptr;
        }
    };

    float largestStep (const std::vector<float>& x)
    {
        float largest = 0.0f;
        for (size_t i = 1; i < x.size(); ++i)
            largest = juce::jmax (largest, std::abs (x[i] - x[i - 1]));
        return largest;
    }

    /** What a structural pass decides, for comparing the engine with itself. */
    juce::String describe (Rig& rig)
    {
        auto& e = rig.engine();
        const auto& body = e.getBodyEngine().getBodyConfig();
        const auto cabA = e.getCabinetEngine().getConfigA(), cabB = e.getCabinetEngine().getConfigB();
        juce::String s;

        s << "amp " << (int) e.getAmpEngine().getModel()
          << ", tuning " << (int) e.getTuningEngine().getTuningPreset()
          << ", cab " << (int) cabA.cabinet << "/" << (int) cabA.speaker << "/" << (int) cabA.mic << " " << cabA.speakerAge
          << ", mic B " << (int) cabB.mic
          << ", body mode " << (int) e.getBodyEngine().getMode() << ", wood " << (int) body.topWood << "/" << (int) body.backWood
          << ", size " << body.scaleWidth << "/" << body.scaleDepth << "/" << body.topThicknessMm << "/" << body.age
          << ", strings " << (int) e.getGuitarSpec().stringMaterial << "/" << (int) e.getGuitarSpec().stringGauge;

        for (int slot = 0; slot < 2; ++slot)
        {
            const auto& p = e.getPickupEngine().getPickupSpec (slot);
            s << ", pickup " << slot << " " << (int) p.type << "/" << (int) p.magnet << (p.coilTapped ? " tapped" : " full")
              << " at " << p.position << " height " << p.heightMm;
        }

        return s;
    }
}

//==============================================================================
/*  Coil tap: heard at the next block, both ways, without a structural pass. */
LUTHIER_TEST (GuitarOverlay, coilTapIsHeardAtTheNextBlock)
{
    Rig rig;
    auto& pickups = rig.engine().getPickupEngine();
    CHECK (pickups.getPickupSpec (0).type == PickupType::Humbucker);
    CHECK (! pickups.getPickupSpec (0).coilTapped);
    CHECK_NEAR (pickups.getSingleCoilShare(), 0.0, 1.0e-9);

    rig.set (ParamIDs::coilTap, 1.0f);
    rig.blocks (1);
    CHECK_MSG (! rig.bridge().isStructuralChangePending(), "a coil tap must not rebuild the instrument");
    CHECK_MSG (pickups.getPickupSpec (0).coilTapped, "the tap is on and the engine still plays the full humbucker");
    CHECK (pickups.getPickupSpec (1).coilTapped);
    CHECK_MSG (pickups.getSingleCoilShare() > 0.5, "a tapped humbucker hears hum");

    rig.set (ParamIDs::coilTap, 0.0f);
    rig.blocks (1);
    CHECK (! pickups.getPickupSpec (0).coilTapped);
}

/*  Tapped in the middle of a note: the change is a glide, not a jump, and the
    returning coil has been listening all along. */
LUTHIER_TEST (GuitarOverlay, coilTapDuringANoteDoesNotClick)
{
    PickupEngine pickups;
    pickups.prepare (kSr, 1);
    pickups.setNumPickups (1);
    pickups.setSelector (PickupSelector::Bridge);

    auto spec = PickupSpec::makeDefault (PickupType::Humbucker, 0.13);
    spec.coilSpacingMm = 60.0;   // wide apart, so the two states differ clearly
    pickups.setPickupSpec (0, spec);
    pickups.reset();

    auto run = [&pickups, n = 0] (int samples) mutable
    {
        std::vector<float> out;

        for (int i = 0; i < samples; ++i, ++n)
        {
            const double x = std::sin (constants::kTwoPi * 220.0 * n / kSr) + 0.5 * std::sin (constants::kTwoPi * 660.0 * n / kSr);
            const double delay = kSr / 220.0;
            out.push_back ((float) pickups.processStrings (&x, &delay, 1));
        }

        return out;
    };

    run (24000);
    const float full = largestStep (run (4800));

    // Every 40 samples of the note's phase, on and off.
    float worst = 0.0f, single = 0.0f;

    for (int k = 0; k < 24; ++k)
    {
        for (bool tap : { true, false })
        {
            pickups.setCoilTapped (0, tap);
            auto around = run (1200 + 40);
            worst = juce::jmax (worst, largestStep (around));

            if (tap)
                single = juce::jmax (single, largestStep (run (2400)));
        }
    }

    CHECK_MSG (worst <= 1.25f * juce::jmax (full, single),
               "the tap stepped " + juce::String (worst, 5) + " against the note's own " + juce::String (juce::jmax (full, single), 5));
}

//==============================================================================
/*  The body's dimensions: the engine's body follows, through the message
    thread's timer, without the structural pass that parks the audio. */
LUTHIER_TEST (GuitarOverlay, bodyDimensionsFollowTheirControls)
{
    struct Dimension { const char* id; float value; double BodyConfig::* field; };
    const Dimension dimensions[] = { { ParamIDs::bodyWidth,     1.25f, &BodyConfig::scaleWidth },
                                     { ParamIDs::bodyDepth,     0.75f, &BodyConfig::scaleDepth },
                                     { ParamIDs::bodyTopThick,  2.0f,  &BodyConfig::topThicknessMm },
                                     { ParamIDs::bodySoundhole, 1.2f,  &BodyConfig::soundHoleScale },
                                     { ParamIDs::bodyAge,       0.9f,  &BodyConfig::age } };

    for (auto type : { GuitarType::LesPaul, GuitarType::Dreadnought })
    {
        Rig rig (type);

        for (const auto& d : dimensions)
        {
            auto& body = rig.engine().getBodyEngine();
            const double before = body.getBodyConfig().*d.field;
            CHECK_MSG (std::abs (before - d.value) > 0.05, juce::String (d.id) + " starts where the test wants it to end");
            const auto designBefore = rig.engine().getBodyCoupling().getStagedDesign();

            rig.set (d.id, d.value);
            rig.blocks (1);
            CHECK_MSG (! rig.bridge().isStructuralChangePending(), juce::String (d.id) + " must not rebuild the instrument");
            CHECK_NEAR (body.getBodyConfig().*d.field, before, 1.0e-9);   // only the message thread builds a body
            rig.settle();

            CHECK_MSG (std::abs (body.getBodyConfig().*d.field - rig.get (d.id)) < 1.0e-6,
                       juce::String (d.id) + " reads " + juce::String (rig.get (d.id), 3) + " and the body is at "
                         + juce::String (body.getBodyConfig().*d.field, 3));

            // body-coupling.md 3: one body, two views.
            if (juce::String (d.id) == ParamIDs::bodyWidth)
                CHECK_MSG (rig.engine().getBodyCoupling().getStagedDesign().f != designBefore.f, "the bridge still sees the old body");
        }

        // A full pass from here changes nothing: the light path and it agree.
        const auto light = describe (rig);
        rig.bridge().applyAllNow();
        rig.blocks (2);
        CHECK_MSG (describe (rig) == light, "a full pass moved the body: " + light + " became " + describe (rig));
    }
}

/*  The dimensions are modulation destinations, so an LFO may ask for a body
    every block: nothing is built on the audio thread, and a hair's movement
    builds nothing at all. */
LUTHIER_TEST (GuitarOverlay, aBodyIsNotRebuiltForAHairsMovement)
{
    Rig rig;
    rig.set (ParamIDs::bodyWidth, 1.2f);
    rig.settle();
    const double at = rig.engine().getBodyEngine().getBodyConfig().scaleWidth;
    CHECK_NEAR (at, 1.2, 1.0e-6);

    rig.set (ParamIDs::bodyWidth, 1.2004f);
    rig.settle();
    CHECK (rig.engine().getBodyEngine().getBodyConfig().scaleWidth == at);
}

/*  Dragging Body Size under a ringing chord. */
LUTHIER_TEST (GuitarOverlay, draggingTheBodySizeDoesNotClick)
{
    auto play = [&ctx] (float width, bool drag)
    {
        Rig rig;
        rig.set (ParamIDs::bodyAmount, 1.0f);
        rig.set (ParamIDs::bodyWidth, width);
        rig.settle();
        rig.blocks (4, { 45, 52, 57 });
        rig.blocks (40);

        std::vector<float> out;

        for (int k = 0; k < 60; ++k)
        {
            if (drag)
            {
                rig.set (ParamIDs::bodyWidth, width + 0.35f * (float) k / 60.0f);
                rig.blocks (0);
                rig.bridge().flushPendingStructuralChange();
            }

            const auto b = rig.blocks (4);
            out.insert (out.end(), b.begin(), b.end());
        }

        if (drag)
        {
            const double reached = rig.engine().getBodyEngine().getBodyConfig().scaleWidth;
            CHECK_MSG (reached > width + 0.3, "the drag did not reach the body: " + juce::String (reached, 3));
        }

        return largestStep (out);
    };

    // The chord's own steepest step differs from body to body.
    const float still = juce::jmax (play (1.0f, false), play (1.15f, false), play (1.35f, false));
    const float dragged = play (1.0f, true);
    CHECK (still > 1.0e-4f);
    CHECK_MSG (dragged <= still * 1.25f,
               "a drag stepped " + juce::String (dragged, 5) + " against the note's own " + juce::String (still, 5));
}

//==============================================================================
/*  The other values only a structural pass used to read. */
LUTHIER_TEST (GuitarOverlay, tuningAndSpeakerAgeFollowTheirControls)
{
    Rig rig;
    auto& engine = rig.engine();
    auto& tuning = engine.getTuningEngine();

    const double openBefore = tuning.getEffectiveOpenFrequency (0);
    const double detuneBefore = tuning.getStringTuning (0).realismDetuneCents;

    rig.set (ParamIDs::concertA, 432.0f);
    rig.set (ParamIDs::tuningDrift, 1.0f);
    rig.set (ParamIDs::intonationErr, 1.2f);
    rig.set (ParamIDs::realismDetune, 15.0f);
    rig.set (ParamIDs::fretless, 1.0f);
    rig.set (ParamIDs::cabSpeakerAge, 0.9f);
    rig.blocks (1);

    CHECK_MSG (! rig.bridge().isStructuralChangePending(), "these are not structural");
    CHECK_NEAR (tuning.getConcertA(), rig.get (ParamIDs::concertA), 1.0e-6);
    CHECK_MSG (std::abs (tuning.getEffectiveOpenFrequency (0) / openBefore - 432.0 / 440.0) < 0.02, "the open string did not follow Concert A");
    CHECK (tuning.isDriftEnabled());
    CHECK_NEAR (tuning.getStringTuning (0).intonationSlope, 1.2, 1.0e-6);
    CHECK_MSG (std::abs (tuning.getStringTuning (0).realismDetuneCents) > 2.0 * std::abs (detuneBefore), "the detune did not follow");
    CHECK (engine.isFretless());
    CHECK_NEAR (engine.getCabinetEngine().getConfigA().speakerAge, 0.9, 1.0e-6);
    CHECK_NEAR (engine.getCabinetEngine().getConfigB().speakerAge, 0.9, 1.0e-6);

    // And back.
    rig.set (ParamIDs::concertA, 440.0f);
    rig.set (ParamIDs::fretless, 0.0f);
    rig.blocks (1);
    CHECK_NEAR (tuning.getConcertA(), 440.0, 1.0e-6);
    CHECK (! engine.isFretless());
}

LUTHIER_TEST (GuitarOverlay, movingTheseControlsDoesNotAllocateOnTheAudioThread)
{
    Rig rig;
    rig.blocks (8, { 45, 52 });

    long allocated = 0;

    for (int k = 0; k < 40; ++k)
    {
        rig.set (ParamIDs::coilTap, (float) (k % 2));
        rig.set (ParamIDs::bodyWidth, 0.8f + 0.01f * (float) k);
        rig.set (ParamIDs::concertA, 430.0f + (float) k * 0.5f);
        rig.set (ParamIDs::intonationErr, 0.02f * (float) k);
        rig.set (ParamIDs::realismDetune, 0.2f * (float) k);
        rig.set (ParamIDs::fretless, (float) (k / 2 % 2));
        rig.set (ParamIDs::cabSpeakerAge, 0.02f * (float) k);
        rig.set (ParamIDs::guitarVolume, 1.0f - 0.02f * (float) (k % 30));

        const long before = allocationsOnThisThread();
        rig.bridge().applyToEngine();
        allocated += allocationsOnThisThread() - before;
    }

    CHECK_MSG (allocated == 0, juce::String (allocated) + " allocations in the per-block pass");
    CHECK_MSG (rig.engine().getPickupEngine().getPickupSpec (0).coilTapped, "the pass did not carry the tap");
}
