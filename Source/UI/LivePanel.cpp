#include "LivePanel.h"
#include "../PluginProcessor.h"
#include "../Accessibility/Accessibility.h"
#include "../Accessibility/Localisation.h"
#include "LiveStrip.h"   // SPEC-SWEEP: GI-4 (tag colours)

namespace luthier
{

namespace
{
    constexpr int kPad = 10;
    constexpr int kRowHeight = 26;
    constexpr int kHeadingHeight = 20;

    void styleHeading (juce::Label& label, const juce::String& text)
    {
        label.setText (text, juce::dontSendNotification);
        label.setFont (Fonts::ui (11.0f).boldened());
        label.setColour (juce::Label::textColourId, Palette::accent);
    }

    void styleNote (juce::Label& label, juce::Colour colour = Palette::textMuted)
    {
        label.setFont (Fonts::ui (10.5f));
        label.setColour (juce::Label::textColourId, colour);
    }

    void revealInViewport (juce::Component& control)
    {
        if (auto* viewport = control.findParentComponentOfClass<juce::Viewport>())
            if (auto* content = viewport->getViewedComponent())
            {
                const auto bounds = content->getLocalArea (&control, control.getLocalBounds()).expanded (4);
                const auto view = viewport->getViewArea();
                auto position = view.getPosition();
                if (bounds.getX() < view.getX()) position.x = bounds.getX();
                else if (bounds.getRight() > view.getRight()) position.x += bounds.getRight() - view.getRight();
                if (bounds.getY() < view.getY()) position.y = bounds.getY();
                else if (bounds.getBottom() > view.getBottom()) position.y += bounds.getBottom() - view.getBottom();
                viewport->setViewPosition (position);
            }
    }
}

//==============================================================================
//  SnapshotGrid
//==============================================================================
// The owner still paints and hit-tests the grid. These transparent cells give
// every slot an accessible action, with only the selected slot in the Tab order.
class SnapshotGrid::Cell final : public juce::Component
{
public:
    Cell (SnapshotGrid& grid, int slot) : owner (grid), index (slot)
    {
        setInterceptsMouseClicks (false, false);
        setWantsKeyboardFocus (slot == owner.getSelectedSlot());
    }

    void selectAndFocus()
    {
        if (! isEnabled())
            return;
        owner.setSelectedSlot (index);
        owner.revealSelectedSlot();
        if (isShowing() && getPeer() != nullptr)
            grabKeyboardFocus();
    }

    void focusGained (FocusChangeType) override
    {
        owner.setSelectedSlot (index);
        owner.revealSelectedSlot();
        owner.repaint();
    }

    void focusLost (FocusChangeType) override { owner.repaint(); }

