/*  What Save As Guitar writes and what comes back: references to parts, the
    parts themselves where no reference would do, and the shared folder of
    "Save with parts" (guitar-workshop.md 6, file-formats.md 3). */

#include "TestFramework.h"

#include "../PluginProcessor.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    struct Saver
    {
        LuthierAudioProcessor processor;
        const juce::String name { "Luthier File Guitar " + juce::String (juce::Random::getSystemRandom().nextInt (1000000)) };
        const juce::String partName { "Luthier File Pickup " + juce::String (juce::Random::getSystemRandom().nextInt (1000000)) };
        juce::File file;
        PartPtr userPart;

        Saver()
        {
            processor.prepareToPlay (48000.0, 512);
            auto* type = processor.getState().getParameter (ParamIDs::guitarType);
            type->setValueNotifyingHost (type->convertTo0to1 ((float) GuitarType::Telecaster));
            processor.getParameterBridge().applyAllNow();
        }

        ~Saver()
        {
            bundleFolder().deleteRecursively();
            file.deleteFile();

            if (userPart != nullptr)
                userPart->file.deleteFile();
        }

        bool editBridgePickup (double resistance)
        {
            return processor.getBench().editField (GuitarSlot::pickupBridge, "dc_resistance_k", resistance);
        }

        /** The bridge pickup, edited and kept as the user's own part. */
        void fitUserPickup (double resistance)
        {
            editBridgePickup (resistance);
            userPart = processor.savePartAs (GuitarSlot::pickupBridge, partName);
        }

        void save (bool bundle = false) { file = processor.saveGuitarAs (name, bundle); }

        juce::File bundleFolder() const
        {
            return PartLibrary::getUserGuitarsFolder().getChildFile (juce::File::createLegalFileName (name) + " parts");
        }

        juce::File bundledPickup() const
        {
            return bundleFolder().getChildFile ("Pickups").getChildFile (partName + Part::kExtension);
        }
    };

    /** A machine with the factory parts and none of the user's. */
    struct OtherMachine
    {
        OtherMachine() : noParts (juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getNonexistentChildFile ("luthier-other-machine", {}))
        {
            library.refreshFrom (PartLibrary::getFactoryPartsFolder(), noParts);
        }

        double bridgeResistance (const juce::File& file)
        {
            WorkshopGuitar guitar;
            report = {};

            if (! library.loadGuitar (file, guitar, report) || guitar.get (GuitarSlot::pickupBridge) == nullptr)
                return -1.0;

            fitted = guitar.get (GuitarSlot::pickupBridge);
            return fitted->number ("dc_resistance_k", -1.0);
        }

        juce::File noParts;
        PartLibrary library;
        PartLibrary::LoadReport report;
        PartPtr fitted;
    };

    juce::var bridgePickupEntry (const juce::File& file)
    {
        return juce::JSON::parse (file.loadFileAsString()).getProperty ("parts", {})
                                                          .getProperty ("pickups", {}).getProperty ("bridge", {});
    }
}

//==============================================================================
LUTHIER_TEST (WorkshopPresets, saveAsGuitarKeepsUnsavedPartEdits)
{
    Saver s;
    CHECK (s.editBridgePickup (13.37));
    s.save();
    CHECK (s.file.existsAsFile());

    // Only the part no reference stands for travels in the file.
    CHECK (bridgePickupEntry (s.file).hasProperty ("embedded"));
    CHECK_MSG (juce::StringArray::fromTokens (s.file.loadFileAsString(), "\n", {}).size() > 0
                 && ! juce::JSON::parse (s.file.loadFileAsString()).getProperty ("parts", {}).getProperty ("neck", {}).hasProperty ("embedded"),
               "an unedited neck was written whole");

    OtherMachine other;
    CHECK_NEAR (other.bridgeResistance (s.file), 13.37, 1.0e-9);

    // And through the session that now points at the file.
    juce::MemoryBlock state;
    s.processor.getStateInformation (state);

    LuthierAudioProcessor restored;
    restored.prepareToPlay (48000.0, 512);
    restored.setStateInformation (state.getData(), (int) state.getSize());
    CHECK (restored.getGuitarReference() == "User/" + s.file.getFileName());
    CHECK_NEAR (restored.getCurrentGuitar().get (GuitarSlot::pickupBridge)->number ("dc_resistance_k", 0.0), 13.37, 1.0e-9);
}

LUTHIER_TEST (WorkshopPresets, anUneditedGuitarSavesByReferenceOnly)
{
    Saver s;
    s.save();
    CHECK (s.file.existsAsFile());

    const auto text = s.file.loadFileAsString();
    CHECK (! text.contains ("\"embedded\""));
    CHECK_MSG (text.removeCharacters ("\r") == juce::JSON::toString (s.processor.getCurrentGuitar().toVar(), false).removeCharacters ("\r"),
               "an unedited guitar is written differently");
}

