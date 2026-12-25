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

//==============================================================================
/*  A guitar with no top part has its own top thickness, whatever was loaded
    before it. */
LUTHIER_TEST (GuitarOverlay, aGuitarWithoutATopDoesNotInheritTheLastOnes)
{
    Rig fresh (GuitarType::Stratocaster);
    CHECK (fresh.processor.getCurrentGuitar().get (GuitarSlot::top) == nullptr);

    Rig after (GuitarType::LesPaul);
    CHECK (after.processor.getCurrentGuitar().get (GuitarSlot::top) != nullptr);
    CHECK_NEAR (after.get (ParamIDs::bodyTopThick), 4.0, 1.0e-6);
    after.pickGuitar (GuitarType::Stratocaster);
    after.blocks (2);

    CHECK_NEAR (after.engine().getBodyEngine().getBodyConfig().topThicknessMm,
                fresh.engine().getBodyEngine().getBodyConfig().topThicknessMm, 1.0e-9);
    CHECK_NEAR (after.get (ParamIDs::bodyTopThick), 2.8, 1.0e-6);

    // The modes with it.
    auto& a = after.engine().getBodyEngine();
    auto& f = fresh.engine().getBodyEngine();
    CHECK (a.getNumModes() == f.getNumModes());

    for (int m = 0; m < juce::jmin (a.getNumModes(), f.getNumModes()); ++m)
        CHECK_NEAR (a.getModes()[m].frequencyHz, f.getModes()[m].frequencyHz, 1.0e-6);
}

/*  A saved session or preset keeps the thickness it was saved with, the one an
    earlier version left behind included. */
LUTHIER_TEST (GuitarOverlay, aSavedTopThicknessSurvivesARestore)
{
    for (float saved : { 4.0f, 1.9f })
    {
        Rig source (GuitarType::Stratocaster);
        source.set (ParamIDs::bodyTopThick, saved);
        source.settle();

        juce::MemoryBlock state;
        source.processor.getStateInformation (state);

        Rig restored (GuitarType::LesPaul);
        restored.processor.setStateInformation (state.getData(), (int) state.getSize());
        restored.settle();

        CHECK (restored.processor.getCurrentGuitar().get (GuitarSlot::top) == nullptr);
        CHECK_NEAR (restored.get (ParamIDs::bodyTopThick), source.get (ParamIDs::bodyTopThick), 1.0e-6);
        CHECK_NEAR (restored.engine().getBodyEngine().getBodyConfig().topThicknessMm, source.get (ParamIDs::bodyTopThick), 1.0e-6);
    }
}

//==============================================================================
/*  While a pickup is dragged, only its place changes: the tap, and a magnet or
    type picked over the part's, stay. */
LUTHIER_TEST (GuitarOverlay, aPickupDragKeepsTheTapAndTheMagnet)
{
    Rig rig;
    auto& pickups = rig.engine().getPickupEngine();

    rig.set (ParamIDs::pickupMagnet (0), (float) (int) MagnetType::Ceramic);
    rig.set (ParamIDs::pickupType (1), (float) (int) PickupType::P90);
    rig.set (ParamIDs::coilTap, 1.0f);
    rig.settle();
    CHECK (pickups.getPickupSpec (0).magnet == MagnetType::Ceramic);
    CHECK (pickups.getPickupSpec (0).coilTapped);
    CHECK (pickups.getPickupSpec (1).type == PickupType::P90);

    const double to0 = pickups.getPickupSpec (0).position + 0.01, to1 = pickups.getPickupSpec (1).position - 0.01;
    rig.engine().setPickupPlacementLive (0, to0, 1.7);
    rig.engine().setPickupPlacementLive (1, to1, 3.1);
    rig.engine().processBlock (rig.buffer, *std::make_unique<juce::MidiBuffer>());   // the drag's own block, no bridge pass before it

    CHECK_NEAR (pickups.getPickupSpec (0).position, to0, 1.0e-9);
    CHECK_NEAR (pickups.getPickupSpec (0).heightMm, 1.7, 1.0e-9);
    CHECK_NEAR (pickups.getPickupSpec (1).position, to1, 1.0e-9);
    CHECK_MSG (pickups.getPickupSpec (0).magnet == MagnetType::Ceramic, "the drag put the part's magnet back");
    CHECK_MSG (pickups.getPickupSpec (0).coilTapped, "the drag dropped the coil tap");
    CHECK_MSG (pickups.getPickupSpec (1).type == PickupType::P90, "the drag put the part's pickup type back");

    // The part's own spec follows the drag, for the structural pass to build on.
    CHECK_NEAR (rig.engine().getPartsPickup (0).position, to0, 1.0e-9);
    CHECK (rig.engine().getPartsPickup (0).magnet != MagnetType::Ceramic);
}

