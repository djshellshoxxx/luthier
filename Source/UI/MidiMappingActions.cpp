#include "MidiMappingActions.h"
#include "../PluginProcessor.h"

namespace luthier::MidiMappingActions
{

void remove (LuthierAudioProcessor& processor, const juce::String& parameterId)
{
    auto& learn = processor.getMidiLearn();
    const juce::String description ("Remove MIDI mapping"), actionClass ("midi-mapping-delete");

    if (! learn.isMappingGlobal (parameterId))
    {
        processor.pushUndoAction (description, actionClass, parameterId);
        learn.removeMappingForParameter (parameterId);
        return;
    }

    // The history belongs to the processor, so it cannot outlive it.
    processor.pushUndoCallback (description, actionClass, parameterId,
        [&processor, parameterId, before = learn.toVar()]
        {
            auto& manager = processor.getMidiLearn();
            manager.fromVar (before);
            manager.setMappingGlobal (parameterId, true);
        },
        [&processor, parameterId] { processor.getMidiLearn().removeMappingForParameter (parameterId); });

    learn.removeMappingForParameter (parameterId);
}

} // namespace luthier::MidiMappingActions
