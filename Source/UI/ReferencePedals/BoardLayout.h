// OWNER: WP17
// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>

namespace luthier::reference::BoardLayout
{
constexpr int minimumDrawerHeight = 160;
constexpr int maximumDrawerHeight = 420;
constexpr int gripHeight = 6;

struct Dock
{
    juce::Rectangle<int> drawer, instrument;
};

// A short editor retains its normal instrument layout behind the collapsible
// strip. A taller editor makes room for the strip without overlap.
inline Dock dock (juce::Rectangle<int> body, int desired, int editorHeight, int minimumEditorHeight)
{
    auto instrument = body;
    const auto drawer = body.removeFromBottom (juce::jlimit (0, body.getHeight(), desired));
    instrument.removeFromBottom (juce::jmin (drawer.getHeight(), juce::jmax (0, editorHeight - minimumEditorHeight)));
    return { drawer, instrument };
}

struct Toolbar
{
    // Order matches the logical tab order in BoardRoot.
    static constexpr std::array<int, 19> widths {
        100, 55, 50, 50, 90, 95, 160, 105, 155, 100, 75, 40, 28, 40, 28, 65, 45, 65, 110
    };
    std::array<juce::Rectangle<int>, widths.size()> controls;
    int width = 0, height = 0;
};

inline Toolbar toolbar (int availableWidth, bool compact)
{
    Toolbar result;
    constexpr int gap = 4;
    const int controlHeight = compact ? 28 : 36;
    int x = gap, y = gap;
    for (size_t i = 0; i < result.controls.size(); ++i)
    {
        const int w = Toolbar::widths[i];
        // Narrow floating windows keep one horizontally scrollable row so
        // that four rows of tools never consume the canvas.
        if (availableWidth >= 760 && x > gap && x + w + gap > availableWidth)
        {
            x = gap;
            y += controlHeight + gap;
        }
        result.controls[i] = { x, y, w, controlHeight };
        x += w + gap;
        result.width = juce::jmax (result.width, x);
    }
    result.height = y + controlHeight + gap;
    return result;
}

inline float fitZoom (juce::Rectangle<int> viewport, juce::Rectangle<int> canvas)
{
    if (viewport.isEmpty() || canvas.isEmpty())
        return 1.0f;
    return juce::jlimit (0.5f, 2.0f, juce::jmin ((float) viewport.getWidth() / canvas.getWidth(),
                                                (float) viewport.getHeight() / canvas.getHeight()));
}
}
