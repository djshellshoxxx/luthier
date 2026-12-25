#pragma once

/*  The typed events that flow from the MIDI interpreter into the string engines.

    Everything here is a fixed-size POD in a fixed-capacity queue: the whole chain
    from MidiBuffer to excitation runs on the audio thread and must never allocate.
*/

#include "../../DSP/Common/DspCommon.h"

namespace luthier
{

//==============================================================================
enum class Technique
{
    Pluck,
    HammerOn,
    PullOff,
    Slide,
    Bend,
    Vibrato,
    PalmMute,
    MutedPick,
    NaturalHarmonic,
    PinchHarmonic,
    ArtificialHarmonic,
    Tap,
    SlideGuitar,
    Strum,
    NumTechniques
};

const char* getTechniqueName (Technique t) noexcept;

//==============================================================================
enum class PlayingMode
{
    Mono,             ///< One string at a time; legato between notes.
    Poly,             ///< Chord voicing engine assigns strings.
    GuitarController, ///< MIDI channel = string, or MPE.
    NumModes
};

enum class StrumDirection { Down, Up, Alternate, NumDirections };

//==============================================================================
struct NoteOnEvent
{
    int    stringIndex   = 0;
    int    midiNote      = 60;
    int    midiChannel   = 1;
    double fretPosition  = 0.0;
    double pitchHz       = 261.626;
    double velocity      = 0.8;
    Technique technique  = Technique::Pluck;
    int    harmonicPartial = 0;
    int    sampleOffset  = 0;
    double slideFromFret = -1.0;   ///< >= 0 means glide from here.
    double slideSeconds  = 0.0;

    /** strum-dynamics 6.1: how much of a chuck this strike is - 0 ordinary, 1
        the fretting hand flat across the strings. */
    double chuck         = 0.0;

    /** strum-dynamics 5: what struck the string, as an Excitation::Material
        index, or -1 for the player's own pick (the PICK group). */
    int    strikerMaterial = -1;

    /** bass-techniques 9 (MODEL-GAPS): the technique the bass step grid (or an
        imported BASS_TECH event) names for this note, as a BassStepType index;
        -1 lets the slap's own triggers decide. Inert on a guitar. */
    int    bassTechnique = -1;

    /** riff-library 5.1: the palm-mute depth this note asks for, 0 to 1; -1
        uses TechniqueEngine::getPalmMuteAmount(). Read at the PalmMute
        damping switch in LuthierEngine::triggerNote. */
    double palmMuteDepth = -1.0;

    /** riff-library 5.1 / 5.4: the note's string, fret and technique were
        chosen explicitly (a riff note, or an imported Luthier-profile NOTE):
        auto-articulation must leave it alone. */
    bool   explicitArticulation = false;
    /*  harmonic-realism.md 4.1: where the harmonic is touched, as a fret
        (fractional), or -1 for a note that is not touched. The string is
        tuned to the stopped fret (fretPosition, the open string for a natural
        harmonic); the touch only selects the partial. A Tap with a touch fret
        is a tapped harmonic (3). */
    double touchFret     = -1.0;

    /*  string-interaction.md 6: a strum crossing a string the fretting hand
        mutes. The string is struck but no note is reported: no string
        activity, no held note, no MIDI out. */
    bool   deadStrike    = false;

    /*  fingerstyle-attack.md 3: the pattern's finger (a Finger from
        Rhythm/Patterns.h: 0 p, 1 i, 2 m, 3 a, 4 e), or -1 for none. */
    int    finger        = -1;

    /** SPEC-SWEEP SQ-8 (string-squeak.md 2): the fret this string's finger was
        still holding when the note was re-voiced here - a chord change that
        moves a held note, the finger travelling along the string without
        lifting. -1 when the finger was lifted (or nothing was held). The note
        is still struck as its technique says; this only adds the travel. */
    double shiftFromFret = -1.0;
    double shiftSeconds  = 0.0;
    // ==== BEGIN FEAT-ASSIST fields ====
    // auto-articulation.md 4.2: what Performance Assist decided. The defaults
    // leave today's behaviour alone.
    juce::uint16 autoRules = 0;             ///< aa_rules bits that fired on this note
    double attackBrightnessScale = 1.0;     ///< 3.5 / 3.7: on Excitation::Params::brightness
    double attackNoiseScale = 1.0;          ///< 3.5 / 3.7: on Excitation::Params::noiseAmount
    double palmMuteAmount = -1.0;           ///< 3.6: -1 uses the controller amount
    bool   upStroke = false;                ///< 3.7
    int    autoOrnament = 0;                ///< 3.8: 1 bend-into half, 2 whole, 3 slide-in
    juce::int64 arrivalSample = 0;          ///< when the key went down
    int    muteLiftSamples = -1;            ///< 3.6: the mute lifts this long after the note, if still held
    bool   autoAccent = false;              ///< 3.5: captured with an accent mark
    juce::uint16 autoStrumMask = 0;         ///< 3.7: a strum's struck strings, on its first note

    // explicitArticulation (auto-articulation.md 5) is riff-library 5.1's field above.
    // ==== END FEAT-ASSIST fields ====
    // muting-rhythm.md 2-4 (TECHNIQUES): the strike's mute, a MuteType index
    // (0 open), with the step's own palm pressure / position or -1 for the
    // defaults, and the pattern step's dynamic (-1 when not from a pattern).
    int    muteType       = 0;
    double mutePressure   = -1.0;
    double mutePositionMm = -1.0;
    double stepDynamic    = -1.0;