/*  A live part swap is taken inside a block, after the bridge has spoken for
    it: the tap may not lapse until the next one. */
LUTHIER_TEST (GuitarOverlay, aLivePartSwapKeepsTheTap)
{
    PartLibrary library;
    library.refresh();
    WorkshopGuitar before;
    PartLibrary::LoadReport report;
    CHECK (library.loadGuitar (PartLibrary::getFactoryGuitarsFolder().getChildFile (LuthierAudioProcessor::getFactoryGuitarPath (GuitarType::LesPaul)),
                               before, report));

    auto after = before;
    for (const auto& part : library.getParts (PartType::pickup))
        if (part->name != before.get (GuitarSlot::pickupBridge)->name && part->text ("family") == "humbucker")
            { after.parts[(size_t) GuitarSlot::pickupBridge] = part; break; }

    LuthierEngine engine;
    engine.prepare (kSr, kBlock);
    engine.applyWorkshopGuitar (mapSpec (before), GuitarType::LesPaul);

    for (int slot = 0; slot < 2; ++slot)
    {
        auto spec = engine.getPickupEngine().getPickupSpec (slot);
        spec.coilTapped = true;
        engine.getPickupEngine().setPickupSpec (slot, spec);
    }

    std::atomic<bool> stop { false };
    std::atomic<int> done { 0 };
    std::thread audio ([&]
    {
        juce::AudioBuffer<float> buffer (2, kBlock);
        juce::MidiBuffer midi;

        while (! stop.load())
        {
            engine.processBlock (buffer, midi);
            ++done;
            std::this_thread::sleep_for (std::chrono::microseconds (300));
        }
    });

    while (done.load() < 4)
        std::this_thread::yield();

    const bool taken = engine.swapPartsAtBlockBoundary (mapSpec (after), GuitarType::LesPaul);
    stop.store (true);
    audio.join();

    CHECK_MSG (taken, "the swap was not taken live");
    CHECK_NEAR (engine.getPickupEngine().getPickupSpec (0).inductanceHenries, engine.getPartsPickup (0).inductanceHenries, 1.0e-12);
    CHECK_MSG (engine.getPickupEngine().getPickupSpec (0).coilTapped, "the swap dropped the tap");
    CHECK (engine.getPickupEngine().getPickupSpec (1).coilTapped);
}

