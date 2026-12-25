#include "AtomicFile.h"

namespace luthier::AtomicFile
{

std::atomic<int> failNextReplaceForTesting { 0 };

namespace
{
    void keepBackupOf (const juce::File& target)
    {
        if (! target.existsAsFile())
            return;

        // Dated folders called "Backup" are what PresetManager's sweep prunes.
        const auto folder = target.getSiblingFile ("Backup")
                                  .getChildFile (juce::Time::getCurrentTime().formatted ("%Y-%m-%d"));

        if (! folder.createDirectory().wasOk())
            return;

        auto destination = folder.getChildFile (target.getFileName() + kBackupExtension);

        // Several saves in a day keep several versions, not one.
        for (int i = 2; destination.exists() && i < 1000; ++i)
            destination = folder.getChildFile (target.getFileNameWithoutExtension() + "-" + juce::String (i)
                                                 + target.getFileExtension() + kBackupExtension);

        target.copyFileTo (destination);
    }
}

bool replaceWithText (const juce::File& target, const juce::String& text, Backup backup)
{
    const int injected = failNextReplaceForTesting.exchange (0);

    if (! target.getParentDirectory().createDirectory().wasOk())
        return false;

    // Its own name for each save, because two instances may be saving at once;
    // not the target's extension, so a crash leaves nothing a scan would load.
    // The destructor removes it on every way out.
    const juce::TemporaryFile temp (target, target.getSiblingFile (target.getFileName() + "."
                                                                     + juce::Uuid().toString().substring (0, 8) + ".tmp"));

    juce::int64 written = 0;

    {
        juce::FileOutputStream out (temp.getFile());

        if (injected == 1 || ! out.openedOk())
            return false;

        // CRLF, as File::replaceWithText writes and these files have always been.
        out.writeText (text, false, false, "\r\n");

        // JUCE's flush reaches the disk: fsync, or FlushFileBuffers on Windows.
        out.flush();

        if (out.getStatus().failed())
            return false;

        written = out.getPosition();
    }

    // A disk that fills up part way is not reported by the last flush.
    if (temp.getFile().getSize() != written)
        return false;

    // Only now that the new version is safe: a save that cannot be written
    // leaves no backup of a file it never replaced.
    if (backup == Backup::keep)
        keepBackupOf (target);

    return injected != 2 && temp.overwriteTargetFileWithTemporary();
}

} // namespace luthier::AtomicFile
