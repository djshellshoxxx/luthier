/*  Regression tests for the string model: slides, vibrato and intonation in the
    engine's per-block pitch, the pitch of damped notes, the voice steal, and the
    bridge coupling of octave pairs. */

#include "TestFramework.h"

#include "../DSP/Coupling/CouplingMatrix.h"
#include "../DSP/String/StringEngine.h"
#include "../LuthierEngine.h"
#include "../Model/Guitar/GuitarLibrary.h"
#include "../Model/Guitar/StringMaterials.h"

#include <complex>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    double centsBetween (double hz, double reference)
    {
        return 1200.0 * std::log2 (juce::jmax (1.0e-6, hz) / juce::jmax (1.0e-6, reference));
    }

    double toDb (double x) { return 20.0 * std::log10 (juce::jmax (1.0e-12, x)); }

    /** A bare engine rendering in host blocks of one size. */
    struct EngineRig
    {
        EngineRig (double sampleRate, int blockSize, GuitarType type = GuitarType::Stratocaster)
            : sr (sampleRate), block (blockSize), buffer (2, blockSize)
        {
            engine.prepare (sr, block);
            engine.setGuitarType (type);
            engine.getTuningEngine().setDriftEnabled (false);
        }

        void run (double seconds, std::function<void()> perBlock = {}, int modWheel = -1)
        {
            const int blocks = juce::jmax (1, (int) std::ceil (seconds * sr / block));

            for (int b = 0; b < blocks; ++b)
            {
                juce::MidiBuffer midi;

                if (b == 0 && modWheel >= 0)
                    midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, modWheel), 0);

                buffer.clear();
                engine.processBlock (buffer, midi);

                if (perBlock)
                    perBlock();
            }
        }

        NoteOnEvent note (int string, double fret)
        {
            NoteOnEvent e;
            e.stringIndex = string;
            e.fretPosition = fret;
            e.pitchHz = nominal (string, fret);
            return e;
        }

        double nominal (int string, double fret) { return engine.getTuningEngine().computeFrequency (string, fret, 0.0); }
        double hz (int string) const { return engine.getString (string).getCurrentFrequency(); }
        double centsOff (int string, double fret) { return centsBetween (hz (string), nominal (string, fret)); }

        double sr;
        int block;
        LuthierEngine engine;
        juce::AudioBuffer<float> buffer;
    };

    Excitation::Params pluck (double velocity = 0.8)
    {
        Excitation::Params p;
        p.velocity = velocity;
        return p;
    }

    void setUpString (StringEngine& s, double sr, double hz)
    {
        s.prepare (sr, 512);

        StringEngine::Physical physical;
        physical.sustainSeconds = 6.0;
        physical.openBrightnessHz = 5000.0;
        physical.inharmonicityB = 0.00005;
        s.setPhysical (physical);
        s.snapToFrequency (hz);
    }
}

//==============================================================================
//  Slides, vibrato and intonation (LuthierEngine)
//==============================================================================
/*  The slide time was used as a smoothing time constant and never restored: a slide
    was 37 % short of its fret when it should have landed, and the vibrato and bends
    on the note after it went through the same slow filter. */
