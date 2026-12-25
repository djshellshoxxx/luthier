/*  midi-learn.md: removing and clearing global mappings for good (G7 part 1),
    the mappings list on Options > MIDI (section 3), and one source driving
    several controls (section 0.4, LEARN-08). */
#include "TestFramework.h"
#include "../PluginProcessor.h"
#include "../UI/MidiMappingActions.h"
#include "../Parameters.h"
#include "../UI/OptionsPages.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    struct ScopedGlobalMappingsFile
    {
        ScopedGlobalMappingsFile()
            : file (juce::File::createTempFile ("midi-global.json"))
        {
            MidiLearnManager::setGlobalMappingsFileForTesting (file);
        }

        ~ScopedGlobalMappingsFile()
        {
            MidiLearnManager::setGlobalMappingsFileForTesting ({});
            file.deleteFile();
        }

        juce::String text() const { return file.loadFileAsString(); }
        juce::File file;
    };

    template <typename Type>
    Type* findChild (juce::Component& root, std::function<bool (Type&)> matches = {})
    {
        for (auto* child : root.getChildren())
        {
            if (auto* typed = dynamic_cast<Type*> (child))
                if (! matches || matches (*typed))
                    return typed;

            if (auto* found = findChild<Type> (*child, matches))
                return found;
        }

        return nullptr;
    }

    juce::TextButton* buttonStarting (juce::Component& root, const juce::String& start)
    {
        return findChild<juce::TextButton> (root, [&start] (juce::TextButton& b)
        {
            return b.isVisible() && b.getButtonText().startsWith (start);
        });
    }

    float valueOf (LuthierAudioProcessor& p, const char* id)
    {
        return p.getState().getParameter (id)->getValue();
    }

    void sendCc (MidiLearnManager& learn, int cc, int value, int channel = 1)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::controllerEvent (channel, cc, value), 0);
        learn.processMidi (midi);
    }

    void makeGlobal (MidiLearnManager& learn, const char* id, int cc)
    {
        learn.addMapping (id, cc);
        learn.setMappingGlobal (id, true);
    }
}

//==============================================================================
LUTHIER_TEST (MidiLearnGlobal, aRemovedGlobalMappingStaysRemoved)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();

    makeGlobal (learn, ParamIDs::ampGain, 88);
    learn.removeMappingForParameter (ParamIDs::ampGain);

    CHECK (! global.text().contains (ParamIDs::ampGain));

    learn.fromVar ({});
    CHECK_MSG (learn.getCcForParameter (ParamIDs::ampGain) < 0, "it came back on a state restore");

    MidiLearnManager second (processor.getState());
    second.fromVar ({});
    CHECK_MSG (second.getNumMappings() == 0, "it came back in a new instance");
}

LUTHIER_TEST (MidiLearnGlobal, undoingARemovalPutsTheMappingBackInTheUsersFile)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();

    makeGlobal (learn, ParamIDs::ampGain, 88);
    MidiMappingActions::remove (processor, ParamIDs::ampGain);
    CHECK (learn.getCcForParameter (ParamIDs::ampGain) < 0);
    CHECK (! global.text().contains (ParamIDs::ampGain));

    processor.undo();
    CHECK (learn.getCcForParameter (ParamIDs::ampGain) == 88);
    CHECK (learn.isMappingGlobal (ParamIDs::ampGain));
    CHECK_MSG (global.text().contains (ParamIDs::ampGain), "other projects have lost it");

    processor.redo();
    CHECK (learn.getCcForParameter (ParamIDs::ampGain) < 0);
    CHECK (! global.text().contains (ParamIDs::ampGain));
}

