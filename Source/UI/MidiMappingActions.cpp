#include "MidiMappingActions.h"
#include "../PluginProcessor.h"

namespace luthier::MidiMappingActions
{

void remove (LuthierAudioProcessor& processor, const juce::String& parameterId)
{
    auto& learn = processor.getMidiLearn();
    const juce::String description ("Remove MIDI mapping"), actionClass ("midi-mapping-delete");

    MidiLearnManager::Mapping stored;

    if (! learn.findGlobalCopy (parameterId, stored))
    {
        processor.pushUndoAction (description, actionClass, parameterId);
        learn.removeMappingForParameter (parameterId);
        return;
    }

    // The history belongs to the processor, so it cannot outlive it.
    processor.pushUndoCallback (description, actionClass, parameterId,
        [&processor, parameterId, before = learn.toVar(), stored]
        {
            auto& manager = processor.getMidiLearn();
            manager.restoreGlobalCopy (stored);
            manager.fromVar (before);   // reads the file, so it comes after
        },
        [&processor, parameterId] { processor.getMidiLearn().removeMappingForParameter (parameterId); });

    learn.removeMappingForParameter (parameterId);
}

} // namespace luthier::MidiMappingActions
