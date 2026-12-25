/*  A part that cannot exist is refused, and everything shipped can
    (error-recovery.md 5, REMAINING.md ER-43). */

#include "TestFramework.h"

#include "../Model/Workshop/PartValidation.h"
#include "../PluginProcessor.h"

#include <limits>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    PartLibrary& shipped()
    {
        static PartLibrary library = []
        {
            PartLibrary l;
            l.refreshFrom (PartLibrary::getFactoryPartsFolder(),
                           juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("luthier-no-user-parts"));
            return l;
        }();

        return library;
    }

    std::shared_ptr<Part> withField (const PartPtr& part, const juce::String& field, const juce::var& value)
    {
        auto copy = std::make_shared<Part> (*part);
        copy->fields = juce::JSON::parse (juce::JSON::toString (part->fields));
        copy->fields.getDynamicObject()->setProperty (field, value);
        copy->isFactory = false;
        return copy;
    }

    juce::var list (std::initializer_list<double> values)
    {
        juce::Array<juce::var> out;
        for (auto v : values)
            out.add (v);
        return out;
    }

    struct Player
    {
        LuthierAudioProcessor processor;

        Player()
        {
            processor.prepareToPlay (48000.0, 512);
            auto* type = processor.getState().getParameter (ParamIDs::guitarType);
            type->setValueNotifyingHost (type->convertTo0to1 ((float) GuitarType::Telecaster));
            processor.getParameterBridge().applyAllNow();
            processor.takeGuitarNotices();
            processor.takeStateNotices();
        }

        juce::String notices()
        {
            auto all = processor.takeGuitarNotices();
            all.addArray (processor.takeStateNotices());
            return all.joinIntoString ("; ");
        }
    };

    const double kNan = std::numeric_limits<double>::quiet_NaN();
    const double kInfinity = std::numeric_limits<double>::infinity();
}

//==============================================================================
LUTHIER_TEST (PartAcoustics, invalidPhysicalFieldsAreReported)
{
    struct Case { PartType type; const char* field; juce::var value; bool valid; };

    const Case cases[]
    {
        { PartType::neck,    "scale_length_mm", -648.0,        false },
        { PartType::neck,    "scale_length_mm", 0.0,           false },
        { PartType::neck,    "scale_length_mm", kNan,          false },
        { PartType::neck,    "scale_length_mm", 1.0e300,       false },
        { PartType::neck,    "scale_length_mm", 2500.0,        true },
        { PartType::neck,    "scale_length_mm", "long",        true },    // not a number: read as unstated
        { PartType::neck,    "strings",         0,             false },
        { PartType::neck,    "strings",         -6,            false },
        { PartType::neck,    "strings",         40,            true },    // clamps, as it did
        { PartType::bridge,  "strings",         -1.0,          false },
        { PartType::bridge,  "mass_g",          -100.0,        false },
        { PartType::bridge,  "coupling",        kInfinity,     false },
        { PartType::body,    "density_kg_m3",   0.0,           false },
        { PartType::body,    "density_kg_m3",   -590.0,        false },
        { PartType::body,    "thickness_mm",    -44.5,         false },
        { PartType::top,     "density_kg_m3",   kInfinity,     false },
        { PartType::pickup,  "inductance_h",    -2.5,          false },
        { PartType::pickup,  "inductance_h",    0.0,           false },
        { PartType::pickup,  "inductance_h",    20.0,          true },    // workshop-ui.md 5's own example
        { PartType::pickup,  "dc_resistance_k", 0.0,           false },
        { PartType::pickup,  "dc_resistance_k", -8.0,          false },
        { PartType::pickup,  "capacitance_pf",  -120.0,        false },
        { PartType::pickup,  "capacitance_pf",  0.0,           true },
        { PartType::pickup,  "coil_turns",      kNan,          false },
        { PartType::wiring,  "volume_pot_ohm",  -500000.0,     false },
        { PartType::wiring,  "volume_pot_ohm",  0.0,           false },
        { PartType::wiring,  "tone_pot_ohm",    -1.0,          false },
        { PartType::wiring,  "tone_cap_f",      -2.2e-8,       false },
        { PartType::wiring,  "tone_cap_f",      0.0,           true },    // no tone capacitor
        { PartType::strings, "gauges_in",       list ({ 0.010, -0.013, 0.017 }), false },
        { PartType::strings, "gauges_in",       list ({ 0.010, kNan, 0.017 }),   false },
        { PartType::strings, "gauges_in",       list ({ 0.010, 0.0, 0.017 }),    true },    // 0 is the set's own
        { PartType::nut,     "slot_depths_mm",  list ({ kInfinity }),            false },
        { PartType::frets,   "count",           0,             true },    // fretless
        { PartType::frets,   "count",           1.0e300,       false },
        { PartType::capo,    "pressure",        kNan,          false },
    };

    for (const auto& c : cases)
    {
        const auto part = withField (shipped().getDefault (c.type), c.field, c.value);
        const auto reason = validatePart (*part);
        const auto what = juce::String (getPartTypeId (c.type)) + " " + c.field + " = " + c.value.toString();

        CHECK_MSG (reason.isEmpty() == c.valid, what + (c.valid ? " was refused: " + reason : juce::String (" was accepted")));

        // The log line has to say which number it was.
        if (! c.valid)
            CHECK_MSG (reason.contains (juce::String (c.field).replaceCharacter ('_', ' ')), what + " reads \"" + reason + "\"");
    }

    // A piezo has no coil: the shipped one states an inductance of zero.
    const auto piezo = shipped().find (PartType::pickup, "Under-Saddle Piezo");
    CHECK (piezo != nullptr && validatePart (*piezo).isEmpty());
    CHECK (describeUnusablePart ("My Neck") == "Cannot use part My Neck (invalid physical parameters).");
}

