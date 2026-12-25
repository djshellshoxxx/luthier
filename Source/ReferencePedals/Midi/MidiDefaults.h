// OWNER: WP5
#pragma once
#include "MidiMap.h"
#include <vector>
namespace luthier::reference::midi
{
// Message-thread defaults below explicit bindings; profiles are always local.
void addDefaultMaps (MapSnap&, const std::vector<PedalInstance>&, const BoardSettings&);

// How a source drives a control of this kind: a press flips a switch, a knob
// follows (MIDI_EXPRESSION 4.1).
BindMode defaultMode (const ParamDesc&) noexcept;

// The stored binding for a control just learned: `param` of `instance`, or the
// board mix when `param` is null. A CC knob gets soft takeover, 4.1's default.
juce::var learnedBinding (int id, const InstanceId& instance, const ParamDesc* param, const LearnCapture&);
}