//==============================================================================
/*  An audition borrows the guitar, not the rig, and gives everything back. */
LUTHIER_TEST (GuitarOverlay, anAuditionLeavesThePlayersSettingsInTheEngine)
{
    Rig rig;

    rig.set (ParamIDs::ampModel, (float) (int) AmpModel::VoxAC30);
    rig.set (ParamIDs::tuningPreset, (float) (int) TuningPreset::DropD);
    rig.set (ParamIDs::cabType, 1.0f);
    rig.set (ParamIDs::cabSpeaker, 3.0f);
    rig.set (ParamIDs::micType2, 0.0f);
    rig.set (ParamIDs::bodyMode, 2.0f);
    rig.set (ParamIDs::bodyWidth, 0.8f);
    rig.set (ParamIDs::bodyTopWood, 3.0f);
    rig.set (ParamIDs::stringGauge, 0.0f);
    rig.set (ParamIDs::pickupMagnet (0), (float) (int) MagnetType::Ceramic);
    rig.set (ParamIDs::pickupType (1), (float) (int) PickupType::P90);
    rig.set (ParamIDs::coilTap, 1.0f);
    rig.settle();
    rig.settle();

    const auto before = describe (rig);
    const auto values = rig.parameterValues();
    CHECK (rig.engine().getAmpEngine().getModel() == AmpModel::VoxAC30);

    // A pickup with a name and a magnet of its own.
    PartPtr candidate;
    for (const auto& p : rig.processor.getPartLibrary().getParts (PartType::pickup))
        if (p->text ("family") == "p90")
            { candidate = p; break; }
    CHECK (candidate != nullptr);
    if (candidate == nullptr)
        return;

    rig.bench().beginAudition (GuitarSlot::pickupBridge, candidate);

    auto& engine = rig.engine();
    CHECK_MSG (engine.getPickupEngine().getPickupSpec (0).type == PickupType::P90, "the candidate is not what sounds");
    CHECK_NEAR (engine.getPickupEngine().getPickupSpec (0).inductanceHenries, engine.getPartsPickup (0).inductanceHenries, 1.0e-12);
    CHECK_MSG (engine.getAmpEngine().getModel() == AmpModel::VoxAC30, "the audition changed the amp");
    CHECK_MSG (engine.getTuningEngine().getTuningPreset() == TuningPreset::DropD, "the audition changed the tuning");
    CHECK_MSG ((int) engine.getCabinetEngine().getConfigA().cabinet == 1, "the audition changed the cabinet");
    CHECK (rig.parameterValues() == values);

    rig.blocks (4);
    CHECK_MSG (! rig.bridge().isStructuralChangePending(), "an audition must not ask for a second rebuild");
    CHECK (engine.getPickupEngine().getPickupSpec (0).type == PickupType::P90);

    rig.bench().endAudition();
    CHECK_MSG (describe (rig) == before, "before: " + before + "; after: " + describe (rig));
    CHECK_MSG (rig.parameterValues() == values, "an audition moved a parameter");
    rig.blocks (4);
    CHECK (! rig.bridge().isStructuralChangePending());
    CHECK (describe (rig) == before);
}

/*  Fitting a part that rebuilds the guitar rebuilds the guitar only. */
LUTHIER_TEST (GuitarOverlay, aFittedPartLeavesThePlayersRig)
{
    Rig rig;
    rig.set (ParamIDs::ampModel, (float) (int) AmpModel::VoxAC30);
    rig.set (ParamIDs::tuningPreset, (float) (int) TuningPreset::DropD);
    rig.set (ParamIDs::cabType, 1.0f);
    rig.set (ParamIDs::coilTap, 1.0f);
    rig.settle();

    // Another fret count cannot be swapped under a sounding note.
    auto guitar = rig.processor.getCurrentGuitar();
    const auto before = mapSpec (guitar);
    bool found = false;

    for (auto type : { PartType::neck, PartType::frets })
        for (const auto& p : rig.processor.getPartLibrary().getParts (type))
            if (! found)
            {
                auto candidate = guitar;
                candidate.parts[(size_t) (type == PartType::neck ? GuitarSlot::neck : GuitarSlot::frets)] = p;
                const auto d = mapSpec (candidate);

                if (d.numStrings == before.numStrings && d.spec.maxFrets != before.spec.maxFrets)
                {
                    guitar = candidate;
                    found = true;
                }
            }

    CHECK_MSG (found, "no neck with another fret count to fit");
    rig.processor.applyEditedGuitar (guitar);
    rig.settle();

    auto& engine = rig.engine();
    CHECK (engine.getGuitarSpec().maxFrets != before.spec.maxFrets);
    CHECK_MSG (engine.getAmpEngine().getModel() == AmpModel::VoxAC30, "the fit changed the amp");
    CHECK_MSG (engine.getTuningEngine().getTuningPreset() == TuningPreset::DropD, "the fit changed the tuning");
    CHECK_MSG ((int) engine.getCabinetEngine().getConfigA().cabinet == 1, "the fit changed the cabinet");
    CHECK (engine.getPickupEngine().getPickupSpec (0).coilTapped);
}