    bool keyPressed (const juce::KeyPress& key) override
    {
        // Plain Tab is an editor mode shortcut. Inside the bank it must leave
        // this one Tab stop, rather than toggling the panel away underneath it.
        const auto mods = key.getModifiers();
        if (key.isKeyCode (juce::KeyPress::tabKey) && ! mods.isCtrlDown()
            && ! mods.isCommandDown() && ! mods.isAltDown())
        {
            moveKeyboardFocusToSibling (! mods.isShiftDown());
            if (auto* focused = juce::Component::getCurrentlyFocusedComponent())
                revealInViewport (*focused);
            return true;
        }
        return owner.keyPressed (key);
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        struct SelectionValue final : juce::AccessibilityTextValueInterface
        {
            explicit SelectionValue (Cell& c) : cell (c) {}
            bool isReadOnly() const override { return true; }
            juce::String getCurrentValueAsString() const override
            {
                return tr (cell.owner.getSelectedSlot() == cell.index
                               ? "a11y.snapshot.selected" : "a11y.snapshot.notSelected");
            }
            void setValueAsString (const juce::String&) override {}
            Cell& cell;
        };
        struct Handler final : juce::AccessibilityHandler
        {
            explicit Handler (Cell& c)
                : juce::AccessibilityHandler (c, juce::AccessibilityRole::radioButton,
                      juce::AccessibilityActions()
                          .addAction (juce::AccessibilityActionType::press, [&c] { c.selectAndFocus(); })
                          .addAction (juce::AccessibilityActionType::toggle, [&c] { c.selectAndFocus(); })
                          .addAction (juce::AccessibilityActionType::focus, [&c] { c.selectAndFocus(); }),
                      { std::make_unique<SelectionValue> (c) }), cell (c) {}

            juce::AccessibleState getCurrentState() const override
            {
                auto state = juce::AccessibilityHandler::getCurrentState()
                                 .withAccessibleOffscreen().withCheckable().withSelectable();
                return cell.owner.getSelectedSlot() == cell.index
                           ? state.withChecked().withSelected() : state;
            }
            juce::String getTitle() const override { return cell.owner.describeSlot (cell.index); }
            juce::String getHelp() const override { return tr ("a11y.snapshot.select"); }
            Cell& cell;
        };
        return std::make_unique<Handler> (*this);
    }

private:
    SnapshotGrid& owner;
    const int index;
};

SnapshotGrid::SnapshotGrid (LuthierAudioProcessor& p)
    : processor (p)
{
    setTooltip ("The snapshot bank. Click a pad to select it; filled pads are lit.");
    setFocusContainerType (juce::Component::FocusContainerType::focusContainer);
    for (int slot = 0; slot < kColumns * kRows; ++slot)
        addAndMakeVisible (cells.add (new Cell (*this, slot)));
    refresh();
}

SnapshotGrid::~SnapshotGrid() = default;

int SnapshotGrid::columnsForWidth (int width)
{
    return juce::jlimit (1, kColumns, width / kMinPadWidth);
}

int SnapshotGrid::rowsForColumns (int columns)
{
    return (kColumns * kRows + columns - 1) / columns;
}

int SnapshotGrid::preferredHeightForWidth (int width)
{
    return rowsForColumns (columnsForWidth (width)) * kMinPadHeight;
}

juce::Rectangle<int> SnapshotGrid::boundsForSlot (int slot, int width, int height)
{
    if (width <= 0 || height <= 0 || ! juce::isPositiveAndBelow (slot, kColumns * kRows))
        return {};

    const int columns = columnsForWidth (width);
    const int rows = rowsForColumns (columns);
    const int column = slot % columns, row = slot / columns;
    const int x = column * width / columns, y = row * height / rows;
    return { x, y, (column + 1) * width / columns - x, (row + 1) * height / rows - y };
}

int SnapshotGrid::slotAtPosition (juce::Point<int> position, int width, int height)
{
    if (! juce::Rectangle<int> (width, height).contains (position))
        return -1;

    const int columns = columnsForWidth (width);
    const int rows = rowsForColumns (columns);
    // Invert each cell's integer-divided bounds exactly, including the last pixel.
    const int column = ((position.x + 1) * columns - 1) / width;
    const int row = ((position.y + 1) * rows - 1) / height;
    const int slot = row * columns + column;
    return slot < kColumns * kRows ? slot : -1;
}

int SnapshotGrid::slotAt (juce::Point<int> position) const
{
    return slotAtPosition (position, getWidth(), getHeight());
}

void SnapshotGrid::setSelectedSlot (int slot)
{
    const int clamped = juce::jlimit (0, kColumns * kRows - 1, slot);

    if (clamped == selected)
        return;

    const bool keepFocus = hasKeyboardFocus (true);
    auto* previous = cells[selected];
    previous->setWantsKeyboardFocus (false);
    selected = clamped;
    cells[selected]->setWantsKeyboardFocus (true);
    if (keepFocus)
        cells[selected]->selectAndFocus();
    for (auto* cell : { previous, cells[selected] })
        if (auto* handler = cell->getAccessibilityHandler())
            handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
    repaint();

    if (onSelectionChanged != nullptr)
        onSelectionChanged();
}

juce::String SnapshotGrid::describeSlot (int slot) const
{
    const auto& bank = processor.getSnapshots();
    const auto& snapshot = bank.getSnapshot (slot);
    auto title = snapshot.isEmpty()
                     ? tr ("a11y.snapshot.empty", { { "number", juce::String (slot + 1) } })
                     : tr ("a11y.snapshot.description",
                           { { "number", juce::String (slot + 1) },
                             { "name", snapshot.label.isNotEmpty() ? snapshot.label : tr ("a11y.snapshot.unnamed") } });
    if (! snapshot.isEmpty() && slot == bank.getCurrentSnapshot())
        title = tr ("a11y.snapshot.current", { { "snapshot", title } });
    return title;
}

void SnapshotGrid::refresh()
{
    setTitle (tr ("a11y.snapshot.bank"));
    setHelpText (tr ("a11y.snapshot.navigation"));
    for (int slot = 0; slot < cells.size(); ++slot)
    {
        auto* cell = cells[slot];
        const auto title = describeSlot (slot);
        if (cell->getTitle() != title)
        {
            cell->setTitle (title);
            if (auto* handler = cell->getAccessibilityHandler())
                handler->notifyAccessibilityEvent (juce::AccessibilityEvent::titleChanged);
        }
    }
    repaint();
}

void SnapshotGrid::resized()
{
    for (int slot = 0; slot < cells.size(); ++slot)
        cells[slot]->setBounds (boundsForSlot (slot, getWidth(), getHeight()));
    if (hasKeyboardFocus (true))
        revealSelectedSlot();
}

void SnapshotGrid::revealSelectedSlot()
{
    revealInViewport (*cells[selected]);
}

bool SnapshotGrid::keyPressed (const juce::KeyPress& key)
{
    if (! isEnabled() || key.getModifiers().isAnyModifierKeyDown()
        || AccessibilitySettings::get().findAction (key).isNotEmpty())
        return false;

    const int columns = columnsForWidth (getWidth());
    int next = selected;
    if (key.isKeyCode (juce::KeyPress::leftKey)) next = selected - 1;
    else if (key.isKeyCode (juce::KeyPress::rightKey)) next = selected + 1;
    else if (key.isKeyCode (juce::KeyPress::upKey))
    {
        if (selected >= columns) next -= columns;
    }
    else if (key.isKeyCode (juce::KeyPress::downKey))
    {
        if (selected / columns + 1 < rowsForColumns (columns)) next += columns;
    }
    else if (key.isKeyCode (juce::KeyPress::homeKey)) next = 0;
    else if (key.isKeyCode (juce::KeyPress::endKey)) next = kColumns * kRows - 1;
    else return false; // Digits, performance shortcuts, Enter and Space belong to the editor.
    setSelectedSlot (next);
    revealSelectedSlot();
    return true;
}

std::unique_ptr<juce::AccessibilityHandler> SnapshotGrid::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::group);
}

