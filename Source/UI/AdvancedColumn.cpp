#include "AdvancedColumn.h"
#include "PaintCache.h"
#include "Search/LiveControls.h"

namespace luthier
{
namespace
{
class Disclosure : public juce::Button
{
public:
    explicit Disclosure (const juce::String& heading) : juce::Button (heading)
    {
        setWantsKeyboardFocus (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setHeading (heading);
    }

    void setHeading (const juce::String& heading)
    {
        setName (heading);
        setTitle (heading + " section");
        setTooltip ("Expand or collapse " + heading + " (Enter or Space)");
        repaint();
    }

    void setExpanded (bool open)
    {
        if (expanded == open)
            return;
        expanded = open;
        repaint();
        if (auto* handler = getAccessibilityHandler())
            handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
    }

    std::function<void()> toggle, openMenu;

    void clicked (const juce::ModifierKeys& mods) override
    {
        if (mods.isPopupMenu())
            openMenu();
        else
            toggle();
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (isEnabled() && ! key.getModifiers().isAnyModifierKeyDown()
            && (key.isKeyCode (juce::KeyPress::returnKey) || key.isKeyCode (juce::KeyPress::spaceKey)))
        {
            toggle();
            return true;
        }
        return false;
    }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const auto bounds = getLocalBounds();
        plate.draw (g, bounds, getName().hashCode64(), [&] (juce::Graphics& image)
        {
            image.fillAll (Palette::background);
            LuthierLookAndFeel::drawSectionHeader (image, bounds.withTrimmedRight (18), getName());
            LuthierLookAndFeel::drawSeparator (image, bounds.withY (bounds.getBottom() - 2).withHeight (1));
        }, true);

        const bool focused = hasKeyboardFocus (false);
        LuthierLookAndFeel::drawChevron (g, { (float) bounds.getRight() - 9.0f, (float) bounds.getCentreY() },
                                         4.0f, expanded ? 2 : 1,
                                         over || down || focused ? Palette::accentBright : Palette::accent, 1.6f);
        if (focused)
        {
            g.setColour (Palette::accentBright);
            g.drawRoundedRectangle (bounds.toFloat().reduced (1.0f), Metrics::controlCorner, 1.5f);
        }
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        struct Handler : juce::AccessibilityHandler
        {
            explicit Handler (Disclosure& h)
                : juce::AccessibilityHandler (h, juce::AccessibilityRole::button,
                      juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [&h] { h.toggle(); })),
                  header (h) {}
            juce::AccessibleState getCurrentState() const override
            {
                const auto state = juce::AccessibilityHandler::getCurrentState().withExpandable();
                return header.expanded ? state.withExpanded() : state.withCollapsed();
            }
            juce::String getHelp() const override { return header.getTooltip(); }
            Disclosure& header;
        };
        return std::make_unique<Handler> (*this);
    }

private:
    bool expanded = true;
    PaintCache plate;
};
}

struct AdvancedColumn::Group
{
    struct Row { juce::Component* control; int height; };
    AdvancedSection id {};
    std::unique_ptr<Disclosure> header;
    std::unique_ptr<PanelHelpButton> help;
    struct Body : juce::Component
    {
        Body() { setInterceptsMouseClicks (false, true); setOpaque (true); }
        void paint (juce::Graphics& g) override { g.fillAll (Palette::background); }
    } body;
    std::vector<Row> rows;
};

AdvancedColumn::AdvancedColumn (const juce::String& title, AdvancedSectionState& s)
    : juce::Component (title), state (s)
{
    setOpaque (true);
    // The first column has controls above its first section.
    addAndMakeVisible (groups.add (new Group())->body);
}

AdvancedColumn::~AdvancedColumn() = default;

void AdvancedColumn::addSection (AdvancedSection id, const juce::String& heading)
{
    auto* group = groups.add (new Group());
    group->id = id;
    group->header = std::make_unique<Disclosure> (heading);
    group->header->toggle = [this, group] { setCollapsed (*group, ! state.isCollapsed (group->id)); };
    group->header->openMenu = [this, group] { showMenu (*group); };
    group->help = std::make_unique<PanelHelpButton> (heading);
    group->help->onHelp = [this] (const juce::String& topic) { if (onHelp) onHelp (topic); };
    search::SearchAnchors::tag (group->body, "columnSection:" + juce::String ((int) id),
                                [this, group] { setCollapsed (*group, false); });
    addAndMakeVisible (*group->header);
    addAndMakeVisible (*group->help);
    addAndMakeVisible (group->body);
}