LUTHIER_TEST (PartAcoustics, everyShippedPartAndGuitarPassesUnchanged)
{
    int parts = 0, guitars = 0;

    for (int t = 0; t < (int) PartType::numTypes; ++t)
        for (const auto& part : shipped().getParts ((PartType) t))
        {
            ++parts;
            CHECK_MSG (validatePart (*part).isEmpty(), part->name + ": " + validatePart (*part));
        }

    for (const auto& entry : juce::RangedDirectoryIterator (PartLibrary::getFactoryGuitarsFolder(), true, "*.luthierguitar"))
    {
        ++guitars;
        const auto name = entry.getFile().getFileName();
        const auto json = juce::JSON::parse (entry.getFile().loadFileAsString());

        WorkshopGuitar guitar;
        PartLibrary::LoadReport report;
        CHECK (shipped().buildGuitar (json, guitar, report));
        CHECK_MSG (report.missing.isEmpty() && report.errors.isEmpty(), name + ": " + report.missing.joinIntoString ("; "));
        CHECK_MSG (isFinite (mapSpec (guitar)), name + " maps to something that is not a number");

        // Each slot holds the very part the file names, and the numbers it gives.
        for (int i = 0; i < kNumGuitarSlots; ++i)
        {
            const auto slot = (GuitarSlot) i;
            const auto entryFor = juce::String (getSlotId (slot)).startsWith ("pickups.")
                ? json["parts"]["pickups"][juce::Identifier (juce::String (getSlotId (slot)).fromFirstOccurrenceOf (".", false, false))]
                : json["parts"][juce::Identifier (getSlotId (slot))];

            if (entryFor.isObject())
                CHECK_MSG (guitar.get (slot) != nullptr
                             && guitar.get (slot) == shipped().resolve (entryFor["reference"].toString(), getSlotPartType (slot)),
                           name + ": the " + getSlotId (slot) + " was replaced");
        }

        CHECK_NEAR (guitar.setup.actionTrebleMm, (double) json["setup"]["action_treble_mm"], 1.0e-12);
        CHECK_NEAR (guitar.setup.reliefMm, (double) json["setup"]["relief_mm"], 1.0e-12);
    }

    CHECK_MSG (parts >= 90 && guitars >= 15, juce::String (parts) + " parts and " + juce::String (guitars) + " guitars checked");
}

LUTHIER_TEST (PartAcoustics, aMappingThatIsNotFiniteIsCaught)
{
    WorkshopGuitar guitar;
    PartLibrary::LoadReport report;
    CHECK (shipped().loadGuitar (PartLibrary::getFactoryGuitarsFolder().getChildFile ("Electric/Classic T-Style.luthierguitar"),
                                 guitar, report));

    const auto good = mapSpec (guitar);
    CHECK (isFinite (good));

    auto bad = good;
    bad.sustainScale = kNan;
    CHECK (! isFinite (bad));

    bad = good;
    bad.pickups[0].spec.inductanceHenries = kInfinity;
    CHECK (! isFinite (bad));

    bad = good;
    bad.tensionNewtons[2] = kNan;
    CHECK (! isFinite (bad));
}

//==============================================================================
LUTHIER_TEST (WorkshopBench, anImpossiblePartIsRefusedAndNothingChanges)
{
    Player p;
    auto& bench = p.processor.getBench();
    const auto before = p.processor.getCurrentGuitar();
    const auto neck = before.get (GuitarSlot::neck);
    const int steps = p.processor.getNumUndoSteps();

    for (const double scale : { -648.0, 0.0 })
    {
        CHECK_MSG (! bench.editField (GuitarSlot::neck, "scale_length_mm", scale),
                   "a scale length of " + juce::String (scale) + " mm was fitted");
        const auto notices = p.notices();
        CHECK_MSG (notices.contains ("Cannot use part " + neck->name + " (invalid physical parameters)."), "notices: " + notices);
    }

    CHECK (! bench.fit (GuitarSlot::neck, withField (neck, "scale_length_mm", kNan)));
    CHECK_MSG (p.processor.getCurrentGuitar() == before, "a refused part changed the guitar");
    CHECK_MSG (p.processor.getNumUndoSteps() == steps, "a refused part left an undo entry");
    CHECK (! p.processor.isGuitarEdited());

    bench.beginAudition (GuitarSlot::neck, withField (neck, "scale_length_mm", -648.0));
    CHECK_MSG (! bench.isAuditioning(), "an impossible part was auditioned");

    const auto slide = shipped().getDefault (PartType::slide);
    CHECK (slide != nullptr && ! bench.fitAccessory (withField (slide, "mass_g", kNan)));
    CHECK (p.processor.getNumUndoSteps() == steps);

    // An unusual one still goes on (workshop-ui.md 5).
    p.notices();
    CHECK (bench.editField (GuitarSlot::pickupBridge, "inductance_h", 20.0));
    CHECK (p.notices().isEmpty());
}

