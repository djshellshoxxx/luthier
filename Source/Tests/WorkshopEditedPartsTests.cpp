/*  An edited part keeps its library name until it is saved as a user part, so a
    restored guitar has to take the part it carries over the library's part of
    that name (guitar-workshop.md 8, workshop-ui.md 5 and 7). */

#include "TestFramework.h"

#include "../PluginProcessor.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    struct Player
    {
        LuthierAudioProcessor processor;

        Player()
        {
            processor.prepareToPlay (48000.0, 512);

            // Free's default guitar plays as a substitute; start from one both editions have.
            auto* type = processor.getState().getParameter (ParamIDs::guitarType);
            type->setValueNotifyingHost (type->convertTo0to1 ((float) GuitarType::Telecaster));
            processor.getParameterBridge().applyAllNow();
        }

        PartPtr part (GuitarSlot slot)                       { return processor.getCurrentGuitar().get (slot); }
        double field (GuitarSlot slot, const char* name)     { return part (slot) != nullptr ? part (slot)->number (name, -1.0) : -1.0; }

        /** The engine numbers its pickups from the bridge. */
        double playedBridgeResistance() { return processor.getEngine().getPickupEngine().getPickupSpec (0).resistanceKOhm; }
    };

    struct ScratchFolder
    {
        ScratchFolder() : dir (juce::File::getSpecialLocation (juce::File::tempDirectory)
                                 .getNonexistentChildFile ("luthier-edited-parts", {})) { dir.createDirectory(); }
        ~ScratchFolder() { dir.deleteRecursively(); }
        juce::File dir;
    };

    PartPtr withField (const PartPtr& part, const char* field, const juce::var& value)
    {
        auto copy = std::make_shared<Part> (*part);
        copy->fields = juce::JSON::parse (juce::JSON::toString (part->fields));
        copy->fields.getDynamicObject()->setProperty (field, value);
        copy->isFactory = false;
        copy->file = juce::File();
        return copy;
    }

    juce::var throughText (const juce::var& json) { return juce::JSON::parse (juce::JSON::toString (json)); }

    WorkshopGuitar factoryGuitar (const PartLibrary& library, const juce::String& path = "Electric/Classic T-Style.luthierguitar")
    {
        WorkshopGuitar g;
        PartLibrary::LoadReport report;
        library.loadGuitar (PartLibrary::getFactoryGuitarsFolder().getChildFile (path), g, report);
        return g;
    }

    constexpr double kEditedResistance = 13.37;
}

//==============================================================================
LUTHIER_TEST (WorkshopPresets, anEditedFactoryFieldSurvivesAStateRoundTrip)
{
    Player source;
    const double shipped = source.field (GuitarSlot::pickupBridge, "dc_resistance_k");
    CHECK (std::abs (shipped - kEditedResistance) > 0.5);

    CHECK (source.processor.getBench().editField (GuitarSlot::pickupBridge, "dc_resistance_k", kEditedResistance));
    CHECK_NEAR (source.playedBridgeResistance(), kEditedResistance, 1.0e-6);

    juce::MemoryBlock state;
    source.processor.getStateInformation (state);

    Player restored;
    restored.processor.setStateInformation (state.getData(), (int) state.getSize());

    CHECK_NEAR (restored.field (GuitarSlot::pickupBridge, "dc_resistance_k"), kEditedResistance, 1.0e-9);
    CHECK_NEAR (restored.playedBridgeResistance(), kEditedResistance, 1.0e-6);
    CHECK_MSG (restored.processor.getCurrentGuitar() == source.processor.getCurrentGuitar(), "the edited guitar came back different");
    CHECK_MSG (restored.part (GuitarSlot::pickupBridge)->isFactory == false, "an edited part claims to be the factory's");

    // The parts nobody edited are the library's own, as the inspector shows them.
    CHECK (restored.part (GuitarSlot::body)->isFactory);
}

