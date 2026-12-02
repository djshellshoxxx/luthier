// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#include "TestFramework.h"
#include "../UI/EditorSize.h"

using namespace luthier;
using namespace luthier::tests;

LUTHIER_TEST (EditorRestore, constrainsSavedSizeInLogicalDisplayCoordinates)
{
    const juce::Rectangle<int> leftMonitor { -1920, 40, 1920, 1000 };
    const auto anchored = EditorSize::availableFrom (leftMonitor, { -1800, 100 });
    CHECK (anchored == juce::Rectangle<int> (-1800, 100, 1800, 940));
    CHECK (EditorSize::fit (2400, 1440, anchored, 1.0) == juce::Point<int> (1566, 940));
    CHECK (EditorSize::availableFrom (leftMonitor, { -2200, 0 }) == leftMonitor);
    CHECK (EditorSize::availableFrom (leftMonitor, { 42, 1200 }) == juce::Rectangle<int> (-1, 1039, 1, 1));
    const auto large = EditorSize::fit (2400, 1440, leftMonitor, 1.0);
    CHECK (large == juce::Point<int> (1666, 1000));
    CHECK (EditorSize::fit (2400, 1440, leftMonitor.translated (3840, -500), 1.0) == large);

    CHECK (EditorSize::fit (1200, 720, leftMonitor, 1.0) == juce::Point<int> (1200, 720));
    CHECK (EditorSize::fit (1280, 900, leftMonitor, 1.0) == juce::Point<int> (1280, 768));
    CHECK (EditorSize::fit (2400, 1440, { 0, 0, 1575, 1000 }, 1.5) == juce::Point<int> (1050, 630));

    // Below 1000 points the existing Advanced layout falls back to Easy.
    CHECK (EditorSize::fit (1600, 960, { 80, -600, 960, 580 }, 1.0) == juce::Point<int> (960, 576));
    CHECK (EditorSize::fit (1600, 960, { 0, 0, 600, 400 }, 0.75) == juce::Point<int> (940, 564));
    // A rounded 5:3 pair must survive repeated openings without losing a point.
    CHECK (EditorSize::fit (1202, 721, leftMonitor, 1.0) == juce::Point<int> (1202, 721));
    CHECK (EditorSize::fit (-1, 0, {}, 1.0) == juce::Point<int> (940, 564));
    CHECK (EditorSize::fit (999999, 999999, {}, 1.0) == juce::Point<int> (2400, 1440));
}
