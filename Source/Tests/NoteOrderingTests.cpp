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

namespace luthier::tests { long allocationsOnThisThread() noexcept; }   // CircuitTests.cpp

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    int ms (double milliseconds) { return (int) (milliseconds * 0.001 * kSr); }

    using Damping = StringEngine::Damping;

    const std::vector<int> kEChord { 40, 47, 52, 56, 59, 64 };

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

        bool started (int note) const
        {
            return std::any_of (heard.begin(), heard.end(), [note] (const Heard& h) { return h.on && h.note == note; });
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

    int riffNote (int s) { return 100 + s; }   // above any live note here, to tell the two apart

    /** 20 strings a second: a six-string chord takes 250 ms to cross. */
    void strumSlowly (Rig& rig) { rig.engine.getMidiInterpreter().setStrumSpeedMs (50.0); }

    void playChord (Rig& rig, int onAt, int offAt = -1)
    {
        for (int n : kEChord)
            rig.on (onAt, n);

        if (offAt >= 0)
            for (int n : kEChord)
                rig.off (offAt, n);
    }

    /** Strums on the beat, 60 bpm, nothing humanised. */
    void strumOnTheBeat (LuthierEngine& engine, double crossingSps, bool freeRun = true, StrumType type = StrumType::down)
    {
        RhythmPattern p;
        p.setName ("Test Quarters");
        p.setKind (RhythmPattern::Kind::strum);
        p.setSubdivision (Subdivision::sixteenth);
        p.setLength (16);
        p.setSwing (0.5);
        p.setCrossingSps (crossingSps);

        for (int i = 0; i < 16; ++i)
        {
            StrumStep step;
            step.type = (i % 4 == 0) ? type : StrumType::rest;
            step.dynamic = 1.0;
            step.stringMask = 0x0FFF;
            p.setStrumStep (i, step);
        }

        RhythmHumanise flat;
        flat.timingMs = flat.velocityPercent = flat.missPercent = flat.ghostPercent = flat.amount = 0.0;

        engine.setTempoBpm (60.0);
        engine.getRhythmEngine().setPattern (p);
        engine.getRhythmEngine().setHumanise (flat);
        engine.getRhythmEngine().setFreeRun (freeRun);
        engine.getRhythmEngine().setEnabled (true);
    }

    /*  A riff audition of one held note on every string, so that whichever
        string a live note is on has both. Its samples count from the next
        block; @p delay is a strum's, added to the note-ons. */
    void playRiff (Rig& rig, int onAt, int offAt, int delay = 0)
    {
        auto riff = std::make_shared<CompiledRiff>();
        riff->tempoBpm = 60.0;   // a beat is a second
        riff->lengthBeats = riff->loopBeats = 60.0;

        for (bool on : { true, false })
            for (int s = 0; s < 6; ++s)
            {
                RiffEvent e;
                e.kind = on ? RiffEvent::Kind::noteOn : RiffEvent::Kind::noteOff;
                e.beat = (on ? onAt : offAt) / kSr;
                e.delaySeconds = on ? delay / kSr : 0.0;
                e.stringIndex = s;
                e.fret = 3.0;
                e.midiNote = riffNote (s);
                riff->events.push_back (e);
            }

        auto& player = rig.engine.getRiffPlayer();
        player.setCompiled (riff, true);
        player.setClockMode (RiffPlayer::ClockMode::own);
        player.play();
    }
}

//==============================================================================
// A note whose key is up before it sounds.

LUTHIER_TEST (NoteOrdering, aSlowStrumReleasedEarlyLeavesNothingRinging)
{
    Rig rig (PlayingMode::Poly);
    strumSlowly (rig);
    playChord (rig, 0, ms (100));
    rig.runTo (ms (400));

    const auto strings = rig.struck();
    CHECK_MSG (strings.size() == 6, juce::String ((int) strings.size()) + " strings struck, expected 6");
    CHECK_MSG (rig.notesStartedAfter (ms (110)) >= 2, "the strum was over before the keys came up");
    CHECK_MSG (rig.numHeld() == 0, juce::String (rig.numHeld()) + " strings still held 300 ms after the last key-up");
    CHECK (rig.hasDamping (strings, Damping::Released));

    // Each string's one off follows its one on, and leaves the note time to speak.
    for (int s : strings)
    {
        juce::int64 on = -1, off = -1;
        int events = 0;

        for (const auto& h : rig.heard)
            if (h.string == s)
            {
                (h.on ? on : off) = h.sample;
                ++events;
            }

        CHECK_MSG (events == 2 && off - on >= ms (9.9),
                   "string " + juce::String (s) + ": " + juce::String (events) + " events, on at " + juce::String (on)
                     + ", off at " + juce::String (off));
    }
}

