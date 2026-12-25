/*  routing-io 6 / 9: whatever stops a MIDI-out source (its switch, the global
    switch, the channel, a preset load, Panic) releases the notes the receiving
    instrument was left holding, on the channel they were sent on.

    Before the fix only the rhythm source was tracked, so pass-through, string
    activity, the tune and the Jam band left notes stuck. */

#include "TestFramework.h"

#include "../PluginProcessor.h"
#include "../Support/BoundedMidi.h"

#include <map>
#include <set>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    using Held = std::map<std::pair<int, int>, int>;   // (channel, note) -> ons not yet offed

    struct Out
    {
        Held held;
        std::vector<juce::MidiMessage> last;   // the latest block's output

        void take (const juce::MidiBuffer& midi)
        {
            last.clear();

            for (const auto metadata : midi)
            {
                const auto m = metadata.getMessage();
                last.push_back (m);

                if (m.isNoteOn())
                    ++held[{ m.getChannel(), m.getNoteNumber() }];
                else if (m.isNoteOff())
                {
                    auto it = held.find ({ m.getChannel(), m.getNoteNumber() });

                    if (it != held.end() && --it->second == 0)
                        held.erase (it);
                }
            }
        }
    };

    /** The latest block released exactly what was held before it, and nothing else. */
    void checkReleased (TestContext& ctx, const Held& before, const Out& out, const juce::String& what)
    {
        CHECK_MSG (! before.empty(), what + ": nothing was sounding, the test proves nothing");

        Held offs;
        for (const auto& m : out.last)
            if (m.isNoteOff())
                ++offs[{ m.getChannel(), m.getNoteNumber() }];

        CHECK_MSG (offs == before, what + ": " + juce::String ((int) offs.size()) + " pitches released, "
                                     + juce::String ((int) before.size()) + " were held");
        CHECK_MSG (out.held.empty(), what + ": notes left on");
    }

    struct Bench
    {
        std::unique_ptr<LuthierAudioProcessor> p = std::make_unique<LuthierAudioProcessor>();
        juce::AudioBuffer<float> buffer;
        juce::MidiBuffer midi;
        Out out;

        Bench()
        {
            if (auto* h = p->getState().getParameter (ParamIDs::macroHumanize))
                h->setValueNotifyingHost (0.0f);

            p->prepareToPlay (kSr, kBlock);
            buffer.setSize (juce::jmax (2, p->getTotalNumInputChannels(), p->getTotalNumOutputChannels()), kBlock);
            p->reserveMidiOutputBuffer (midi);
        }

        static MidiOutConfig only (bool MidiOutConfig::* source)
        {
            MidiOutConfig cfg;
            cfg.enabled = true;
            cfg.passThrough = false;
            cfg.*source = true;
            return cfg;
        }

        void set (const MidiOutConfig& cfg) { p->getRouting().setMidiOutConfig (cfg); }

        void block (std::initializer_list<juce::MidiMessage> in = {})
        {
            buffer.clear();
            midi.clear();
            for (const auto& m : in)
                midi.addEvent (m, 0);
            p->processBlock (buffer, midi);
            out.take (midi);
        }

        void run (int blocks) { for (int i = 0; i < blocks; ++i) block(); }

        void holdNote() { block ({ juce::MidiMessage::noteOn (1, 52, 0.8f) }); run (40); }
    };
}

LUTHIER_TEST (MidiOut, disablingPassThroughReleasesItsNotes)
{
    Bench b;
    auto cfg = Bench::only (&MidiOutConfig::passThrough);
    b.set (cfg);
    b.block ({ juce::MidiMessage::noteOn (3, 60, 0.8f) });
    b.run (2);
    const auto before = b.out.held;

    cfg.passThrough = false;
    b.set (cfg);
    b.block();
    checkReleased (ctx, before, b.out, "pass-through off");
    b.block();
    CHECK (b.out.last.empty());
}

LUTHIER_TEST (MidiOut, disablingStringActivityReleasesItsNotes)
{
    Bench b;
    auto cfg = Bench::only (&MidiOutConfig::stringActivity);
    b.set (cfg);
    b.holdNote();
    const auto before = b.out.held;

    cfg.stringActivity = false;
    b.set (cfg);
    b.block();
    checkReleased (ctx, before, b.out, "string activity off");
}