LUTHIER_TEST (StringModel, aFingerSlideLandsOnTimeAndKeepsItsVibrato)
{
    constexpr int string = 3;
    constexpr double from = 3.0;

    for (int block : { 64, 512 })
    {
        for (double frets : { 2.0, 12.0 })
        {
            const auto label = juce::String (frets, 0) + " frets, block " + juce::String (block) + ": ";
            EngineRig slid (48000.0, block), plucked (48000.0, block);

            for (auto* rig : { &slid, &plucked })
            {
                rig->engine.triggerNoteNow (rig->note (string, from));
                rig->run (0.3);
            }

            auto slide = slid.note (string, from + frets);
            slide.technique = Technique::Slide;
            slide.slideFromFret = from;
            slide.slideSeconds = slid.engine.getTechniqueEngine().slideDurationFor (frets);
            slid.engine.triggerNoteNow (slide);
            plucked.engine.triggerNoteNow (plucked.note (string, from + frets));

            // Still on its way at 40 %, there by 120 %.
            double before = 0.0;
            slid.run (0.4 * slide.slideSeconds, [&] { before = slid.centsOff (string, from + frets); });
            CHECK_MSG (block > 64 || (before < -20.0 && before > -100.0 * frets + 10.0),
                       label + "at 40 % of the slide the pitch was " + juce::String (before, 1) + " cents from the target");

            const int done = juce::jmax (1, (int) std::ceil (0.4 * slide.slideSeconds * 48000.0 / block)) * block;
            slid.run (1.2 * slide.slideSeconds - done / 48000.0);
            CHECK_MSG (std::abs (slid.centsOff (string, from + frets)) < 10.0,
                       label + "the slide landed " + juce::String (slid.centsOff (string, from + frets), 1) + " cents off");

            // The same mod-wheel vibrato on the slid note and on a plucked one.
            auto depthOf = [&] (EngineRig& rig)
            {
                double depth = 0.0;
                rig.run (3.0, {}, 127);
                rig.run (1.0, [&] { depth = std::max (depth, std::abs (rig.centsOff (string, from + frets))); });
                return depth;
            };

            const double afterSlide = depthOf (slid), afterPluck = depthOf (plucked);
            CHECK_MSG (afterPluck > 5.0, label + "no vibrato on the plucked note");
            CHECK_MSG (std::abs (afterSlide / afterPluck - 1.0) < 0.1,
                       label + "vibrato " + juce::String (afterSlide, 1) + " cents after a slide, "
                         + juce::String (afterPluck, 1) + " after a pluck");
        }
    }
}

/*  A worn crown and the saddle height move a fretted note by a few cents. The offset
    was written at the note-on and replaced by the next block's pitch. */
LUTHIER_TEST (StringModel, aWornFretKeepsItsIntonationOffset)
{
    constexpr int string = 2;

    for (int block : { 64, 512 })
    {
        const auto label = "block " + juce::String (block) + ": ";

        auto makeRig = [block] (bool characterOn)
        {
            auto rig = std::make_unique<EngineRig> (48000.0, block);
            auto& character = rig->engine.getCharacterEngine();
            character.setEnabled (characterOn);
            character.setAmount (1.0);
            character.setFretWear (0, 1.0);
            character.setFretWear (5, 1.0);
            character.setFretWear (12, 0.0);
            return rig;
        };

        auto heldFor = [] (EngineRig& rig, double fret)
        {
            rig.engine.triggerNoteNow (rig.note (string, fret));
            rig.run (1.0);
            return rig.centsOff (string, fret);
        };

        auto worn = makeRig (true);
        const auto& character = worn->engine.getCharacterEngine();
        const double saddleAt5 = character.getSaddleIntonationCents (string, 5.0);
        const double expected = character.getFretDetuneCents (5.0) + saddleAt5;

        // Everything else that moves the pitch, so only the offset is compared.
        auto fresh = makeRig (false);
        const double elsewhere = heldFor (*fresh, 5.0);
        CHECK_MSG (std::abs (elsewhere) < 0.01, label + "Character off moved the note " + juce::String (elsewhere, 3) + " cents");

        CHECK (expected < -2.0);
        CHECK_NEAR (heldFor (*worn, 5.0), expected, 0.05);

        // The nut stops an open string, not a fret.
        auto open = makeRig (true);
        CHECK_NEAR (heldFor (*open, 0.0), 0.0, 0.01);

        // A bar does not touch the frets.
        auto barred = makeRig (true);
        SlideSettings bar;
        bar.enabled = true;
        bar.mode = SlideMode::lapSteel;
        bar.intonationAssist = 0.0;
        barred->engine.setSlideSettings (bar);
        auto onTheBar = barred->note (string, 5.0);
        onTheBar.technique = Technique::SlideGuitar;
        barred->engine.triggerNoteNow (onTheBar);
        barred->run (1.0);
        CHECK (barred->engine.getSlideEngine().isUnderBar (string));
        CHECK_NEAR (barred->centsOff (string, 5.0), 0.0, 0.05);

        // A tap stops the string at its own fret, and lifting it hands the string back.
        auto tapped = makeRig (true);
        TapSettings taps;
        taps.armed = true;
        taps.source = TapSource::fretboard;
        tapped->engine.setTapSettings (taps);
        heldFor (*tapped, 5.0);
        TapGesture gesture;
        gesture.stringIndex = string;
        gesture.fret = 12.0;
        gesture.durationMs = 200.0;
        tapped->engine.getTechniqueLayer().tap.requestGesture (gesture);
        tapped->run (0.1);
        CHECK (tapped->engine.getTechniqueLayer().tap.isTapping (string));
        CHECK_NEAR (tapped->centsOff (string, 12.0), character.getSaddleIntonationCents (string, 12.0), 0.05);
        tapped->run (0.5);
        CHECK (! tapped->engine.getTechniqueLayer().tap.isTapping (string));
        CHECK_NEAR (tapped->centsOff (string, 5.0), expected, 0.05);
    }
}

