/*  string-interaction.md 2-3: another hand on a string that has been let go.

    A palm or a neighbour's fretting finger adds damping. A released string is
    already stopped by the finger that left it, in a quarter of a second, and
    a palm or a finger that would take longer than that must not lengthen it -
    nor, when it lifts, hand back the open string the note was before its key
    came up.
*/

#include "TestFramework.h"

#include "../LuthierEngine.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    using Damping = StringEngine::Damping;

    /** A released string's T60 (B-03), and the reading's tolerance. */
    constexpr double kReleased = 0.25, kReleasedMax = 0.26;

    struct Rig
    {
        explicit Rig (StringInteractionSettings si = {})
        {
            engine.prepare (kSr, kBlock);
            engine.setGuitarType (GuitarType::Stratocaster);
            engine.getCharacterEngine().setEnabled (false);
            engine.getTapBuffers().setPerStringWanted (true);
            engine.setStringInteraction (si);
            engine.reset();
        }

        void play (int s, double fret, Technique t = Technique::Pluck)
        {
            NoteOnEvent n;
            n.stringIndex = s;
            n.midiNote = 40 + s;
            n.fretPosition = fret;
            n.technique = t;
            n.velocity = 0.8;
            n.pitchHz = engine.getTuningEngine().computeFrequency (s, fret, 0.0);
            engine.triggerNoteNow (n);
        }

        void letGo (int s, bool letRing = false)
        {
            NoteOffEvent off;
            off.stringIndex = s;
            off.letRing = letRing;
            engine.releaseNoteNow (off);
        }

        void palm (double amount) { engine.getTechniqueEngine().setPalmMuteAmount (amount); }

        void run (double seconds)
        {
            juce::MidiBuffer midi;

            for (int b = juce::jmax (1, (int) std::ceil (seconds * kSr / kBlock)); --b >= 0;)
            {
                buffer.clear();
                engine.processBlock (buffer, midi);

                for (int s = 0; s < engine.getNumStrings(); ++s)
                    for (int i = 0; i < kBlock; ++i)
                        out[(size_t) s].push_back (engine.getTapBuffers().stringRead (s)[i]);
            }
        }

        /** What the string's loop loses now, as a T60. */
        double t60 (int s) const
        {
            const auto& str = engine.getString (s);
            const double g = juce::jlimit (1.0e-9, 0.999999999, str.getLoopGain());
            return -6.907755 * str.getCurrentDelaySamples() / (kSr * std::log (g));
        }

        /** The string's own output over its last `seconds`, in dB. */
        double levelDb (int s, double seconds) const
        {
            const auto& x = out[(size_t) s];
            double sum = 0.0;
            const auto n = juce::jmin (x.size(), (size_t) (seconds * kSr));

            for (size_t i = x.size() - n; i < x.size(); ++i)
                sum += x[i] * x[i];

            return juce::Decibels::gainToDecibels (std::sqrt (sum / (double) juce::jmax ((size_t) 1, n)), -300.0);
        }

        juce::String state (int s) const
        {
            const auto& str = engine.getString (s);
            return "damping " + juce::String ((int) str.getDamping()) + " at " + juce::String (str.getDampingAmount(), 2)
                     + ", T60 " + juce::String (t60 (s), 2) + " s";
        }

        LuthierEngine engine;
        juce::AudioBuffer<float> buffer { 2, kBlock };
        std::array<std::vector<double>, kMaxStrings> out;
    };
}

//==============================================================================
LUTHIER_TEST (ReleasedDamping, aPalmDoesNotHoldAReleasedNoteOpen)
{
    // The muted note itself, and an open one beside it that the palm covers.
    for (auto technique : { Technique::PalmMute, Technique::Pluck })
        for (double P : { 0.3, 0.5, 1.0 })
        {
            Rig rig;
            rig.palm (P);
            rig.play (5, 0.0, Technique::PalmMute);
            rig.play (4, 0.0, technique);
            rig.run (0.1);
            const double before = rig.levelDb (4, 0.02);

            rig.letGo (4);
            rig.run (0.05);
            CHECK_MSG (rig.t60 (4) <= kReleasedMax, "palm " + juce::String (P, 1) + ", 50 ms after the note-off: " + rig.state (4));

            rig.run (0.2);
            const double drop = before - rig.levelDb (4, 0.02);
            CHECK_MSG (drop >= 40.0, "palm " + juce::String (P, 1) + ": only " + juce::String (drop, 1) + " dB down after 250 ms");
        }
}

