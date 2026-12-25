#pragma once

/*  Whether a part can be played at all (error-recovery.md 5: "Part-acoustics
    mapping produces invalid coefficients: refuse the swap").

    This is not a check on taste. workshop-ui.md 5 lets a user who wants a 20 H
    pickup have one, so an extreme but finite value passes; only what cannot
    exist is refused - a number that is not finite, a negative mass, a neck of
    no length. A value the mapping already reads as "not stated" (a zero gauge
    or capacitance) passes too.

    Message thread only.
*/

#include "PartAcoustics.h"

namespace luthier
{

/** Why the part cannot be used, for the log; empty if it can. */
juce::String validatePart (const Part& part);

/** The backstop: true if every number the engine takes from the mapping is finite. */
bool isFinite (const DerivedAcoustics& derived);

/** error-recovery.md 5's banner for a refused part. */
juce::String describeUnusablePart (const juce::String& partName);

} // namespace luthier
