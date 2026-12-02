// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary
#pragma once

#include <juce_graphics/juce_graphics.h>
#include <cmath>

namespace luthier::EditorSize
{
constexpr int defaultWidth = 1200, defaultHeight = 720;
constexpr int minimumWidth = 940, minimumHeight = 560;
constexpr int maximumWidth = 2400, maximumHeight = 1440;

/** The host owns the top-left of an attached editor. Its remaining space can
    be smaller than the monitor, including on monitors with negative origins. */
inline juce::Rectangle<int> availableFrom (juce::Rectangle<int> userArea, juce::Point<int> editorCorner)
{
    if (userArea.isEmpty())
        return {};

    const int left = juce::jlimit (userArea.getX(), userArea.getRight() - 1, editorCorner.x);
    const int top = juce::jlimit (userArea.getY(), userArea.getBottom() - 1, editorCorner.y);
    return juce::Rectangle<int>::leftTopRightBottom (left, top, userArea.getRight(), userArea.getBottom());
}

/** Editor and display dimensions are logical points. The host owns the window
    position; userArea may start on either side of the desktop origin. */
inline juce::Point<int> fit (int savedWidth, int savedHeight, juce::Rectangle<int> userArea, double scale)
{
    constexpr double aspect = (double) defaultWidth / defaultHeight;
    double width = juce::jlimit (minimumWidth, maximumWidth, savedWidth);
    double height = juce::jlimit (minimumHeight, maximumHeight, savedHeight);
    if (! userArea.isEmpty() && std::isfinite (scale) && scale > 0.0)
    {
        width = std::min (width, std::floor (userArea.getWidth() / scale));
        height = std::min (height, std::floor (userArea.getHeight() / scale));
    }

    // A smaller screen can force Easy mode. Preserve the existing usable
    // minimum even if the display is physically smaller than the Easy layout.
    if (juce::roundToInt (width / aspect) > height)
        width = std::floor (height * aspect);
    const int fittedWidth = std::max (minimumWidth, (int) width);
    return { fittedWidth, juce::roundToInt (fittedWidth / aspect) };
}
}
