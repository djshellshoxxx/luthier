#include "TestFramework.h"
#include "PresetBrowserTestHelpers.h"
#include "../UI/AdvancedPanel.h"

using namespace luthier;
using namespace luthier::tests;

LUTHIER_TEST (ScrollWheel, overflowButtonsPageFromKeyboardAndAccessibility)
{
    juce::Component content;
    ScrollHintViewport viewport;
    viewport.setBounds (0, 0, 240, 120);
    viewport.addToDesktop (0);
    viewport.setVisible (true);
    content.setSize (200, 300);
    viewport.setViewedComponent (&content, false);

    juce::Button* up = nullptr;
    juce::Button* down = nullptr;
    for (auto* child : viewport.getChildren())
        if (auto* button = dynamic_cast<juce::Button*> (child))
        {
            if (button->getName() == "Scroll up") up = button;
            if (button->getName() == "Scroll down") down = button;
        }

    CHECK (up != nullptr && down != nullptr);
    if (up == nullptr || down == nullptr)
        return;
    CHECK (! up->isVisible() && down->isVisible());
    CHECK (down->getWantsKeyboardFocus());
    auto& bar = viewport.getVerticalScrollBar();
    CHECK (bar.isVisible() && bar.getWidth() >= 12);
    auto* tip = dynamic_cast<juce::TooltipClient*> (&bar);
    CHECK (tip != nullptr && tip->getTooltip().isNotEmpty());
    CHECK (bar.getRight() == viewport.getWidth());
    CHECK (down->getRight() <= bar.getX());
    CHECK (! down->hitTest (0, down->getHeight() / 2));
    CHECK (down->hitTest (down->getWidth() / 2, down->getHeight() / 2));

    // The button posts its click to the message queue for every activation path.
    auto& downComponent = static_cast<juce::Component&> (*down);
    CHECK (downComponent.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    CHECK (browser::waitFor ([&] { return viewport.getViewPositionY() > 0; }, 1000));
    const int firstPage = viewport.getViewPositionY();
    CHECK (firstPage == juce::roundToInt (0.8f * (float) viewport.getMaximumVisibleHeight()));
    CHECK (up->isVisible() && down->isVisible());
    down->grabKeyboardFocus();
    const bool peerGrantedFocus = down->hasKeyboardFocus (false);
    CHECK (downComponent.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
    CHECK (browser::waitFor ([&] { return viewport.getViewPositionY() > firstPage; }, 1000));
    CHECK (up->isVisible() && ! down->isVisible());
    if (peerGrantedFocus)
        CHECK (up->hasKeyboardFocus (false));

    auto* handler = up->getAccessibilityHandler();
    CHECK (handler != nullptr);
    if (handler != nullptr)
    {
        CHECK (handler->getRole() == juce::AccessibilityRole::button);
        CHECK (handler->getTitle() == "Scroll up");
        CHECK (handler->getActions().invoke (juce::AccessibilityActionType::press));
        CHECK (browser::waitFor ([&] { return down->isVisible(); }, 1000));
    }
    content.setSize (200, 60);
    CHECK (! up->isVisible() && ! down->isVisible());
}
