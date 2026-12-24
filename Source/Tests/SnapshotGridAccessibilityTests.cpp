#include "TestFramework.h"
#include "PresetBrowserTestHelpers.h"
#include "../PluginEditor.h"
#include "../UI/LivePanel.h"
#include "../UI/Search/SearchNavigator.h"
#include "../UI/Search/CommandPalette.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
struct ShortcutScope
{
    juce::var saved = AccessibilitySettings::get().toVar();
    ShortcutScope() { AccessibilitySettings::get().resetAllShortcuts(); }
    ~ShortcutScope() { AccessibilitySettings::get().fromVar (saved); }
};

template <typename T>
T* findComponent (juce::Component& root)
{
    if (auto* found = dynamic_cast<T*> (&root)) return found;
    for (auto* child : root.getChildren())
        if (auto* found = findComponent<T> (*child)) return found;
    return nullptr;
}

juce::uint64 pixelDigest (const juce::Image& image)
{
    juce::uint64 result = 0;
    const juce::Image::BitmapData pixels (image, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < pixels.height; ++y)
        for (int x = 0; x < pixels.width; ++x)
            result = result * 31 + pixels.getPixelColour (x, y).getARGB();
    return result;
}
}

LUTHIER_TEST (SnapshotGridAccessibility, arrowsFollowTheResponsiveGridAndClampAtItsEdges)
{
    ShortcutScope shortcuts;
    LuthierAudioProcessor processor;
    SnapshotGrid grid (processor);

    for (const int width : { 163, 245, 287, 320 })
    {
        grid.setSize (width, SnapshotGrid::preferredHeightForWidth (width));
        const int columns = width / SnapshotGrid::kMinPadWidth;
        CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::homeKey)));
        CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::leftKey)));
        CHECK (grid.getSelectedSlot() == 0);
        for (int slot = 1; slot < 128; ++slot)
        {
            CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
            CHECK (grid.getSelectedSlot() == slot);
        }
        CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
        CHECK (grid.getSelectedSlot() == 127);
        CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
        CHECK (grid.getSelectedSlot() == 127);
        CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::upKey)));
        CHECK (grid.getSelectedSlot() == 127 - columns);

        grid.setSelectedSlot (columns - 1);
        CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::upKey)));
        CHECK (grid.getSelectedSlot() == columns - 1); // Stay in the top row's column.
        CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
        CHECK (grid.getSelectedSlot() == 2 * columns - 1);
        CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::endKey)));
        CHECK (grid.getSelectedSlot() == 127);
    }

    grid.setSize (245, SnapshotGrid::preferredHeightForWidth (245)); // Twelve columns; eight cells in the last row.
    grid.setSelectedSlot (119);
    CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
    CHECK (grid.getSelectedSlot() == 127); // A missing last-row column lands on its final cell.
    grid.setSelectedSlot (120);
    CHECK (grid.keyPressed (juce::KeyPress (juce::KeyPress::downKey)));
    CHECK (grid.getSelectedSlot() == 120); // Already on the final row: do not jump sideways.
    grid.setSelectedSlot (-1);
    CHECK (grid.getSelectedSlot() == 0);
    grid.setSelectedSlot (128);
    CHECK (grid.getSelectedSlot() == 127);

    for (const auto key : { juce::KeyPress ('1'), juce::KeyPress ('p'), juce::KeyPress ('['),
                            juce::KeyPress (juce::KeyPress::returnKey), juce::KeyPress (juce::KeyPress::spaceKey),
                            juce::KeyPress (juce::KeyPress::escapeKey), juce::KeyPress (juce::KeyPress::pageDownKey) })
        CHECK (! grid.keyPressed (key));
    for (const auto modifier : { juce::ModifierKeys::shiftModifier, juce::ModifierKeys::ctrlModifier,
                                juce::ModifierKeys::commandModifier, juce::ModifierKeys::altModifier })
        CHECK (! grid.keyPressed (juce::KeyPress (juce::KeyPress::leftKey, modifier, 0)));
    CHECK (grid.getSelectedSlot() == 127);
    CHECK (AccessibilitySettings::get().rebind ("panic", juce::KeyPress (juce::KeyPress::homeKey)));
    CHECK (! grid.keyPressed (juce::KeyPress (juce::KeyPress::homeKey)));
    CHECK (grid.getSelectedSlot() == 127);
}

