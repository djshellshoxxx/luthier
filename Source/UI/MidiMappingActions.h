#pragma once

#include <juce_core/juce_core.h>

namespace luthier
{

class LuthierAudioProcessor;

/*  Removing a learned mapping from the interface, as one undo entry
    (action-and-undo.md 3.12). Global mappings are in the user's settings file
    and not in the plugin's state, so the undo has to put one back there itself.
    Message thread. */
namespace MidiMappingActions
{
    void remove (LuthierAudioProcessor& processor, const juce::String& parameterId);
}

} // namespace luthier
