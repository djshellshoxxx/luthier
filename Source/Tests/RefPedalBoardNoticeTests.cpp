/*  The board's status line says what the board did by itself: feedback shut off,
    quality lowered, MIDI lost. All of it was measured and shown nowhere. */
#include "TestFramework.h"
#include "../PluginProcessor.h"
#include "../ReferencePedals/Midi/MidiRouter.h"
#include "../ReferencePedals/Midi/MidiMap.h"
#include "../UI/ReferencePedals/BoardRoot.h"

using namespace luthier;
using namespace luthier::reference;

LUTHIER_TEST (RefPedalBoardNotice, theMostSeriousThingIsSaidFirst)
{
    BoardNotice notice;
    BoardMeters meters;
    CHECK (notice.update (meters, 0.0).isEmpty());

    meters.cpuEcoApplied = true;
    CHECK (notice.update (meters, 0.0).contains ("Eco"));

    meters.cpuGovernorFailed = true;
    CHECK (notice.update (meters, 0.0).contains ("cannot keep up"));

    meters.fbTripped = true;
    CHECK (notice.update (meters, 0.0).contains ("Feedback"));

    meters.preparationFailed = true;
    CHECK (notice.update (meters, 0.0).contains ("could not be prepared"));

    CHECK (notice.update ({}, 0.0).isEmpty());
}

LUTHIER_TEST (RefPedalBoardNotice, anOverloadIsNotShownForever)
{
    BoardNotice notice;
    BoardMeters meters;
    meters.cpuEcoApplied = true;   // stays set until the board is prepared again
    CHECK (notice.update (meters, 5.0).contains ("Eco"));
    CHECK (notice.update (meters, 5.0 + BoardNotice::kCpuSeconds * 0.9).isNotEmpty());
    CHECK (notice.update (meters, 5.0 + BoardNotice::kCpuSeconds * 1.1).isEmpty());

    // The next one is news again.
    notice.update ({}, 200.0);
    CHECK (notice.update (meters, 201.0).contains ("Eco"));
}

LUTHIER_TEST (RefPedalBoardNotice, lostMidiIsShownForAWhileAndOldLossesNever)
{
    BoardNotice notice;
    BoardMeters meters;
    meters.midiDropped = 40;   // before the board was opened
    CHECK (notice.update (meters, 100.0).isEmpty());

    meters.midiDropped = 41;
    CHECK (notice.update (meters, 101.0).contains ("MIDI"));
    CHECK (notice.update (meters, 101.0 + BoardNotice::kMidiSeconds * 0.9).isNotEmpty());
    CHECK (notice.update (meters, 101.0 + BoardNotice::kMidiSeconds * 1.1).isEmpty());
}

// A controller moved with the board closed fills the echo queue. Nothing was lost.
LUTHIER_TEST (RefPedalBoardNotice, echoesNobodyReadsAreNotLostMidi)
{
    midi::MidiRouter router;
    router.prepare (48000.0, 64);

    auto map = std::make_unique<midi::MapSnap>();
    midi::Binding binding;
    binding.srcNum = 20;
    binding.target = 0;
    map->add (binding);
    router.publishMap (std::move (map));

    HostTransport host;
    midi::RouteOut out;

    for (int block = 0; block < 40; ++block)
    {
        juce::MidiBuffer input;

        for (int i = 0; i < 32; ++i)
            input.addEvent (juce::MidiMessage::controllerEvent (1, 20, (block + i) % 128), i);

        router.process (input, host, block * 64, 64, out);
    }

    CHECK (router.droppedCount() > 0);
    CHECK_MSG (router.lostCount() == 0, juce::String (router.lostCount()) + " messages counted as lost");
}

LUTHIER_TEST (RefPedalBoardNotice, theStatusLineShowsAndClearsIt)
{
    LuthierAudioProcessor processor;
    processor.prepareToPlay (48000.0, 128);
    auto& board = processor.getEngine().getReferencePedals();
    CHECK (board.model().apply (cmd::Add { "generic.boost" }));
    CHECK (board.model().apply (cmd::SetBoardEnabled { true }));

    BoardRoot root (board.model(), &processor);
    root.setSize (480, 232);   // too low for the ordinary status line
    root.updateNotice (0.0);
    const auto ordinary = root.statusText();
    CHECK (ordinary.contains ("pedals"));

    // The board has to be running to be overloaded.
    juce::AudioBuffer<float> audio (processor.getTotalNumOutputChannels(), 128);
    juce::MidiBuffer midi;

    for (int i = 0; i < 20; ++i)
    {
        audio.clear();
        processor.processBlock (audio, midi);
    }

    // Two seconds of overload: the boost goes to Eco.
    board.setProcessorLoad (0.95, true, 2.0);
    board.reclaim();

    if (! board.readMeters().cpuEcoApplied)
    {
        CHECK_MSG (false, "the board did not report the overload");
        return;
    }

    root.updateNotice (1.0);
    CHECK (root.statusText().contains ("Eco"));

    // An edit is not an error; the notice stays while its cause does.
    CHECK (board.model().apply (cmd::SetMix { 0.5f, 1 }));
    CHECK (root.statusText().contains ("Eco"));

    processor.prepareToPlay (48000.0, 128);
    root.updateNotice (2.0);
    CHECK (root.statusText().contains ("pedals"));
}