LUTHIER_TEST (NoteOrdering, anOrdinaryStrumKeepsItsTiming)
{
    // The default crossing is over long before the keys come up: nothing waits.
    Rig rig (PlayingMode::Poly);
    rig.engine.getMidiInterpreter().setStrumSpeedMs (5.0);
    playChord (rig, 0, ms (100));
    rig.runTo (ms (300));

    CHECK (rig.struck().size() == 6 && rig.numHeld() == 0);

    for (const auto& h : rig.heard)
        CHECK_MSG (h.on ? h.sample <= ms (40)
                        : (h.sample >= ms (100) && h.sample <= ms (100 + 15)),   // the release stagger
                   juce::String (h.on ? "on" : "off") + " at " + juce::String (h.sample));
}

LUTHIER_TEST (NoteOrdering, aNoteShorterThanItsJitterStillEnds)
{
    Rig rig (PlayingMode::Mono, 1.0);

    for (int i = 0; i < 40; ++i)
    {
        const int at = ms (100.0 * i) + 200;
        rig.on (at, 60);
        rig.off (at + ms (1), 60);
        rig.runTo (at + ms (80));
        CHECK_MSG (rig.numHeld() == 0, "note " + juce::String (i) + " is still held 79 ms after its key-up");
    }

    CHECK_MSG (rig.notesStartedAfter (-1) == 40, juce::String (rig.notesStartedAfter (-1)) + " notes sounded, expected 40");
}

LUTHIER_TEST (NoteOrdering, aZeroLengthNoteSoundsAndEnds)
{
    for (double humanise : { 0.0, 1.0 })
        for (auto mode : { PlayingMode::Mono, PlayingMode::GuitarController })
        {
            Rig rig (mode, humanise);

            for (int i = 0; i < 10; ++i)
            {
                const int at = ms (100.0 * i) + 200;
                rig.on (at, 64);
                rig.off (at, 64);
                rig.runTo (at + ms (80));
                CHECK_MSG (rig.numHeld() == 0, "a zero-length note is still held");
            }

            CHECK (rig.notesStartedAfter (-1) == 10);
        }
}

LUTHIER_TEST (NoteOrdering, aBassNoteShorterThanItsFingersDelayStillEnds)
{
    Rig rig (PlayingMode::Mono, 0.0, GuitarType::JazzBass);
    rig.engine.setUseFingers (true);
    BassFingerstyleSettings fingers;
    fingers.alternationVariation = 1.0;   // the middle finger lands 6 ms late
    rig.engine.setBassFingerstyle (fingers);

    for (int i = 0; i < 6; ++i)
    {
        const int at = ms (100.0 * i) + 200;
        rig.on (at, 33);
        rig.off (at + ms (2), 33);
        rig.runTo (at + ms (80));
        CHECK_MSG (rig.numHeld() == 0, "bass note " + juce::String (i) + " is still held");
    }

    CHECK (rig.notesStartedAfter (-1) == 6);
}

//==============================================================================
// A key pressed as the last one comes up.

LUTHIER_TEST (NoteOrdering, aRepeatedNoteIsNotChokedByTheOneBefore)
{
    for (auto mode : { PlayingMode::Mono, PlayingMode::GuitarController })
        for (double humanise : { 0.0, 1.0 })
        {
            const juce::String name = juce::String (mode == PlayingMode::Mono ? "mono" : "guitar controller")
                                        + (humanise > 0.0 ? ", jittered" : "");
            Rig rig (mode, humanise);
            int choked = 0;
            rig.on (200, 64);

            for (int i = 1; i <= 20; ++i)
            {
                const int at = ms (100.0 * i) + 200;
                rig.off (at, 64);
                rig.on (at, 64);
                rig.runTo (at + ms (50));

                const int s = rig.stringHolding (64);
                choked += s < 0 || rig.engine.getString (s).getDamping() == Damping::Released ? 1 : 0;
            }

            CHECK_MSG (choked == 0, name + ": " + juce::String (choked) + " of 20 repeated notes were cut off with the key down");

            rig.off (ms (2200), 64);
            rig.runTo (ms (2300));
            CHECK_MSG (rig.numHeld() == 0, name + ": the last note did not end");
        }
}

