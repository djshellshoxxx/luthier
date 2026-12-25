/*  The capo and the slide travel like the guitar's own parts: whole when they
    are the user's, and never swapped for another without saying so
    (guitar-workshop.md 4.1 and 8, file-formats.md 14.6). */

#include "TestFramework.h"

#include "../PluginProcessor.h"
#include "../Support/ErrorLog.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    std::shared_ptr<Part> userCapo()
    {
        auto part = std::make_shared<Part>();
        part->name = "My Two-String Capo 9431";
        part->type = PartType::capo;
        part->fields = juce::JSON::parse (R"({"type": "partial", "string_mask": [false, false, true, true, false, false], "pressure": 0.6})");
        return part;
    }

    std::shared_ptr<Part> userSlide()
    {
        auto part = std::make_shared<Part>();
        part->name = "My Brass Bar 9431";
        part->type = PartType::slide;
        part->fields = juce::JSON::parse (R"({"material": "brass", "mass_g": 187.0, "length_mm": 66.0, "diameter_mm": 23.0})");
        return part;
    }

    juce::uint32 clampedStrings (LuthierAudioProcessor& p) { return p.getEngine().getTuningEngine().getCapoStringMask(); }

    juce::var presetWith (const PartPtr& capo, const PartPtr& slide)
    {
        LuthierAudioProcessor source;
        source.prepareToPlay (48000.0, 512);
        source.setCapoPart (capo);
        source.setSlidePart (slide);
        return juce::JSON::parse (juce::JSON::toString (source.getPresetManager().toVar ("Accessories")));
    }

    /** As a preset older than the embedded parts names them. */
    juce::var byNameOnly (juce::var preset)
    {
        auto* block = preset.getProperty ("guitar", {}).getDynamicObject();
        block->removeProperty ("capoPart");
        block->removeProperty ("slidePart");
        return preset;
    }

    int countOf (const juce::String& text, const juce::String& what)
    {
        int n = 0;
        for (int at = text.indexOf (what); at >= 0; at = text.indexOf (at + 1, what))
            ++n;
        return n;
    }

    struct ScratchLog
    {
        ScratchLog() : dir (juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("luthier-accessory-log", {}))
        {
            dir.createDirectory();
            ErrorLog::setFolderForTesting (dir);
        }

        ~ScratchLog() { ErrorLog::setFolderForTesting ({}); dir.deleteRecursively(); }
        juce::String text() const { return ErrorLog::getLogFile().loadFileAsString(); }
        juce::File dir;
    };
}

//==============================================================================
LUTHIER_TEST (WorkshopCapo, aUserPartialCapoTravelsToAMachineWithoutIt)
{
    const auto preset = presetWith (userCapo(), nullptr);

    LuthierAudioProcessor p;
    p.prepareToPlay (48000.0, 512);
    p.takeGuitarNotices();
    CHECK (p.getPresetManager().fromVar (preset));

    CHECK_MSG (clampedStrings (p) == 0b1100u, "the capo clamps strings " + juce::String::toHexString ((int) clampedStrings (p)));
    CHECK (p.getCapoPart() != nullptr && p.getCapoPart()->name == "My Two-String Capo 9431" && ! p.getCapoPart()->isFactory);
    CHECK_MSG (! p.takeGuitarNotices().joinIntoString (";").contains ("Capo"), "a capo that arrived was called missing");
}

LUTHIER_TEST (WorkshopCapo, aUserSlideTravelsToAMachineWithoutIt)
{
    const auto preset = presetWith (userCapo(), userSlide());

    LuthierAudioProcessor p;
    p.prepareToPlay (48000.0, 512);
    CHECK (p.getPresetManager().fromVar (preset));

    const auto& bar = p.getEngine().getSlideEngine().getBar();
    CHECK (p.getSlidePart() != nullptr && p.getSlidePart()->name == "My Brass Bar 9431");
    CHECK (bar.material == SlideMaterial::brass);
    CHECK_NEAR (bar.massGrams, 187.0, 1.0e-9);
}

LUTHIER_TEST (WorkshopCapo, aMissingCapoOrSlideSaysSo)
{
    const auto preset = byNameOnly (presetWith (userCapo(), userSlide()));
    ScratchLog log;

    LuthierAudioProcessor p;
    p.prepareToPlay (48000.0, 512);
    p.takeGuitarNotices();
    CHECK (p.getPresetManager().fromVar (preset));

    const auto notices = p.takeGuitarNotices().joinIntoString ("; ");
    CHECK_MSG (notices.contains ("Capo My Two-String Capo 9431 not found, using factory default."), "notices: " + notices);
    CHECK_MSG (notices.contains ("Slide My Brass Bar 9431 not found, using factory default."), "notices: " + notices);
    CHECK (countOf (log.text(), "PART_MISSING") == 2);
    CHECK (p.getCapoPart() == p.getPartLibrary().getDefault (PartType::capo));
}

LUTHIER_TEST (WorkshopCapo, anUndoKeepsTheUsersCapoAndReportsNothing)
{
    LuthierAudioProcessor p;
    p.prepareToPlay (48000.0, 512);
    p.setCapoPart (userCapo());
    p.pushUndoState ("Something");
    p.takeGuitarNotices();
    p.undo();
    CHECK_MSG (clampedStrings (p) == 0b1100u, "an undo changed the capo");

    // Saved by name only, and not installed here: the load says so, an undo
    // passing over the same state again does not.
    auto uninstalled = userCapo();
    uninstalled->isFactory = true;
    p.setCapoPart (uninstalled);
    p.pushUndoState ("Something else");
    p.takeGuitarNotices();
    p.undo();
    const auto notices = p.takeGuitarNotices();
    CHECK_MSG (notices.isEmpty(), "an undo raised: " + notices.joinIntoString ("; "));
}

LUTHIER_TEST (WorkshopCapo, factoryAccessoriesAreStillSavedByName)
{
    LuthierAudioProcessor p;
    p.prepareToPlay (48000.0, 512);
    const auto partial = p.getPartLibrary().find (PartType::capo, "Partial 3-String Capo");
    p.setCapoPart (partial);
    p.setSlidePart (p.getPartLibrary().getDefault (PartType::slide));

    const auto block = p.getGuitarBlock();
    CHECK (block.getProperty ("capo", {}).toString() == "Partial 3-String Capo");
    CHECK (! block.hasProperty ("capoPart") && ! block.hasProperty ("slidePart"));

    // A block of the wrong shape falls back to the name.
    auto preset = juce::JSON::parse (juce::JSON::toString (p.getPresetManager().toVar ("Odd")));
    auto* guitar = preset.getProperty ("guitar", {}).getDynamicObject();
    guitar->setProperty ("capoPart", userSlide()->toVar());
    guitar->setProperty ("slidePart", "not a part");

    LuthierAudioProcessor q;
    q.prepareToPlay (48000.0, 512);
    CHECK (q.getPresetManager().fromVar (preset));
    CHECK (q.getCapoPart() == partial || q.getCapoPart()->name == partial->name);
    CHECK (q.getCapoPart()->type == PartType::capo && clampedStrings (q) == 0b11100u);
}