/*  The vibrato's fade-in took 2 % of the way per host block, so its time constant
    was 66 ms at 64 samples and 2.1 s at 2048: a live take and its bounce differed. */
LUTHIER_TEST (StringModel, vibratoFadesInAtTheSameSpeedAtEveryBlockSize)
{
    constexpr int string = 2;

    // Loudness of the wobble rather than its peak: at 2048 samples the pitch moves
    // about four times per cycle, which misses most of the peaks.
    auto depth = [] (double sr, int block, double fromSeconds, double seconds)
    {
        EngineRig rig (sr, block);
        rig.engine.triggerNoteNow (rig.note (string, 5.0));
        rig.run (0.2);

        double sum = 0.0;
        int count = 0;
        rig.run (fromSeconds, {}, 127);
        rig.run (seconds, [&] { const double c = rig.centsOff (string, 5.0); sum += c * c; ++count; });
        return std::sqrt (sum / juce::jmax (1, count));
    };

    const double early = depth (48000.0, 512, 0.3, 0.9);
    const double settled = depth (48000.0, 512, 4.0, 0.9);
    CHECK_MSG (settled > 5.0 && early < settled * 0.85 && early > settled * 0.4,
               "at 48 kHz and 512 the wobble was " + juce::String (early, 2) + " cents early and "
                 + juce::String (settled, 2) + " settled");

    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (int block : { 64, 512, 2048 })
        {
            const double here = depth (sr, block, 0.3, 0.9);
            CHECK_MSG (std::abs (here / early - 1.0) < 0.10,
                       juce::String (sr, 0) + " Hz, block " + juce::String (block) + ": "
                         + juce::String (here, 2) + " cents against " + juce::String (early, 2));
        }
}

//==============================================================================
//  Gauges
//==============================================================================
/*  The compiled 12-string read a six-string gauge set by string number, which gave
    the G octave a .053 and the low E's octave a .200. */
LUTHIER_TEST (StringModel, aCompiledTwelveStringIsStrungByCourse)
{
    LuthierEngine engine;
    engine.prepare (48000.0, 256);
    engine.setGuitarType (GuitarType::TwelveString);
    CHECK (engine.getNumStrings() == 12);

    engine.getValidator().reset();

    for (auto gauge : { StringGauge::AcousticLight, StringGauge::Regular })
    {
        engine.setStringGauge (gauge);

        for (int s = 0; s < 12; ++s)
        {
            const int course = GuitarLibrary::courseForString (s);
            const double main = StringMaterials::getGaugeDiameterInches (gauge, course);
            const double inches = engine.getStringSpec (s).diameterInches;
            const auto label = "string " + juce::String (s) + " is ." + juce::String (juce::roundToInt (inches * 1000.0)).paddedLeft ('0', 3);

            if (GuitarLibrary::twelveStringOctaveOffset (s) == 0.0)
                CHECK_MSG (std::abs (inches - main) < 1.0e-9, label + ", not the course's " + juce::String (main, 3));
            else
                CHECK_MSG (inches > main * 0.3 && inches < main * 0.6, label + " beside a " + juce::String (main, 3));

            CHECK_MSG (StringMaterials::isTensionPlayable (engine.getStringSpec (s).tensionNewtons, engine.getGuitarSpec().scaleLengthMm),
                       label + " at " + juce::String (engine.getStringSpec (s).tensionNewtons, 1) + " N");
        }
    }

    CHECK_MSG (engine.getValidator().getFailureCount (ValidationCheck::StringTension) == 0,
               "the validator corrected " + juce::String (engine.getValidator().getFailureCount (ValidationCheck::StringTension)) + " tensions");

    // The factory 10-47 set's proportions, on the .012 to .053 set.
    engine.setStringGauge (StringGauge::AcousticLight);
    CHECK_NEAR (engine.getStringSpec (5).diameterInches, 0.024 * 8.0 / 23.0, 1.0e-6);
    CHECK_NEAR (engine.getStringSpec (11).diameterInches, 0.053 * 27.0 / 47.0, 1.0e-6);

    // A gauge of the player's own still wins, and every other guitar reads its set as before.
    engine.setCustomStringGauge (5, 0.009);
    CHECK_NEAR (engine.getStringSpec (5).diameterInches, 0.009, 1.0e-9);

    for (int t = 0; t < (int) GuitarType::NumTypes; ++t)
    {
        LuthierEngine other;
        other.prepare (48000.0, 256);
        other.setGuitarType ((GuitarType) t);

        if (other.getGuitarSpec().twelveString)
            continue;

        for (int s = 0; s < other.getNumStrings(); ++s)
            CHECK_NEAR (other.getStringSpec (s).diameterInches,
                        juce::jlimit (0.005, 0.2, StringMaterials::getGaugeDiameterInches (other.getGuitarSpec().stringGauge, s)), 1.0e-9);
    }
}

