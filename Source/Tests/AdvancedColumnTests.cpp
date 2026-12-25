#include "TestFramework.h"
#include "../UI/AdvancedColumn.h"
#include "../UI/Widgets.h"
#include "../UI/Search/LiveControls.h"

using namespace luthier;
using namespace luthier::tests;

LUTHIER_TEST (AdvancedColumn, disclosurePreservesLayoutSearchAndKeyboardReachability)
{
    AdvancedSectionState state;
    juce::TextButton leading ("Workshop"), bodyControl ("Mode"), roomControl ("Mix");
    AdvancedColumn column ("Instrument", state);
    column.addControl (&leading, 24);
    column.addSection (AdvancedSection::body, "Body");
    column.addControl (&bodyControl, 52);
    column.addGap (8);
    column.addSection (AdvancedSection::room, "Room");
    column.addControl (&roomControl, 36);
    const int height = column.layout (240);
    column.addToDesktop (0);
    column.setVisible (true);

    juce::Component* header = nullptr;
    for (auto* child : column.getChildren())
        if (child->getName() == "Body") header = child;
    CHECK (header != nullptr);
    if (header == nullptr)
        return;

    CHECK (header->getWantsKeyboardFocus());
    auto* handler = header->getAccessibilityHandler();
    CHECK (handler != nullptr);
    if (handler == nullptr)
        return;
    CHECK (handler->getRole() == juce::AccessibilityRole::button);
    CHECK (handler->getTitle() == "Body section");
    CHECK (handler->getCurrentState().isExpandable());
    CHECK (handler->getCurrentState().isExpanded());
    CHECK (leading.isShowing() && bodyControl.isShowing() && roomControl.isShowing());
    const int roomY = column.revealSection ("room");

    bodyControl.grabKeyboardFocus();
    const bool peerGrantedFocus = bodyControl.hasKeyboardFocus (false);
    CHECK (handler->getActions().invoke (juce::AccessibilityActionType::press));
    CHECK (state.isCollapsed (AdvancedSection::body) && ! state.isCollapsed (AdvancedSection::room));
    CHECK (handler->getCurrentState().isCollapsed());
    CHECK (leading.isShowing() && ! bodyControl.isShowing() && roomControl.isShowing());
    CHECK (header->isShowing());
    if (peerGrantedFocus)
        CHECK (header->hasKeyboardFocus (false));
    const int removed = height - column.getHeight();
    CHECK (removed == 52 + 8 + 2 * 4);
    CHECK (column.revealSection ("Room") == roomY - removed);
    CHECK (column.getSectionContaining (&bodyControl) == "Body");
    CHECK (column.getSectionContaining (&leading).isEmpty());

    CHECK (header->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
    CHECK (bodyControl.isShowing() && column.getHeight() == height);
    CHECK (header->keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    CHECK (! bodyControl.isShowing());

    // The parameter navigator opens tagged ancestors, including a folded body.
    bool opened = false;
    for (const auto& step : search::SearchAnchors::chain (bodyControl))
        opened |= search::SearchAnchors::open (*step.component);
    CHECK (opened && bodyControl.isShowing());
    CHECK (header->keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    CHECK (column.revealSection ("body") == header->getY());
    CHECK (bodyControl.isShowing() && ! state.isCollapsed (AdvancedSection::body));
    CHECK (column.revealSection ("unknown") == -1);
}

LUTHIER_TEST (AdvancedColumn, microphoneRenamingPreservesFoldAndUpdatesHelp)
{
    AdvancedSectionState state;
    state.setCollapsed (AdvancedSection::microphones, true);
    juce::TextButton mic;
    AdvancedColumn column ("Amplification", state);
    column.addSection (AdvancedSection::microphones, "Cabinet");
    column.addControl (&mic, 60);
    column.layout (224);
    const int foldedHeight = column.getHeight();
    column.renameSection ("Cabinet", "Microphones");
    CHECK (state.isCollapsed (AdvancedSection::microphones));
    CHECK (column.getSections() == juce::StringArray { "Microphones" });
    CHECK (column.getSectionContaining (&mic) == "Microphones");
    CHECK (column.getHeight() == foldedHeight);
    std::vector<PanelHelpButton*> help;
    column.appendHelpButtons (help);
    CHECK (help.size() == 1 && help.front()->getTopic() == "Microphones");
    CHECK (column.revealSection ("Cabinet") == -1);
    CHECK (column.revealSection ("Microphones") >= 0);
    CHECK (column.getHeight() > foldedHeight && ! state.isCollapsed (AdvancedSection::microphones));
}

LUTHIER_TEST (AdvancedColumn, malformedAndLegacyStateExpandAndFutureBitsSurvive)
{
    AdvancedSectionState state;
    for (const auto& value : { juce::var ("4"), juce::var (-1), juce::var (3.5), juce::var (true),
                               juce::var ((juce::int64) 1 << 34), juce::var (juce::Array<juce::var> { 3 }),
                               juce::var (new juce::DynamicObject()), juce::var() })
    {
        state.setCollapsed (AdvancedSection::body, true);
        state.restore (value);
        CHECK (state.getMask() == 0);
    }
    constexpr int futureSection = 1 << 29;
    state.restore (futureSection);
    state.setCollapsed (AdvancedSection::room, true);
    CHECK (state.isCollapsed (AdvancedSection::room));
    state.setCollapsed (AdvancedSection::room, false);
    CHECK (state.getMask() == futureSection);
}

LUTHIER_TEST (AdvancedColumn, savedFoldSetRoundTripsThroughPresetJson)
{
    AdvancedSectionState state;
    juce::DynamicObject::Ptr preset (new juce::DynamicObject());
    preset->setProperty ("name", "Bent steel");
    state.setCollapsed (AdvancedSection::bridge, true);
    state.setCollapsed (AdvancedSection::microphones, true);
    state.writeToPreset (*preset);
    const auto saved = juce::JSON::parse (juce::JSON::toString (juce::var (preset.get())));
    AdvancedSectionState restored;
    restored.restore (saved.getProperty (AdvancedSectionState::property, {}));
    CHECK (restored.getMask() == state.getMask());
    CHECK (restored.isCollapsed (AdvancedSection::bridge));
    CHECK (restored.isCollapsed (AdvancedSection::microphones));
    restored.setCollapsed (AdvancedSection::bridge, false);
    restored.setCollapsed (AdvancedSection::microphones, false);
    restored.writeToPreset (*preset);
    CHECK (! preset->hasProperty (AdvancedSectionState::property));
    CHECK (preset->getProperty ("name").toString() == "Bent steel");
}

LUTHIER_TEST (AdvancedColumn, modifierWheelStepsAChoiceAndPlainWheelScrollsOnce)
{
    AdvancedSectionState state;
    ColumnParameterChoice choice;
    AdvancedColumn column ("Instrument", state);
    juce::Viewport viewport;
    viewport.setSize (220, 120);
    column.addSection (AdvancedSection::temperament, "Temperament");
    column.addControl (&choice, 36);
    column.addGap (320);
    column.layout (200);
    viewport.setViewedComponent (&column, false);
    choice.addItemList ({ "Equal", "Just", "Custom" }, 1);
    choice.setSelectedId (1, juce::dontSendNotification);
    juce::Label* label = nullptr;
    for (auto* child : choice.getChildren())
        if (auto* text = dynamic_cast<juce::Label*> (child))
            label = text;
    CHECK (label != nullptr);
    if (label == nullptr)
        return;

    const auto wheel = [&] (juce::Component& hit, juce::ModifierKeys mods)
    {
        const auto p = hit.getLocalBounds().getCentre().toFloat();
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), p, mods,
                                  1.0f, 0, 0, 0, 0, &hit, &hit, now, p, now, 0, false);
        juce::MouseWheelDetails details {};
        details.deltaY = -0.25f;
        hit.mouseWheelMove (e, details);
        if (&hit == label)
            choice.mouseWheelMove (e, details); // the second, listener copy from JUCE
    };
    wheel (choice, {});
    const int distance = viewport.getViewPositionY();
    CHECK (distance > 0 && choice.getSelectedId() == 1);
    viewport.setViewPosition (0, 0);
    wheel (*label, {});
    CHECK (viewport.getViewPositionY() == distance && choice.getSelectedId() == 1);
    wheel (*label, juce::ModifierKeys::ctrlModifier);
    CHECK (viewport.getViewPositionY() == distance && choice.getSelectedId() == 2);
    wheel (choice, juce::ModifierKeys::commandModifier);
    CHECK (viewport.getViewPositionY() == distance && choice.getSelectedId() == 3);

    // The same widget in another view keeps JUCE's normal disabled wheel.
    juce::Component other;
    other.addAndMakeVisible (choice);
    choice.setSelectedId (1, juce::dontSendNotification);
    wheel (choice, juce::ModifierKeys::ctrlModifier);
    CHECK (choice.getSelectedId() == 1);
}