void SnapshotGrid::paint (juce::Graphics& g)
{
    const auto& bank = processor.getSnapshots();
    const int current = bank.getCurrentSnapshot();
    static const auto numbers = []
    {
        std::array<juce::String, kColumns * kRows> labels;
        for (size_t i = 0; i < labels.size(); ++i)
            labels[i] = juce::String ((int) i + 1);
        return labels;
    }();
    g.setFont (Fonts::mono (10.0f));

    for (int slot = 0; slot < kColumns * kRows; ++slot)
    {
        auto cell = boundsForSlot (slot, getWidth(), getHeight()).reduced (1);

        if (cell.isEmpty() || ! g.clipRegionIntersects (cell))
            continue;

        const bool filled = slot < bank.getNumSnapshots()
                              && ! bank.getSnapshot (slot).isEmpty();

        /*  Three states, and they have to be distinguishable without colour -
            accessibility.md 6's colourblind palettes swap the hues out. Filled is
            a solid fill, selected gets a bright border, and the one that is
            actually loaded gets a dot. */
        g.setColour (filled ? Palette::accentDim.withAlpha (0.55f)
                            : Palette::panelSunken);
        g.fillRoundedRectangle (cell.toFloat(), 2.0f);

        g.setColour (slot == selected ? Palette::accentBright : Palette::edge);
        g.drawRoundedRectangle (cell.toFloat(), 2.0f, slot == selected ? 1.6f : 0.8f);

        g.setColour (filled || slot == selected ? Palette::textPrimary : Palette::textMuted);
        g.drawFittedText (numbers[(size_t) slot], cell.withTrimmedBottom (2), juce::Justification::centred, 1);

        if (slot == current && filled)
        {
            g.setColour (Palette::textPrimary);
            g.fillEllipse ((float) cell.getCentreX() - 2.0f, (float) cell.getBottom() - 5.0f, 4.0f, 4.0f);
        }

        if (slot == selected && hasKeyboardFocus (true))
        {
            const auto ring = cell.toFloat().reduced (2.0f);
            g.setColour (Palette::backgroundDeep);
            g.drawRoundedRectangle (ring, 2.0f, 3.0f);
            g.setColour (Palette::textPrimary);
            g.drawRoundedRectangle (ring, 2.0f, 1.0f);
        }
    }
}