LUTHIER_TEST (ReleasedDamping, aNeighboursFingerDoesNotReopenAReleasedString)
{
    // SI-06's two styles: rock spread, classical fingertip.
    for (double style : { 1.0, 0.1 })
        for (int released : { 2, 4 })   // under the finger's underside, and its tip
        {
            auto after = [style, released] (double adjacentMute)
            {
                StringInteractionSettings si;
                si.adjacentMute = adjacentMute;
                si.frettingStyle = style;
                Rig rig (si);
                rig.play (released, 0.0);
                rig.run (0.1);
                rig.letGo (released);
                rig.play (3, 5.0);
                rig.run (0.05);
                return rig.t60 (released);
            };

            const double with = after (0.6), without = after (0.0);
            CHECK_NEAR (without, kReleased, 0.01);
            CHECK_MSG (with <= without + 1.0e-6,
                       "style " + juce::String (style, 1) + ", string " + juce::String (released) + ": T60 "
                         + juce::String (with, 2) + " s under the finger, " + juce::String (without, 2) + " s without it");
        }
}

LUTHIER_TEST (ReleasedDamping, aLiftedPalmLeavesAReleasedStringReleased)
{
    Rig rig;
    rig.palm (0.6);
    rig.play (5, 0.0, Technique::PalmMute);   // puts the palm down
    rig.play (4, 0.0);
    rig.run (0.05);
    CHECK_MSG (rig.engine.getString (4).getDamping() == Damping::PalmMute, "the palm is not on the open string");

    rig.letGo (4);
    rig.run (0.02);
    rig.palm (0.0);
    rig.run (0.02);
    CHECK_MSG (rig.engine.getString (4).getDamping() == Damping::Released && rig.t60 (4) <= kReleasedMax,
               "the palm lifted off a note that was let go: " + rig.state (4));
}

LUTHIER_TEST (ReleasedDamping, aLighterPalmDoesNotLengthenAReleasedString)
{
    // A short string under a full palm stops sooner than a fingertip stops
    // it; as the palm eases off, the fingertip's stop is still there.
    Rig rig;
    rig.palm (1.0);
    rig.play (1, 0.0, Technique::PalmMute);
    rig.play (0, 15.0);
    rig.run (0.05);
    rig.letGo (0);
    rig.run (0.02);
    CHECK_MSG (rig.t60 (0) <= kReleasedMax, "full palm: " + rig.state (0));

    for (double P : { 0.9, 0.5, 0.1, 0.0 })
    {
        rig.palm (P);
        rig.run (0.02);
        CHECK_MSG (rig.t60 (0) <= kReleasedMax, "palm eased to " + juce::String (P, 1) + ": " + rig.state (0));
    }
}

LUTHIER_TEST (ReleasedDamping, aLetRingNoteComesBackWhenThePalmLifts)
{
    // The pedal holds it: here the open string is the right thing to give back.
    Rig rig;
    rig.palm (0.6);
    rig.play (5, 0.0, Technique::PalmMute);
    rig.play (4, 0.0);
    rig.run (0.05);
    rig.letGo (4, true);
    rig.run (0.02);
    CHECK_MSG (rig.engine.getString (4).getDamping() == Damping::PalmMute, "under the palm: " + rig.state (4));
    rig.palm (0.0);
    rig.run (0.02);
    CHECK_MSG (rig.engine.getString (4).getDamping() == Damping::Open, "the palm lifted off a ringing string: " + rig.state (4));
}

//==============================================================================
// sustain-and-decay.md 5: a release that takes its time, or rings.