//==============================================================================
//  The string loop
//==============================================================================
/*  The loop was shortened by the loop filter's delay at 0 Hz. Damping brings the
    cutoff down to the note, where the filter delays it less: a full palm mute on E5
    was a third of a semitone sharp and a high note swooped up as it was released. */
LUTHIER_TEST (StringModel, dampedNotesStayInTune)
{
    using Damping = StringEngine::Damping;

    // Frequency from the phase advance over one period, under a four-period window:
    // a muted note is gone before an FFT could resolve it.
    auto measure = [] (const std::vector<double>& x, int start, double hz, double sr)
    {
        const int window = (int) (4.0 * sr / hz), hop = (int) std::round (sr / hz);

        auto phasor = [&] (int from)
        {
            std::complex<double> sum;

            for (int i = 0; i < window; ++i)
                sum += (0.5 - 0.5 * std::cos (constants::kTwoPi * i / window)) * x[(size_t) (from + i)]
                         * std::polar (1.0, -constants::kTwoPi * hz * (from + i) / sr);

            return sum;
        };

        return hz + std::arg (phasor (start + hop) / phasor (start)) * sr / (constants::kTwoPi * hop);
    };

    struct Case { const char* name; Damping damping; double amount, highestHz; };

    // The bass palm to the top of a bass's neck; the others to A5.
    const Case cases[] = { { "open", Damping::Open, 1.0, 880.0 },
                           { "palm mute 0.5", Damping::PalmMute, 0.5, 880.0 },
                           { "palm mute 1.0", Damping::PalmMute, 1.0, 880.0 },
                           { "bass palm mute", Damping::PalmMuteBass, 1.0, 440.0 },
                           { "released", Damping::Released, 1.0, 880.0 } };

    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (const auto& c : cases)
            for (double hz : { 98.0, 196.0, 294.0, 440.0, 659.0, 880.0 })
            {
                if (hz > c.highestHz)
                    continue;

                StringEngine s;
                setUpString (s, sr, hz);

                const bool atRelease = c.damping == Damping::Released;
                const int releaseAt = atRelease ? (int) (0.1 * sr) : 0;

                if (! atRelease)
                    s.setDamping (c.damping, c.amount);

                s.excite (pluck());

                std::vector<double> x ((size_t) (0.25 * sr));

                for (int i = 0; i < (int) x.size(); ++i)
                {
                    if (atRelease && i == releaseAt)
                        s.setDamping (c.damping, c.amount);

                    x[(size_t) i] = s.processSample (0.0);
                }

                // Once the pluck is all in the loop: a period, and its timing jitter.
                const double measured = measure (x, releaseAt + (int) (0.0015 * sr + 2.0 * sr / hz), hz, sr);
                const double cents = centsBetween (measured, hz);

                CHECK_MSG (std::abs (cents) < 12.0,
                           juce::String (c.name) + ", " + juce::String (hz, 0) + " Hz at " + juce::String (sr, 0) + ": "
                             + juce::String (cents, 1) + " cents off");
            }
}