void SnapshotGrid::mouseDown (const juce::MouseEvent& e)
{
    const int slot = slotAt (e.getPosition());

    if (slot >= 0)
        cells[slot]->selectAndFocus();
}

void SnapshotGrid::mouseMove (const juce::MouseEvent& e)
{
    const int slot = slotAt (e.getPosition());

    if (slot < 0)
    {
        setTooltip ({});
        return;
    }

    const auto& bank = processor.getSnapshots();

    const bool filled = slot < bank.getNumSnapshots() && ! bank.getSnapshot (slot).isEmpty();

    /*  The number is one-based because that is what the live strip and the
        snapshot digits use; the slot index is an implementation detail nobody
        performing should have to translate. */
    setTooltip ("Snapshot " + juce::String (slot + 1)
                  + (filled ? ": " + bank.getSnapshot (slot).label : " (empty)"));
}

//==============================================================================
//  LivePanel::SetlistModel
//==============================================================================
class LivePanel::SetlistModel final : public juce::ListBoxModel
{
public:
    explicit SetlistModel (LuthierAudioProcessor& p) : processor (p) {}

    int getNumRows() override
    {
        return processor.getSetlist().getSetlist().getNumEntries();
    }

    void paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        const auto& set = processor.getSetlist().getSetlist();

        if (! juce::isPositiveAndBelow (row, set.getNumEntries()))
            return;

        if (selected)
        {
            g.setColour (Palette::accent.withAlpha (0.18f));
            g.fillRect (0, 0, width, height);
        }

        const auto& entry = set.getEntry (row);

        // The position in the set is the point of a setlist, so it leads.
        g.setColour (Palette::textMuted);
        g.setFont (Fonts::ui (10.0f));
        g.drawText (juce::String (row + 1), 4, 0, 22, height,
                    juce::Justification::centredLeft, false);

        // SPEC-SWEEP: SM-31 - an entry whose preset the load could not find is
        // greyed and says so, before the gig rather than at the song.
        g.setColour (entry.resolved ? Palette::textPrimary : Palette::textDisabled);
        g.setFont (Fonts::ui (11.0f));
        g.drawText (entry.resolved ? entry.getDisplayName() : entry.getDisplayName() + " (missing)",
                    28, 0, width - 90, height, juce::Justification::centredLeft, true);

        g.setColour (Palette::textDisabled);
        g.setFont (Fonts::ui (10.0f));
        g.drawText ("snap " + juce::String (entry.snapshotIndex + 1),
                    width - 60, 0, 56, height, juce::Justification::centredRight, false);
    }

private:
    LuthierAudioProcessor& processor;
};

