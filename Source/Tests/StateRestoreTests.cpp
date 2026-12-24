/*  A host handing a live instance a state it must refuse, or one from another
    session (error-recovery.md 0.2, state-model.md 1 and 8.1). */

#include "TestFramework.h"

#include "../PluginProcessor.h"
#include "../ReferencePedals/BoardState.h"
#include "../Support/ErrorLog.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    struct ScopedDiagnostics
    {
        ScopedDiagnostics()  { folder.createDirectory(); ErrorLog::setFolderForTesting (folder); }
        ~ScopedDiagnostics() { ErrorLog::setFolderForTesting ({}); folder.deleteRecursively(); }

        juce::Array<juce::File> backups() const
        {
            return folder.findChildFiles (juce::File::findFiles, false, "state-backup-*.json");
        }

        juce::File folder { juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("luthier-state-restore-" + juce::Uuid().toString()) };
    };

    juce::String stateText (LuthierAudioProcessor& p)
    {
        juce::MemoryBlock block;
        p.getStateInformation (block);
        return LuthierAudioProcessor::stateBlobToText (block.getData(), (int) block.getSize());
    }

    void restore (LuthierAudioProcessor& p, const juce::String& json,
                  LuthierAudioProcessor::RestoreScope scope = LuthierAudioProcessor::RestoreScope::full)
    {
        p.restoreState (json.toRawUTF8(), (int) json.getNumBytesAsUTF8(), scope);
    }

    void setGain (LuthierAudioProcessor& p, float normalised)
    {
        p.getState().getParameter (ParamIDs::ampGain)->setValueNotifyingHost (normalised);
    }

    float gain (LuthierAudioProcessor& p) { return p.getState().getParameter (ParamIDs::ampGain)->getValue(); }
}

//==============================================================================
/*  The strict pedalboard extractor refuses documents that the JSON parser takes
    (a null board, a repeated key anywhere, a board over 256 KB). Refusing one
    used to leave the instance on its own sound with nothing said, and the next
    project save replaced the only copy of the original. */
LUTHIER_TEST (StateRestore, aStateRefusedForItsBoardIsKeptAndReported)
{
    ScopedDiagnostics diagnostics;

    LuthierAudioProcessor processor;
    processor.prepareToPlay (kSr, kBlock);
    setGain (processor, 0.9f);
    const auto good = stateText (processor);

    auto withBoard = [&good] (const juce::var& board)
    {
        auto state = juce::JSON::parse (good);
        state.getDynamicObject()->setProperty ("referencePedals", board);
        return juce::JSON::toString (state, true);
    };

    auto* huge = new juce::DynamicObject();
    huge->setProperty ("schema", 1);
    huge->setProperty ("unknown", juce::String::repeatedString ("x", (int) reference::BoardState::maxBytes));

    const juce::StringArray refused { withBoard (juce::var()),
                                      "{\"clickToMain\":false," + good.trimStart().substring (1),
                                      withBoard (juce::var (huge)) };

    setGain (processor, 0.2f);
    processor.takeStateWarnings();
    int kept = 0;

    for (const auto& json : refused)
    {
        CHECK (juce::JSON::parse (json).hasProperty ("preset"));

        restore (processor, json);
        CHECK_NEAR (gain (processor), 0.2, 1.0e-4);
        CHECK_MSG (processor.takeStateWarnings().joinIntoString ("|").contains ("could not be read"),
                   "refusal " + juce::String (kept) + " was silent");

        const auto backups = diagnostics.backups();
        CHECK_MSG (backups.size() == ++kept, juce::String (backups.size()) + " backups after " + juce::String (kept) + " refusals");

        bool found = false;
        for (const auto& file : backups)
            found = found || file.loadFileAsString() == json;
        CHECK_MSG (found, "no backup holds refusal " + juce::String (kept));

        // An undo or A/B blob is this instance's own, never the user's project.
        restore (processor, json, LuthierAudioProcessor::RestoreScope::soundOnly);
        CHECK (diagnostics.backups().size() == kept);
        CHECK (processor.takeStateWarnings().isEmpty());
    }
}

//==============================================================================
/*  The A/B buffers belong to the session that filled them. */
LUTHIER_TEST (StateRestore, anotherSessionsStateClearsTheCompare)
{
    ScopedDiagnostics diagnostics;

    LuthierAudioProcessor processor;
    processor.prepareToPlay (kSr, kBlock);
    setGain (processor, 0.7f);
    const auto other = stateText (processor);

    setGain (processor, 0.2f);
    processor.setSlotBActive (true);
    setGain (processor, 0.9f);
    processor.setSlotBActive (false);
    CHECK_NEAR (gain (processor), 0.2, 1.0e-4);
    processor.takeStateNotices();

    // A state that is refused leaves the compare alone.
    restore (processor, "{\"clickToMain\":false," + other.trimStart().substring (1));
    CHECK (processor.takeStateNotices().isEmpty());
    processor.setSlotBActive (true);
    CHECK_NEAR (gain (processor), 0.9, 1.0e-4);
    processor.setSlotBActive (false);
    processor.takeStateNotices();

    restore (processor, other);
    CHECK_NEAR (gain (processor), 0.7, 1.0e-4);
    CHECK (! processor.isSlotBActive());
    CHECK_MSG (processor.takeStateNotices().joinIntoString ("|").contains ("A/B cleared"), "the compare went silently");

    processor.setSlotBActive (true);
    CHECK_MSG (std::abs (gain (processor) - 0.7f) < 1.0e-4f,
               "B recalled the previous session's sound: gain " + juce::String (gain (processor)));
    CHECK (processor.takeStateNotices().joinIntoString ("|").contains ("B slot is empty"));
    processor.setSlotBActive (false);
    CHECK_NEAR (gain (processor), 0.7, 1.0e-4);

    // With nothing being compared there is nothing to say.
    LuthierAudioProcessor fresh;
    fresh.prepareToPlay (kSr, kBlock);
    restore (fresh, other);
    CHECK (! fresh.takeStateNotices().joinIntoString ("|").contains ("A/B cleared"));
}