LUTHIER_TEST (MidiLearnGlobal, undoingTheRemovalOfAnUnflaggedCopyRestoresTheFile)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();

    // Learned again with the same knob, the mapping here is no longer flagged.
    makeGlobal (learn, ParamIDs::ampGain, 88);
    learn.setMappingRange (ParamIDs::ampGain, 0.25, 0.5, true);
    const auto file = global.text();
    learn.addMapping (ParamIDs::ampGain, 88);
    CHECK (! learn.isMappingGlobal (ParamIDs::ampGain));

    MidiMappingActions::remove (processor, ParamIDs::ampGain);
    CHECK (! global.text().contains (ParamIDs::ampGain));
    processor.undo();
    CHECK (learn.getCcForParameter (ParamIDs::ampGain) == 88);
    CHECK_MSG (global.text() == file, "the user's file is not what it was");

    // A session mapping on another knob leaves the file alone both ways.
    learn.addMapping (ParamIDs::ampGain, 20);
    MidiMappingActions::remove (processor, ParamIDs::ampGain);
    CHECK (global.text() == file);
    processor.undo();
    CHECK (learn.getCcForParameter (ParamIDs::ampGain) == 20);
    CHECK (global.text() == file);
}

LUTHIER_TEST (MidiLearnGlobal, removingByCcAndFromAnOlderInstanceSticks)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;

    makeGlobal (processor.getMidiLearn(), ParamIDs::ampGain, 88);

    LuthierAudioProcessor other;   // open before the removal
    processor.getMidiLearn().removeMappingForCc (88);

    CHECK (! global.text().contains (ParamIDs::ampGain));

    other.getMidiLearn().fromVar ({});
    CHECK_MSG (other.getMidiLearn().getNumMappings() == 0, "the already open instance brought it back");
}

LUTHIER_TEST (MidiLearnGlobal, anUnflaggedCopyOfAGlobalMappingIsRemovedWithIt)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();

    learn.addMapping (ParamIDs::ampGain, 88);
    const auto savedBeforeItWasGlobal = learn.toVar();
    learn.setMappingGlobal (ParamIDs::ampGain, true);

    learn.fromVar (savedBeforeItWasGlobal);
    CHECK (learn.isMappingGlobal (ParamIDs::ampGain));
    learn.removeMappingForParameter (ParamIDs::ampGain);
    CHECK (! global.text().contains (ParamIDs::ampGain));
}

LUTHIER_TEST (MidiLearnGlobal, resetKeepsTheUsersGlobalMappings)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();

    makeGlobal (learn, ParamIDs::ampGain, 88);
    learn.addMapping (ParamIDs::ampBass, 22);

    processor.resetEverything();

    CHECK (learn.getCcForParameter (ParamIDs::ampBass) < 0);
    CHECK_MSG (learn.getCcForParameter (ParamIDs::ampGain) == 88, "Reset dropped a global mapping");
    CHECK (global.text().contains (ParamIDs::ampGain));
}

LUTHIER_TEST (MidiLearnGlobal, rangeAndInvertRoundTripThroughSessionAndGlobalFile)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();

    makeGlobal (learn, ParamIDs::ampGain, 88);
    learn.setMappingRange (ParamIDs::ampGain, 0.2, 0.6, true);

    const auto session = learn.toVar();

    LuthierAudioProcessor fresh;   // reads the file only
    sendCc (fresh.getMidiLearn(), 88, 127);
    CHECK_NEAR (valueOf (fresh, ParamIDs::ampGain), 0.2f, 1.0e-3f);

    learn.fromVar (session);
    sendCc (learn, 88, 0);
    CHECK_NEAR (valueOf (processor, ParamIDs::ampGain), 0.6f, 1.0e-3f);
}

LUTHIER_TEST (MidiLearnGlobal, optionsClearConfirmsThenForgetsBothStores)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();
    makeGlobal (learn, ParamIDs::ampGain, 88);

    MidiPage page (processor);
    page.setSize (830, 500);

    auto* clear = buttonStarting (page, "Clear all MIDI mappings");
    CHECK (clear != nullptr);
    if (clear == nullptr)
        return;

    clear->onClick();
    CHECK_MSG (learn.getNumMappings() == 1, "cleared without asking about a shared mapping");
    CHECK (global.text().contains (ParamIDs::ampGain));

    auto* cancel = buttonStarting (page, "Cancel");
    CHECK (cancel != nullptr);
    if (cancel == nullptr)
        return;

    cancel->onClick();
    CHECK (learn.getNumMappings() == 1);
    CHECK (buttonStarting (page, "Clear all MIDI mappings") == clear);

    clear->onClick();
    clear->onClick();
    CHECK (learn.getNumMappings() == 0);
    CHECK (! global.text().contains (ParamIDs::ampGain));

    learn.fromVar ({});
    CHECK (learn.getNumMappings() == 0);
}

