#pragma once

/*  How a take is laid out in Guitar Pro's beats (notation-export.md 2.2).

    Guitar Pro stores no positions: a note starts where the lengths before it add
    up to. So onsets are what is rounded here, to a 48th of a beat, and every length
    is then the exact distance to fill, written as one value or as several tied ones.
    Rounding the lengths themselves let the error pile up along the bar.
*/

#include "PerformanceScore.h"

#include <array>
#include <vector>

namespace luthier
{

/** One length Guitar Pro can write. */
struct GuitarProLength
{
    int ticks = 0;             ///< 48 to the quarter note.
    const char* name = "";     ///< GPIF's NoteValue.
    int dots = 0;
    bool triplet = false;      ///< Three in the time of two.
};

/** Notes struck together, and how long they last. */
struct GuitarProBeat
{
    int start = 0, end = 0;    ///< Ticks from the start of the bar.
    std::vector<const ScoreNote*> notes;
    bool tiedIn = false;       ///< Goes on from the bar before.
    bool tiedOut = false;      ///< Goes on into the bar after.
};

struct GuitarProBar
{
    static constexpr int numVoices = 4;

    int ticks = 192;
    std::array<std::vector<GuitarProBeat>, numVoices> voices;
};

namespace GuitarProRhythm
{
    constexpr int kTicksPerBeat = 48;

    /** The fewest lengths that add up to `ticks`, the longest first. */
    std::vector<GuitarProLength> split (int ticks);

    /** The bars from `firstMeasure` to `lastMeasure`. A note that rounds to the bar
        line opens the next bar, one that rings over it is tied into the next bar,
        and what a fifth voice held joins the fourth. */
    std::vector<GuitarProBar> plan (const ScoreTrack& track, int firstMeasure, int lastMeasure);
}

} // namespace luthier