    /** SPEC-SWEEP SD-5 (strum-dynamics 2.1): the stroke this strike is part of -
        +1 a down-strum, -1 an up-strum, 0 not a strum. A down-stroke meets the
        string at a steeper angle (harder, brighter, more click), an up-stroke
        at a shallower one (softer, more chirp, less click). */
    int    strumDirection = 0;

    int    order = 0;   ///< stamped by PlayEventQueue
};

struct NoteOffEvent
{
    int stringIndex  = 0;
    int midiNote     = 60;
    int sampleOffset = 0;
    bool letRing     = false;
    int order        = 0;   ///< stamped by PlayEventQueue
};

struct BendEvent
{
    int    stringIndex  = -1;      ///< -1 = all strings.
    double cents        = 0.0;
    int    sampleOffset = 0;
};

struct PressureEvent
{
    int    stringIndex  = -1;
    double value        = 0.0;
    int    sampleOffset = 0;
};

struct ControlEvent
{
    int ccNumber     = 0;
    double value     = 0.0;
    int sampleOffset = 0;
};

//==============================================================================
/** Fixed-capacity, allocation-free event queue for one block.

    Note-ons and note-offs are kept apart, but each is stamped with its place
    among the two: a strum, jitter or stagger moves an event's sample, and the
    order they were played in is what says which note a note-off ends. */
class PlayEventQueue
{
public:
    static constexpr int kCapacity = 192;

    void clear() noexcept
    {
        numNoteOns = 0;
        numNoteOffs = 0;
        numBends = 0;
        numPressures = 0;
        numControls = 0;
        lastOrder = 0;
        allNotesOffOrder = 0;
        overflowed = false;
    }

    bool addNoteOn (const NoteOnEvent& e) noexcept
    {
        if (numNoteOns >= kCapacity) { overflowed = true; return false; }
        noteOns[numNoteOns] = e;
        noteOns[numNoteOns++].order = ++lastOrder;
        return true;
    }

    /** @p first: let go before anything else in this queue was played. */
    bool addNoteOff (const NoteOffEvent& e, bool first = false) noexcept
    {
        if (numNoteOffs >= kCapacity) { overflowed = true; return false; }
        noteOffs[numNoteOffs] = e;
        noteOffs[numNoteOffs++].order = first ? 0 : ++lastOrder;
        return true;
    }

    /** What was played before this and has not sounded by @p sampleOffset never
        does. The strings already sounding need their own note-offs. */
    void addAllNotesOff (int sampleOffset) noexcept
    {
        allNotesOffOrder = ++lastOrder;
        allNotesOffSample = sampleOffset;
    }

    bool addBend (const BendEvent& e) noexcept
    {
        if (numBends >= kCapacity) { overflowed = true; return false; }
        bends[numBends++] = e;
        return true;
    }

    bool addPressure (const PressureEvent& e) noexcept
    {
        if (numPressures >= kCapacity) { overflowed = true; return false; }
        pressures[numPressures++] = e;
        return true;
    }

    bool addControl (const ControlEvent& e) noexcept
    {
        if (numControls >= kCapacity) { overflowed = true; return false; }
        controls[numControls++] = e;
        return true;
    }

    int getNumNoteOns() const noexcept   { return numNoteOns; }
    int getNumNoteOffs() const noexcept  { return numNoteOffs; }
    int getNumBends() const noexcept     { return numBends; }
    int getNumPressures() const noexcept { return numPressures; }
    int getNumControls() const noexcept  { return numControls; }

    const NoteOnEvent&   getNoteOn (int i) const noexcept   { return noteOns[juce::jlimit (0, kCapacity - 1, i)]; }
    const NoteOffEvent&  getNoteOff (int i) const noexcept  { return noteOffs[juce::jlimit (0, kCapacity - 1, i)]; }
    const BendEvent&     getBend (int i) const noexcept     { return bends[juce::jlimit (0, kCapacity - 1, i)]; }
    const PressureEvent& getPressure (int i) const noexcept { return pressures[juce::jlimit (0, kCapacity - 1, i)]; }
    const ControlEvent&  getControl (int i) const noexcept  { return controls[juce::jlimit (0, kCapacity - 1, i)]; }

    NoteOnEvent& getMutableNoteOn (int i) noexcept { return noteOns[juce::jlimit (0, kCapacity - 1, i)]; }

    int getLastOrder() const noexcept         { return lastOrder; }
    int getAllNotesOffOrder() const noexcept  { return allNotesOffOrder; }   ///< 0 = none
    int getAllNotesOffSample() const noexcept { return allNotesOffSample; }

    /** True if the block produced more events than the queue can hold. Surfaces in
        the diagnostics panel rather than failing silently. */
    bool didOverflow() const noexcept { return overflowed; }

private:
    NoteOnEvent   noteOns[kCapacity];
    NoteOffEvent  noteOffs[kCapacity];
    BendEvent     bends[kCapacity];
    PressureEvent pressures[kCapacity];
    ControlEvent  controls[kCapacity];

    int numNoteOns = 0, numNoteOffs = 0, numBends = 0, numPressures = 0, numControls = 0;
    int lastOrder = 0, allNotesOffOrder = 0, allNotesOffSample = 0;
    bool overflowed = false;
};

} // namespace luthier
