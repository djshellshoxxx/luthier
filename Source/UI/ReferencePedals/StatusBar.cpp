// OWNER: WP17
#include "StatusBar.h"

namespace luthier::reference
{
juce::String BoardNotice::update (const BoardMeters& meters, double nowSeconds)
{
    // What was lost before the board was opened is over.
    if (started && meters.midiDropped != midiSeen)
        midiUntil = nowSeconds + kMidiSeconds;

    started = true;
    midiSeen = meters.midiDropped;

    const bool overload = meters.cpuGovernorFailed || meters.cpuEcoApplied;

    if (overload && ! overloadSeen)
        cpuUntil = nowSeconds + kCpuSeconds;

    overloadSeen = overload;

    if (meters.preparationFailed)
        return "The board could not be prepared and passes the sound through. Undo the last change or remove a pedal.";

    if (meters.fbFault || meters.fbTripped)
        return "Feedback got too loud and was shut off. Turn its gain down, then switch it off and on in Settings.";

    if (meters.cpuGovernorFailed && nowSeconds < cpuUntil)
        return "The computer cannot keep up with this board. Turn off or remove a pedal.";

    if (meters.cpuEcoApplied && nowSeconds < cpuUntil)
        return "The computer could not keep up, so pedal quality was set to Eco. Undo brings it back.";

    if (nowSeconds < midiUntil)
        return "Too much MIDI at once: some messages were lost.";

    return {};
}
} // namespace luthier::reference
