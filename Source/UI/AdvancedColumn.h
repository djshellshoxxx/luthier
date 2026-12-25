#pragma once

#include "../Presets/AdvancedSectionState.h"
#include "PanelHelpButton.h"

namespace luthier
{
/** One scrollable Advanced column. Folding a section hides its entire control
    subtree while keeping its disclosure, contextual Help and search route live. */
class AdvancedColumn : public juce::Component
{
public:
    AdvancedColumn (const juce::String& title, AdvancedSectionState&);
    ~AdvancedColumn() override;

    void addSection (AdvancedSection id, const juce::String& heading);
    void addControl (juce::Component*, int height);
    void addGap (int height);
    int layout (int width);

    juce::StringArray getSections() const;
    juce::String getSectionContaining (const juce::Component*) const;
    int revealSection (const juce::String& heading);
    void renameSection (const juce::String& from, const juce::String& to);
    void appendHelpButtons (std::vector<PanelHelpButton*>&) const;

    std::function<void (const juce::String&)> onHelp;
    std::function<void()> onLayoutEdit;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    struct Group;
    void setCollapsed (Group&, bool collapsed);
    void showMenu (Group&);

    AdvancedSectionState& state;
    juce::OwnedArray<Group> groups;
};
} // namespace luthier
