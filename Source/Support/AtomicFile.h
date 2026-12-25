#pragma once

/*  One text file replaced safely (file-formats.md 13): written to a temporary
    beside it, flushed to the disk, then renamed over it in one step. Whatever
    goes wrong, the target is either the old file or the new one, never neither
    and never half of one.

    Message thread or a worker; never the audio thread.
*/

#include <juce_core/juce_core.h>
#include <atomic>

namespace luthier::AtomicFile
{

enum class Backup
{
    none,
    keep    ///< the version replaced goes to Backup/<yyyy-mm-dd>/ beside it (13, step 4)
};

/** Added to a backup's name, so that a folder scan for the file's own extension skips it. */
inline constexpr const char* kBackupExtension = ".bak";

/** Replaces `target`, creating its folder if need be. False leaves it as it was. */
bool replaceWithText (const juce::File& target, const juce::String& text, Backup backup = Backup::none);

/** For tests: the next replacement fails at 1 = the write, 2 = the rename. Taken once. */
extern std::atomic<int> failNextReplaceForTesting;

} // namespace luthier::AtomicFile
