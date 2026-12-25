#pragma once

/*  The chords of a Tune in its score (tab-export.md 1.2 steps 1 and 2).

    A section with rhythm on is played offline through its own RhythmEngine, so
    the tab is strummed or picked as playback is; one with rhythm off, or with
    no pattern the libraries hold, is voiced as block chords by the
    RubricVoicer. Humanise is off and the engine's seed fixed, so the same tune
    always gives the same notes.

    Notation simplifications: every string of a stroke is written on the
    stroke's grid beat; a stroke lasts until the next one, and no further than
    its chord or bar; a block chord held over a bar line is tied.

    The writers read track 0 only, so chords share it with the melody, in a
    voice of their own. Melody wins: a chord note wanting a string the melody
    uses at any point while it lasts moves to a free string within reach, or
    else is left out and counted.

    Worker or message thread; allocates freely.
*/

#include "TuneMidi.h"

namespace luthier
{

/** Call after the melody is in `score`'s measures: the melody is read from
    there, and the tuning from its track. */
void addTuneChords (const Tune& tune, PerformanceScore& score, int maxFret, TuneScoreReport& report);

} // namespace luthier