LUTHIER_TEST (Workshop, aCorruptPartInAPresetFallsBackAndTheRenderIsFinite)
{
    Player source;
    auto guitar = source.processor.getCurrentGuitar();
    const auto neckName = guitar.get (GuitarSlot::neck)->name;
    guitar.parts[(size_t) GuitarSlot::neck] = withField (guitar.get (GuitarSlot::neck), "scale_length_mm", -648.0);

    auto preset = source.processor.getPresetManager().toVar ("Corrupt neck");
    auto* block = new juce::DynamicObject();
    block->setProperty ("reference", source.processor.getGuitarReference());
    block->setProperty ("override", guitar.toEmbeddedVar());
    preset.getDynamicObject()->setProperty ("guitar", juce::var (block));

    Player p;
    CHECK (p.processor.getPresetManager().fromVar (preset));
    p.processor.getParameterBridge().applyAllNow();

    const auto neck = p.processor.getCurrentGuitar().get (GuitarSlot::neck);
    CHECK (neck != nullptr && neck == p.processor.getPartLibrary().getDefault (PartType::neck));
    CHECK_MSG (neck != nullptr && neck->number ("scale_length_mm", 0.0) > 0.0, "the impossible neck was fitted");

    const auto notices = p.notices();
    CHECK_MSG (notices.contains (neckName) && notices.contains ("invalid physical parameters"), "notices: " + notices);

    // The rest of the preset's guitar is as saved.
    CHECK (p.processor.getCurrentGuitar().get (GuitarSlot::pickupBridge)->name == guitar.get (GuitarSlot::pickupBridge)->name);

    p.processor.getEngine().reset();
    juce::AudioBuffer<float> buffer (2, 512);
    bool finite = true;
    float late = 0.0f;

    for (int i = 0; i < 48; ++i)
    {
        juce::MidiBuffer midi;
        if (i == 0)
            midi.addEvent (juce::MidiMessage::noteOn (1, 52, 0.9f), 0);

        buffer.clear();
        p.processor.processBlock (buffer, midi);

        for (int s = 0; s < 512; ++s)
            finite = finite && std::isfinite (buffer.getSample (0, s));

        if (i >= 24)
            late = juce::jmax (late, buffer.getMagnitude (0, 512));
    }

    CHECK (finite);
    CHECK_MSG (late > 1.0e-4f, "the string died: " + juce::String (late, 7) + " after a quarter of a second");
}

LUTHIER_TEST (Workshop, aGuitarsOwnNumbersAreFinite)
{
    WorkshopGuitar guitar, loaded;
    PartLibrary::LoadReport report;
    CHECK (shipped().loadGuitar (PartLibrary::getFactoryGuitarsFolder().getChildFile ("Electric/Classic T-Style.luthierguitar"),
                                 guitar, report));

    guitar.placements[2].positionMm = kNan;
    guitar.placements[2].heightTrebleMm = kInfinity;
    guitar.setup.actionTrebleMm = kNan;
    guitar.setup.reliefMm = -kInfinity;
    guitar.setup.nutSlotDepthsMm = juce::Array<double> { 0.4, kNan, 0.6 };
    guitar.setup.intonationMm = juce::Array<double> { kInfinity };
    guitar.finish.aging = kNan;

    report = {};
    CHECK (shipped().buildGuitar (guitar.toVar(), loaded, report));

    CHECK (std::isfinite (loaded.placements[2].positionMm) && std::isfinite (loaded.placements[2].heightTrebleMm));
    CHECK (std::isfinite (loaded.setup.actionTrebleMm) && std::isfinite (loaded.setup.reliefMm));
    CHECK (loaded.setup.nutSlotDepthsMm.size() == 3 && std::isfinite (loaded.setup.nutSlotDepthsMm[1]));
    CHECK_NEAR (loaded.setup.nutSlotDepthsMm[2], 0.6, 1.0e-12);
    CHECK (std::isfinite (loaded.setup.intonationMm[0]) && std::isfinite (loaded.finish.aging));
    CHECK (isFinite (mapSpec (loaded)));
    CHECK_MSG (! report.missing.isEmpty(), "unusable setup numbers were replaced without a word");
}