LUTHIER_TEST (ReleasedDamping, aPalmOverAReleaseRampEndsReleased)
{
    StringEngine::SustainShape shape;
    shape.releaseSeconds = 0.08;

    // The palm lands while the finger is still leaving, or was there first.
    for (bool palmFirst : { false, true })
    {
        Rig rig;
        rig.engine.setSustainShape (shape);

        if (palmFirst)
        {
            rig.palm (0.6);
            rig.play (5, 0.0, Technique::PalmMute);
        }

        rig.play (4, 0.0);
        rig.run (0.1);
        rig.letGo (4);
        rig.run (0.02);

        if (! palmFirst)
        {
            rig.palm (0.6);
            rig.play (5, 0.0, Technique::PalmMute);
        }

        rig.run (0.03);
        rig.palm (0.0);
        rig.run (0.1);
        CHECK_MSG (rig.engine.getString (4).getDamping() == Damping::Released && rig.t60 (4) <= kReleasedMax,
                   juce::String (palmFirst ? "palm down first: " : "palm landing mid-release: ") + rig.state (4));
    }
}

LUTHIER_TEST (ReleasedDamping, aRingingReleaseKeepsItsTouchWhenThePalmLifts)
{
    // 5.3: the clumsy lift leaves a light touch, not a stop. That is the
    // state the palm hands back.
    StringEngine::SustainShape shape;
    shape.releaseRing = 0.5;

    Rig rig;
    rig.engine.setSustainShape (shape);
    rig.palm (0.6);
    rig.play (5, 0.0, Technique::PalmMute);
    rig.play (4, 5.0);
    rig.run (0.1);
    rig.letGo (4);
    rig.run (0.02);
    rig.palm (0.0);
    rig.run (0.02);
    CHECK_MSG (rig.engine.getString (4).getDamping() == Damping::LightTouch, rig.state (4));
    CHECK_NEAR (rig.engine.getString (4).getDampingAmount(), 0.6, 1.0e-9);
}

//==============================================================================
LUTHIER_TEST (ReleasedDamping, aTapLetGoUnderThePalmStaysReleased)
{
    // two-hand-tapping.md 4: a tap with nothing fretted under it stops the
    // string itself, without a note-off.
    Rig rig;
    TapSettings tap;
    tap.armed = true;
    rig.engine.setTapSettings (tap);
    rig.palm (0.6);
    rig.play (5, 0.0, Technique::PalmMute);
    rig.run (0.02);

    auto& taps = rig.engine.getTechniqueLayer().tap;
    TapGesture gesture;
    gesture.stringIndex = 4;
    gesture.pullOffAfter = false;   // no flick: the string stops rather than ringing open
    gesture.durationMs = 0.0;
    taps.requestGesture (gesture);
    rig.run (0.1);
    CHECK_MSG (taps.isTapping (4) && rig.engine.getString (4).getDamping() == Damping::PalmMute,
               "the A string is not being tapped under the palm: " + rig.state (4));
    taps.requestRelease (4, gesture.fret);
    rig.run (0.05);
    CHECK (! taps.isTapping (4));
    CHECK_MSG (rig.t60 (4) <= kReleasedMax, "the tap let go under the palm: " + rig.state (4));
    rig.palm (0.0);
    rig.run (0.02);
    CHECK_MSG (rig.engine.getString (4).getDamping() == Damping::Released && rig.t60 (4) <= kReleasedMax,
               "then the palm lifted: " + rig.state (4));
}

//==============================================================================
LUTHIER_TEST (ReleasedDamping, theT60AHandWouldGiveIsTheOneTheLoopRuns)
{
    // The comparison is only as good as its copy of the loop's arithmetic.
    Rig rig;
    rig.run (0.1);
    auto& str = rig.engine.getString (4);

    for (auto d : { Damping::Open, Damping::LightTouch, Damping::PalmMute, Damping::PalmMuteBass, Damping::Released,
                    Damping::Choked, Damping::Silenced, Damping::Chuck, Damping::Muted })
        for (double amount : { 0.0, 0.3, 0.6, 1.0 })
        {
            if (d == Damping::Muted)
                str.setMutedDamping (0.12, 800.0);
            else
                str.setDamping (d, amount);

            const double predicted = str.getT60For (d, amount);
            juce::ignoreUnused (str.processSample (0.0));
            const double running = rig.t60 (4);
            CHECK_MSG (std::abs (running / predicted - 1.0) < 0.01,
                       "damping " + juce::String ((int) d) + " at " + juce::String (amount, 1) + ": the loop runs "
                         + juce::String (running, 3) + " s, the comparison used " + juce::String (predicted, 3) + " s");
        }
}
