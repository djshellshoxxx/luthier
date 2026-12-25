#pragma once

/*  The preset folders the user added in Options > File locations, kept in the
    UI preferences so that every instance and every session scans them.

    A folder that is not there is skipped but stays in the list: it may be on a
    drive that is not plugged in today. The built-in folders are never listed.

    Message thread.
*/

#include <juce_core/juce_core.h>

namespace luthier
{

class PresetManager;

namespace SavedPresetFolders
{
    juce::StringArray get();

    void add (const juce::File& folder);
    void remove (const juce::File& folder);

    /** Adds every saved folder that is there to what `manager` scans. */
    void restore (PresetManager& manager);
}

} // namespace luthier