//==============================================================================
//  LivePanel
//==============================================================================
LivePanel::LivePanel (LuthierAudioProcessor& p)
    : processor (p), grid (p), morphSetup (p), monitorSetup (p)
{
    setlistModel = std::make_unique<SetlistModel> (processor);

    styleHeading (bankHeading, "SNAPSHOT BANK");
    styleHeading (setlistHeading, "SETLIST");
    styleHeading (morphHeading, "MORPH AND CROSSFADE");

    addAndMakeVisible (bankHeading);
    addAndMakeVisible (setlistHeading);
    addAndMakeVisible (morphHeading);

    // ---- the bank ------------------------------------------------------------
    addAndMakeVisible (grid);
    grid.onSelectionChanged = [this] { refresh(); };

    styleNote (slotLabel);
    addAndMakeVisible (slotLabel);

    auto addButton = [this] (juce::TextButton& button, const juce::String& tooltip,
                             std::function<void()> action)
    {
        button.setTooltip (tooltip);
        button.onClick = std::move (action);

        AccessibleSetup::configureButton (button, button.getButtonText(), tooltip);
        addAndMakeVisible (button);
    };

    addButton (captureButton, "Store the current sound in the selected slot",
               [this] { captureSelected(); });

    addButton (recallButton, "Load the selected slot, crossfading over the time below",
               [this]
               {
                   processor.recallSnapshotAsUserAction (grid.getSelectedSlot());   // action-and-undo.md 3.7
                   refresh();
               });

    addButton (renameButton, "Give the selected snapshot a name",
               [this] { renameSelected(); });

    addButton (clearButton, "Empty the selected slot", [this] { clearSelected(); });

    // SPEC-SWEEP: GI-4 - the colour tag without a right-click.
    addButton (colourButton, "Give the selected snapshot one of sixteen colour tags",
               [this]
               {
                   juce::Component::SafePointer<LivePanel> safe (this);

                   buildColourMenu().showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&colourButton),
                                                    [safe] (int result)
                   {
                       if (safe != nullptr)
                           safe->applyColourMenuResult (result);
                   });
               });

    // ---- the setlist ---------------------------------------------------------
    setlistBox.setModel (setlistModel.get());
    setlistBox.setRowHeight (22);
    setlistBox.setColour (juce::ListBox::backgroundColourId, Palette::panelSunken);
    addAndMakeVisible (setlistBox);

    styleNote (setlistEmptyLabel, Palette::textDisabled);
    setlistEmptyLabel.setText ("No setlist loaded. Add a snapshot to start one.",
                               juce::dontSendNotification);
    addAndMakeVisible (setlistEmptyLabel);

    addButton (addToSetlistButton, "Put the selected snapshot at the end of the set",
               [this] { addSelectedToSetlist(); });

    addButton (removeFromSetlistButton, "Take the selected row out of the set",
               [this]
               {
                   auto set = processor.getSetlist().getSetlist();

                   if (set.removeEntry (setlistBox.getSelectedRow()))
                   {
                       processor.pushUndoState ("Remove setlist entry");   // action-and-undo.md 3.10
                       processor.getSetlist().setSetlist (set);
                       rebuildSetlistRows();
                   }
               });

    addButton (setlistUpButton, "Move this row one earlier in the set",
               [this]
               {
                   const int row = setlistBox.getSelectedRow();
                   auto set = processor.getSetlist().getSetlist();

                   if (row > 0 && set.moveEntry (row, row - 1))
                   {
                       processor.pushUndoState ("Move setlist entry");   // action-and-undo.md 3.10
                       processor.getSetlist().setSetlist (set);
                       rebuildSetlistRows();
                       setlistBox.selectRow (row - 1);
                   }
               });

    addButton (setlistDownButton, "Move this row one later in the set",
               [this]
               {
                   const int row = setlistBox.getSelectedRow();
                   auto set = processor.getSetlist().getSetlist();

                   if (row >= 0 && row + 1 < set.getNumEntries() && set.moveEntry (row, row + 1))
                   {
                       processor.pushUndoState ("Move setlist entry");   // action-and-undo.md 3.10
                       processor.getSetlist().setSetlist (set);
                       rebuildSetlistRows();
                       setlistBox.selectRow (row + 1);
                   }
               });

    // ---- morph and crossfade -------------------------------------------------
    styleNote (crossfadeLabel);
    crossfadeLabel.setText ("Crossfade", juce::dontSendNotification);
    addAndMakeVisible (crossfadeLabel);

    /*  0 to 500 ms, which is `SnapshotBank::setCrossfadeMs`'s own clamp. A wider
        range would let the slider show a number the engine had silently refused -
        the first version offered five seconds and a test caught the slider
        reading 900 while the bank held 500. */
    crossfade.setRange (0.0, 500.0, 1.0);
    crossfade.setTextValueSuffix (" ms");
    crossfade.setTooltip ("How long a recall takes to arrive. Zero is an instant switch.");
    crossfade.onValueChange = [this]
    {
        if (! updatingControls)
            processor.getSnapshots().setCrossfadeMs (crossfade.getValue());
    };
    addAndMakeVisible (crossfade);

    for (int i = 0; i < (int) MorphCurve::numCurves; ++i)
        morphCurveBox.addItem (getMorphCurveName ((MorphCurve) i), i + 1);

    morphCurveBox.setTooltip ("How the morph travels between the two snapshots.");
    morphCurveBox.onChange = [this]
    {
        if (! updatingControls)
            processor.getSnapshots().setMorphCurve ((MorphCurve) (morphCurveBox.getSelectedId() - 1));
    };
    addAndMakeVisible (morphCurveBox);

    morphEnabled.setTooltip ("Blend continuously between two snapshots instead of "
                             "stepping from one to the next.");
    morphEnabled.onClick = [this]
    {
        if (! updatingControls)
            processor.getSnapshots().setMorphEnabled (morphEnabled.getToggleState());

        refresh();
    };
    addAndMakeVisible (morphEnabled);

    styleNote (morphSlotsLabel, Palette::textDisabled);
    addAndMakeVisible (morphSlotsLabel);

    // SPEC-SWEEP: LP-16 / LP-18 / LP-19 / LP-11 - position, exclusions, Bezier,
    // footswitch CCs; LP-31 / GI-119 - the monitor mix.
    addAndMakeVisible (morphSetup);
    morphSetup.onLayoutChanged = [this]
    {
        if (onPreferredHeightChanged) onPreferredHeightChanged();
        resized();
    };

    styleHeading (monitorHeading, "MONITOR");
    addAndMakeVisible (monitorHeading);
    addAndMakeVisible (monitorSetup);

    refresh();
    startTimerHz (6);
}

