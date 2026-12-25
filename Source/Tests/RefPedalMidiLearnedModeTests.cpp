/*  What MIDI Learn on the pedalboard stores for each kind of control
    (MIDI_EXPRESSION 4.1): a press flips a footswitch, and does not only hold it. */
#include "TestFramework.h"
#include "../ReferencePedals/Midi/MidiDefaults.h"
#include "../ReferencePedals/Midi/MidiRouter.h"
#include "../ReferencePedals/Midi/MidiState.h"
#include "../ReferencePedals/PedalRegistry.h"

using namespace luthier::reference;
using namespace luthier::reference::midi;

namespace
{
    constexpr int kCc = 102;

    struct LearnedBoard
    {
        LearnedBoard()
        {
            PedalRegistry::registerAll();
            pedal.instanceId = juce::Uuid();
            pedal.modelId = "mxr-phase90-script";
            pedal.slot = 0;
            desc = PedalRegistry::find (pedal.modelId.c_str());
            router.prepare (48000, 512);
        }

        juce::var learn (const ParamDesc* param, MidiSrc source = MidiSrc::CC) const
        {
            LearnCapture capture;
            capture.valid = true; capture.type = source; capture.chan = 1; capture.num = kCc;
            return learnedBinding (1, pedal.instanceId, param, capture);
        }

        void publish (const juce::var& binding)
        {
            auto* midi = new juce::DynamicObject();
            midi->setProperty ("bindings", juce::Array<juce::var> { binding });
            BoardSettings settings;
            settings.enabled = true;
            settings.midi = juce::var (midi);
            valid = MidiState::validate (settings.midi);
            router.publishMap (MidiState::buildMap ({ pedal }, settings));
        }

        /** What the control was set to by this CC value, or -1 for nothing. */
        float send (int value)
        {
            juce::MidiBuffer in;
            in.addEvent (juce::MidiMessage::controllerEvent (1, kCc, value), 0);
            RouteOut out;
            router.process (in, {}, position, 512, out);
            position += 512;
            return out.nWrites > 0 ? out.writes[(size_t) out.nWrites - 1].norm : -1.f;
        }

        PedalInstance pedal;
        const PedalDesc* desc = nullptr;
        MidiRouter router;
        int64_t position = 0;
        bool valid = false;
    };
}

LUTHIER_TEST (RefPedalMidiLearned, aPressFlipsAFootswitchAndTheReleaseDoesNot)
{
    LearnedBoard board;
    CHECK (board.desc != nullptr);
    if (board.desc == nullptr) return;

    const int engage = PedalRegistry::laneMap (board.desc->modelId).engageParam;
    CHECK (engage >= 0);
    if (engage < 0) return;

    board.publish (board.learn (&board.desc->params[engage]));
    CHECK (board.valid);
    CHECK_NEAR (board.send (127), 1.0, 0.0);
    CHECK_MSG (board.send (0) < 0.f, "letting the footswitch go turned the pedal off");
    CHECK_NEAR (board.send (127), 0.0, 0.0);
    CHECK (board.send (0) < 0.f);
}

LUTHIER_TEST (RefPedalMidiLearned, aKnobFollowsOnceTheControllerReachesIt)
{
    LearnedBoard board;
    if (board.desc == nullptr) return;

    int knob = -1;
    for (int i = 0; i < board.desc->numParams && knob < 0; ++i)
        if (board.desc->params[i].kind == ParamKind::Continuous) knob = i;
    CHECK (knob >= 0);
    if (knob < 0) return;

    board.pedal.params[(size_t) knob] = .5f;
    board.publish (board.learn (&board.desc->params[knob]));
    CHECK (board.valid);
    CHECK_MSG (board.send (10) < 0.f, "the knob jumped");
    CHECK_NEAR (board.send (100), 100.0 / 127.0, 1.0e-6);
    CHECK_NEAR (board.send (20), 20.0 / 127.0, 1.0e-6);
}

LUTHIER_TEST (RefPedalMidiLearned, everyKindOfControlGetsItsMode)
{
    LearnedBoard board;
    const auto stored = [&] (ParamKind kind)
    {
        ParamDesc param { "x_y", "Y", "", kind, Taper::Linear, 0, 1, 0, 1, 0, nullptr, 0, 0, -1 };
        return (BindMode) (int) board.learn (&param)["mode"];
    };
    CHECK (stored (ParamKind::Toggle) == BindMode::Toggle);
    CHECK (stored (ParamKind::Momentary) == BindMode::Momentary);
    CHECK (stored (ParamKind::Trigger) == BindMode::Trigger);
    CHECK (stored (ParamKind::Enum) == BindMode::Step);
    CHECK (stored (ParamKind::Continuous) == BindMode::Absolute);

    // Pressure and bends start at rest, not where the hand left them.
    CHECK (((int) board.learn (nullptr)["flags"] & BF_SoftTakeover) != 0);
    CHECK (((int) board.learn (nullptr, MidiSrc::ChanAT)["flags"] & BF_SoftTakeover) == 0);
    CHECK (board.learn (nullptr)["instanceId"].toString() == "board");
}