LUTHIER_TEST (NoteOrdering, aRepeatedNoteRingsAsLoudAsADetachedOne)
{
    auto levelAfter = [] (int gap)
    {
        Rig rig (PlayingMode::Mono);
        rig.on (0, 64);
        rig.off (ms (300) - gap, 64);
        rig.on (ms (300), 64);
        rig.runTo (ms (500));
        double level = 0.0;

        for (int s = 0; s < 6; ++s)
            level = juce::jmax (level, rig.engine.getString (s).getLevel());

        return juce::Decibels::gainToDecibels (level);
    };

    const double repeated = levelAfter (0), detached = levelAfter (ms (5));
    CHECK_MSG (std::abs (repeated - detached) < 2.0,
               "200 ms in, the repeated note is " + juce::String (repeated - detached, 1) + " dB from a detached one");
}

LUTHIER_TEST (NoteOrdering, aLegatoLineKeepsItsNewestNote)
{
    // Detached to the sample (off, on), then overlapped (on, off): the new
    // note outlives the old one's release either way.
    Rig rig (PlayingMode::Mono, 1.0);
    const int notes[] = { 64, 65, 67, 65, 64, 67, 64, 65 };
    int previous = -1, choked = 0;

    for (int i = 0; i < 24; ++i)
    {
        const int at = ms (100.0 * i) + 200, note = notes[i % 8];
        const bool overlapped = i >= 12;

        if (previous >= 0 && ! overlapped) rig.off (at, previous);
        rig.on (at, note);
        if (previous >= 0 && overlapped) rig.off (at + ms (20), previous);

        rig.runTo (at + ms (60));
        const int s = rig.stringHolding (note);
        choked += s < 0 || rig.engine.getString (s).getDamping() == Damping::Released ? 1 : 0;
        previous = note;
    }

    CHECK_MSG (choked == 0, juce::String (choked) + " of 24 legato notes were cut off with the key down");

    // What MIDI out is told: on a string, a note that was let go is reported
    // ended before the next one starts, or a synth following it hangs.
    std::array<int, kMaxStrings> sounding;
    sounding.fill (-1);
    int unended = 0;

    for (const auto& h : rig.heard)
    {
        if (h.sample >= ms (1180))   // the overlapped half: those keys were still down
            break;

        unended += h.on && sounding[(size_t) h.string] >= 0 ? 1 : 0;
        sounding[(size_t) h.string] = h.on ? h.note : -1;
    }

    CHECK_MSG (unended == 0, juce::String (unended) + " notes were replaced without a note-off to MIDI out");
}

LUTHIER_TEST (NoteOrdering, aChordReleasedStraightAfterItsRestrikeStillEnds)
{
    // The re-strike takes the strings from the old chord's staggered releases,
    // not from its own.
    Rig rig (PlayingMode::GuitarController);
    const int keys[3] = { 64, 59, 55 };
    const int at = ms (300);

    for (int s = 0; s < 3; ++s)
    {
        rig.on (0, keys[s], s + 1);
        rig.off (at, keys[s], s + 1);
    }

    for (int s = 0; s < 3; ++s) rig.on (at + 48, keys[s], s + 1);
    for (int s = 0; s < 3; ++s) rig.off (at + 96, keys[s], s + 1);

    rig.runTo (ms (450));
    CHECK_MSG (rig.notesStartedAfter (at) == 3, "the chord was not struck again");
    CHECK_MSG (rig.numHeld() == 0, juce::String (rig.numHeld()) + " strings of the re-struck chord never ended");
}

//==============================================================================
// Pedals, the E-Bow, all notes off and panic, with notes still to sound.

LUTHIER_TEST (NoteOrdering, aPedalLiftedBeforeANoteSoundsStillEndsIt)
{
    // Keys up inside the chord window, then well into the strum.
    for (int offAt : { ms (1), ms (60) })
    {
        Rig rig (PlayingMode::Poly);
        strumSlowly (rig);
        rig.cc (0, 64, 127);
        playChord (rig, 1, offAt);
        rig.cc (ms (100), 64, 0);
        rig.runTo (ms (450));

        const auto strings = rig.struck();
        CHECK (strings.size() == 6);
        CHECK_MSG (rig.numHeld() == 0 && rig.hasDamping (strings, Damping::Released),
                   "keys up at " + juce::String (offAt) + ": a string rings on with the keys and the pedal up");
    }
}

