/*  Saving parts and guitars never risks the file being replaced
    (file-formats.md 13 and 16, error-recovery.md 0.3). */

#include "TestFramework.h"

#include "../PluginProcessor.h"
#include "../Presets/PresetManager.h"
#include "../Support/AtomicFile.h"
#include "../UI/Search/SearchProviders.h"

#include <thread>

using namespace luthier;
using namespace luthier::tests;
using namespace luthier::search;

namespace
{
    struct SaveFolder
    {
        SaveFolder() : dir (juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getNonexistentChildFile ("luthier-save-safety", {})) { dir.createDirectory(); }
        ~SaveFolder() { dir.deleteRecursively(); }

        int files (bool recursive = true) const { return dir.getNumberOfChildFiles (juce::File::findFiles) + (recursive ? inFolders() : 0); }
        int inFolders() const
        {
            int n = 0;
            for (const auto& d : dir.findChildFiles (juce::File::findDirectories, false))
                n += d.findChildFiles (juce::File::findFiles, true).size();
            return n;
        }

        juce::File dir;
    };

    Part somePart (double mass)
    {
        Part part;
        part.name = "Test Bridge";
        part.type = PartType::bridge;
        part.fields = juce::JSON::parse ("{\"mass_g\": " + juce::String (mass) + "}");
        return part;
    }

    WorkshopGuitar someGuitar (const juce::String& body)
    {
        WorkshopGuitar guitar;
        guitar.name = "Test Guitar";
        guitar.bodyStyle = body;
        return guitar;
    }

    const PartLibrary& noParts()
    {
        static const PartLibrary library;
        return library;
    }

    juce::File todaysBackup (const juce::File& saved)
    {
        return saved.getSiblingFile ("Backup").getChildFile (juce::Time::getCurrentTime().formatted ("%Y-%m-%d"))
                    .getChildFile (saved.getFileName() + AtomicFile::kBackupExtension);
    }
}

//==============================================================================
LUTHIER_TEST (Workshop, aSaveNeverLeavesAMomentWithoutTheFile)
{
    // A crash can land anywhere, so another process watching the file must
    // always find one: the replacement is a single step.
    SaveFolder folder;
    const auto partFile = folder.dir.getChildFile ("Watched.luthierpart");
    const auto guitarFile = folder.dir.getChildFile ("Watched.luthierguitar");
    CHECK (somePart (100.0).save (partFile));
    CHECK (someGuitar ("first").save (guitarFile, noParts()));

    std::atomic<bool> done { false };
    std::atomic<int> partGone { 0 }, guitarGone { 0 };

    std::thread watcher ([&]
    {
        while (! done.load())
        {
            if (! partFile.exists())    ++partGone;
            if (! guitarFile.exists())  ++guitarGone;
        }
    });

    bool saved = true;

    for (int i = 0; i < 400; ++i)
    {
        saved = somePart (100.0 + i).save (partFile) && saved;

        if (i % 8 == 0)   // each keeps a backup
            saved = someGuitar (juce::String (i)).save (guitarFile, noParts()) && saved;
    }

    done = true;
    watcher.join();

    CHECK (saved);
    CHECK_MSG (partGone.load() == 0, "the part file was missing " + juce::String (partGone.load()) + " times");
    CHECK_MSG (guitarGone.load() == 0, "the guitar file was missing " + juce::String (guitarGone.load()) + " times");
}

LUTHIER_TEST (Workshop, aFailedReplaceLeavesTheOldPartAndGuitar)
{
    SaveFolder folder;
    const auto partFile = folder.dir.getChildFile ("Kept.luthierpart");
    const auto guitarFile = folder.dir.getChildFile ("Kept.luthierguitar");
    CHECK (somePart (100.0).save (partFile));
    CHECK (someGuitar ("old").save (guitarFile, noParts()));

    const auto oldPart = partFile.loadFileAsString(), oldGuitar = guitarFile.loadFileAsString();

    for (int stage : { 1, 2 })
    {
        AtomicFile::failNextReplaceForTesting = stage;
        CHECK_MSG (! somePart (200.0).save (partFile), "a failed part save (stage " + juce::String (stage) + ") reported success");
        AtomicFile::failNextReplaceForTesting = stage;
        CHECK_MSG (! someGuitar ("new").save (guitarFile, noParts()), "a failed guitar save (stage " + juce::String (stage) + ") reported success");
        AtomicFile::failNextReplaceForTesting = 0;

        CHECK_MSG (partFile.loadFileAsString() == oldPart, "the old part is gone");
        CHECK_MSG (guitarFile.loadFileAsString() == oldGuitar, "the old guitar is gone");
        CHECK_MSG (folder.files (false) == 2, "a failed save left a file behind");
    }

    // A write that never finished replaced nothing, so it keeps no backup either.
    AtomicFile::failNextReplaceForTesting = 1;
    const int before = folder.files();
    CHECK (! someGuitar ("new").save (guitarFile, noParts()));
    AtomicFile::failNextReplaceForTesting = 0;
    CHECK (folder.files() == before);

    CHECK (somePart (200.0).save (partFile));
    CHECK (partFile.loadFileAsString() != oldPart);
}