/*  The wiring part is the circuit, so an auditioned one has to be in it. */
LUTHIER_TEST (GuitarOverlay, anAuditionedWiringPartIsInTheCircuit)
{
    Rig rig;
    rig.set (ParamIDs::guitarVolume, 0.6f);
    rig.set (ParamIDs::guitarTone, 0.7f);
    rig.settle();

    const auto values = rig.parameterValues();
    const auto before = rig.engine().getLiveCircuitComponents();
    const auto candidate = rig.part (PartType::wiring, "Modern Double-Cut Wiring");   // 250 k, a treble bleed
    CHECK (candidate != nullptr);
    if (candidate == nullptr)
        return;

    rig.bench().beginAudition (GuitarSlot::wiring, candidate);
    rig.blocks (1);

    const auto during = rig.engine().getLiveCircuitComponents();
    CHECK_NEAR (during.volumePot, 250.0e3, 1.0);
    CHECK_NEAR (during.tonePot, 250.0e3, 1.0);
    CHECK (during.bleed == TrebleBleed::kinman);
    CHECK_MSG (during.volume == before.volume && during.tone == before.tone, "the knobs are the player's");
    CHECK (rig.parameterValues() == values);

    rig.bench().endAudition();
    rig.blocks (1);
    CHECK_MSG (rig.engine().getLiveCircuitComponents() == before, "the circuit did not come back");
    CHECK (rig.parameterValues() == values);
}

/*  A guitar loaded while an audition is up is the instrument from then on. */
LUTHIER_TEST (GuitarOverlay, aGuitarLoadedDuringAnAuditionIsNotHiddenByIt)
{
    Rig rig;
    const auto candidate = rig.part (PartType::wiring, "Active Two-Knob Wiring");
    CHECK (candidate != nullptr);
    if (candidate == nullptr)
        return;

    rig.bench().beginAudition (GuitarSlot::wiring, candidate);
    rig.blocks (1);
    CHECK (rig.engine().getLiveCircuitComponents().active);

    rig.pickGuitar (GuitarType::Stratocaster);
    rig.blocks (1);
    CHECK_MSG (! rig.engine().getLiveCircuitComponents().active, "the old candidate's wiring is still in the circuit");
    CHECK_NEAR (rig.engine().getLiveCircuitComponents().volumePot, rig.get (ParamIDs::circuitVolumePot), 1.0);
}

/*  Section 6: the pane renders the guitar, wiring included. */
LUTHIER_TEST (GuitarOverlay, theSpectrumPaneHearsAWiringPart)
{
    Rig rig;
    const auto committed = rig.processor.getCurrentGuitar();
    const auto candidate = rig.part (PartType::wiring, "Modern Double-Cut Wiring");
    CHECK (candidate != nullptr);
    if (candidate == nullptr)
        return;

    auto changed = committed;
    changed.parts[(size_t) GuitarSlot::wiring] = candidate;

    // What the circuit itself says about 250 k pots against 500 k.
    const auto components = [&] (const WorkshopGuitar& g)
    {
        const auto d = mapSpec (g);
        CircuitComponents c;
        c.coilInductance = d.pickups[0].spec.inductanceHenries;
        c.coilResistance = d.pickups[0].spec.resistanceKOhm * 1000.0;
        c.coilCapacitance = d.pickups[0].spec.capacitancePf * 1.0e-12;
        c.volumePot = d.wiring.volumePot;
        c.tonePot = d.wiring.tonePot;
        c.toneCap = d.wiring.toneCap;
        c.taper = d.wiring.taper;
        c.bleed = d.wiring.bleed;
        return c;
    };

    double expected = 0.0;
    for (double hz = 100.0; hz < 12000.0; hz *= 1.06)
        expected = juce::jmax (expected, std::abs (GuitarCircuit::magnitudeDb (components (changed), hz)
                                                     - GuitarCircuit::magnitudeDb (components (committed), hz)));
    CHECK_MSG (expected > 0.5, "the two circuits should differ: " + juce::String (expected, 2) + " dB");

    const auto delta = SpectrumDelta::compute (committed, changed, GuitarType::LesPaul);
    CHECK_MSG (! delta.noChange, "the pane says \"" + delta.summary + "\" of circuits " + juce::String (expected, 2) + " dB apart");

    CHECK (SpectrumDelta::compute (changed, changed, GuitarType::LesPaul).noChange);
}

