#include "TestFramework.h"
#include "PresetBrowserTestHelpers.h"
#include "../UI/LivePanel.h"
#include "../UI/ResetStopButton.h"

using namespace luthier;
using namespace luthier::tests;

LUTHIER_TEST (LivePanel, snapshotPadsHaveUsableTargetsAtNarrowAndWideWidths)
{
    for (const int width : { 163, 245, 287, 288, 320, 579, 940 })
    {
        const int height = SnapshotGrid::preferredHeightForWidth (width);
        for (int slot = 0; slot < 128; ++slot)
        {
            const auto r = SnapshotGrid::boundsForSlot (slot, width, height);
            CHECK (r.getWidth() >= 20 && r.getHeight() >= 24);
            CHECK (SnapshotGrid::slotAtPosition (r.getTopLeft(), width, height) == slot);
            CHECK (SnapshotGrid::slotAtPosition (r.getBottomRight().translated (-1, -1), width, height) == slot);
        }
        CHECK (SnapshotGrid::slotAtPosition ({ width, 0 }, width, height) == -1);
        CHECK (SnapshotGrid::slotAtPosition ({ 0, height }, width, height) == -1);
        CHECK (SnapshotGrid::slotAtPosition ({ -1, 0 }, width, height) == -1);
    }
    const int height = SnapshotGrid::preferredHeightForWidth (245);
    CHECK (SnapshotGrid::slotAtPosition ({ 244, height - 1 }, 245, height) == -1);
    CHECK (SnapshotGrid::slotAtPosition ({ 0, 0 }, 0, 0) == -1);
}

LUTHIER_TEST (Header, resetAndStopRequiresAnExplicitConfirmation)
{
    juce::Component window;
    ResetStopButton button;
    int calls = 0;
    button.onConfirmed = [&] { ++calls; };
    window.addAndMakeVisible (button);
    window.setSize (180, 60);
    button.setBounds (8, 8, 120, 32);
    window.addToDesktop (juce::ComponentPeer::windowIsTemporary);
    window.setVisible (true);
    window.toFront (true);

    for (const bool confirm : { false, true })
    {
        button.triggerClick();
        CHECK (browser::waitFor ([] { return juce::Component::getCurrentlyModalComponent() != nullptr; }, 1500));
        auto* menu = juce::Component::getCurrentlyModalComponent();
        if (menu == nullptr)
            return;
        CHECK (calls == 0);
        if (confirm)
            menu->keyPressed (juce::KeyPress (juce::KeyPress::downKey));
        menu->keyPressed (juce::KeyPress (juce::KeyPress::returnKey));
        CHECK (browser::waitFor ([] { return juce::Component::getCurrentlyModalComponent() == nullptr; }, 1500));
        browser::pumpMessages (20);
        CHECK (calls == (confirm ? 1 : 0));
    }
}