LivePanel::~LivePanel()
{
    stopTimer();
    setlistBox.setModel (nullptr);
}

void LivePanel::timerCallback()
{
    /*  A snapshot can be captured or recalled from the live strip, from a
        setlist step or from a MIDI program change while this panel is on screen,
        so it re-reads rather than assuming it is the only writer. */
    refresh();
}

void LivePanel::refresh()
{
    const juce::ScopedValueSetter<bool> guard (updatingControls, true);

    auto& bank = processor.getSnapshots();

    const int slot = grid.getSelectedSlot();
    const bool filled = slot < bank.getNumSnapshots() && ! bank.getSnapshot (slot).isEmpty();

    slotLabel.setText ("Slot " + juce::String (slot + 1)
                         + (filled ? ": " + bank.getSnapshot (slot).label
                                   : juce::String (" - empty")),
                       juce::dontSendNotification);

    /*  Recall, rename and clear are meaningless on an empty slot, and a button
        that does nothing is worse than one that is plainly unavailable. */
    recallButton.setEnabled (filled);
    renameButton.setEnabled (filled);
    clearButton.setEnabled (filled);
    colourButton.setEnabled (filled);   // SPEC-SWEEP: GI-4
    addToSetlistButton.setEnabled (filled);

    crossfade.setValue (bank.getCrossfadeMs(), juce::dontSendNotification);
    morphCurveBox.setSelectedId ((int) bank.getMorphCurve() + 1, juce::dontSendNotification);
    morphEnabled.setToggleState (bank.isMorphEnabled(), juce::dontSendNotification);

    morphCurveBox.setEnabled (bank.isMorphEnabled());

    morphSlotsLabel.setText (bank.isMorphEnabled()
                               ? "Morphing between snapshots "
                                   + juce::String (bank.getMorphSlotA() + 1) + " and "
                                   + juce::String (bank.getMorphSlotB() + 1)
                                   + ". Position: below, the live strip, automation or a mod source."
                               : "Off: a recall steps to the new sound over the crossfade time.",
                             juce::dontSendNotification);

    const int rows = processor.getSetlist().getSetlist().getNumEntries();

    setlistEmptyLabel.setVisible (rows == 0);
    setlistBox.setVisible (rows > 0);

    removeFromSetlistButton.setEnabled (setlistBox.getSelectedRow() >= 0);
    setlistUpButton.setEnabled (setlistBox.getSelectedRow() > 0);
    setlistDownButton.setEnabled (setlistBox.getSelectedRow() >= 0
                                    && setlistBox.getSelectedRow() + 1 < rows);

    grid.refresh();
}

