#pragma once

#include <juce_core/juce_core.h>
#include <atomic>

namespace luthier
{
// Bit positions are part of the preset format. Append new sections without
// renumbering existing ones; translated and dynamically renamed headings share an ID.
enum class AdvancedSection
{
    temperament = 0, body = 1, strings = 2, stringSet = 3, tuningRealism = 4,
    selectedString = 5, neck = 6, sympathetic = 7, bridge = 8, pickups = 9,
    circuit = 10, pedalboard = 11, playingHand = 12, stringNoise = 13,
    amplifier = 14, effectsLoop = 15, microphones = 16, room = 17, sustain = 18,
    performance = 19, humanise = 20, master = 21
};

class AdvancedSectionState
{
public:
    static constexpr const char* property = "collapsedColumnSections";

    int getMask() const noexcept { return bits.load (std::memory_order_relaxed); }

    bool isCollapsed (AdvancedSection id) const noexcept
    {
        return (getMask() & bit (id)) != 0;
    }

    void setCollapsed (AdvancedSection id, bool collapsed) noexcept
    {
        if (collapsed)
            bits.fetch_or (bit (id), std::memory_order_relaxed);
        else
            bits.fetch_and (~bit (id), std::memory_order_relaxed);
    }

    void writeToPreset (juce::DynamicObject& preset) const
    {
        if (const int mask = getMask(); mask != 0)
            preset.setProperty (property, mask);
        else
            preset.removeProperty (property);
    }

    void restore (const juce::var& value)
    {
        // Absent in older presets. Preserve unrecognised bits from newer builds.
        const auto n = value.isInt() || value.isInt64() ? static_cast<juce::int64> (value) : 0;
        bits.store (n >= 0 && n <= 0x7fffffff ? static_cast<int> (n) : 0, std::memory_order_relaxed);
    }

private:
    static int bit (AdvancedSection id) noexcept { return 1 << static_cast<int> (id); }
    std::atomic<int> bits { 0 };
};
} // namespace luthier
