/*  What the user set must be there after a restart: swapped shortcuts, added
    preset folders, favourites whose file was damaged. And a tuning file with a
    number that is not one is refused, not played. */
#include "TestFramework.h"
#include "../PluginProcessor.h"
#include "../Accessibility/Accessibility.h"
#include "../DSP/Techniques/MicrotonalScale.h"
#include "../Presets/PresetLibraryPrefs.h"
#include "../Presets/SavedPresetFolders.h"
#include "../Support/ConfigRecovery.h"
#include "../UI/UiPreferences.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    /** UiPreferences writes through to its config file; this puts it back. */
    struct PreservedPreferences
    {
        PreservedPreferences()
            : file (UiPreferences::getConfigFile()), existed (file.existsAsFile()),
              contents (existed ? file.loadFileAsString() : juce::String()) {}

        ~PreservedPreferences()
        {
            if (existed) file.replaceWithText (contents); else file.deleteFile();
            UiPreferences::get().reset();
            UiPreferences::get().load();
        }

        juce::File file;
        bool existed;
        juce::String contents;
    };

    struct TempFolder
    {
        TempFolder()  { folder.createDirectory(); }
        ~TempFolder() { folder.deleteRecursively(); }
        juce::File folder { juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getChildFile ("luthier-saved-data-" + juce::Uuid().toString()) };
    };
}

LUTHIER_TEST (SavedUserData, twoSwappedShortcutsBothComeBack)
{
    auto& settings = AccessibilitySettings::get();
    settings.resetAllShortcuts();

    std::vector<ShortcutBinding> bound;
    for (const auto& binding : settings.getShortcuts())
        if (binding.key.isValid())
            bound.push_back (binding);

    CHECK (bound.size() >= 2);
    const auto a = bound[0], b = bound[1];

    // By way of a free key, as a user has to do it.
    const juce::KeyPress spare (juce::KeyPress::F24Key, juce::ModifierKeys::ctrlModifier, 0);
    CHECK (settings.rebind (a.id, spare));
    CHECK (settings.rebind (b.id, a.key));
    CHECK (settings.rebind (a.id, b.key));

    const auto saved = juce::JSON::toString (settings.toVar(), false);
    settings.resetAllShortcuts();
    settings.fromVar (juce::JSON::parse (saved));

    CHECK (settings.findShortcut (a.id)->key == b.key);
    CHECK (settings.findShortcut (b.id)->key == a.key);

    settings.resetAllShortcuts();
}

LUTHIER_TEST (SavedUserData, aSavedKeyWinsOverAnUntouchedDefault)
{
    auto& settings = AccessibilitySettings::get();
    settings.resetAllShortcuts();

    std::vector<ShortcutBinding> bound;
    for (const auto& binding : settings.getShortcuts())
        if (binding.key.isValid())
            bound.push_back (binding);

    CHECK (bound.size() >= 2);

    // A file from before the second action had this key.
    auto* shortcuts = new juce::DynamicObject();
    shortcuts->setProperty (bound[0].id, bound[1].key.getTextDescription());
    auto state = settings.toVar();
    state.getDynamicObject()->setProperty ("shortcuts", shortcuts);
    settings.fromVar (state);

    CHECK (settings.findShortcut (bound[0].id)->key == bound[1].key);
    CHECK (! settings.findShortcut (bound[1].id)->key.isValid());
    CHECK (settings.findAction (bound[1].key) == bound[0].id);

    settings.resetAllShortcuts();
}

LUTHIER_TEST (SavedUserData, anAddedPresetFolderIsScannedNextTime)
{
    const PreservedPreferences preserved;
    TempFolder temp;
    const auto gone = temp.folder.getChildFile ("unplugged");

    SavedPresetFolders::add (temp.folder);
    SavedPresetFolders::add (temp.folder);   // once is enough
    SavedPresetFolders::add (gone);

    UiPreferences::get().reset();
    UiPreferences::get().load();
    CHECK (SavedPresetFolders::get().size() == 2);

    LuthierAudioProcessor processor;
    auto& manager = processor.getPresetManager();
    CHECK (manager.getSearchFolders().contains (temp.folder));
    CHECK (! manager.getSearchFolders().contains (gone));

    SavedPresetFolders::remove (temp.folder);
    CHECK (! SavedPresetFolders::get().contains (temp.folder.getFullPathName()));
    CHECK (SavedPresetFolders::get().size() == 1);
}

LUTHIER_TEST (SavedUserData, aDamagedFavouritesFileIsSetAsideNotOverwritten)
{
    TempFolder temp;
    const auto file = temp.folder.getChildFile ("preset-library.json");
    auto& prefs = PresetLibraryPrefs::get();
    const auto setAside = [&] { return temp.folder.getNumberOfChildFiles (juce::File::findFiles, "preset-library.json.corrupted-*"); };

    for (const auto* text : { "{ \"magic\": \"luthier.presetlibrary\", \"favourites\": [ oops",
                              "{ \"magic\": \"something.else\", \"schema\": 1 }" })
    {
        ConfigRecovery::takeRecoveredFiles();
        temp.folder.deleteRecursively();
        temp.folder.createDirectory();
        file.replaceWithText (text);
        prefs.setFile (file);
        prefs.load();
        prefs.setFavourite ("bank/one", true);   // saves
        CHECK_MSG (setAside() == 1, juce::String ("lost: ") + text);
        CHECK (ConfigRecovery::takeRecoveredFiles().contains ("preset-library.json"));
    }

    // A good one survives a reload.
    prefs.setFile (file);
    prefs.load();
    CHECK (prefs.isFavourite ("bank/one"));
    prefs.setFile ({});
}

LUTHIER_TEST (SavedUserData, aScaleWithANumberThatIsNotOneIsRefused)
{
    for (const auto* bad : { "nan.", "inf.", "-inf." })
        for (const bool last : { false, true })
        {
            MicrotonalScale scale;
            juce::String error;
            const juce::String body = last ? "100.0\n" + juce::String (bad) + "\n" : juce::String (bad) + "\n1200.0\n";
            CHECK_MSG (! scale.loadScala ("! x.scl\nx\n 2\n" + body, error), juce::String (bad) + " was accepted");
            CHECK (error.isNotEmpty());
        }
}