LUTHIER_TEST (Workshop, aSaveUsesItsOwnTemporaryFile)
{
    // Two instances saving the same guitar must not write into one temporary.
    SaveFolder folder;
    const auto file = folder.dir.getChildFile ("Shared.luthierpart");
    const auto othersTemp = folder.dir.getChildFile ("Shared.luthierpart.tmp");
    CHECK (othersTemp.replaceWithText ("another instance is writing this"));

    CHECK (somePart (100.0).save (file));
    CHECK_MSG (othersTemp.loadFileAsString() == "another instance is writing this", "the save took another writer's temporary");
}

//==============================================================================
LUTHIER_TEST (WorkshopPresets, savingAGuitarBacksUpThePrevious)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 512);

    const juce::String name = "Luthier Backup Guitar " + juce::String (juce::Random::getSystemRandom().nextInt (1000000));
    const auto file = processor.saveGuitarAs (name);
    CHECK (file.existsAsFile());
    CHECK_MSG (! todaysBackup (file).exists(), "a first save has nothing to back up");

    const auto first = file.loadFileAsString();
    const auto expired = file.getSiblingFile ("Backup").getChildFile ("2001-02-03");
    CHECK (expired.createDirectory().wasOk());

    auto guitar = processor.getCurrentGuitar();
    guitar.setup.actionTrebleMm = 3.21;
    processor.applyEditedGuitar (guitar);
    CHECK (processor.saveGuitarAs (name) == file);
    CHECK (file.loadFileAsString() != first);

    CHECK_MSG (todaysBackup (file).loadFileAsString() == first, "the replaced guitar was not kept");
    CHECK_MSG (! expired.exists(), "backups past the 30 days were kept");

    // Two saves in a day keep two versions.
    const auto second = file.loadFileAsString();
    guitar.setup.actionTrebleMm = 2.22;
    processor.applyEditedGuitar (guitar);
    CHECK (processor.saveGuitarAs (name) == file);
    CHECK (todaysBackup (file).loadFileAsString() == first);

    juce::StringArray kept;
    for (const auto& f : todaysBackup (file).getParentDirectory().findChildFiles (juce::File::findFiles, false, name + "*"))
        kept.add (f.loadFileAsString());
    CHECK_MSG (kept.size() == 2 && kept.contains (second), juce::String (kept.size()) + " backups kept");

    for (const auto& f : todaysBackup (file).getParentDirectory().findChildFiles (juce::File::findFiles, false, name + "*"))
        f.deleteFile();
    file.deleteFile();
}

LUTHIER_TEST (Workshop, backupsAreNotListedAsGuitars)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 512);

    const juce::String name = "Luthier Listed Guitar " + juce::String (juce::Random::getSystemRandom().nextInt (1000000));
    const auto file = processor.saveGuitarAs (name);
    CHECK (processor.saveGuitarAs (name) == file);
    CHECK (todaysBackup (file).existsAsFile());

    int listed = 0;
    for (const auto& f : processor.getPartLibrary().getGuitarFiles())
        if (f.getFileName().contains (name))
            ++listed;
    CHECK_MSG (listed == 1, "the library lists the guitar " + juce::String (listed) + " times");

    GuitarProvider provider (processor, nullptr);
    std::vector<SearchItem> items;
    provider.collect (items);

    int found = 0;
    for (const auto& item : items)
        if (item.id.contains (name))
            ++found;
    CHECK_MSG (found == 1, "search finds the guitar " + juce::String (found) + " times");

    todaysBackup (file).deleteFile();
    file.deleteFile();
}