void AdvancedColumn::addControl (juce::Component* control, int height)
{
    if (control == nullptr)
        return;
    auto* group = groups.getLast();
    group->body.addAndMakeVisible (control);
    group->rows.push_back ({ control, height });
}

void AdvancedColumn::addGap (int height)
{
    groups.getLast()->rows.push_back ({ nullptr, height });
}

void AdvancedColumn::setCollapsed (Group& group, bool collapsed)
{
    if (state.isCollapsed (group.id) != collapsed)
    {
        state.setCollapsed (group.id, collapsed);
        if (onLayoutEdit)
            onLayoutEdit();
    }
    layout (getWidth());
}

int AdvancedColumn::layout (int width)
{
    int y = Metrics::grid;
    const int innerWidth = juce::jmax (0, width - 2 * Metrics::grid);

    for (auto* group : groups)
    {
        const bool expanded = group->header == nullptr || ! state.isCollapsed (group->id);
        if (auto* header = group->header.get())
        {
            constexpr int height = 24;
            const int helpWidth = PanelHelpButton::kSize + Metrics::gridHalf;
            header->setBounds (Metrics::grid, y, juce::jmax (0, innerWidth - helpWidth), height);
            group->help->setBounds (width - Metrics::grid - PanelHelpButton::kSize,
                                   y + (height - PanelHelpButton::kSize) / 2 - 1,
                                   PanelHelpButton::kSize, PanelHelpButton::kSize);
            header->setExpanded (expanded);
            if (! expanded && group->body.hasKeyboardFocus (true))
                header->grabKeyboardFocus();
            y += height + Metrics::gridHalf;
        }

        group->body.setVisible (expanded);
        if (! expanded)
            continue;

        int bodyHeight = 0;
        for (const auto& row : group->rows)
        {
            if (row.control != nullptr)
                row.control->setBounds (0, bodyHeight, innerWidth, row.height);
            bodyHeight += row.height + Metrics::gridHalf;
        }
        group->body.setBounds (Metrics::grid, y, innerWidth, bodyHeight);
        y += bodyHeight;
    }

    const int height = y + Metrics::grid;
    setSize (width, height);
    return height;
}

void AdvancedColumn::resized() { layout (getWidth()); }
void AdvancedColumn::paint (juce::Graphics& g) { g.fillAll (Palette::background); }

juce::StringArray AdvancedColumn::getSections() const
{
    juce::StringArray result;
    for (auto* group : groups)
        if (group->header != nullptr)
            result.add (group->header->getName());
    return result;
}

juce::String AdvancedColumn::getSectionContaining (const juce::Component* component) const
{
    for (auto* group : groups)
        if (component != nullptr && group->header != nullptr
            && (component == group->header.get() || component == group->help.get()
                || component == &group->body || group->body.isParentOf (component)))
            return group->header->getName();
    return {};
}

int AdvancedColumn::revealSection (const juce::String& heading)
{
    for (auto* group : groups)
        if (group->header != nullptr && group->header->getName().equalsIgnoreCase (heading))
        {
            setCollapsed (*group, false);
            return group->header->getY();
        }
    return -1;
}

void AdvancedColumn::renameSection (const juce::String& from, const juce::String& to)
{
    for (auto* group : groups)
        if (group->header != nullptr && group->header->getName() == from)
        {
            group->header->setHeading (to);
            group->help->setTopic (to);
            return;
        }
}

void AdvancedColumn::appendHelpButtons (std::vector<PanelHelpButton*>& result) const
{
    for (auto* group : groups)
        if (group->help != nullptr)
            result.push_back (group->help.get());
}

void AdvancedColumn::showMenu (Group& group)
{
    const auto heading = group.header->getName();
    juce::PopupMenu menu;
    menu.addItem (1, state.isCollapsed (group.id) ? "Expand " + heading : "Collapse " + heading);
    menu.addItem (2, "Docs: " + heading);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (group.header.get()),
                        [safe = juce::Component::SafePointer<AdvancedColumn> (this), target = &group] (int result)
    {
        if (safe == nullptr)
            return;
        if (result == 1)
            safe->setCollapsed (*target, ! safe->state.isCollapsed (target->id));
        else if (result == 2 && safe->onHelp)
            safe->onHelp (target->header->getName());
    });
}

void AdvancedColumn::mouseDown (const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu())
        for (int i = groups.size(); --i >= 0;)
            if (auto* group = groups[i]; group->header != nullptr && event.y >= group->header->getY())
            {
                showMenu (*group);
                return;
            }
}
} // namespace luthier
