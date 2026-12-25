// OWNER: WP17
#pragma once
#include "../../ReferencePedals/BoardTypes.h"
#include <juce_core/juce_core.h>

namespace luthier::reference
{
/*  What the board did to protect the sound without being asked, in words for the
    status line. Message thread. */
class BoardNotice final
{
public:
    /** How long a loss of MIDI stays on the line after the last lost message. */
    static constexpr double kMidiSeconds = 10.0;

    /** The same for an overload: the board remembers one until it is prepared
        again, long after the player has dealt with it. */
    static constexpr double kCpuSeconds = 60.0;

    /** The most serious thing the player should know now, or empty. */
    juce::String update (const BoardMeters&, double nowSeconds);

private:
    bool started = false;
    uint32_t midiSeen = 0;
    double midiUntil = 0.0, cpuUntil = 0.0;
    bool overloadSeen = false;
};
} // namespace luthier::reference