LUTHIER_TEST (MidiLearnGlobal, optionsClearOfAFewSessionMappingsNeedsNoConfirmation)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    processor.getMidiLearn().addMapping (ParamIDs::ampGain, 20);

    MidiPage page (processor);

    if (auto* clear = buttonStarting (page, "Clear all MIDI mappings"))
        clear->onClick();

    CHECK (processor.getMidiLearn().getNumMappings() == 0);
}

//==============================================================================
LUTHIER_TEST (MidiLearnSources, oneCcDrivesSeveralControlsAndSurvivesASave)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();

    learn.addMapping (ParamIDs::ampGain, 21);
    learn.addMapping (ParamIDs::ampBass, 21);
    CHECK (learn.getNumMappings() == 2);
    CHECK (learn.getParameterForCc (21) == ParamIDs::ampGain);   // the oldest

    sendCc (learn, 21, 127);
    CHECK_NEAR (valueOf (processor, ParamIDs::ampGain), 1.0f, 1.0e-3f);
    CHECK_NEAR (valueOf (processor, ParamIDs::ampBass), 1.0f, 1.0e-3f);

    juce::MemoryBlock state;
    processor.getStateInformation (state);
    LuthierAudioProcessor restored;
    restored.setStateInformation (state.getData(), (int) state.getSize());

    sendCc (restored.getMidiLearn(), 21, 0);
    CHECK_NEAR (valueOf (restored, ParamIDs::ampGain), 0.0f, 1.0e-3f);
    CHECK_NEAR (valueOf (restored, ParamIDs::ampBass), 0.0f, 1.0e-3f);

    // Relearning one control leaves the other on CC 21.
    learn.addMapping (ParamIDs::ampGain, 30);
    CHECK (learn.getCcForParameter (ParamIDs::ampGain) == 30);
    CHECK (learn.getCcForParameter (ParamIDs::ampBass) == 21);
}

LUTHIER_TEST (MidiLearnSources, aPresetClaimStillMasksGlobalsAndGlobalsShareASource)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();

    makeGlobal (learn, ParamIDs::ampGain, 40);
    makeGlobal (learn, ParamIDs::ampBass, 40);

    LuthierAudioProcessor fresh;
    CHECK_MSG (fresh.getMidiLearn().getNumMappings() == 2, "only one of two globals on a CC was merged");

    auto* entry = new juce::DynamicObject();
    entry->setProperty ("parameter", ParamIDs::ampMid);
    entry->setProperty ("cc", 40);
    juce::Array<juce::var> preset;
    preset.add (juce::var (entry));

    fresh.getMidiLearn().fromVar (preset);
    CHECK (fresh.getMidiLearn().getNumMappings() == 1);
    CHECK (fresh.getMidiLearn().getParameterForCc (40) == ParamIDs::ampMid);
}

