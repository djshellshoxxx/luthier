/*  The phaser has two controls on one rate: SPEED, and EXT SPEED (0..127) for an
    expression pedal. A board restore writes both, in index order, so the stored
    default of an EXT SPEED nobody touched used to replace the saved SPEED. */

#include "TestFramework.h"
#include "../ReferencePedals/Board.h"
#include "../ReferencePedals/BoardState.h"
#include "../ReferencePedals/PedalRegistry.h"
#include "../ReferencePedals/Models/mxr_phase90_script.h"
#include <functional>

using namespace luthier::reference;
using models::MxrPhase90Script;

namespace
{
    enum { speed = 0, variant = 2, extSpeed = 9, hiss = 11, stereoMode = 12 };

    // The board owns the model; the newest one built is the one it renders.
    MxrPhase90Script* newest = nullptr;

    std::unique_ptr<IPedal> makePhaser()
    {
        auto phaser = std::make_unique<MxrPhase90Script>();
        newest = phaser.get();
        return phaser;
    }

    struct PhaserBoard
    {
        Board board;
        InstanceId id;
        double rate = 48000.0;

        PhaserBoard() { board.prepare (rate, 128); }

        bool add()
        {
            return board.model().apply (cmd::Add { MxrPhase90Script::descriptor().modelId, -1,
                                                   Placement::beforeExistingPre, 0, id })
                && board.model().apply (cmd::SetEnabled { id, true })
                && board.model().apply (cmd::SetBoardEnabled { true });
        }

        bool set (int index, float normalised) { return board.model().apply (cmd::SetParam { id, index, normalised }); }

        void prepare (double newRate) { rate = newRate; board.prepare (rate, 128); }

        /** The LFO rate the board is rendering, once swaps and ramps are over. */
        double lfoHz()
        {
            double left[128], right[128];
            const auto run = [&] (int blocks)
            {
                double cycles = 0.0;

                for (int b = 0; b < blocks; ++b)
                {
                    const double before = newest->modulationPhase();
                    std::fill_n (left, 128, 0.0);
                    std::fill_n (right, 128, 0.0);
                    board.processStereo (left, right, 128, Placement::beforeExistingPre);
                    const double advance = newest->modulationPhase() - before;
                    cycles += advance - std::floor (advance);
                }

                return cycles * rate / (blocks * 128.0);
            };

            run (150);
            return run (150);
        }
    };

    double scriptHz (double s) { return 0.3 * std::pow (25.0, s); }
    double blockHz (double s)  { return 0.3 * std::pow (16.0 / 0.3, s); }

    void checkRate (luthier::tests::TestContext& ctx, PhaserBoard& rig, double wanted, const char* after)
    {
        const double hz = rig.lfoHz();
        CHECK_MSG (std::abs (hz - wanted) < 0.01 * wanted,
                   juce::String ("LFO runs at ") + juce::String (hz, 3) + " Hz after " + after
                     + ", wanted " + juce::String (wanted, 3));
    }
}

LUTHIER_TEST (RefPedalPhaserSpeed, theSavedSpeedSurvivesEveryRestore)
{
    PedalRegistry::TestScope scope;
    CHECK (PedalRegistry::add (MxrPhase90Script::descriptor(), makePhaser, &MxrPhase90Script::prepareMemory));

    PhaserBoard rig;
    CHECK (rig.add());
    CHECK (rig.set (speed, 0.1f));
    checkRate (ctx, rig, scriptHz (0.1), "a knob move");

    rig.prepare (44100.0);
    checkRate (ctx, rig, scriptHz (0.1), "a sample-rate change");

    // Config parameters replace the running model.
    CHECK (rig.set (hiss, 1.0f));
    checkRate (ctx, rig, scriptHz (0.1), "a HISS change");
    CHECK (rig.set (stereoMode, 1.0f));
    checkRate (ctx, rig, scriptHz (0.1), "a STEREO MODE change");
    CHECK (rig.set (variant, 1.0f));
    checkRate (ctx, rig, blockHz (0.1), "a VARIANT change");
    CHECK (rig.set (variant, 0.0f));

    // Undo and redo rewrite every parameter of a model that keeps running.
    CHECK (rig.board.model().apply (cmd::SetTrim { rig.id, 1.0f, 0.0f }));
    CHECK (rig.board.model().undo());
    checkRate (ctx, rig, scriptHz (0.1), "an unrelated undo");
    CHECK (rig.board.model().redo());
    checkRate (ctx, rig, scriptHz (0.1), "an unrelated redo");

    CHECK (rig.board.model().apply (cmd::SetScene { 0, {} }));
    CHECK (rig.set (speed, 0.9f));
    checkRate (ctx, rig, scriptHz (0.9), "a second knob move");
    CHECK (rig.board.model().apply (cmd::ApplySnapshot { 0, {} }));
    checkRate (ctx, rig, scriptHz (0.1), "a snapshot recall");

    juce::String saved, error;
    CHECK_MSG (BoardState::save (rig.board.model(), saved, &error), error);
    PhaserBoard reopened;
    CHECK_MSG (BoardState::restore (reopened.board.model(), saved, &error), error);
    checkRate (ctx, reopened, scriptHz (0.1), "reopening the session");
}

/*  Nothing in the state says which of the two moved last. A session that was
    left on EXT SPEED has to keep loading at the rate it was saved with. */
LUTHIER_TEST (RefPedalPhaserSpeed, anExtSpeedOffItsDefaultStillSetsTheRestoredRate)
{
    PedalRegistry::TestScope scope;
    CHECK (PedalRegistry::add (MxrPhase90Script::descriptor(), makePhaser, &MxrPhase90Script::prepareMemory));

    PhaserBoard rig;
    CHECK (rig.add());
    CHECK (rig.set (speed, 0.1f));
    CHECK (rig.set (extSpeed, 0.8f));
    checkRate (ctx, rig, scriptHz (0.8), "an EXT SPEED move");

    CHECK (rig.board.model().apply (cmd::SetTrim { rig.id, 1.0f, 0.0f }));
    CHECK (rig.board.model().undo());
    checkRate (ctx, rig, scriptHz (0.8), "an unrelated undo");

    rig.prepare (44100.0);
    checkRate (ctx, rig, scriptHz (0.8), "a sample-rate change");

    juce::String saved, error;
    CHECK_MSG (BoardState::save (rig.board.model(), saved, &error), error);
    PhaserBoard reopened;
    CHECK_MSG (BoardState::restore (reopened.board.model(), saved, &error), error);
    checkRate (ctx, reopened, scriptHz (0.8), "reopening the session");
}

LUTHIER_TEST (RefPedalPhaserSpeed, anExtSpeedSweepDrivesTheRateThroughItsDefault)
{
    PedalRegistry::TestScope scope;
    CHECK (PedalRegistry::add (MxrPhase90Script::descriptor(), makePhaser, &MxrPhase90Script::prepareMemory));

    PhaserBoard rig;
    CHECK (rig.add());
    CHECK (rig.set (speed, 0.1f));

    // 64 is the default, and on the way through it is a position like any other.
    for (int cc : { 0, 32, 63, 64, 65, 100, 127, 64, 0 })
    {
        CHECK (rig.set (extSpeed, (float) cc / 127.0f));
        checkRate (ctx, rig, scriptHz (cc / 127.0), ("EXT SPEED " + juce::String (cc)).toRawUTF8());
    }
}
