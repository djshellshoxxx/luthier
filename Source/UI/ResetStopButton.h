#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace luthier
{

/** Header entry for the undoable global reset. Dismissal leaves playback running. */
class ResetStopButton final : public juce::TextButton
{
public:
    ResetStopButton() : juce::TextButton ("Reset & Stop...")
    {
        setTitle ("Reset settings and stop playback");
        setTooltip ("Stop playback and return settings to their defaults. Asks first and can be undone.");
    }

    std::function<void()> onConfirmed;

private:
    void clicked() override
    {
        juce::PopupMenu menu;
        menu.addItem (1, "Cancel");
        menu.addItem (2, "Reset settings and stop playback");
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withInitiallySelectedItem (1),
                            [safe = juce::Component::SafePointer<ResetStopButton> (this)] (int choice)
        {
            if (choice == 2 && safe != nullptr && safe->onConfirmed)
                safe->onConfirmed();
        });
    }
};

}