LUTHIER_TEST (NoteOrdering, aHeldPedalKeepsALateStrumRinging)
{
    Rig rig (PlayingMode::Poly);
    strumSlowly (rig);
    rig.cc (0, 64, 127);
    playChord (rig, 1, ms (60));
    rig.cc (ms (600), 64, 0);
    rig.runTo (ms (500));

    const auto strings = rig.struck();
    CHECK (strings.size() == 6);
    CHECK_MSG (rig.numHeld() == 0, juce::String (rig.numHeld()) + " strings still read as held under the pedal");
    CHECK_MSG (rig.hasDamping (strings, Damping::Open), "a string was damped under the pedal");

    rig.runTo (ms (650));
    CHECK_MSG (rig.hasDamping (strings, Damping::Released), "the pedal came up and a string rings on");
}

LUTHIER_TEST (NoteOrdering, theEBowHoldsOrLetsGoOfALateStrum)
{
    for (int mask : { 0x3f, 0 })
    {
        Rig rig (PlayingMode::Poly);
        strumSlowly (rig);
        EBowSettings ebow;
        ebow.enabled = true;
        ebow.stringMask = mask;
        rig.engine.setEBow (ebow);
        playChord (rig, 0, ms (100));
        rig.runTo (ms (450));

        CHECK (rig.struck().size() == 6);
        CHECK_MSG (rig.numHeld() == 0, juce::String (rig.numHeld()) + " strings still held under the E-Bow, mask " + juce::String (mask));

        for (int s : rig.struck())
            CHECK_MSG ((rig.engine.getString (s).getDamping() == Damping::Open) == (mask != 0),
                       "mask " + juce::String (mask) + ": string " + juce::String (s) + " is "
                         + (mask != 0 ? "damped" : "ringing"));
    }
}

LUTHIER_TEST (NoteOrdering, allNotesOffDropsWhatHasNotSounded)
{
    // Keys still down, then already up when it arrives.
    for (int offAt : { -1, ms (60) })
    {
        Rig rig (PlayingMode::Poly);
        strumSlowly (rig);
        playChord (rig, 0, offAt);
        rig.cc (ms (100), 123, 0);
        rig.runTo (ms (450));

        CHECK_MSG (rig.notesStartedAfter (ms (100)) == 0,
                   juce::String (rig.notesStartedAfter (ms (100))) + " strings sounded after all notes off");
        CHECK_MSG (rig.numHeld() == 0, juce::String (rig.numHeld()) + " strings held after all notes off");
    }

    // On one block with the note it follows.
    Rig rig (PlayingMode::Mono);
    rig.on (50, 64);
    rig.cc (100, 123, 0);
    rig.on (150, 60);
    rig.runTo (ms (50));
    CHECK_MSG (rig.stringHolding (64) < 0, "all notes off missed the note before it in the block");
    CHECK_MSG (rig.stringHolding (60) >= 0, "all notes off took the note after it");
}

LUTHIER_TEST (NoteOrdering, panicLeavesNothingWaitingToSound)
{
    Rig rig (PlayingMode::Poly);
    strumSlowly (rig);
    playChord (rig, 0);
    rig.runTo (ms (100));
    rig.engine.panic();
    const auto at = rig.position;
    rig.runTo (ms (450));
    CHECK (rig.notesStartedAfter (at) == 0 && rig.numHeld() == 0);
}

//==============================================================================
// The rhythm engine schedules through the same strings.

LUTHIER_TEST (NoteOrdering, theRhythmEnginesRestrikeIsNotDamped)
{
    Rig rig (PlayingMode::Poly);
    strumOnTheBeat (rig.engine, 200.0);

    for (int n : kEChord)
        rig.on (0, n);

    rig.runTo (ms (1100));   // the second strum is at 1 s

    const auto strings = rig.struck (ms (990));
    CHECK_MSG (strings.size() >= 4, "only " + juce::String ((int) strings.size()) + " strings in the second strum");

    for (int s : strings)
        CHECK_MSG (rig.engine.getStringMidiNote (s) >= 0 && rig.engine.getString (s).getDamping() == Damping::Open,
                   "string " + juce::String (s) + " was damped as it was struck again");
}