LUTHIER_TEST (WorkshopBench, undoingTheSecondFieldEditKeepsTheFirst)
{
    Player p;
    auto& bench = p.processor.getBench();
    const double shippedInductance = p.field (GuitarSlot::pickupBridge, "inductance_h");

    CHECK (bench.editField (GuitarSlot::pickupBridge, "dc_resistance_k", kEditedResistance));
    CHECK (bench.editField (GuitarSlot::pickupBridge, "inductance_h", 6.75));

    p.processor.undo();
    CHECK_NEAR (p.field (GuitarSlot::pickupBridge, "dc_resistance_k"), kEditedResistance, 1.0e-9);
    CHECK_NEAR (p.field (GuitarSlot::pickupBridge, "inductance_h"), shippedInductance, 1.0e-9);

    p.processor.redo();
    CHECK_NEAR (p.field (GuitarSlot::pickupBridge, "dc_resistance_k"), kEditedResistance, 1.0e-9);
    CHECK_NEAR (p.field (GuitarSlot::pickupBridge, "inductance_h"), 6.75, 1.0e-9);
}

LUTHIER_TEST (WorkshopBench, aSlotRecallKeepsEditedFields)
{
    Player p;
    auto& bench = p.processor.getBench();
    const double shipped = p.field (GuitarSlot::pickupBridge, "dc_resistance_k");

    CHECK (bench.editField (GuitarSlot::pickupBridge, "dc_resistance_k", kEditedResistance));
    bench.storeSlot (0);

    CHECK (bench.revert (GuitarSlot::pickupBridge));
    CHECK_NEAR (p.field (GuitarSlot::pickupBridge, "dc_resistance_k"), shipped, 1.0e-9);

    CHECK (bench.recallSlot (0));
    CHECK_NEAR (p.field (GuitarSlot::pickupBridge, "dc_resistance_k"), kEditedResistance, 1.0e-9);
}

//==============================================================================
LUTHIER_TEST (Workshop, anEmbeddedPartBeatsADifferentUserPartOfTheSameName)
{
    ScratchFolder user;
    PartLibrary library;
    library.refreshFrom (PartLibrary::getFactoryPartsFolder(), user.dir);

    auto saved = factoryGuitar (library);
    const auto fitted = saved.get (GuitarSlot::pickupBridge);
    CHECK (fitted != nullptr);

    if (fitted == nullptr)
        return;

    saved.parts[(size_t) GuitarSlot::pickupBridge] = withField (fitted, "dc_resistance_k", kEditedResistance);
    const auto json = throughText (saved.toEmbeddedVar());

    // Another machine's user has their own part of that name.
    CHECK (withField (fitted, "dc_resistance_k", 5.5)->save (user.dir.getChildFile ("Pickups").getChildFile ("Mine.luthierpart")));
    library.refreshFrom (PartLibrary::getFactoryPartsFolder(), user.dir);
    CHECK_NEAR (library.find (PartType::pickup, fitted->name)->number ("dc_resistance_k", 0.0), 5.5, 1.0e-9);

    WorkshopGuitar loaded;
    PartLibrary::LoadReport report;
    CHECK (library.buildGuitar (json, loaded, report));
    CHECK_NEAR (loaded.get (GuitarSlot::pickupBridge)->number ("dc_resistance_k", 0.0), kEditedResistance, 1.0e-9);
    CHECK_MSG (! loaded.get (GuitarSlot::pickupBridge)->isFactory && ! loaded.get (GuitarSlot::pickupBridge)->isCategoryDefault,
               "an embedded part passes for a library one");

    // A guitar that only names its parts still takes the user's.
    CHECK (library.buildGuitar (throughText (factoryGuitar (library).toVar()), loaded, report));
    CHECK_NEAR (loaded.get (GuitarSlot::pickupBridge)->number ("dc_resistance_k", 0.0), 5.5, 1.0e-9);
}