LUTHIER_TEST (SnapshotGridAccessibility, everyCellHasASelectionOnlyActionAndLiveSpokenState)
{
    LuthierAudioProcessor processor;
    auto& bank = processor.getSnapshots();
    bank.clear();
    CHECK (bank.capture (0, "Verse"));
    CHECK (bank.capture (5, "Chorus"));
    CHECK (bank.capture (127, "Encore"));
    bank.setCrossfadeMs (0.0);
    CHECK (bank.recall (0));
    auto* gain = processor.getState().getParameter (ParamIDs::masterGain);
    CHECK (gain != nullptr);
    if (gain == nullptr) return;
    gain->setValueNotifyingHost (0.37f); // A recall would now change the live sound.
    const auto before = juce::JSON::toString (bank.toVar());
    const int undoBefore = processor.getNumUndoSteps();

    SnapshotGrid grid (processor);
    grid.setSize (245, SnapshotGrid::preferredHeightForWidth (245));
    juce::Component window;
    window.setSize (grid.getWidth(), grid.getHeight());
    window.addAndMakeVisible (grid);
    window.addToDesktop (juce::ComponentPeer::windowIsTemporary);
    window.setVisible (true);
    auto* group = grid.getAccessibilityHandler();
    CHECK (group != nullptr);
    if (group == nullptr) return;
    CHECK (group->getRole() == juce::AccessibilityRole::group);
    CHECK (group->getChildren().size() == 128);
    CHECK (grid.getNumChildComponents() == 128);
    if (grid.getNumChildComponents() != 128) return;

    int previous = 0;
    for (int slot = 0; slot < 128; ++slot)
    {
        auto* cell = grid.getChildComponent (slot);
        CHECK (cell->getBounds() == SnapshotGrid::boundsForSlot (slot, grid.getWidth(), grid.getHeight()));
        auto* handler = cell->getAccessibilityHandler();
        CHECK (handler != nullptr);
        if (handler == nullptr) return;
        CHECK (handler->getRole() == juce::AccessibilityRole::radioButton);
        CHECK (handler->getCurrentState().isAccessibleOffscreen());
        CHECK (handler->getCurrentState().isSelectable());
        CHECK (handler->getActions().invoke (juce::AccessibilityActionType::press));
        CHECK (grid.getSelectedSlot() == slot);
        CHECK (handler->getCurrentState().isSelected() && handler->getCurrentState().isChecked());
        CHECK (handler->getValueInterface() != nullptr);
        if (handler->getValueInterface() != nullptr)
            CHECK (handler->getValueInterface()->getCurrentValueAsString() == tr ("a11y.snapshot.selected"));
        if (previous != slot)
            CHECK (! grid.getChildComponent (previous)->getAccessibilityHandler()->getCurrentState().isSelected());
        previous = slot;
    }
    auto* last = grid.getChildComponent (127)->getAccessibilityHandler();
    CHECK (last->getActions().invoke (juce::AccessibilityActionType::toggle));
    CHECK (grid.getSelectedSlot() == 127); // A radio action cannot deselect the bank.
    CHECK (grid.getChildComponent (1)->getAccessibilityHandler()->getTitle()
           == tr ("a11y.snapshot.empty", { { "number", "2" } }));
    CHECK (grid.getChildComponent (0)->getAccessibilityHandler()->getTitle()
           == tr ("a11y.snapshot.current", { { "snapshot", tr ("a11y.snapshot.description",
                  { { "number", "1" }, { "name", "Verse" } }) } }));
    CHECK (juce::JSON::toString (bank.toVar()) == before);
    CHECK (bank.getCurrentSnapshot() == 0);
    CHECK_NEAR (gain->getValue(), 0.37f, 0.000001f);
    CHECK (processor.getNumUndoSteps() == undoBefore);

    bank.setLabel (5, "New chorus");
    grid.refresh();
    auto* chorus = grid.getChildComponent (5)->getAccessibilityHandler();
    CHECK (chorus->getTitle() == tr ("a11y.snapshot.description", { { "number", "6" }, { "name", "New chorus" } }));
    CHECK (chorus->getActions().invoke (juce::AccessibilityActionType::focus));
    CHECK (grid.getSelectedSlot() == 5 && bank.getCurrentSnapshot() == 0);
    grid.setEnabled (false);
    CHECK (last->getActions().invoke (juce::AccessibilityActionType::press));
    CHECK (grid.getSelectedSlot() == 5);
}