LUTHIER_TEST (NoteOrdering, aRhythmStrumCutShortLeavesNothingRinging)
{
    Rig rig (PlayingMode::Poly);
    strumOnTheBeat (rig.engine, 20.0);
    playChord (rig, 0, ms (100));
    rig.runTo (ms (450));

    CHECK_MSG (rig.notesStartedAfter (ms (110)) >= 2, "the strum was over before the keys came up");
    CHECK_MSG (rig.numHeld() == 0, juce::String (rig.numHeld()) + " strings still held after the chord was let go");
    CHECK (rig.hasDamping (rig.struck(), Damping::Released));
}

LUTHIER_TEST (NoteOrdering, theRhythmEngineLettingGoDoesNotEndALiveNote)
{
    // The transport stops, so the engine lets go of its strings, in the block
    // a new key lands in: those releases are not that note's.
    Rig rig (PlayingMode::Mono);
    strumOnTheBeat (rig.engine, 200.0, false);

    for (int n : { 40, 47, 52 })
        rig.on (0, n);

    const int stopBlock = ms (500) / kBlock;

    for (int b = 0; b < stopBlock; ++b)
    {
        rig.engine.setTransportPosition ((double) rig.position / kSr, true);
        rig.block();
    }

    rig.on ((int) rig.position + 100, 64);
    rig.engine.setTransportPosition ((double) rig.position / kSr, false);
    rig.block();

    const int s = rig.stringHolding (64);
    bool released = false;

    for (int i = 0; i < rig.engine.getRhythmEvents().getNumNoteOffs(); ++i)
        released = released || rig.engine.getRhythmEvents().getNoteOff (i).stringIndex == s;

    CHECK_MSG (s >= 0 && released, "the live note is not on a string the rhythm engine let go of");
    rig.runTo ((int) rig.position + ms (100));
    CHECK_MSG (s >= 0 && rig.engine.getStringMidiNote (s) == 64, "the rhythm engine's release ended the live note");
}

LUTHIER_TEST (NoteOrdering, aRasgueadoSoundsAllFourStrokes)
{
    // Four up-strokes, each 10-20 ms after the last. A stroke that started
    // ahead of the one before it would take its strings.
    Rig rig (PlayingMode::Poly);
    strumOnTheBeat (rig.engine, 200.0, true, StrumType::rasgueado);

    for (int n : kEChord)
        rig.on (0, n);

    constexpr int beats = 24;
    rig.runTo (ms (1000.0 * beats - 100.0));
    CHECK (rig.struck().size() == 6);

    for (int s : rig.struck())
    {
        std::vector<juce::int64> strikes;

        for (const auto& h : rig.heard)
            if (h.on && h.string == s)
                strikes.push_back (h.sample);

        int badGaps = 0;

        for (size_t i = 1; i < strikes.size(); ++i)
        {
            const auto gap = strikes[i] - strikes[i - 1];

            if (gap < ms (500))   // the next beat's burst
                badGaps += gap < ms (10) - 1 || gap > ms (20) + 1 ? 1 : 0;
        }

        CHECK_MSG ((int) strikes.size() == 4 * beats && badGaps == 0,
                   "string " + juce::String (s) + ": " + juce::String ((int) strikes.size()) + " strikes in "
                     + juce::String (beats) + " rasgueados, " + juce::String (badGaps) + " not 10-20 ms after the last");
    }
}

//==============================================================================
// A riff audition plays the same strings from a queue of its own, numbered after
// the live one in every block, whichever sounds first.

LUTHIER_TEST (NoteOrdering, aRiffNoteLeavesALiveNoteStillToCome)
{
    // Let go long after the block both are in, then inside it.
    for (int offAt : { ms (100), 240 })
    {
        const juce::String name = "key up at " + juce::String (offAt) + ": ";
        Rig rig (PlayingMode::Mono);
        playRiff (rig, 10, ms (1000));
        rig.on (200, 64);
        rig.off (offAt, 64);

        rig.runTo (ms (50));
        CHECK (rig.struck().size() == 6);
        CHECK_MSG (rig.started (64), name + "the live note never sounded");
        CHECK_MSG ((rig.stringHolding (64) >= 0) == (offAt > ms (50)),
                   name + "50 ms in, the live note is " + (offAt > ms (50) ? "not held" : "still held"));

        rig.runTo (ms (150));
        CHECK_MSG (rig.stringHolding (64) < 0, name + "the live note never ended");
        CHECK_MSG (rig.numHeld() == 5, name + juce::String (rig.numHeld()) + " strings held, expected the riff's other 5");
    }
}