//==============================================================================
LUTHIER_TEST (MidiLearnList, rowsMatchTheMappingsAndRemoveThem)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();
    makeGlobal (learn, ParamIDs::ampGain, 88);
    learn.addMapping (ParamIDs::ampBass, 22, 3);

    MidiPage page (processor);
    page.setSize (830, 500);

    auto* list = findChild<juce::ListBox> (page);
    CHECK (list != nullptr);
    if (list == nullptr)
        return;

    CHECK (list->getTitle().isNotEmpty());
    CHECK (list->getWantsKeyboardFocus());
    CHECK (list->getHeight() >= 3 * list->getRowHeight());

    auto* model = list->getListBoxModel();
    CHECK (model->getNumRows() == learn.getNumMappings());

    for (int row = 0; row < learn.getNumMappings(); ++row)
    {
        const auto m = learn.getMapping (row);
        const auto name = model->getNameForRow (row);
        const auto target = processor.getState().getParameter (m.parameterId)->getName (64);

        CHECK_MSG (name.contains (MidiLearnManager::describeSource (m.ccNumber)), name);
        CHECK_MSG (name.contains (target), name);
        CHECK_MSG (name.contains (m.channel == 0 ? juce::String ("any channel")
                                                 : "channel " + juce::String (m.channel)), name);
        CHECK_MSG (name.contains ("global") == m.global, name);

        auto* component = list->getComponentForRowNumber (row);
        CHECK (component != nullptr);
        if (component == nullptr)
            continue;

        CHECK (component->getTitle() == name);
        auto* remove = findChild<juce::TextButton> (*component);
        CHECK (remove != nullptr && remove->getWantsKeyboardFocus() && remove->getTitle().contains (target));
    }

    // Delete on the keyboard removes the selected row, the global file too.
    list->selectRow (0);
    CHECK (list->keyPressed (juce::KeyPress (juce::KeyPress::deleteKey)));
    CHECK (learn.getCcForParameter (ParamIDs::ampGain) < 0);
    CHECK (! global.text().contains (ParamIDs::ampGain));
    CHECK (model->getNumRows() == 1);

    // The row's button removes the other, as an undoable step.
    if (auto* component = list->getComponentForRowNumber (0))
        if (auto* remove = findChild<juce::TextButton> (*component))
            remove->onClick();

    CHECK (learn.getNumMappings() == 0);
    CHECK (model->getNumRows() == 0);

    processor.undo();
    CHECK (learn.getCcForParameter (ParamIDs::ampBass) == 22);
}

//==============================================================================
LUTHIER_TEST (MidiLearnSources, aFullSourceRefusesMoreAndKeepsWhatAFileHolds)
{
    ScopedGlobalMappingsFile global;
    LuthierAudioProcessor processor;
    auto& learn = processor.getMidiLearn();
    const auto& all = processor.getParameters();
    juce::StringArray ids;

    for (int i = 0; ids.size() < MidiLearnManager::kMaxTargetsPerSource + 1 && i < all.size(); ++i)
        if (auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*> (all[i]))
            ids.add (p->paramID);

    for (int i = 0; i < MidiLearnManager::kMaxTargetsPerSource; ++i)
        CHECK (learn.addMapping (ids[i], 21));

    const auto extra = ids[MidiLearnManager::kMaxTargetsPerSource];
    CHECK (learn.addMapping (extra, 30));
    CHECK (! learn.addMapping (extra, 21));
    CHECK_MSG (learn.getCcForParameter (extra) == 30, "a refused mapping changed the old one");
    CHECK (learn.addMapping (ids[0], 21));   // already one of the sixteen

    // Learning onto a full source changes nothing and pushes no undo entry.
    const int undoSteps = processor.getNumUndoSteps();
    learn.startLearning (extra);
    sendCc (learn, 21, 64);
    learn.servicePendingLearn();
    CHECK (! learn.isLearning());
    CHECK (learn.getRefusedSource() == 21);
    CHECK (learn.getCcForParameter (extra) == 30);
    CHECK (processor.getNumUndoSteps() == undoSteps);

    learn.removeMappingForParameter (ids[1]);
    CHECK_MSG (learn.getRefusedSource() < 0, "the refusal outlived the mappings it was about");
    CHECK (learn.addMapping (ids[1], 21));

    // A file with one too many keeps it, undriven.
    auto saved = learn.toVar();

    for (auto& mapping : *saved.getArray())
        if (mapping.getProperty ("parameter", {}).toString() == extra)
            mapping.getDynamicObject()->setProperty ("cc", 21);

    learn.fromVar (saved);
    CHECK (learn.getNumMappings() == MidiLearnManager::kMaxTargetsPerSource + 1);
    const auto lastId = learn.getMapping (learn.getNumMappings() - 1).parameterId;
    auto* last = processor.getState().getParameter (lastId);
    const float before = last->getValue();
    sendCc (learn, 21, before > 0.5f ? 0 : 127);
    CHECK_NEAR (last->getValue(), before, 1.0e-6f);
}