LUTHIER_TEST (SnapshotGridAccessibility, oneTabStopTracksSelectionAndScrollsIntoView)
{
    ShortcutScope shortcuts;
    LuthierAudioProcessor processor;
    SnapshotGrid grid (processor);
    juce::Viewport viewport;
    juce::TextButton before ("Before"), after ("After");
    juce::Component window;
    window.setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
    window.setSize (280, 150);
    window.addAndMakeVisible (before);
    window.addAndMakeVisible (viewport);
    window.addAndMakeVisible (after);
    before.setBounds (0, 0, 245, 24);
    viewport.setBounds (0, 28, 257, 76);
    viewport.setScrollBarsShown (true, false);
    // juce::Viewport is itself a Tab stop. Take it out so the walk below counts only the bank's.
    viewport.setWantsKeyboardFocus (false);
    after.setBounds (0, 108, 245, 24);
    grid.setSize (245, SnapshotGrid::preferredHeightForWidth (245));
    viewport.setViewedComponent (&grid, false);

    juce::KeyboardFocusTraverser traversal;
    for (const int slot : { 0, 64, 127 })
    {
        grid.setSelectedSlot (slot);
        const auto stops = traversal.getAllComponents (&window);
        CHECK (stops.size() == 3);
        CHECK (traversal.getNextComponent (&before) == grid.getChildComponent (slot));
        CHECK (traversal.getNextComponent (grid.getChildComponent (slot)) == &after);
        CHECK (traversal.getPreviousComponent (&after) == grid.getChildComponent (slot));
    }

    window.addToDesktop (juce::ComponentPeer::windowIsTemporary);
    window.setVisible (true);
    window.toFront (true);
    auto* peer = window.getPeer();
    CHECK (peer != nullptr);
    if (peer == nullptr) return;
    before.grabKeyboardFocus();
    CHECK (before.hasKeyboardFocus (false));
    CHECK (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey)));
    CHECK (grid.getChildComponent (127)->hasKeyboardFocus (false));
    CHECK (viewport.getViewArea().contains (grid.getChildComponent (127)->getBounds()));

    grid.setSize (163, SnapshotGrid::preferredHeightForWidth (163));
    CHECK (viewport.getViewArea().contains (grid.getChildComponent (127)->getBounds()));
    CHECK (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::homeKey)));
    CHECK (grid.getChildComponent (0)->hasKeyboardFocus (false));
    CHECK (viewport.getViewArea().contains (grid.getChildComponent (0)->getBounds()));
    CHECK (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey)));
    CHECK (after.hasKeyboardFocus (false));
    const juce::KeyPress previous (juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier, 0);
    CHECK (peer->handleKeyPress (previous));
    CHECK (grid.getChildComponent (0)->hasKeyboardFocus (false));
    CHECK (peer->handleKeyPress (previous));
    CHECK (before.hasKeyboardFocus (false));
}