LUTHIER_TEST (NoteOrdering, aLiveStrumAndARiffStrumBothSoundWhole)
{
    {
        Rig rig (PlayingMode::Poly);
        strumSlowly (rig);
        playChord (rig, 0);
        rig.runTo (ms (100));
        playRiff (rig, 10, ms (2000));   // ahead of the rest of the live strum
        rig.runTo (ms (400));

        for (int n : kEChord)
            CHECK_MSG (rig.started (n), "live note " + juce::String (n) + " was lost to the riff");
    }
    {
        Rig rig (PlayingMode::Mono);
        playRiff (rig, 0, ms (2000), ms (60));
        rig.on (ms (20), 64);
        rig.runTo (ms (100));
        CHECK (rig.started (64));

        for (int s = 0; s < 6; ++s)
            CHECK_MSG (rig.started (riffNote (s)), "the riff's note on string " + juce::String (s) + " was lost to a live one");
    }
}

LUTHIER_TEST (NoteOrdering, aLiveReleaseStillDueDoesNotEndTheRiffNoteAfterIt)
{
    // The live chord's fingers leave one by one, after the riff has struck.
    Rig rig (PlayingMode::GuitarController);
    const int keys[3] = { 64, 59, 55 };

    for (int s = 0; s < 3; ++s)
        rig.on (0, keys[s], s + 1);

    rig.runTo (ms (100));
    CHECK (rig.numHeld() == 3);

    for (int s = 0; s < 3; ++s)
        rig.off ((int) rig.position, keys[s], s + 1);

    playRiff (rig, 1, ms (1000));
    rig.runTo ((int) rig.position + ms (60));

    CHECK (rig.struck().size() == 6);
    CHECK_MSG (rig.numHeld() == 6, "the live chord's releases ended " + juce::String (6 - rig.numHeld()) + " riff notes");
    CHECK (rig.hasDamping (rig.struck(), Damping::Open));

    // MIDI out does not carry the riff, so it needs the end of each live note.
    for (int note : keys)
        CHECK_MSG (std::any_of (rig.heard.begin(), rig.heard.end(), [note] (const Rig::Heard& h) { return ! h.on && h.note == note; }),
                   "live note " + juce::String (note) + " was replaced without a note-off to MIDI out");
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

        /*  The change goes ahead unparked if this thread is not scheduled for
            200 ms, as under a stalled host; on a loaded machine, ask again. */
        void park()
        {
            for (int attempt = 0; attempt < 10; ++attempt)
            {
                parked = done = false;

                ui = std::thread ([this]
                {
                    const LuthierEngine::ScopedStructuralChange change (engine);
                    parked = true;

                    while (! done.load())
                        juce::Thread::sleep (1);
                });

                while (! parked.load())
                    block();   // fades out, then parks

                const auto rendered = engine.getSoundingNotesPublishCount();
                block();

                if (engine.getSoundingNotesPublishCount() == rendered)
                    return;

                unpark();
            }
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

LUTHIER_TEST (NoteOrdering, orderingNeverAllocates)
{
    // Everything above in one take: the schedule and the parked MIDI are fixed-size.
    ParkedRig rig;
    rig.engine.getMidiInterpreter().setPlayingMode (PlayingMode::Poly);
    strumSlowly (rig);
    const int start = (int) rig.position;

    for (int i = 0; i < 8; ++i)
        playChord (rig, start + ms (60.0 * i), start + ms (60.0 * i + 30));

    rig.cc (start + ms (400), 123, 0);

    auto allocationsIn = [&rig] (int blocks)
    {
        long count = 0;

        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;

            for (const auto& e : rig.script)
                if (e.sample >= rig.position && e.sample < rig.position + kBlock)
                    midi.addEvent (e.message, (int) (e.sample - rig.position));

            rig.buffer.clear();
            const long before = allocationsOnThisThread();
            rig.engine.processBlock (rig.buffer, midi);
            count += allocationsOnThisThread() - before;
            rig.position += kBlock;
        }

        return count;
    };

    CHECK_MSG (allocationsIn (ms (600) / kBlock) == 0, "playing allocated on the audio thread");

    rig.park();
    playChord (rig, (int) rig.position);
    CHECK_MSG (allocationsIn (4) == 0, "keeping parked MIDI allocated on the audio thread");
    rig.unpark();
    CHECK_MSG (allocationsIn (4) == 0, "replaying parked MIDI allocated on the audio thread");
}