/*  A pluck on a ringing string fades the old note over 5 ms, which is less than one
    trip round a low string's loop: the rest of the old wave came back at full level
    under the new note, at whatever phase it had. */
LUTHIER_TEST (StringModel, aRepluckLeavesNothingOfTheOldNote)
{
    constexpr double sr = 48000.0;

    for (double hz : { 41.203, 82.407, 110.0, 196.0, 329.63 })
        for (double newHz : { hz, hz * 1.5 })
        {
            const auto label = juce::String (hz, 0) + " to " + juce::String (newHz, 0) + " Hz: ";

            // Two strings with the same history of random draws, so their second plucks
            // are the same samples. One is silent when it comes.
            StringEngine ringing, silent;

            for (auto* s : { &ringing, &silent })
            {
                setUpString (*s, sr, hz);
                s->excite (pluck());
            }

            std::vector<double> old;
            double previous = 0.0, ownStep = 0.0;

            for (int i = 0; i < (int) (0.3 * sr); ++i)
            {
                const double y = ringing.processSample (0.0);
                silent.processSample (0.0);

                if (i > (int) (0.2 * sr))
                {
                    ownStep = std::max (ownStep, std::abs (y - previous));
                    old.push_back (y);
                }

                previous = y;
            }

            silent.setDamping (StringEngine::Damping::Silenced);

            for (int i = 0; i < (int) (2.0 * sr); ++i)
                silent.processSample (0.0);

            silent.setDamping (StringEngine::Damping::Open);

            for (auto* s : { &ringing, &silent })
            {
                s->snapToFrequency (newHz);
                s->excite (pluck());
            }

            CHECK (ringing.isStealPending() && ! silent.isStealPending());

            // The fade, and the gap before the new note first comes round, are smooth.
            double fadeStep = 0.0;
            std::vector<double> difference;
            const int quiet = (int) (sr / newHz) - 16;

            while (ringing.isStealPending() && old.size() < (size_t) sr)
            {
                const double y = ringing.processSample (0.0);
                fadeStep = std::max (fadeStep, std::abs (y - previous));
                previous = y;
                old.push_back (y);
            }

            silent.processSample (0.0);   // the sample both plucks are launched on

            for (int i = 0; i < (int) (0.2 * sr); ++i)
            {
                const double y = ringing.processSample (0.0);

                if (i < quiet)
                    fadeStep = std::max (fadeStep, std::abs (y - previous));

                previous = y;
                difference.push_back (y - silent.processSample (0.0));
            }

            CHECK_MSG (fadeStep <= ownStep * 1.05, label + "the steal stepped " + juce::String (fadeStep, 4)
                                                     + " against the note's own " + juce::String (ownStep, 4));

            const int from = (int) (0.05 * sr);
            const double left = toDb (rms (difference.data() + from, (int) difference.size() - from)
                                        / rms (old.data(), (int) (0.1 * sr) - 1));
            CHECK_MSG (left < -40.0, label + "the old note is still there at " + juce::String (left, 1) + " dB");
        }
}

//==============================================================================
//  Bridge coupling
//==============================================================================
namespace
{
    struct CourseRender
    {
        std::vector<double> low, octave;

        /** The level at the octave's fundamental in one second of the course, dB. */
        double levelDb (double hz, int second) const
        {
            constexpr int n = 48000;
            std::complex<double> sum;

            for (int i = 0; i < n; ++i)
            {
                const auto at = (size_t) (second * n + i);
                sum += (0.5 - 0.5 * std::cos (constants::kTwoPi * i / n)) * (low[at] + octave[at])
                         * std::polar (1.0, -constants::kTwoPi * hz * i / n);
            }

            return toDb (4.0 * std::abs (sum) / n);
        }
    };