//==============================================================================
/*  ui-wiring 6.3: an audition comes and goes without a click, and the next chord
    is struck through the same rig as if there had been none. The reference is
    the same playing with no audition: a second strike over ringing strings is
    steeper than the first. */
LUTHIER_TEST (GuitarOverlay, anAuditionReturnsToTheSameChord)
{
    auto play = [&ctx] (bool audition)
    {
        Rig rig (GuitarType::Stratocaster);
        std::vector<float> out;

        auto add = [&out, &rig] (int count, std::initializer_list<int> notes = {})
        {
            const auto b = rig.blocks (count, notes);
            out.insert (out.end(), b.begin(), b.end());
        };

        add (94, { 45, 52, 57 });

        if (audition)
        {
            const auto part = rig.part (PartType::pickup, "Active Bridge Humbucker 10k");
            CHECK (part != nullptr);
            rig.bench().beginAudition (GuitarSlot::pickupBridge, part);
        }

        add (94);

        if (audition)
            rig.bench().endAudition();

        add (94);
        add (94, { 45, 52, 57 });
        return out;
    };

    auto steepest = [] (const std::vector<float>& x, size_t from, size_t to)
    {
        float s = 0.0f;
        for (size_t i = juce::jmax ((size_t) 1, from); i < juce::jmin (to, x.size()); ++i)
            s = juce::jmax (s, std::abs (x[i] - x[i - 1]));
        return s;
    };

    const auto plain = play (false), tried = play (true);
    const size_t restrike = 3 * 94 * kBlock;
    const float natural = steepest (plain, 0, plain.size());
    CHECK (natural > 0.01f);

    const float during = steepest (tried, 0, restrike);
    CHECK_MSG (during <= natural * 1.1f, "the audition stepped " + juce::String (during, 5) + " against " + juce::String (natural, 5));

    const float after = steepest (tried, restrike, tried.size()), expected = steepest (plain, restrike, plain.size());
    CHECK_MSG (std::abs (after / expected - 1.0f) < 0.05f,
               "the next chord struck at " + juce::String (after, 5) + " instead of " + juce::String (expected, 5));
}

//==============================================================================
/*  character-wear.md 5: the worn pot and the drifted cap are applied once, and
    by the amount the player set. */
LUTHIER_TEST (GuitarOverlay, wornElectronicsReachTheCircuitOnce)
{
    Rig rig;
    auto& character = rig.engine().getCharacterEngine();
    character.setEnabled (true);
    character.setPotLinearityAmount (0.9);
    character.setCapacitorDriftRange (0.25);
    CHECK (std::abs (character.getCapacitorDrift() - 1.0) > 1.0e-3);

    rig.set (ParamIDs::guitarVolume, 0.7f);
    rig.set (ParamIDs::circuitToneCap, 47.0f);

    for (double amount : { 1.0, 0.25, 0.0 })
    {
        rig.set (ParamIDs::macroCharacter, (float) amount);
        rig.blocks (1);
        CHECK_NEAR (character.getAmount(), amount, 1.0e-6);
        CHECK_NEAR (character.getPotLinearityAmount(), 0.9, 1.0e-9);

        const auto live = rig.engine().getLiveCircuitComponents();
        const double volume = rig.get (ParamIDs::guitarVolume), cap = (double) rig.get (ParamIDs::circuitToneCap) * 1.0e-9;

        CHECK_NEAR (live.volume, character.applyPotTaper (volume), 1.0e-9);
        CHECK_NEAR (live.toneCap / cap, character.getToneCapMultiplier(), 1.0e-9);

        if (amount == 0.0)
        {
            CHECK (live.volume == volume);
            CHECK (live.toneCap == cap);
        }
        else
        {
            CHECK (std::abs (live.volume - volume) > 1.0e-3);
            CHECK (std::abs (live.toneCap / cap - 1.0) > 1.0e-4);
        }
    }
}
