// OWNER: WP17
// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary
#include "TestFramework.h"
#include "../UI/EditorSize.h"
#include "../UI/ReferencePedals/BoardLayout.h"

using namespace luthier;
using namespace luthier::tests;

LUTHIER_TEST (BoardDockLayout, drawerAndToolbarRemainReachable)
{
    using namespace reference::BoardLayout;
    for (const auto size : std::array<juce::Point<int>, 4> {{
             { 940, 564 }, { 1200, 720 }, { 1566, 940 }, { 1666, 1000 } }})
    {
        const juce::Rectangle<int> body (0, 48, size.x, size.y - 48 - 18 - 32);
        for (int desired : { 0, minimumDrawerHeight, 232, maximumDrawerHeight })
        {
            const auto layout = dock (body, desired, size.y, EditorSize::minimumHeight);
            CHECK (layout.drawer.getBottom() == body.getBottom());
            CHECK (layout.drawer.getHeight() == desired);
            CHECK (layout.instrument.getHeight() >= EditorSize::minimumHeight - 48 - 18 - 32);
            CHECK (desired > 0 || layout.instrument == body);
        }
        const auto tools = toolbar (size.x, true);
        CHECK (tools.width <= size.x);
        CHECK (tools.height + gripHeight + 20 < minimumDrawerHeight);
        for (size_t i = 0; i < tools.controls.size(); ++i)
        {
            const auto button = tools.controls[i];
            CHECK (button.getX() >= 0 && button.getRight() <= size.x);
            CHECK (button.getY() >= 0 && button.getBottom() <= tools.height);
            for (size_t j = 0; j < i; ++j)
                CHECK (! button.intersects (tools.controls[j]));
        }
    }

    const auto narrow = toolbar (480, false);
    CHECK (narrow.width > 480 && narrow.height == narrow.controls.front().getHeight() + 8);
    CHECK_NEAR (fitZoom ({ 0, 0, 900, 150 }, { 0, 0, 1100, 300 }), 0.5f, 0.00001f);
    CHECK_NEAR (fitZoom ({ 0, 0, 825, 600 }, { 0, 0, 1100, 300 }), 0.75f, 0.00001f);
    CHECK_NEAR (fitZoom ({ 0, 0, 2000, 1200 }, { 0, 0, 500, 200 }), 2.0f, 0.00001f);
}