juce::PopupMenu LivePanel::buildColourMenu() const
{
    // SPEC-SWEEP: GI-4
    const int slot = grid.getSelectedSlot();
    const auto& bank = processor.getSnapshots();
    const int current = slot < bank.getNumSnapshots() ? bank.getSnapshot (slot).colourTag : -1;

    juce::PopupMenu menu;
    menu.addSectionHeader ("Colour tag");

    for (int tag = 0; tag < Snapshot::kNumColourTags; ++tag)
        menu.addColouredItem (1 + tag, "Tag " + juce::String (tag + 1), getSnapshotTagColour (tag),
                              true, tag == current);

    return menu;
}

void LivePanel::applyColourMenuResult (int result)
{
    if (result < 1 || result > Snapshot::kNumColourTags)
        return;

    processor.getSnapshots().setColourTag (grid.getSelectedSlot(), result - 1);
    refresh();
}

void LivePanel::rebuildSetlistRows()
{
    setlistBox.updateContent();
    setlistBox.repaint();
    refresh();
}

//==============================================================================
void LivePanel::captureSelected()
{
    const int slot = grid.getSelectedSlot();

    /*  A capture over a filled slot keeps the existing label rather than
        silently replacing it with nothing - the slot keeps its name and gets a
        new sound, which is what re-capturing a pad means to a player. The
        capture is one undo entry (action-and-undo.md 3.7). */
    const auto& bank = processor.getSnapshots();

    const juce::String existing = (slot < bank.getNumSnapshots() && ! bank.getSnapshot (slot).isEmpty())
                                    ? bank.getSnapshot (slot).label
                                    : juce::String();

    processor.captureSnapshotAsUserAction (slot, existing);
    refresh();
}

void LivePanel::clearSelected()
{
    processor.deleteSnapshotAsUserAction (grid.getSelectedSlot(), true);   // action-and-undo.md 3.7
    refresh();
}

void LivePanel::renameSelected()
{
    const int slot = grid.getSelectedSlot();

    auto& bank = processor.getSnapshots();

    if (slot >= bank.getNumSnapshots() || bank.getSnapshot (slot).isEmpty())
        return;

    /*  An inline callout rather than a modal dialog: modal loops are disabled in
        the plugin build, which is the same reason the right-click menu's value
        entry uses one. */
    auto* editor = new juce::TextEditor();
    editor->setSize (180, 24);
    editor->setText (bank.getSnapshot (slot).label, false);
    editor->selectAll();
    editor->setColour (juce::TextEditor::backgroundColourId, Palette::panelSunken);

    auto& box = juce::CallOutBox::launchAsynchronously (
        std::unique_ptr<juce::Component> (editor), renameButton.getScreenBounds(), nullptr);

    editor->onReturnKey = [this, editor, slot, &box]
    {
        processor.renameSnapshotAsUserAction (slot, editor->getText());   // action-and-undo.md 3.7
        refresh();
        box.dismiss();
    };

    editor->onEscapeKey = [&box] { box.dismiss(); };
    editor->grabKeyboardFocus();
}

void LivePanel::addSelectedToSetlist()
{
    SetlistEntry entry;
    entry.snapshotIndex = grid.getSelectedSlot();

    /*  The preset path is what a setlist entry recalls first; an entry added from
        here inherits the preset that is loaded now, which is the one the snapshot
        was captured against. */
    entry.presetPath = processor.getPresetManager().getCurrentPresetFile().getFullPathName();

    auto set = processor.getSetlist().getSetlist();
    set.addEntry (entry);

    processor.pushUndoState ("Add setlist entry");   // action-and-undo.md 3.10
    processor.getSetlist().setSetlist (set);
    rebuildSetlistRows();
}

//==============================================================================
void LivePanel::paint (juce::Graphics& g)
{
    g.fillAll (Palette::panel);
}

