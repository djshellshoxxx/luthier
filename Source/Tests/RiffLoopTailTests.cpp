// A note held to the end of a looped riff ends there: its off sits on the loop
// point, which no span of the pass reaches.
#include "TestFramework.h"
#include "../Riffs/RiffPlayer.h"
#include "../Riffs/RiffCompiler.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 480;                    // 0.02 beats at 120
    constexpr double kBlocksPerBeat = 50.0;

    std::shared_ptr<const CompiledRiff> riffOf (std::vector<ScoreNote> notes)
    {
        Riff riff;
        riff.meta.id = "test.lick.loop-tail-1";
        riff.meta.name = "Loop Tail";
        riff.meta.created = riff.meta.modified = "2026-12-24T00:00:00Z";
        riff.meta.versionCreated = riff.meta.versionModified = "1.3.0";
        riff.genre = "blues";
        riff.keyRoot = "A";
        riff.scale = "minor_pentatonic";
        riff.tempoBpm = 120.0;
        riff.lengthBeats = 4.0;
        riff.notes = std::move (notes);
        riff.updatePitches();
        riff.techniques = riff.computeTechniques();
        return RiffCompiler::compile (riff, {}, GuitarSpecSummary::forRiff (riff));
    }

    ScoreNote note (double beat, double beats, int stringIndex, int fret)
    {
        ScoreNote n;
        n.startBeat = beat;
        n.durationBeats = beats;
        n.stringIndex = stringIndex;
        n.fret = fret;
        n.velocity = 0.8;
        return n;
    }

    void run (RiffPlayer& player, double beats)
    {
        RiffPlayer::Output out;

        for (int b = 0; b < (int) (beats * kBlocksPerBeat); ++b)
        {
            out.clear();
            player.renderSubBlock (kBlock, 0.0, false, 0.0, out);
        }
    }
}

LUTHIER_TEST (RiffLoopTail, aNoteHeldToTheLoopPointEndsThere)
{
    RiffPlayer player;
    player.prepare (kSr);
    player.setCompiled (riffOf ({ note (1.0, 1.0, 1, 5), note (3.0, 1.0, 2, 7) }), true);
    player.setLooping (true);
    player.play();

    run (player, 3.5);
    CHECK (player.getSoundingMask() == (1 << 2));

    run (player, 1.0);   // beat 0.5 of the second pass, before any note
    CHECK (player.getLoopCount() == 1);
    CHECK_MSG (player.getSoundingMask() == 0, "still ringing: mask " + juce::String (player.getSoundingMask()));
}

LUTHIER_TEST (RiffLoopTail, aStringStruckAgainOnTheFirstBeatKeepsItsNewNote)
{
    RiffPlayer player;
    player.prepare (kSr);
    player.setCompiled (riffOf ({ note (0.0, 1.0, 2, 5), note (3.0, 1.0, 2, 7) }), true);
    player.setLooping (true);
    player.play();

    run (player, 4.5);   // inside the second pass's first note
    CHECK (player.getLoopCount() == 1);
    CHECK (player.getSoundingMask() == (1 << 2));

    run (player, 1.0);   // and it ends where it is written to
    CHECK (player.getSoundingMask() == 0);
}
