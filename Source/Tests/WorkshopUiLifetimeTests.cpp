#include "TestFramework.h"
#include "PresetBrowserTestHelpers.h"
#include "../PluginEditor.h"
#include "../UI/WorkshopPanel.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
template <typename T>
T* findChildOfType (juce::Component& root)
{
    if (auto* found = dynamic_cast<T*> (&root)) return found;
    for (auto* child : root.getChildren())
        if (auto* found = findChildOfType<T> (*child)) return found;
    return nullptr;
}

template <typename T>
void collectChildrenOfType (juce::Component& root, std::vector<T*>& out)
{
    if (auto* found = dynamic_cast<T*> (&root)) out.push_back (found);
    for (auto* child : root.getChildren())
        collectChildrenOfType<T> (*child, out);
}

juce::uint64 digestOf (juce::Component& c)
{
    const auto image = c.createComponentSnapshot (c.getLocalBounds());
    const juce::Image::BitmapData pixels (image, juce::Image::BitmapData::readOnly);
    juce::uint64 result = 0;
    for (int y = 0; y < pixels.height; ++y)
        for (int x = 0; x < pixels.width; ++x)
            result = result * 31 + pixels.getPixelColour (x, y).getARGB();
    return result;
}

/** The Workshop with the bridge selected and "Save as user part" pressed. */
struct SavePartDialog
{
    SavePartDialog()
    {
        processor.prepareToPlay (48000.0, 512);
        panel = std::make_unique<WorkshopPanel> (processor);
        panel->setSize (1200, 760);
        panel->getIllustration().select (GuitarRegion::bridge);

        for (auto* child : panel->getChildren())
            if (auto* button = dynamic_cast<juce::TextButton*> (child))
                if (button->getButtonText() == "Save as user part" && button->onClick != nullptr)
                    button->onClick();

        window = dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent());

        if (window != nullptr)
            if (auto* name = window->getTextEditor ("name"))
                name->setText (partName, false);
    }

    ~SavePartDialog() { partFiles (true); }

    int partFiles (bool remove = false) const
    {
        const auto files = PartLibrary::getUserPartsFolder()
                               .findChildFiles (juce::File::findFiles, true, juce::String (partName) + "*");
        if (remove)
            for (auto& f : files)
                f.deleteFile();
        return files.size();
    }

    static constexpr const char* partName = "Lifetime test part";

    LuthierAudioProcessor processor;
    std::unique_ptr<WorkshopPanel> panel;
    juce::Component::SafePointer<juce::AlertWindow> window;
};
}

//==============================================================================
LUTHIER_TEST (WorkshopUiLifetime, savePartDialogSavesWhileThePanelLives)
{
    SavePartDialog d;
    CHECK (d.window != nullptr);
    if (d.window == nullptr) return;
    d.window->exitModalState (1);
    CHECK (browser::waitFor ([&] { return d.window == nullptr; }, 2000));
    CHECK (d.partFiles() == 1);
}

LUTHIER_TEST (WorkshopUiLifetime, savePartDialogAnsweredAfterThePanelDiedDoesNothing)
{
    SavePartDialog d;
    CHECK (d.window != nullptr);
    if (d.window == nullptr) return;
    d.window->exitModalState (1);   // the callback is still queued
    d.panel.reset();
    CHECK (browser::waitFor ([&] { return d.window == nullptr; }, 2000));
    CHECK (d.partFiles() == 0);
}

LUTHIER_TEST (WorkshopUiLifetime, savePartDialogClosesWithThePanel)
{
    SavePartDialog d;
    CHECK (d.window != nullptr);
    if (d.window == nullptr) return;
    d.panel.reset();
    CHECK (browser::waitFor ([&] { return d.window == nullptr; }, 2000));
    CHECK (juce::Component::getNumCurrentlyModalComponents() == 0);
    CHECK (d.partFiles() == 0);
}