LUTHIER_TEST (SnapshotGridAccessibility, keyboardSearchEntersTheRealEditorBankAndTabLeavesIt)
{
    ShortcutScope shortcuts;
    LuthierAudioProcessor processor;
    processor.getUiState().advancedMode = true;
    auto editor = std::make_unique<LuthierAudioProcessorEditor> (processor);
    juce::Component hostWindow;
    hostWindow.setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
    hostWindow.setSize (1200, 720);
    hostWindow.addAndMakeVisible (*editor);
    editor->setBounds (hostWindow.getLocalBounds());
    hostWindow.addToDesktop (juce::ComponentPeer::windowIsTemporary);
    hostWindow.setVisible (true);
    hostWindow.toFront (true);
    editor->grabKeyboardFocus();
    auto* peer = hostWindow.getPeer();
    auto* advanced = findComponent<AdvancedPanel> (*editor);
    CHECK (peer != nullptr && advanced != nullptr && advanced->isVisible());
    if (peer == nullptr || advanced == nullptr || ! advanced->isVisible()) return;

    // Use the existing global keyboard search route, not a mouse click or a
    // test-only grabKeyboardFocus() on a grid cell.
    const auto* search = AccessibilitySettings::get().findShortcut ("search");
    CHECK (search != nullptr);
    if (search == nullptr) return;
    CHECK (peer->handleKeyPress (search->key));
    auto& palette = editor->getSearch().getPalette();
    CHECK (palette.isOpen());
    for (const char character : std::string ("LIVE"))
        CHECK (peer->handleKeyPress (juce::KeyPress ((int) character, {}, character)));
    browser::pumpMessages (20);
    CHECK (palette.getQuery() == "LIVE");
    for (size_t step = 0; step < palette.getRows().size(); ++step)
    {
        if (const auto* row = palette.getSelected(); row != nullptr && row->itemId == "place:tab:LIVE") break;
        CHECK (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::downKey)));
    }
    CHECK (palette.getSelected() != nullptr && palette.getSelected()->itemId == "place:tab:LIVE");
    if (palette.getSelected() == nullptr || palette.getSelected()->itemId != "place:tab:LIVE") return;
    CHECK (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::returnKey)));
    browser::pumpMessages (20);
    CHECK (! palette.isOpen());
    auto* live = findComponent<LivePanel> (*advanced);
    auto* grid = live != nullptr ? findComponent<SnapshotGrid> (*live) : nullptr;
    CHECK (live != nullptr && live->isShowing() && grid != nullptr && grid->hasKeyboardFocus (true));
    if (live == nullptr || grid == nullptr || ! grid->hasKeyboardFocus (true)) return;

    const auto bankBefore = juce::JSON::toString (processor.getSnapshots().toVar());
    CHECK (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::endKey)));
    CHECK (grid->getSelectedSlot() == 127 && grid->getChildComponent (127)->hasKeyboardFocus (false));
    auto* viewport = grid->findParentComponentOfClass<juce::Viewport>();
    CHECK (viewport != nullptr);
    if (viewport != nullptr)
        CHECK (viewport->getViewArea().contains (live->getLocalArea (grid->getChildComponent (127),
                                                                     grid->getChildComponent (127)->getLocalBounds())));
    const auto cell = grid->getChildComponent (127)->getBounds();
    const auto focused = pixelDigest (grid->createComponentSnapshot (cell));
    CHECK (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey)));
    auto* capture = juce::Component::getCurrentlyFocusedComponent();
    CHECK (capture != nullptr && capture->getTitle() == "Capture");
    CHECK (advanced->isVisible()); // The editor's global Tab action was not invoked in the grid.
    CHECK (focused != pixelDigest (grid->createComponentSnapshot (cell)));
    if (viewport != nullptr && capture != nullptr)
        CHECK (viewport->getViewArea().contains (live->getLocalArea (capture, capture->getLocalBounds())));
    const juce::KeyPress previous (juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier, 0);
    CHECK (AccessibilitySettings::get().findAction (previous).isEmpty());
    CHECK (peer->handleKeyPress (previous));
    CHECK (grid->getChildComponent (127)->hasKeyboardFocus (false));
    CHECK (juce::JSON::toString (processor.getSnapshots().toVar()) == bankBefore);

    const bool liveMode = processor.isLiveMode();
    CHECK (peer->handleKeyPress (juce::KeyPress ('l', {}, 'l')));
    CHECK (processor.isLiveMode() != liveMode); // Existing global shortcuts still bubble from a cell.
    CHECK (peer->handleKeyPress (juce::KeyPress ('l', {}, 'l')));
    CHECK (processor.isLiveMode() == liveMode);
    CHECK (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey)));
    CHECK (! grid->hasKeyboardFocus (true));
    CHECK (peer->handleKeyPress (juce::KeyPress (juce::KeyPress::tabKey)));
    CHECK (! advanced->isVisible()); // Tab outside the bank keeps its owner-defined mode binding.
}