int LivePanel::getPreferredHeightForWidth (int width) const
{
    const int bank = kHeadingHeight + SnapshotGrid::preferredHeightForWidth (width - 2 * kPad)
                     + 4 + 18 + kRowHeight;
    const int morph = kHeadingHeight + 3 * kRowHeight + 18 + morphSetup.getPreferredHeight();
    const int monitor = kHeadingHeight + MonitorSetupPanel::kPreferredHeight;
    const int setlist = kHeadingHeight + 3 * kRowHeight + 4 + kRowHeight;
    return 5 * kPad + bank + morph + monitor + setlist;
}

void LivePanel::resized()
{
    auto bounds = getLocalBounds().reduced (kPad);

    // ---- bank ----------------------------------------------------------------
    bankHeading.setBounds (bounds.removeFromTop (kHeadingHeight));

    grid.setBounds (bounds.removeFromTop (SnapshotGrid::preferredHeightForWidth (bounds.getWidth())));

    bounds.removeFromTop (4);
    slotLabel.setBounds (bounds.removeFromTop (18));

    auto buttonRow = bounds.removeFromTop (kRowHeight);
    const int buttonWidth = juce::jmax (48, buttonRow.getWidth() / 5 - 4);   // SPEC-SWEEP: GI-4, five buttons

    captureButton.setBounds (buttonRow.removeFromLeft (buttonWidth));
    buttonRow.removeFromLeft (4);
    recallButton.setBounds (buttonRow.removeFromLeft (buttonWidth));
    buttonRow.removeFromLeft (4);
    renameButton.setBounds (buttonRow.removeFromLeft (buttonWidth));
    buttonRow.removeFromLeft (4);
    clearButton.setBounds (buttonRow.removeFromLeft (buttonWidth));
    buttonRow.removeFromLeft (4);
    colourButton.setBounds (buttonRow.removeFromLeft (buttonWidth));   // SPEC-SWEEP: GI-4

    bounds.removeFromTop (kPad);

    // ---- morph, which is short, so it goes before the list that stretches -----
    morphHeading.setBounds (bounds.removeFromTop (kHeadingHeight));

    auto crossfadeRow = bounds.removeFromTop (kRowHeight);
    crossfadeLabel.setBounds (crossfadeRow.removeFromLeft (70));
    crossfade.setBounds (crossfadeRow);

    morphEnabled.setBounds (bounds.removeFromTop (kRowHeight));

    auto curveRow = bounds.removeFromTop (kRowHeight);
    morphCurveBox.setBounds (curveRow.removeFromLeft (juce::jmin (180, curveRow.getWidth())));

    morphSlotsLabel.setBounds (bounds.removeFromTop (18));

    morphSetup.setBounds (bounds.removeFromTop (morphSetup.getPreferredHeight()));   // SPEC-SWEEP

    bounds.removeFromTop (kPad);

    // SPEC-SWEEP: LP-31 / GI-119
    monitorHeading.setBounds (bounds.removeFromTop (kHeadingHeight));
    monitorSetup.setBounds (bounds.removeFromTop (MonitorSetupPanel::kPreferredHeight));

    bounds.removeFromTop (kPad);

    // ---- setlist takes what is left ------------------------------------------
    setlistHeading.setBounds (bounds.removeFromTop (kHeadingHeight));

    auto setlistButtons = bounds.removeFromBottom (kRowHeight);
    const int setlistButtonWidth = juce::jmax (56, setlistButtons.getWidth() / 4 - 4);

    addToSetlistButton.setBounds (setlistButtons.removeFromLeft (setlistButtonWidth + 30));
    setlistButtons.removeFromLeft (4);
    removeFromSetlistButton.setBounds (setlistButtons.removeFromLeft (setlistButtonWidth));
    setlistButtons.removeFromLeft (4);
    setlistUpButton.setBounds (setlistButtons.removeFromLeft (44));
    setlistButtons.removeFromLeft (4);
    setlistDownButton.setBounds (setlistButtons.removeFromLeft (44));

    bounds.removeFromBottom (4);

    setlistBox.setBounds (bounds);
    setlistEmptyLabel.setBounds (bounds.removeFromTop (20));
}

} // namespace luthier
