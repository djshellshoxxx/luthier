#include "SavedPresetFolders.h"
#include "PresetManager.h"
#include "../UI/UiPreferences.h"

namespace luthier::SavedPresetFolders
{

namespace
{
    constexpr const char* kKey = "presets.extraFolders";

    void set (const juce::StringArray& paths)
    {
        juce::Array<juce::var> list;

        for (const auto& path : paths)
            list.add (path);

        auto& preferences = UiPreferences::get();
        preferences.setString (kKey, juce::JSON::toString (juce::var (list), true));
        preferences.save();
    }
}

juce::StringArray get()
{
    juce::StringArray paths;
    const auto saved = juce::JSON::parse (UiPreferences::get().getString (kKey, {}));

    if (const auto* list = saved.getArray())
        for (const auto& item : *list)
            if (juce::File::isAbsolutePath (item.toString()))   // the file can be edited by hand
                paths.addIfNotAlreadyThere (item.toString());

    return paths;
}

void add (const juce::File& folder)
{
    if (folder == PresetManager::getFactoryPresetFolder() || folder == PresetManager::getUserPresetFolder())
        return;

    auto paths = get();

    if (paths.addIfNotAlreadyThere (folder.getFullPathName()))
        set (paths);
}

void remove (const juce::File& folder)
{
    auto paths = get();
    const int before = paths.size();
    paths.removeString (folder.getFullPathName());

    if (paths.size() != before)
        set (paths);
}

void restore (PresetManager& manager)
{
    for (const auto& path : get())
        manager.addSearchFolder (juce::File (path));
}

} // namespace luthier::SavedPresetFolders