// The use-after-free this guards is only visible to the sanitiser builds; here
// it pins that Return still applies the edit and Escape still drops it.
LUTHIER_TEST (WorkshopUiLifetime, inspectorFieldEditorAppliesOnReturnAndDropsOnEscape)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 512);
    WorkshopPanel panel (processor);
    panel.setSize (1200, 760);
    panel.getIllustration().select (GuitarRegion::bridge);
    browser::pumpMessages (100);

    auto edit = [&] (const juce::String& typed, int key)
    {
        panel.createComponentSnapshot (panel.getLocalBounds());   // paint lays the rows out
        auto& component = static_cast<juce::Component&> (panel);
        juce::TextEditor* editor = nullptr;

        for (int y = 40; y < panel.getHeight() && editor == nullptr; y += 4)
        {
            const juce::Point<float> at ((float) panel.getWidth() - 120.0f, (float) y);
            component.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, {},
                                                   1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &panel, &panel,
                                                   juce::Time::getCurrentTime(), at,
                                                   juce::Time::getCurrentTime(), 2, false));
            for (auto* child : panel.getChildren())
                if (auto* found = dynamic_cast<juce::TextEditor*> (child))
                    editor = found;

            // Only a numeric field takes any number typed at it.
            if (editor != nullptr && ! editor->getText().containsOnly ("0123456789."))
            {
                editor->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
                browser::pumpMessages (30);
                editor = nullptr;
                y += 12;
            }
        }

        CHECK (editor != nullptr);
        if (editor == nullptr) return;
        juce::Component::SafePointer<juce::TextEditor> safe (editor);
        editor->setText (typed, false);
        editor->keyPressed (juce::KeyPress (key));
        CHECK (browser::waitFor ([&] { return safe == nullptr; }, 2000));
    };

    const auto before = panel.getInspectorLines().joinIntoString ("\n");
    edit ("7.25", juce::KeyPress::escapeKey);
    CHECK (panel.getInspectorLines().joinIntoString ("\n") == before);
    edit ("7.25", juce::KeyPress::returnKey);
    CHECK (panel.getInspectorLines().joinIntoString ("\n").contains (": 7.25"));
}

//==============================================================================
LUTHIER_TEST (WorkshopUiLifetime, keyboardFocusOnAScrollViewportIsVisible)
{
    const auto shortcuts = AccessibilitySettings::get().toVar();
    AccessibilitySettings::get().resetAllShortcuts();

    {
        LuthierAudioProcessor processor;
        processor.getUiState().advancedMode = true;
        auto editor = std::make_unique<LuthierAudioProcessorEditor> (processor);
        juce::Component host;
        host.setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
        host.setSize (1400, 800);
        host.addAndMakeVisible (*editor);
        editor->setBounds (host.getLocalBounds());
        host.addToDesktop (juce::ComponentPeer::windowIsTemporary);
        host.setVisible (true);
        host.toFront (true);
        editor->grabKeyboardFocus();

        auto* peer = host.getPeer();
        auto* advanced = findChildOfType<AdvancedPanel> (*editor);
        CHECK (peer != nullptr && advanced != nullptr);

        if (peer != nullptr && advanced != nullptr)
        {
            // WORKSHOP, the first tab, hides column 3.
            const int tabBefore = advanced->getWorkspaceTab();
            CHECK (advanced->setWorkspaceTabNamed ("LIVE"));
            browser::pumpMessages (30);

            std::vector<ScrollHintViewport*> viewports;
            collectChildrenOfType (*advanced, viewports);
            viewports.erase (std::remove_if (viewports.begin(), viewports.end(),
                                             [] (auto* v) { return ! v->isShowing(); }), viewports.end());
            CHECK_MSG (viewports.size() == 4, juce::String ((int) viewports.size()) + " viewports showing");

            const juce::KeyPress shiftTab (juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier, 0);
            std::set<ScrollHintViewport*> reached;

            // Shift+Tab needs a control to start from: the editor has no sibling to move to.
            if (auto traverser = editor->createKeyboardFocusTraverser())
                if (auto all = traverser->getAllComponents (advanced); ! all.empty())
                    all.back()->grabKeyboardFocus();

            for (int press = 0; press < 2000 && reached.size() < viewports.size(); ++press)
            {
                peer->handleKeyPress (shiftTab);
                browser::pumpMessages (1);
                auto* viewport = dynamic_cast<ScrollHintViewport*> (juce::Component::getCurrentlyFocusedComponent());

                if (viewport == nullptr || ! reached.insert (viewport).second)
                    continue;

                // No pumping between the two snapshots: focus is all that differs.
                const auto focused = digestOf (*viewport);
                auto& component = static_cast<juce::Component&> (*viewport);
                editor->grabKeyboardFocus();
                const auto unfocused = digestOf (*viewport);
                CHECK_MSG (focused != unfocused, "no ring on viewport " + juce::String ((int) reached.size()));

                // A click in empty column space focuses it too, and must not outline it.
                viewport->grabKeyboardFocus();
                component.focusGained (juce::Component::focusChangedByMouseClick);
                CHECK (digestOf (*viewport) == unfocused);
            }

            advanced->setWorkspaceTab (tabBefore);
            CHECK_MSG (reached.size() == viewports.size(),
                       "Shift+Tab reached " + juce::String ((int) reached.size()) + " viewports");
        }
    }

    AccessibilitySettings::get().fromVar (shortcuts);
}