LUTHIER_TEST (Workshop, anUneditedEmbeddedPartIsTheLibrarysOwn)
{
    // Every shipped guitar: carried whole through text, each part is still the
    // shared library object, so nothing shipped turns into an "edited" part.
    ScratchFolder user;
    PartLibrary library;
    library.refreshFrom (PartLibrary::getFactoryPartsFolder(), user.dir);
    int guitars = 0;

    for (const auto& entry : juce::RangedDirectoryIterator (PartLibrary::getFactoryGuitarsFolder(), true, "*.luthierguitar"))
    {
        WorkshopGuitar original, loaded;
        PartLibrary::LoadReport report;
        CHECK (library.loadGuitar (entry.getFile(), original, report));
        CHECK (library.buildGuitar (throughText (original.toEmbeddedVar()), loaded, report));
        ++guitars;

        for (int i = 0; i < kNumGuitarSlots; ++i)
            CHECK_MSG (loaded.parts[(size_t) i] == original.parts[(size_t) i],
                       entry.getFile().getFileName() + ": " + getSlotId ((GuitarSlot) i) + " is no longer the library part");
    }

    CHECK (guitars >= 15);
}

LUTHIER_TEST (Workshop, anEmbeddedPartOfTheWrongTypeIsIgnored)
{
    ScratchFolder user;
    PartLibrary library;
    library.refreshFrom (PartLibrary::getFactoryPartsFolder(), user.dir);

    const auto original = factoryGuitar (library);
    auto json = throughText (original.toEmbeddedVar());

    // The bridge entry carries a tuner, and its reference is unknown here.
    auto* bridge = json.getProperty ("parts", {}).getProperty ("bridge", {}).getDynamicObject();
    CHECK (bridge != nullptr);

    if (bridge == nullptr)
        return;

    bridge->setProperty ("embedded", original.get (GuitarSlot::tuners)->toVar());
    bridge->setProperty ("reference", "Bridges/No Such Bridge 9431.luthierpart");

    WorkshopGuitar loaded;
    PartLibrary::LoadReport report;
    CHECK (library.buildGuitar (json, loaded, report));
    CHECK_MSG (loaded.get (GuitarSlot::bridge)->type == PartType::bridge,
               juce::String ("the bridge slot holds a ") + getPartTypeId (loaded.get (GuitarSlot::bridge)->type));
    CHECK_MSG (report.missing.joinIntoString (";").contains ("No Such Bridge 9431"), report.missing.joinIntoString ("; "));
}

LUTHIER_TEST (Workshop, anEmbeddedPartWithARetiredNameKeepsItsFieldsUnderTheNewOne)
{
    ScratchFolder user;
    PartLibrary library;
    library.refreshFrom (PartLibrary::getFactoryPartsFolder(), user.dir);

    const juce::String oldName = "Kluson 15 to 1", newName = PartLibrary::renamedFactoryPart (oldName);
    const auto current = library.find (PartType::tuners, newName);
    CHECK (current != nullptr && newName != oldName);

    if (current == nullptr)
        return;

    auto old = std::make_shared<Part> (*withField (current, "stability", 0.41));
    old->name = oldName;

    auto guitar = factoryGuitar (library);
    guitar.parts[(size_t) GuitarSlot::tuners] = old;

    WorkshopGuitar loaded;
    PartLibrary::LoadReport report;
    CHECK (library.buildGuitar (throughText (guitar.toEmbeddedVar()), loaded, report));
    CHECK_NEAR (loaded.get (GuitarSlot::tuners)->number ("stability", 0.0), 0.41, 1.0e-9);
    CHECK_MSG (loaded.get (GuitarSlot::tuners)->name == newName, "the tuners are called " + loaded.get (GuitarSlot::tuners)->name);

    // Unchanged fields under the old name are today's library part.
    auto same = std::make_shared<Part> (*current);
    same->name = oldName;
    guitar.parts[(size_t) GuitarSlot::tuners] = same;
    CHECK (library.buildGuitar (throughText (guitar.toEmbeddedVar()), loaded, report));
    CHECK (loaded.get (GuitarSlot::tuners) == current);
}