LUTHIER_TEST (MidiOut, theGlobalSwitchReleasesEverySource)
{
    Bench b;
    auto cfg = Bench::only (&MidiOutConfig::stringActivity);
    cfg.passThrough = true;
    b.set (cfg);
    b.holdNote();
    const auto before = b.out.held;

    cfg.enabled = false;
    b.set (cfg);
    b.block();
    checkReleased (ctx, before, b.out, "MIDI out off");
}

LUTHIER_TEST (MidiOut, aChannelChangeReleasesOnTheOldChannel)
{
    Bench b;
    auto cfg = Bench::only (&MidiOutConfig::stringActivity);
    b.set (cfg);
    b.holdNote();
    const auto before = b.out.held;

    cfg.channel = 5;
    b.set (cfg);
    b.block();
    checkReleased (ctx, before, b.out, "channel 1 to 5");
}

LUTHIER_TEST (MidiOut, loadingAPresetWithMidiOutOffReleasesTheNotes)
{
    Bench b;
    const auto silent = b.p->getPresetManager().toVar ("No MIDI out");
    b.set (Bench::only (&MidiOutConfig::stringActivity));
    b.holdNote();
    const auto before = b.out.held;

    CHECK (b.p->getPresetManager().fromVar (silent));
    CHECK (! b.p->getRouting().getMidiOutConfig().enabled);
    b.block();
    checkReleased (ctx, before, b.out, "preset load");
}

LUTHIER_TEST (MidiOut, panicReleasesStringActivityNotes)
{
    Bench b;
    b.set (Bench::only (&MidiOutConfig::stringActivity));
    b.holdNote();
    const auto before = b.out.held;

    b.p->panic();
    b.block();
    checkReleased (ctx, before, b.out, "panic");
}

LUTHIER_TEST (MidiOut, passThroughSustainIsLiftedAndAllNotesOffClearsTheTracker)
{
    {
        Bench b;
        auto cfg = Bench::only (&MidiOutConfig::passThrough);
        b.set (cfg);
        b.block ({ juce::MidiMessage::controllerEvent (2, 64, 127) });
        cfg.passThrough = false;
        b.set (cfg);
        b.block();
        CHECK (b.out.last.size() == 1 && b.out.last[0].isController() && b.out.last[0].getChannel() == 2
               && b.out.last[0].getControllerNumber() == 64 && b.out.last[0].getControllerValue() == 0);
    }

    for (int cc : { 120, 123 })
    {
        Bench b;
        auto cfg = Bench::only (&MidiOutConfig::passThrough);
        b.set (cfg);
        b.block ({ juce::MidiMessage::noteOn (2, 60, 0.8f) });
        b.block ({ juce::MidiMessage::controllerEvent (2, cc, 0) });
        cfg.passThrough = false;
        b.set (cfg);
        b.block();
        CHECK_MSG (b.out.last.empty(), "released notes the host had already ended with CC " + juce::String (cc));
    }
}

LUTHIER_TEST (MidiOut, disablingTheTuneReleasesItsNotes)
{
    Bench b;
    Tune tune;
    tune.meta.tempoBpm = 120.0;
    TuneSection verse;
    verse.lengthBars = 2;
    ChordCell cell;
    ProgressionError error = ProgressionError::none;
    parseChordSymbol ("Am", cell, error);
    cell.durationBeats = 8.0;
    verse.chords = { cell };
    MelodyTrack melody;
    melody.notes.push_back (MelodyNote::make (0.0, 7.0, 76, 120));
    verse.melody = melody;
    tune.addSection (verse);
    b.p->getTuneSession().newTune (tune);

    auto cfg = Bench::only (&MidiOutConfig::tunePlayback);
    b.set (cfg);
    b.p->serviceTune();
    b.p->getTunePlayer().setCountInBars (0);
    b.p->getTunePlayer().play();

    for (int i = 0; i < 100; ++i)
    {
        if (i % 6 == 0)
            b.p->serviceTune();
        b.block();
    }

    const auto before = b.out.held;
    cfg.tunePlayback = false;
    b.set (cfg);
    b.block();
    checkReleased (ctx, before, b.out, "tune source off");
}

