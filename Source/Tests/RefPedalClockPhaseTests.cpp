// MIDI_EXPRESSION.md 3.3, 3.5: under MIDI clock the beat is where the song is,
// not how long the plugin has been loaded.
#include "TestFramework.h"
#include "../ReferencePedals/Midi/ClockSync.h"

using namespace luthier::reference;
using namespace luthier::reference::midi;

namespace
{
/** A sequencer: 24 clocks per beat, rendered in blocks of 256. */
struct Bench
{
    static constexpr int block = 256;
    double sr = 48000, bpm = 120;
    ClockSync clock;
    RouteOut out;
    int64_t now = 0;
    double nextClock = 0;

    Bench() { clock.prepare (sr); }

    /** The beat at the start of the last block, after `beats` more beats. */
    double run (double beats, std::initializer_list<int> statuses = {}, int spp = 0, double jitterMs = 0)
    {
        const int64_t end = now + (int64_t) (beats * 60 / bpm * sr);
        bool first = true;
        int n = 0;
        while (now < end)
        {
            out.clear();
            clock.begin ({}, TempoSource::MidiClock, 97, now, out);
            if (first)
                for (int s : statuses) clock.event ((uint8_t) s, (uint8_t) (spp & 127), (uint8_t) (spp >> 7), now, out);
            first = false;
            for (; nextClock < (double) (now + block); nextClock += 60 * sr / (24 * bpm))
                clock.event (0xf8, 0, 0, std::max (now, (int64_t) (nextClock + ((n++ & 1) ? jitterMs : 0) * sr / 1000)), out);
            clock.finish (now + block, out);
            now += block;
        }
        return out.time.ppq;
    }
};
}

LUTHIER_TEST (RefPedalClockPhase, startPutsTheBeatAtZeroWheneverItComes)
{
    for (double idle : { 2.0, 3.37, 7.81 })
    {
        Bench b;
        b.run (idle); // clocks run before Start
        const double before = b.nextClock;
        const double ppq = b.run (8, { 0xfa });
        const double expected = ((double) (b.now - Bench::block) - before) / (b.sr * 60 / b.bpm);
        CHECK_NEAR (ppq, expected, 0.01);
    }
}

LUTHIER_TEST (RefPedalClockPhase, continueResumesFromTheSongPosition)
{
    Bench b;
    b.run (4, { 0xfa });
    b.run (1.3, { 0xfc });
    const double before = b.nextClock;
    const double ppq = b.run (2, { 0xf2, 0xfb }, 4 * 4 * 9); // bar 10
    const double expected = 36 + ((double) (b.now - Bench::block) - before) / (b.sr * 60 / b.bpm);
    CHECK_NEAR (ppq, expected, 0.01);
}

LUTHIER_TEST (RefPedalClockPhase, aLongJitteryRunDoesNotDrift)
{
    Bench b;
    b.run (2.4);
    const double before = b.nextClock;
    const double ppq = b.run (400, { 0xfa }, 0, 1.0);
    const double expected = ((double) (b.now - Bench::block) - before) / (b.sr * 60 / b.bpm);
    CHECK_NEAR (ppq, expected, 0.02);
}