LUTHIER_TEST (WorkshopPresets, aSavedGuitarFollowsTheUserPartItNames)
{
    // guitar-workshop.md 6: "editing a part updates every guitar that uses it",
    // with or without the parts beside the guitar.
    for (bool bundle : { false, true })
    {
        Saver s;
        s.fitUserPickup (11.11);
        CHECK (s.userPart != nullptr);

        if (s.userPart == nullptr)
            return;

        s.save (bundle);
        CHECK (! s.file.loadFileAsString().contains ("\"embedded\""));

        auto updated = std::make_shared<Part> (*s.userPart);
        updated->fields = juce::JSON::parse (juce::JSON::toString (s.userPart->fields));
        updated->fields.getDynamicObject()->setProperty ("dc_resistance_k", 12.12);
        CHECK (updated->save (s.userPart->file));

        PartLibrary here;
        here.refresh();
        WorkshopGuitar guitar;
        PartLibrary::LoadReport report;
        CHECK (here.loadGuitar (s.file, guitar, report));
        CHECK_NEAR (guitar.get (GuitarSlot::pickupBridge)->number ("dc_resistance_k", 0.0), 12.12, 1.0e-9);
    }
}

LUTHIER_TEST (WorkshopPresets, aBundledGuitarLoadsWithNoUserParts)
{
    Saver s;
    s.fitUserPickup (11.11);
    s.save (true);
    CHECK (s.file.existsAsFile());
    CHECK (s.bundledPickup().existsAsFile());

    OtherMachine other;
    CHECK_NEAR (other.bridgeResistance (s.file), 11.11, 1.0e-9);
    CHECK_MSG (other.report.missing.isEmpty(), other.report.missing.joinIntoString ("; "));
    CHECK (other.fitted != nullptr && other.fitted->name == s.partName && ! other.fitted->isFactory);

    // A part in that folder that cannot be read is a fallback and a report.
    CHECK (s.bundledPickup().replaceWithText ("{ not a part"));
    other.bridgeResistance (s.file);
    CHECK (other.fitted != nullptr && other.fitted->isFactory);
    CHECK_MSG (other.report.missing.joinIntoString (";").contains (s.partName), other.report.missing.joinIntoString ("; "));

    // Nor is a file of another type taken for a pickup.
    CHECK (s.processor.getCurrentGuitar().get (GuitarSlot::neck)->save (s.bundledPickup()));
    other.bridgeResistance (s.file);
    CHECK (other.fitted != nullptr && other.fitted->type == PartType::pickup);
}

// One user pickup in two places, and one of the two edited but not saved: both
// go by the same name, and the folder has room for one.
LUTHIER_TEST (WorkshopPresets, anEditedTwinDoesNotTakeTheBundledPartsPlace)
{
    for (auto edited : { GuitarSlot::pickupBridge, GuitarSlot::pickupNeck })
    {
        Saver s;
        s.fitUserPickup (11.11);
        CHECK (s.processor.getBench().fit (GuitarSlot::pickupNeck, s.userPart));
        CHECK (s.processor.getBench().editField (edited, "dc_resistance_k", 7.77));
        s.save (true);

        OtherMachine other;
        const double bridge = other.bridgeResistance (s.file);
        WorkshopGuitar guitar;
        PartLibrary::LoadReport report;
        CHECK (other.library.loadGuitar (s.file, guitar, report));
        const double neck = guitar.get (GuitarSlot::pickupNeck)->number ("dc_resistance_k", -1.0);

        CHECK_NEAR (bridge, edited == GuitarSlot::pickupBridge ? 7.77 : 11.11, 1.0e-9);
        CHECK_NEAR (neck, edited == GuitarSlot::pickupNeck ? 7.77 : 11.11, 1.0e-9);
    }
}

LUTHIER_TEST (WorkshopPresets, aBundleThatCannotBeWrittenSaysSo)
{
    Saver s;
    s.processor.takeGuitarNotices();

    // A file sits where the parts folder has to go.
    PartLibrary::getUserGuitarsFolder().createDirectory();
    CHECK (s.bundleFolder().replaceWithText ("in the way"));

    s.save (true);
    CHECK_MSG (s.file.existsAsFile(), "the guitar itself saved, and is reported so");

    const auto notices = s.processor.takeGuitarNotices().joinIntoString ("; ");
    CHECK_MSG (notices.contains (s.name + " parts"), "notices: " + notices);
}