LUTHIER_TEST (MidiOut, stoppingTheJamSourceReleasesItsNotes)
{
    for (const bool bandOff : { false, true })
    {
        Bench b;
        auto cfg = Bench::only (&MidiOutConfig::jamParts);
        b.set (cfg);

        auto* enabled = b.p->getState().getParameter (ParamIDs::jamEnabled);
        enabled->setValueNotifyingHost (1.0f);
        b.p->serviceJam();
        b.block ({ juce::MidiMessage::noteOn (1, 45, 0.8f), juce::MidiMessage::noteOn (1, 48, 0.8f),
                   juce::MidiMessage::noteOn (1, 52, 0.8f) });

        for (int i = 0; i < 2000 && (i < 100 || b.out.held.empty()); ++i)
        {
            if (i % 6 == 0)
                b.p->serviceJam();
            b.block();
        }

        const auto before = b.out.held;

        if (bandOff)
            enabled->setValueNotifyingHost (0.0f);
        else
        {
            cfg.jamParts = false;
            b.set (cfg);
        }

        b.block();
        checkReleased (ctx, before, b.out, bandOff ? "Jam off" : "Jam MIDI source off");
    }
}

LUTHIER_TEST (MidiOut, aFullBufferRetriesTheReleasesNextBlock)
{
    MidiOutRouter router;
    router.prepare (kSr, kBlock);
    juce::MidiBuffer midi;
    midi.ensureSize (BoundedMidi::kReserveBytes);
    Out out;

    auto cfg = Bench::only (&MidiOutConfig::stringActivity);
    StringActivityQueue activity;
    activity.push ({ 0, 0, 60, 0.8f, true });
    activity.push ({ 0, 1, 64, 0.8f, true });
    router.emitBounded (midi, cfg, activity, kBlock, BoundedMidi::kReserveBytes);
    out.take (midi);
    activity.clear();

    cfg.stringActivity = false;

    for (int left : { 1, 0 })
    {
        router.emitBounded (midi, cfg, activity, kBlock, BoundedMidi::eventCost (3));
        out.take (midi);
        CHECK ((int) out.last.size() == 1);
        CHECK ((int) out.held.size() == left);
    }
}

LUTHIER_TEST (MidiOut, aLongLegatoLineIsReleasedOnceNotOncePerNote)
{
    MidiOutRouter router;
    router.prepare (kSr, kBlock);
    juce::MidiBuffer midi;
    midi.ensureSize (BoundedMidi::kReserveBytes);
    Out out;

    auto cfg = Bench::only (&MidiOutConfig::stringActivity);
    StringActivityQueue activity;

    // Hammer-ons: the engine reports each new note, and no end for the old one.
    for (int i = 0; i < 200; ++i)
    {
        activity.clear();
        activity.push ({ 0, 2, 60, 0.8f, true });
        activity.push ({ 100, 2, 62, 0.8f, true });
        router.emit (midi, cfg, activity, kBlock);
        out.take (midi);
        CHECK (out.last.size() == 2);   // the stream itself is as the engine played it
    }

    activity.clear();
    router.requestDrain();
    router.emit (midi, cfg, activity, kBlock);
    out.take (midi);
    CHECK_MSG (out.last.size() == 2, juce::String ((int) out.last.size()) + " releases for two notes");

    std::set<int> released;
    for (const auto& m : out.last)
        if (m.isNoteOff())
            released.insert (m.getNoteNumber());
    CHECK (released == (std::set<int> { 60, 62 }));

    router.requestDrain();
    router.emit (midi, cfg, activity, kBlock);
    out.take (midi);
    CHECK (out.last.empty());
}

LUTHIER_TEST (MidiOut, twoStringsOnOnePitchStayTrackedUntilBothEnd)
{
    MidiOutRouter router;
    router.prepare (kSr, kBlock);
    juce::MidiBuffer midi;
    midi.ensureSize (BoundedMidi::kReserveBytes);
    Out out;

    auto cfg = Bench::only (&MidiOutConfig::stringActivity);
    StringActivityQueue activity;
    activity.push ({ 0, 0, 64, 0.8f, true });
    activity.push ({ 0, 1, 64, 0.8f, true });
    activity.push ({ 10, 0, 64, 0.0f, false });
    router.emit (midi, cfg, activity, kBlock);
    out.take (midi);
    activity.clear();

    const auto before = out.held;
    cfg.enabled = false;
    router.emit (midi, cfg, activity, kBlock);
    out.take (midi);
    checkReleased (ctx, before, out, "two strings, one released");
}
