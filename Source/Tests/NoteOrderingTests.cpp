/*  A string plays its events in the order they were played.

    A strum, timing jitter and the bass's middle finger all move a note-on away
    from the sample its key went down, and a release stagger moves a note-off,
    so on one string the two can pass each other. Whatever moved them: a key
    that is up leaves nothing ringing, and a key that is down is not choked by
    the note before it.

    Read from the engine's own string activity (what sounded, on which sample)
    and from the strings' damping.
*/

#include "TestFramework.h"

#include "../LuthierEngine.h"

#include <atomic>
#include <thread>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    int ms (double milliseconds) { return (int) (milliseconds * 0.001 * kSr); }

    using Damping = StringEngine::Damping;

    struct Rig
    {
        struct Heard { int string, note; bool on; juce::int64 sample; };

        explicit Rig (PlayingMode mode, double humaniseAmount = 0.0, GuitarType type = GuitarType::Stratocaster)
        {
            engine.prepare (kSr, kBlock);
            engine.setGuitarType (type);
            engine.getCharacterEngine().setEnabled (false);
            engine.getMidiInterpreter().setPlayingMode (mode);
            humanise (humaniseAmount);
            engine.reset();
        }

        void humanise (double amount)
        {
            auto h = engine.getMidiInterpreter().getHumanisation();
            h.amount = amount;
            engine.getMidiInterpreter().setHumanisation (h);
        }

        /** Events at one sample keep the order they are added in. */
        void at (int sample, const juce::MidiMessage& m) { script.push_back ({ sample, m }); }

        void on (int sample, int note, int channel = 1)  { at (sample, juce::MidiMessage::noteOn (channel, note, (juce::uint8) 100)); }
        void off (int sample, int note, int channel = 1) { at (sample, juce::MidiMessage::noteOff (channel, note)); }
        void cc (int sample, int number, int value)      { at (sample, juce::MidiMessage::controllerEvent (1, number, value)); }

        void block()
        {
            juce::MidiBuffer midi;

            for (const auto& e : script)
                if (e.sample >= position && e.sample < position + kBlock)
                    midi.addEvent (e.message, (int) (e.sample - position));

            buffer.clear();
            engine.processBlock (buffer, midi);

            const auto& activity = engine.getStringActivity();

            for (int i = 0; i < activity.size(); ++i)
                heard.push_back ({ activity[i].stringIndex, activity[i].midiNote, activity[i].isNoteOn,
                                   position + activity[i].sampleOffset });

            position += kBlock;
        }

        void runTo (int sample)
        {
            while (position < sample)
                block();
        }

        int numHeld() const
        {
            int n = 0;

            for (int s = 0; s < engine.getNumStrings(); ++s)
                n += engine.getStringMidiNote (s) >= 0 ? 1 : 0;

            return n;
        }

        int stringHolding (int note) const
        {
            for (int s = 0; s < engine.getNumStrings(); ++s)
                if (engine.getStringMidiNote (s) == note)
                    return s;

            return -1;
        }

        /** The strings that have been struck. */
        std::vector<int> struck (juce::int64 from = 0) const
        {
            std::vector<int> strings;

            for (int s = 0; s < engine.getNumStrings(); ++s)
                if (std::any_of (heard.begin(), heard.end(), [s, from] (const Heard& h) { return h.on && h.string == s && h.sample >= from; }))
                    strings.push_back (s);

            return strings;
        }

        int notesStartedAfter (juce::int64 sample) const
        {
            return (int) std::count_if (heard.begin(), heard.end(), [sample] (const Heard& h) { return h.on && h.sample > sample; });
        }

        bool hasDamping (const std::vector<int>& strings, Damping d) const
        {
            return std::all_of (strings.begin(), strings.end(), [this, d] (int s) { return engine.getString (s).getDamping() == d; });
        }

        struct Scripted { juce::int64 sample; juce::MidiMessage message; };

        LuthierEngine engine;
        juce::AudioBuffer<float> buffer { 2, kBlock };
        std::vector<Scripted> script;
        std::vector<Heard> heard;
        juce::int64 position = 0;
    };
}

//==============================================================================
// MIDI that arrived while a structural change had the engine parked.

namespace
{
    /*  This thread is the audio thread; another one holds the structural
        change, so the engine is parked for exactly the blocks a test renders. */
    struct ParkedRig : Rig
    {
        ParkedRig() : Rig (PlayingMode::Mono) { runTo (4 * kBlock); }

        ~ParkedRig() { unpark(); }

        void park()
        {
            ui = std::thread ([this]
            {
                const LuthierEngine::ScopedStructuralChange change (engine);
                parked = true;

                while (! done.load())
                    juce::Thread::sleep (1);
            });

            while (! parked.load())
                block();   // fades out, then parks
        }

        void unpark()
        {
            done = true;

            if (ui.joinable())
                ui.join();
        }

        std::thread ui;
        std::atomic<bool> parked { false }, done { false };
    };
}

LUTHIER_TEST (NoteOrdering, aParkedNotePrecedesTheReleaseAfterIt)
{
    ParkedRig rig;
    rig.park();
    rig.on ((int) rig.position + 10, 64);
    rig.block();
    CHECK_MSG (rig.struck().empty(), "the engine was not parked");

    // The key comes up on the first sample the engine is back for.
    rig.unpark();
    rig.off ((int) rig.position, 64);
    rig.runTo ((int) rig.position + ms (100));
    CHECK_MSG (rig.struck().size() == 1, "the parked note never sounded");
    CHECK_MSG (rig.numHeld() == 0, "the parked note is held with its key up");
}

LUTHIER_TEST (NoteOrdering, aFullParkBufferStillReleases)
{
    // Past the old 16 KB, then past the reserve itself.
    for (int events : { 3000, 9000 })
    {
        ParkedRig rig;
        rig.on ((int) rig.position, 64);
        rig.runTo ((int) rig.position + ms (50));
        CHECK (rig.numHeld() == 1);
        rig.park();

        for (int i = 0; i < events; ++i)
            rig.cc ((int) rig.position + (i / 500) * kBlock, 3, i % 128);

        rig.runTo ((int) rig.position + (events / 500) * kBlock);
        rig.off ((int) rig.position, 64);
        rig.block();
        rig.unpark();
        rig.runTo ((int) rig.position + ms (100));
        CHECK_MSG (rig.numHeld() == 0, "a release was lost behind " + juce::String (events) + " parked events");
    }
}

LUTHIER_TEST (NoteOrdering, panicForgetsAParkedNote)
{
    ParkedRig rig;
    rig.park();
    rig.on ((int) rig.position + 10, 64);
    rig.block();
    rig.unpark();
    rig.engine.panic();
    rig.runTo ((int) rig.position + ms (100));
    CHECK_MSG (rig.struck().empty(), "a note kept from before the panic sounded after it");
}