    /** A 12-string's low course wired as LuthierEngine wires it, the low string plucked. */
    CourseRender renderCourse (double amount, double lowHz, double lowInches, double octaveInches, double cents)
    {
        constexpr double sr = 48000.0;
        constexpr double scaleMm = 648.0;

        StringEngine strings[2];
        CouplingMatrix coupling;
        coupling.prepare (sr, 2);
        coupling.setAmount (amount);
        coupling.buildDefault (0.020);

        const double hz[2] = { lowHz, 2.0 * lowHz * std::pow (2.0, cents / 1200.0) };
        const double inches[2] = { lowInches, octaveInches };

        for (int s = 0; s < 2; ++s)
        {
            strings[s].prepare (sr, 512);
            strings[s].setIndex (s);
            strings[s].setPhysical (StringMaterials::toPhysical (
                StringMaterials::computeSpec (StringMaterial::PhosphorBronze, StringGauge::AcousticLight, StringAge::Fresh,
                                              s, hz[s], scaleMm, inches[s]), scaleMm));
            strings[s].snapToFrequency (hz[s]);
            coupling.setStringFrequency (s, hz[s]);
        }

        strings[0].excite (pluck());

        double bridge[kMaxStrings] {}, in[kMaxStrings] {};
        CourseRender r;

        for (int i = 0; i < (int) sr * 5; ++i)
        {
            coupling.process (bridge, in);
            r.low.push_back (strings[0].processSample (in[0]));
            r.octave.push_back (strings[1].processSample (in[1]));

            for (int s = 0; s < 2; ++s)
                bridge[s] = strings[s].getBridgeOutput();
        }

        return r;
    }

    struct Course { double hz, low, octave; };
    const Course kCourses[] = { { 82.407, 0.047, 0.027 }, { 110.0, 0.039, 0.018 }, { 146.832, 0.030, 0.012 } };
}

/*  A string's second partial and its octave neighbour's fundamental fed each other
    with nothing taken from the sender: the low course's 165 Hz rang nine times too
    long at the default amount and grew at full Sympathetic. */
LUTHIER_TEST (StringModel, anOctavePairDecaysLikeItsStrings)
{
    for (const auto& c : kCourses)
    {
        const auto alone = renderCourse (0.0, c.hz, c.low, c.octave, 0.0);
        const double aloneRate = (alone.levelDb (2.0 * c.hz, 1) - alone.levelDb (2.0 * c.hz, 4)) / 3.0;

        for (double amount : { 0.85, 1.0 })
            for (double cents : { 0.0, 1.5, 3.0 })
            {
                const auto pair = renderCourse (amount, c.hz, c.low, c.octave, cents);
                juce::String trace;
                bool falls = true;

                for (int k = 0; k < 5; ++k)
                {
                    const double level = pair.levelDb (2.0 * c.hz, k);
                    falls = falls && (k == 0 || level < pair.levelDb (2.0 * c.hz, k - 1) - 3.0);
                    trace << juce::String (level, 1) << " ";
                }

                const double rate = (pair.levelDb (2.0 * c.hz, 1) - pair.levelDb (2.0 * c.hz, 4)) / 3.0;
                const auto label = juce::String (2.0 * c.hz, 0) + " Hz, amount " + juce::String (amount, 2) + ", "
                                     + juce::String (cents, 1) + " cents: ";

                CHECK_MSG (falls, label + "dB per second " + trace);
                CHECK_MSG (rate > aloneRate / 1.5, label + "falls " + juce::String (rate, 1) + " dB/s, "
                                                     + juce::String (aloneRate, 1) + " uncoupled");
            }
    }
}

/*  ...while the unplucked octave string still answers. The unison pair's floor (0.02)
    here would leave it 34 dB further down. */
LUTHIER_TEST (StringModel, anOctaveStringStillRingsInSympathy)
{
    for (const auto& c : kCourses)
        for (double cents : { 0.0, 3.0 })
        {
            const auto pair = renderCourse (0.85, c.hz, c.low, c.octave, cents);
            double plucked = 0.0, octave = 0.0;

            for (size_t i = 0; i < 48000; ++i)
            {
                plucked = std::max (plucked, std::abs (pair.low[i]));
                octave = std::max (octave, std::abs (pair.octave[i]));
            }

            CHECK_MSG (toDb (octave / plucked) > -39.0,
                       juce::String (2.0 * c.hz, 0) + " Hz, " + juce::String (cents, 0) + " cents: the octave string rings at "
                         + juce::String (toDb (octave / plucked), 1) + " dB re the plucked one");
        }
}
