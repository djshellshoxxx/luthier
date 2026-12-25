#include "MidiInterpreter.h"
#include "../../DSP/String/Harmonics.h"
#include "../../Rhythm/MutedThump.h"
#include "../../Support/BoundedMidi.h"

#include <algorithm>

namespace luthier
{

//==============================================================================
const char* getMidiTargetName (MidiTarget t) noexcept
{
    switch (t)
    {
        case MidiTarget::None:              return "None";
        case MidiTarget::VibratoDepth:      return "Vibrato Depth";
        case MidiTarget::VibratoRate:       return "Vibrato Rate";
        case MidiTarget::WhammyBar:         return "Whammy Bar";
        case MidiTarget::Expression:        return "Expression";
        case MidiTarget::MasterLevel:       return "Master Level";
        case MidiTarget::PalmMute:          return "Palm Mute";
        case MidiTarget::MutedPick:         return "Muted Pick";
        case MidiTarget::PickPosition:      return "Pick Position";
        case MidiTarget::SlideToggle:       return "Slide Mode";
        case MidiTarget::SlideGuitarToggle: return "Slide Guitar";
        case MidiTarget::PinchHarmonic:     return "Pinch Harmonic";
        case MidiTarget::NaturalHarmonic:   return "Natural Harmonic";
        case MidiTarget::Tap:               return "Tap";
        case MidiTarget::StrumSpeed:        return "Strum Speed";
        case MidiTarget::StrumDirection:    return "Strum Direction";
        case MidiTarget::Humanize:          return "Humanize";
        case MidiTarget::Drive:             return "Drive";
        case MidiTarget::Tone:              return "Tone";
        case MidiTarget::Space:             return "Space";
        case MidiTarget::Body:              return "Body";
        case MidiTarget::Attack:            return "Attack";
        case MidiTarget::ArtificialHarmonic: return "Artificial Harmonic";
        case MidiTarget::TappedHarmonic:    return "Tapped Harmonic";
        case MidiTarget::RightHandTool:     return "Right-Hand Tool";
        case MidiTarget::RestStroke:        return "Rest Stroke";
        case MidiTarget::PitchBend:         return "Pitch Bend";
        case MidiTarget::NumTargets:
        default:                            return "None";
    }
}

//==============================================================================
void MidiInterpreter::prepare (double sampleRate, int strings)
{
    sr = sampleRate;
    numStrings = juce::jlimit (1, kMaxStrings, strings);

    stringBendRange.fill (2.0);
    resetChannelMap();
    autoArt.prepare (sampleRate, numStrings);   // FEAT-ASSIST
    motif.prepare (sampleRate);                  // easter-egg: Dueling Banjos
    setChordWindowMs (chordWindowMs);
    reset();
}

void MidiInterpreter::reset() noexcept
{
    for (auto& s : slots)
    {
        s.midiNote = -1;
        s.channel = -1;
        s.held = false;
        s.sostenutoHeld = false;
        s.bendCents = 0.0;
        s.pressure = 0.0;
        s.timbre = 0.0;
        s.startedAt = 0;
        s.releaseDueAt = -1;
        s.releaseWasLetRing = false;
        s.pedalRinging = false;
        s.pedalRingingNote = -1;
    }

    lastStringForChannel.fill (-1);   // SPEC-SWEEP CT-18
    channelWheel.fill (0.0);
    channelPressure.fill (0.0);

    numPending = 0;
    currentTimestamp = 0;
    sustainDown = false;
    sostenutoDown = false;
    vibratoDepth = 0.0;
    whammyPosition = 0.0;
    // Controller values go back to their defaults like the pedals above: left
    // as they were, the first render after a preset whose CC routing differs
    // starts from the old preset's last value and does not repeat.
    expressionValue = 0.5;
    pickPosition = 0.5;
    releaseControllerSettings();
    // SPEC-SWEEP PT-21: CC 11 scales the master gain, so a stale value makes the
    // first render after a fresh engine differ from every later one (the whole
    // preset renders 4.15 dB apart). Back to unity like the controllers above.
    masterLevel.store (1.0, std::memory_order_relaxed);
    globalBendCents = 0.0;
    activeNoteCount = 0;
    lastMonoString = -1;
    activity = false;
    motif.reset();   // easter-egg: a transport reset ends any phrase in progress
    nextStrumIsUp = false;
    {
        const juce::SpinLock::ScopedLockType sl (lastChordLock);
        lastChordCount = 0;
    }

    // Deterministic humanisation after a reset, for reproducible renders.
    rng.setSeed (0x4D1D1ull);
    strumCount = 0;
    rightHandTool = 0;
    restStrokeHeld = false;
    pickPositionMoved = false;

    // FEAT-ASSIST (auto-articulation.md 4.1): history and hand position go too.
    autoArt.reset();
    pendingLegato.active = false;
    lastGroupArrival = -1000000000;
    lastGroupMask = 0;
    lastGroupSize = 0;
}

void MidiInterpreter::setNumStrings (int n) noexcept
{
    numStrings = juce::jlimit (1, kMaxStrings, n);
    autoArt.setNumStrings (numStrings);   // FEAT-ASSIST
}

void MidiInterpreter::setEngines (TuningEngine* t, TechniqueEngine* te, RubricVoicer* cv) noexcept
{
    tuning = t;
    technique = te;
    voicer = cv;
    autoArt.setTuning (t);   // FEAT-ASSIST
}

void MidiInterpreter::setPlayingMode (PlayingMode m) noexcept
{
    if (m == mode)
        return;

    mode = m;
    numPending = 0;
    pendingLegato.active = false;   // FEAT-ASSIST
}

void MidiInterpreter::setPitchBendRange (double semitones) noexcept
{
    bendRangeSemitones = juce::jlimit (0.5, 96.0, semitones);
}

void MidiInterpreter::setStringBendRange (int stringIndex, double semitones) noexcept
{
    if (juce::isPositiveAndBelow (stringIndex, kMaxStrings))
        stringBendRange[(size_t) stringIndex] = juce::jlimit (0.5, 96.0, semitones);
}

void MidiInterpreter::releaseControllerSettings() noexcept
{
    strumSpeedMs.release();
    strumDirection.release();
    vibratoRate.release();
    humaniseAmount.release();
    humanise.amount = humaniseAmount;
}

void MidiInterpreter::resetChannelMap() noexcept
{
    // The default convention: channel 1 is the high E, and the strings run
    // upward from there.
    for (int s = 0; s < kMaxStrings; ++s)
        channelMap[(size_t) s] = s + 1;
}

void MidiInterpreter::setChannelForString (int stringIndex, int channel) noexcept
{
    if (juce::isPositiveAndBelow (stringIndex, kMaxStrings))
        channelMap[(size_t) stringIndex] = juce::jlimit (0, 16, channel);
}

int MidiInterpreter::getChannelForString (int stringIndex) const noexcept
{
    return juce::isPositiveAndBelow (stringIndex, kMaxStrings)
             ? channelMap[(size_t) stringIndex] : 0;
}

void MidiInterpreter::setPitchDeadZoneCents (double cents) noexcept
{
    pitchDeadZoneCents = juce::jlimit (0.0, 100.0, cents);
}

void MidiInterpreter::setMinimumNoteDurationMs (double ms) noexcept
{
    minNoteDurationMs = juce::jlimit (0.0, 1000.0, ms);
}

void MidiInterpreter::setChordWindowMs (double ms) noexcept
{
    chordWindowMs = juce::jlimit (0.0, 50.0, ms);
    chordWindowSamples = juce::jmax (0, (int) (chordWindowMs * 0.001 * sr));
}

void MidiInterpreter::setStrumSpeedMs (double ms) noexcept
{
    strumSpeedMs.push (juce::jlimit (0.0, 60.0, ms));
}

int MidiInterpreter::getLatencySamples() const noexcept
{
    return (mode == PlayingMode::Poly) ? chordWindowSamples : 0;
}

//==============================================================================
void MidiInterpreter::resetCcMapToDefaults() noexcept
{
    ccMap.fill (MidiTarget::None);

    // Engine spec 2, "CC assignments".
    ccMap[1]  = MidiTarget::VibratoDepth;      // mod wheel
    ccMap[2]  = MidiTarget::WhammyBar;         // breath
    ccMap[4]  = MidiTarget::Expression;        // foot
    ccMap[11] = MidiTarget::MasterLevel;       // expression
    ccMap[65] = MidiTarget::SlideToggle;       // portamento
    ccMap[67] = MidiTarget::PalmMute;          // soft pedal

    // The user-mappable block, given sensible defaults rather than left blank.
    ccMap[70] = MidiTarget::PickPosition;
    ccMap[71] = MidiTarget::MutedPick;
    ccMap[72] = MidiTarget::PinchHarmonic;
    ccMap[73] = MidiTarget::NaturalHarmonic;
    ccMap[74] = MidiTarget::Tap;               // also MPE timbre; see handleController
    ccMap[75] = MidiTarget::SlideGuitarToggle;
    ccMap[76] = MidiTarget::StrumSpeed;
    ccMap[77] = MidiTarget::StrumDirection;
    ccMap[78] = MidiTarget::VibratoRate;
    ccMap[79] = MidiTarget::Humanize;

    // harmonic-realism.md 6 and fingerstyle-attack.md 5: CC 102-119 are
    // undefined in MIDI 1.0 and were unused here.
    ccMap[102] = MidiTarget::RightHandTool;
    ccMap[103] = MidiTarget::ArtificialHarmonic;
    ccMap[104] = MidiTarget::TappedHarmonic;
    ccMap[105] = MidiTarget::RestStroke;
}

void MidiInterpreter::setCcTarget (int ccNumber, MidiTarget target) noexcept
{
    if (juce::isPositiveAndBelow (ccNumber, 128))
        ccMap[(size_t) ccNumber] = target;
}

MidiTarget MidiInterpreter::getCcTarget (int ccNumber) const noexcept
{
    if (! juce::isPositiveAndBelow (ccNumber, 128))
        return MidiTarget::None;

    return ccMap[(size_t) ccNumber];
}

//==============================================================================
int MidiInterpreter::stringForChannel (int channel) const noexcept
{
    /*  The map rather than arithmetic (controllers.md 4).

        The default map is the old convention - channel 1 is the high E - so
        nothing changes for a controller that follows it. A Roland GK, which puts
        the high E on channel 11, is now expressible without a special case. */
    for (int s = 0; s < numStrings; ++s)
        if (channelMap[(size_t) s] == channel)
            return s;

    return -1;
}

void MidiInterpreter::setPitchCurve (const float* points, int numPoints) noexcept
{
    numPitchCurvePoints = (points == nullptr || numPoints < 2) ? 0 : juce::jmin (numPoints, kPitchCurvePoints);

    for (int i = 0; i < numPitchCurvePoints; ++i)
        pitchCurve[(size_t) i] = juce::jlimit (0.0f, 1.0f, points[i]);
}

double MidiInterpreter::applyPitchCurve (double normalised) const noexcept
{
    const double clamped = juce::jlimit (-1.0, 1.0, normalised);

    if (numPitchCurvePoints < 2)
        return clamped;

    const double magnitude = std::abs (clamped);
    const double position = magnitude * (double) (numPitchCurvePoints - 1);
    const int lower = juce::jlimit (0, numPitchCurvePoints - 1, (int) position);
    const int upper = juce::jmin (numPitchCurvePoints - 1, lower + 1);
    const double fraction = position - (double) lower;
    const double value = pitchCurve[(size_t) lower] + (pitchCurve[(size_t) upper] - pitchCurve[(size_t) lower]) * fraction;

    return (clamped < 0.0 ? -1.0 : 1.0) * value;
}

int MidiInterpreter::macroTargetSlot (MidiTarget target) noexcept
{
    switch (target)
    {
        case MidiTarget::Drive:  return 0;
        case MidiTarget::Tone:   return 1;
        case MidiTarget::Space:  return 2;
        case MidiTarget::Body:   return 3;
        case MidiTarget::Attack: return 4;
        default:                 return -1;
    }
}

float MidiInterpreter::takeMacroTarget (MidiTarget target) noexcept
{
    const int slot = macroTargetSlot (target);
    return slot >= 0 ? macroTargets[(size_t) slot].exchange (-1.0f, std::memory_order_relaxed) : -1.0f;
}

int MidiInterpreter::mpeStringForChannel (int channel) const noexcept
{
    for (int s = 0; s < numStrings; ++s)
        if (slots[(size_t) s].channel == channel && slots[(size_t) s].held)
            return s;

    return -1;
}

int MidiInterpreter::getStringMidiNote (int stringIndex) const noexcept
{
    if (! juce::isPositiveAndBelow (stringIndex, kMaxStrings))
        return -1;

    return slots[(size_t) stringIndex].midiNote;
}

void MidiInterpreter::setMpeEnabled (bool e) noexcept
{
    if (std::exchange (mpeEnabled, e) != e)
        forgetChannelExpression();
}

void MidiInterpreter::forgetChannelExpression() noexcept
{
    channelWheel.fill (0.0);
    channelPressure.fill (0.0);

    // A note that is held keeps what it has; the bend a released one rang out with is not
    // the next one's.
    for (auto& slot : slots)
        if (! slot.held)
            slot.bendCents = slot.pressure = 0.0;
}

double MidiInterpreter::memberBendCents (double normalised) const noexcept
{
    // SPEC-SWEEP (CT-7, CT-10): the member range (48 semitones by default), through the
    // controller profile's pitch curve.
    return applyPitchCurve (normalised) * bendRangeSemitones * 100.0;
}

void MidiInterpreter::takeChannelExpression (int stringIndex) noexcept
{
    if (! mpeEnabled)
        return;

    auto& slot = slots[(size_t) stringIndex];
    const bool member = juce::isPositiveAndBelow (slot.channel, 17) && slot.channel > 0 && slot.channel != mpeMasterChannel;

    slot.pressure = member ? channelPressure[(size_t) slot.channel] : 0.0;
    slot.bendCents = ! member ? 0.0
                   : aftertouchTarget == MidiTarget::PitchBend && slot.pressure > 0.0 ? slot.pressure * bendRangeSemitones * 100.0
                                                                                      : memberBendCents (channelWheel[(size_t) slot.channel]);

    if (std::abs (slot.bendCents) < pitchDeadZoneCents)
        slot.bendCents = 0.0;
}

void MidiInterpreter::bendEveryString (double cents, int blockOffset, PlayEventQueue& out) noexcept
{
    globalBendCents = cents;

    BendEvent e;
    e.stringIndex = -1;
    e.cents = cents;
    e.sampleOffset = blockOffset;
    out.addBend (e);
}

double MidiInterpreter::getStringVibratoDepth (int stringIndex) const noexcept
{
    if (aftertouchTarget != MidiTarget::VibratoDepth || ! juce::isPositiveAndBelow (stringIndex, kMaxStrings))
        return vibratoDepth;

    const auto& slot = slots[(size_t) stringIndex];
    return slot.held ? juce::jmax (vibratoDepth, slot.pressure) : vibratoDepth;
}

double MidiInterpreter::getStringBendCents (int stringIndex) const noexcept
{
    if (! juce::isPositiveAndBelow (stringIndex, kMaxStrings))
        return globalBendCents;

    return globalBendCents + slots[(size_t) stringIndex].bendCents;
}

//==============================================================================
void MidiInterpreter::processBlock (const juce::MidiBuffer& midi,
                                    int numSamples,
                                    int64_t blockStartSample,
                                    PlayEventQueue& out) noexcept
{
    out.clear();
    blockStart = blockStartSample;
    blockLength = numSamples;
    assistBeginBlock();   // FEAT-ASSIST

    for (const auto metadata : midi)
    {
        const auto message = BoundedMidi::inspect (metadata);
        const int offset = juce::jlimit (0, juce::jmax (0, numSamples - 1), metadata.samplePosition);
        const int64_t timestamp = blockStartSample + offset;
        const int channel = message.getChannel();

        // FEAT-ASSIST (auto-articulation.md 3.3, 3.8, 5): a waiting legato note
        // whose time has come, and what the explicit rows need from this event.
        if (pendingLegato.active)
            assistBeforeEvent (timestamp, out);

        if (isAssistEffective())
        {
            offSharesNoteOn = false;

            if (message.isNoteOff())
                for (const auto other : midi)
                    if (other.samplePosition == metadata.samplePosition && BoundedMidi::inspect (other).isNoteOn())
                        offSharesNoteOn = true;

            if (message.isPitchWheel())
                autoArt.noteBend ((mpeEnabled || mode == PlayingMode::GuitarController) ? -2 : -1, timestamp);

            if (message.isController())
            {
                const auto target = getCcTarget (message.getControllerNumber());

                if (target == MidiTarget::StrumSpeed || target == MidiTarget::StrumDirection)
                    autoArt.noteStrumController (timestamp);
            }
        }

        // SPEC-SWEEP HI-37 (host-integration 9.1): notes held on two or more
        // member channels with per-channel bend or CC 74 is MPE traffic.
        if (! mpeEnabled && mode != PlayingMode::GuitarController && channel >= 2 && channel <= 16)
        {
            const auto bit = (juce::uint32) 1u << (juce::uint32) channel;

            if (message.isNoteOn())
                mpeChannelsWithNotes |= bit;
            else if (message.isNoteOff())
                mpeChannelsWithNotes &= ~bit;
            else if ((message.isPitchWheel() || (message.isController() && message.getControllerNumber() == 74))
                     && (mpeChannelsWithNotes & bit) != 0
                     && juce::countNumberOfBits (mpeChannelsWithNotes) >= 2)
                mpeTrafficDetected.store (true, std::memory_order_relaxed);
        }

        if (message.isNoteOn())
        {
            activity = true;
            handleNoteOn (message.getNoteNumber(), channel,
                          (double) message.getVelocity() / 127.0,
                          timestamp, offset, out);
        }
        else if (message.isNoteOff())
        {
            currentTimestamp = timestamp;
            handleNoteOff (message.getNoteNumber(), channel, offset, out);
        }
        else if (message.isPitchWheel())
        {
            const double normalised = ((double) message.getPitchWheelValue() - 8192.0) / 8192.0;

            if (mpeEnabled && mpeMasterChannel > 0 && channel == mpeMasterChannel)
            {
                // The zone's own wheel: every note in it, over the zone's range.
                bendEveryString (normalised * masterBendSemitones * 100.0, offset, out);
            }
            else if ((mpeEnabled || mode == PlayingMode::GuitarController) && channel > 0)
            {
                // Per-note / per-string bend.
                int target = -1;
                channelWheel[(size_t) juce::jlimit (0, 16, channel)] = normalised;

                if (mode == PlayingMode::GuitarController)
                {
                    target = mpeEnabled ? mpeStringForChannel (channel)   // SPEC-SWEEP CT-18
                                        : stringForChannel (channel);
                }
                else
                {
                    for (int s = 0; s < numStrings; ++s)
                        if (slots[(size_t) s].channel == channel && slots[(size_t) s].held)
                            target = s;
                }

                if (target >= 0)
                {
                    // The per-string table is for hex pickups.
                    const double cents = mpeEnabled ? memberBendCents (normalised)
                                                    : applyPitchCurve (normalised) * stringBendRange[(size_t) target] * 100.0;

                    /*  controllers.md 5: some hex pickups never stop hunting for
                        the pitch of a sustained note, and emit a steady dribble
                        of small bends around it. Passing those through would
                        modulate the string engine's delay line continuously for
                        a note the player is holding still.

                        A bend inside the dead zone is ignored - but only while
                        the current bend is also inside it, so that a real bend
                        is never truncated on its way back to pitch. */
                    const bool bothInsideDeadZone =
                        pitchDeadZoneCents > 0.0
                          && std::abs (cents) < pitchDeadZoneCents
                          && std::abs (slots[(size_t) target].bendCents) < pitchDeadZoneCents;

                    if (! bothInsideDeadZone)
                    {
                        slots[(size_t) target].bendCents = cents;

                        BendEvent e;
                        e.stringIndex = target;
                        e.cents = cents;
                        e.sampleOffset = offset;
                        out.addBend (e);
                    }
                }
            }
            else
            {
                bendEveryString (normalised * bendRangeSemitones * 100.0, offset, out);
            }
        }
        else if (message.isAftertouch() || message.isChannelPressure())
        {
            const double value = (double) (message.isAftertouch()
                                             ? message.getAfterTouchValue()
                                             : message.getChannelPressureValue()) / 127.0;

            int target = -1;

            // A member channel is one finger, whether or not its note has started.
            const bool oneFinger = mpeEnabled && channel > 0 && channel != mpeMasterChannel;

            if (oneFinger)
                channelPressure[(size_t) juce::jlimit (0, 16, channel)] = value;

            if (mpeEnabled || mode == PlayingMode::GuitarController)
            {
                if (mode == PlayingMode::GuitarController)
                    target = mpeEnabled ? mpeStringForChannel (channel)   // SPEC-SWEEP CT-18
                                        : stringForChannel (channel);
                else
                    for (int s = 0; s < numStrings; ++s)
                        if (slots[(size_t) s].channel == channel && slots[(size_t) s].held)
                            target = s;
            }

            if (target >= 0)
                slots[(size_t) target].pressure = value;

            PressureEvent e;
            e.stringIndex = target;
            e.value = value;
            e.sampleOffset = offset;
            out.addPressure (e);

            // SPEC-SWEEP (PT-23): aftertouch switched to bend pushes the string it
            // belongs to (or, without per-string routing, every string) upward
            // across the bend range.
            if (aftertouchTarget == MidiTarget::PitchBend && target >= 0)
            {
                const double range = mpeEnabled ? bendRangeSemitones : stringBendRange[(size_t) target];
                slots[(size_t) target].bendCents = value * range * 100.0;

                BendEvent bend;
                bend.stringIndex = target;
                bend.cents = slots[(size_t) target].bendCents;
                bend.sampleOffset = offset;
                out.addBend (bend);
            }
            else if ((aftertouchTarget == MidiTarget::VibratoDepth && target >= 0)
                     || (oneFinger && (aftertouchTarget == MidiTarget::VibratoDepth || aftertouchTarget == MidiTarget::PitchBend)))
            {
                // Its string's alone (getStringVibratoDepth), or the note's that is to come.
            }
            else
            {
                applyTarget (aftertouchTarget, value, offset, out);
            }
        }
        else if (message.isController())
        {
            handleController (message.getControllerNumber(),
                              message.getControllerValue(),
                              channel, offset, out);
        }
        else if (message.isAllNotesOff() || message.isAllSoundOff())
        {
            allNotesOff (out, offset);
        }
    }

    // Close any chord group whose window has expired.
    flushChordGroup (blockStartSample + numSamples - chordWindowSamples, 0, numSamples, out);

    assistEndBlock (numSamples, out);   // FEAT-ASSIST: deadlines and controller state

    // And carry out any note-off that was held back for being too early.
    flushDeferredReleases (blockStartSample, numSamples, out);

    activeNoteCount = 0;

    for (int s = 0; s < numStrings; ++s)
        if (slots[(size_t) s].held)
            ++activeNoteCount;
}

//==============================================================================
void MidiInterpreter::handleNoteOn (int midiNote, int channel, double velocity,
                                    int64_t timestamp, int blockOffset, PlayEventQueue& out) noexcept
{
    if (tuning == nullptr || voicer == nullptr || technique == nullptr)
        return;

    // easter-egg: every physical note-on feeds the Dueling Banjos motif
    // detector here - the single choke point before any mode/voicing branch,
    // so the phrase is recognised whatever the playing mode. Allocation-free.
    motif.noteOn (midiNote, timestamp);

    currentTimestamp = timestamp;

    // Humanised velocity: no two strokes of a real hand are the same.
    const double velJitter = humanise.velocityVariation * humanise.amount;
    velocity = juce::jlimit (0.02, 1.0, velocity * (1.0 + rng.nextGaussian() * velJitter * 0.5));

    // harmonic-realism.md 4.2: with the sounding-pitch mapping a harmonic-
    // armed note names the pitch heard, and bypasses the voicer.
    if (harmonicSettings.soundingPitch && mode != PlayingMode::GuitarController
        && isHarmonicArmed (velocity)
        && emitSoundingHarmonic (midiNote, channel, velocity, timestamp, blockOffset, out))
        return;

    if (mode == PlayingMode::GuitarController)
    {
        // SPEC-SWEEP (CT-17/CT-18): MPE is per note, not per string. The master
        // channel carries no notes; a member channel is voiced by pitch and
        // sticks to the string it last played while that string can reach the
        // note, so a player's slide or legato phrase stays on one string.
        if (mpeEnabled)
        {
            if (mpeMasterChannel > 0 && channel == mpeMasterChannel)
                return;

            const int previous = getLastStringForChannel (channel);
            int stringIndex = -1;

            if (juce::isPositiveAndBelow (previous, numStrings))
            {
                const auto& held = slots[(size_t) previous];
                const bool takenByAnother = held.held && held.channel != channel;
                const double f = tuning->frequencyToFretPosition (
                    previous, midiToHz ((double) midiNote, tuning->getConcertA()));

                if (! takenByAnother && f > -0.5 && f <= (double) tuning->getHighestPlayableFret (previous) + 0.5)
                    stringIndex = previous;
            }

            if (stringIndex < 0)
            {
                const auto v = voicer->voiceSingleNote (midiNote, velocity, previous);

                if (! v.valid)
                    return;

                stringIndex = v.stringIndex;

                // Another member channel is holding that string: take the nearest
                // free string that can reach the note, so MPE polyphony does not
                // steal a sounding note.
                const auto& chosen = slots[(size_t) stringIndex];

                if (chosen.held && chosen.channel != channel)
                {
                    const double hz = midiToHz ((double) midiNote, tuning->getConcertA());

                    for (int distance = 1; distance < numStrings; ++distance)
                    {
                        bool found = false;

                        for (int candidate : { stringIndex - distance, stringIndex + distance })
                        {
                            if (! juce::isPositiveAndBelow (candidate, numStrings))
                                continue;

                            const auto& slot = slots[(size_t) candidate];
                            const double f = tuning->frequencyToFretPosition (candidate, hz);

                            if (! (slot.held && slot.channel != channel)
                                  && f > -0.5 && f <= (double) tuning->getHighestPlayableFret (candidate) + 0.5)
                            {
                                stringIndex = candidate;
                                found = true;
                                break;
                            }
                        }

                        if (found)
                            break;
                    }
                }
            }

            if (juce::isPositiveAndBelow (channel, 17))
                lastStringForChannel[(size_t) channel] = stringIndex;

            const double targetHz = midiToHz ((double) midiNote, tuning->getConcertA());
            const double fret = juce::jlimit (0.0, (double) tuning->getHighestPlayableFret (stringIndex),
                                              tuning->frequencyToFretPosition (stringIndex, targetHz));

            VoicedNote v;
            v.midiNote = midiNote;
            v.stringIndex = stringIndex;
            v.fretPosition = fret;
            v.velocity = velocity;
            v.valid = true;

            slots[(size_t) stringIndex].channel = channel;
            emitVoicedNote (v, timestamp, blockOffset, 0, out);
            return;
        }

        int stringIndex = stringForChannel (channel);

        if (stringIndex < 0)
        {
            // Not a per-string channel: fall back to picking a string by pitch,
            // a free one - the per-string channels may be holding the rest (PR #2).
            voicer->setOccupiedStrings (occupiedStringMask (&midiNote, 1));
            auto v = voicer->voiceSingleNote (midiNote, velocity, lastMonoString);

            if (! v.valid)
            {
                voicer->setOccupiedStrings (heldStringMask (midiNote));
                v = voicer->voiceSingleNote (midiNote, velocity, lastMonoString);
            }

            voicer->setOccupiedStrings (0);

            if (! v.valid)
                return;

            stringIndex = v.stringIndex;
        }

        const double targetHz = midiToHz ((double) midiNote, tuning->getConcertA());
        double fret = tuning->frequencyToFretPosition (stringIndex, targetHz);

        /*  Identity rule 2: a note that cannot be played on this string is clipped
            into range rather than producing a nonsense pitch. The top of the range
            is the capo'd one (ambiguity-resolutions 4.5) - a capo at 5 makes the
            neck five frets shorter, and clamping to the raw fret count would put a
            note off the end of it. */
        // SPEC-SWEEP (CT-14): counted, so the processor can log the clip.
        if (fret < -0.5 || fret > (double) tuning->getHighestPlayableFret (stringIndex) + 0.5)
            clippedNotes.fetch_add (1, std::memory_order_relaxed);

        fret = juce::jlimit (0.0, (double) tuning->getHighestPlayableFret (stringIndex), fret);

        VoicedNote v;
        v.midiNote = midiNote;
        v.stringIndex = stringIndex;
        v.fretPosition = fret;
        v.velocity = velocity;
        v.valid = true;

        slots[(size_t) stringIndex].channel = channel;
        emitVoicedNote (v, timestamp, blockOffset, 0, out);
        return;
    }

    if (mode == PlayingMode::Mono)
    {
        // FEAT-ASSIST (auto-articulation.md 4.2): planSingle instead of the voicer.
        if (assistMonoNoteOn (midiNote, channel, velocity, timestamp, blockOffset, out))
            return;

        const auto v = voicer->voiceSingleNote (midiNote, velocity, lastMonoString);

        if (! v.valid)
            return;

        lastMonoString = v.stringIndex;
        slots[(size_t) v.stringIndex].channel = channel;
        emitVoicedNote (v, timestamp, blockOffset, 0, out);
        return;
    }

    // ---- Poly mode: collect into a chord group -------------------------------
    // A note after the group's window has closed starts a group of its own.
    if (numPending > 0 && timestamp - pending[0].timestamp > chordWindowSamples)
        flushChordGroup (timestamp, blockOffset, blockOffset + 1, out);

    if (numPending >= kMaxPending)
        flushChordGroup (timestamp, blockOffset, blockOffset + 1, out);

    if (numPending < kMaxPending)
    {
        auto& p = pending[(size_t) numPending++];
        p.midiNote = midiNote;
        p.channel = channel;
        p.velocity = velocity;
        p.timestamp = timestamp;
        p.used = false;
        p.releasedAt = -1;
    }

    if (chordWindowSamples == 0)
        flushChordGroup (timestamp, blockOffset, blockOffset + 1, out);
}

//==============================================================================
uint16_t MidiInterpreter::heldStringMask (int exceptMidiNote) const noexcept
{
    uint16_t mask = 0;

    for (int s = 0; s < numStrings; ++s)
        if (slots[(size_t) s].held && slots[(size_t) s].midiNote != exceptMidiNote)
            mask = (uint16_t) (mask | (1u << s));

    return mask;
}

uint16_t MidiInterpreter::ringingStringMask (int exceptMidiNote) const noexcept
{
    uint16_t mask = 0;

    for (int s = 0; s < numStrings; ++s)
    {
        const auto& slot = slots[(size_t) s];

        if (slot.pedalRinging && ! slot.held && slot.pedalRingingNote != exceptMidiNote)
            mask = (uint16_t) (mask | (1u << s));
    }

    return mask;
}

uint16_t MidiInterpreter::occupiedStringMask (const int* notes, int count) const noexcept
{
    uint16_t held = heldStringMask();
    uint16_t ringing = ringingStringMask();

    for (int i = 0; i < count; ++i)
    {
        held = (uint16_t) (held & heldStringMask (notes[i]));
        ringing = (uint16_t) (ringing & ringingStringMask (notes[i]));
    }

    const int free = numStrings - juce::countNumberOfBits ((juce::uint32) (held | ringing));

    return free >= count ? (uint16_t) (held | ringing) : held;
}

void MidiInterpreter::placeUnvoicedNotes (const int* notes, const double* velocities, int count,
                                          uint16_t occupied, ChordVoicing& voicing) noexcept
{
    if (voicer == nullptr)
        return;

    // The strings the chord took are taken too.
    for (int i = 0; i < voicing.numNotes; ++i)
        if (voicing.notes[(size_t) i].valid)
            occupied = (uint16_t) (occupied | (1u << voicing.notes[(size_t) i].stringIndex));

    bool claimed[ChordVoicing::kMaxNotes] = {};

    for (int k = 0; k < count; ++k)
    {
        bool placed = false;

        for (int i = 0; i < voicing.numNotes && ! placed; ++i)
        {
            if (! claimed[i] && voicing.notes[(size_t) i].valid
                 && voicing.notes[(size_t) i].midiNote == notes[k])
            {
                claimed[i] = true;
                placed = true;
            }
        }

        if (placed)
            continue;

        if (voicing.numNotes >= ChordVoicing::kMaxNotes)
            break;

        voicer->setOccupiedStrings (occupied);
        const auto v = voicer->voiceSingleNote (notes[k], velocities[k], -1);

        if (! v.valid)
            continue;   // no free string sounds it: dropped, as it always was

        occupied = (uint16_t) (occupied | (1u << v.stringIndex));
        voicing.notes[(size_t) voicing.numNotes++] = v;
        voicing.droppedNotes = juce::jmax (0, voicing.droppedNotes - 1);
    }

    voicer->setOccupiedStrings (0);
}

//==============================================================================
void MidiInterpreter::flushChordGroup (int64_t upToSample, int blockOffset, int numSamples,
                                       PlayEventQueue& out) noexcept
{
    if (numPending == 0 || voicer == nullptr || tuning == nullptr)
        return;

    // Only flush notes whose window has closed.
    if (pending[0].timestamp > upToSample && chordWindowSamples > 0)
        return;

    int notes[kMaxPending];
    double velocities[kMaxPending];
    int64_t arrivals[kMaxPending];
    int64_t releases[kMaxPending];
    int channels[kMaxPending];
    const int count = numPending;

    for (int i = 0; i < count; ++i)
    {
        notes[i] = pending[(size_t) i].midiNote;
        velocities[i] = pending[(size_t) i].velocity;
        arrivals[i] = pending[(size_t) i].timestamp;
        releases[i] = pending[(size_t) i].releasedAt;
        channels[i] = pending[(size_t) i].channel;
    }

    const int64_t groupTimestamp = pending[0].timestamp;
    numPending = 0;

    /*  The group sounds when its window closes: its first note's sample plus
        the window, which is the latency getLatencySamples() reports, so after
        the host's compensation it lands where it was played. That sample is
        always inside the block doing the flush. (It used the flush's own
        offset, which at the end-of-block flush is 0, so every chord started
        at its block's first sample, up to a block early - found by
        midi-export 6's live PICK event test.) */
    blockOffset = (int) juce::jlimit ((int64_t) 0, (int64_t) juce::jmax (0, blockLength - 1),
                                      groupTimestamp + chordWindowSamples - blockStart);
    juce::ignoreUnused (numSamples);

    {
        // Try-locked: a UI reading the previous chord just keeps it one block.
        const juce::SpinLock::ScopedTryLockType sl (lastChordLock);

        if (sl.isLocked())
        {
            lastChordCount = juce::jmin (count, (int) lastChordNotes.size());
            std::copy (notes, notes + lastChordCount, lastChordNotes.begin());
        }
    }

    // FEAT-ASSIST (auto-articulation.md 3.1, 4.2): a single note is placed by
    // planSingle; a chord's voicer starts from the hand position.
    const bool assisted = isAssistEffective();

    if (assisted && count == 1
        && assistFlushSingle (notes[0], velocities[0], arrivals[0], releases[0], groupTimestamp, blockOffset, out))
        return;

    if (assisted && autoArt.rule (AssistRule::position))
        voicer->setPreferredPosition (autoArt.getHandPosition());

    /*  PR #2: the strings still holding a note are out of bounds. A chord played
        while another is held has to fit around it, or its cheapest fingering
        lands on a ringing string and kills it (C4 held on the B string, then E4
        and G4: both fit the high E, and G4 at fret 3 used to end E4 open). A
        note already held and played again re-picks its own string. */
    uint16_t occupied = occupiedStringMask (notes, count);

    voicer->setOccupiedStrings (occupied);
    auto voicing = voicer->voice (notes, velocities, count);

    // What the chord search could not place goes note by note onto free strings.
    placeUnvoicedNotes (notes, velocities, count, occupied, voicing);

    // With the pedal-ringing strings kept out a note may be left with none that
    // can sound it: then it takes a ringing string, never a held one.
    const uint16_t heldOnly = [this, notes, count]
    {
        uint16_t held = heldStringMask();

        for (int i = 0; i < count; ++i)
            held = (uint16_t) (held & heldStringMask (notes[i]));

        return held;
    }();

    if (occupied != heldOnly && voicing.numNotes < count)
    {
        occupied = heldOnly;
        voicer->setOccupiedStrings (occupied);
        voicing = voicer->voice (notes, velocities, count);
        placeUnvoicedNotes (notes, velocities, count, occupied, voicing);
    }

    if (assisted)
        autoArt.setHandPositionFromVoicing (voicer->getLastScore().handPosition);

    if (voicing.numNotes == 0)
        return;

    // ---- strum ---------------------------------------------------------------
    // A single note is not strummed; two or more are.
    const bool isChord = voicing.numNotes > 1;

    bool strumUp = (strumDirection == StrumDirection::Up);

    if (strumDirection == StrumDirection::Alternate)
    {
        strumUp = nextStrumIsUp;
        nextStrumIsUp = ! nextStrumIsUp;
    }

    /*  strum-dynamics 1.1: MPE / hex routing (source 1) and a chord the player
        rolled (source 2) carry their own timing: each note sounds at its own
        arrival, one window late like every chord, and nothing is synthesised -
        "a player who rolls a chord gets their roll". Only a chord that arrived
        all at once is strummed, as one gesture at the global crossing (source 4). */
    int64_t lastArrival = groupTimestamp;

    for (int i = 0; i < count; ++i)
        lastArrival = juce::jmax (lastArrival, arrivals[i]);

    const bool playedSpread = mpeEnabled || lastArrival > groupTimestamp;

    std::array<StrumStrike, kMaxStrings> strikes {};
    int planned = 0;

    // FEAT-ASSIST (auto-articulation.md 3.7): the chord's plan and its own timing.
    AssistPlan chordPlan;
    std::array<double, kMaxStrings> assistDelays {};
    bool assistTimed = false;

    if (assisted)
        assistPlanChordNotes (voicing, groupTimestamp, playedSpread, chordPlan);

    if (isChord && ! playedSpread && (strumSpeedMs > 0.0 || assisted))
    {
        std::array<int, kMaxStrings> order {};
        int numOrdered = 0;

        for (int i = 0; i < voicing.numNotes && numOrdered < kMaxStrings; ++i)
            if (voicing.notes[(size_t) i].valid)
                order[(size_t) numOrdered++] = voicing.notes[(size_t) i].stringIndex;

        // A downstroke crosses the low strings first: string index counts down
        // from the high E, so the low strings have the HIGHEST index.
        if (strumUp)
            std::sort (order.begin(), order.begin() + numOrdered);
        else
            std::sort (order.begin(), order.begin() + numOrdered, [] (int a, int b) { return a > b; });

        // Human strums vary in speed; a machine-even strum is instantly recognisable.
        // FEAT-ASSIST: no draw where today makes none (0.1), so Humanize's sequence is the same.
        const double speedVar = strumSpeedMs > 0.0 ? 1.0 + rng.nextGaussian() * humanise.strumSpeedVariation
                                                               * humanise.amount * 0.5
                                                   : 1.0;

        // Striker and chuck are the rhythm engine's; a live chord is the player's pick.
        auto live = strumSettings;
        live.strikerDown = live.strikerUp = Striker::pick;

        StrumRequest request;
        request.strings = order.data();
        request.numStrings = numOrdered;
        request.down = ! strumUp;
        request.sourceSps = 1000.0 / (strumSpeedMs * juce::jmax (0.05, speedVar));
        request.strumIndex = strumCount++;
        request.missScale = 0.0;   // a key the player pressed always sounds

        if (assisted)
            assistTimed = assistPlanStrum (request, order.data(), numOrdered, voicing, groupTimestamp,
                                           speedVar, chordPlan, assistDelays);

        planned = assistTimed ? 0 : strumGesture.plan (live, request, strikes.data(), (int) strikes.size());

        if (assisted && planned > 0)
            assistShapeStrikes (strikes.data(), planned, chordPlan);
    }

    // SPEC-SWEEP SD-5: the notes below are one stroke, in its direction.
    pendingStrumDirection = planned > 0 ? (strumUp ? -1 : 1) : 0;

    for (int i = 0; i < voicing.numNotes; ++i)
    {
        const auto& note = voicing.notes[(size_t) i];

        if (! note.valid)
            continue;

        int delaySamples = 0;
        double velocityScale = 1.0;

        if (planned > 0)
        {
            for (int k = 0; k < planned; ++k)
            {
                if (strikes[(size_t) k].stringIndex == note.stringIndex)
                {
                    delaySamples = (int) std::round (strikes[(size_t) k].timeSeconds * sr);
                    velocityScale = strikes[(size_t) k].force;
                    break;
                }
            }
        }
        else if (assistTimed)
        {
            delaySamples = (int) std::round (assistDelays[(size_t) i] * sr);   // FEAT-ASSIST
        }
        else if (playedSpread)
        {
            for (int k = 0; k < count; ++k)
            {
                if (notes[k] == note.midiNote)
                {
                    delaySamples = (int) (arrivals[k] - groupTimestamp);
                    break;
                }
            }
        }

        // The channel it was played on, for its bend and its release. A unison's second
        // note is the second one that came in.
        for (int k = 0; k < count; ++k)
        {
            if (notes[k] == note.midiNote && channels[k] >= 0)
            {
                slots[(size_t) juce::jlimit (0, numStrings - 1, note.stringIndex)].channel = std::exchange (channels[k], -1);
                break;
            }
        }

        auto humanised = note;
        humanised.velocity = juce::jlimit (0.02, 1.0, note.velocity * velocityScale);

        if (assisted)
            assistEmitChordNote (humanised, chordPlan, i, arrivals, notes, count, groupTimestamp,
                                 blockOffset, delaySamples, out);   // FEAT-ASSIST
        else
            emitVoicedNote (humanised, groupTimestamp, blockOffset, delaySamples, out);

        // Released before its window closed: it still sounds, for as long as it
        // was held, and flushDeferredReleases ends it. The floor keeps the
        // note-off after the note-on whatever strum delay or jitter moved it.
        for (int k = 0; k < count; ++k)
        {
            if (notes[k] != note.midiNote || releases[k] < 0)
                continue;

            auto& slot = slots[(size_t) juce::jlimit (0, numStrings - 1, note.stringIndex)];
            const int64_t heldFor = juce::jmax (releases[k] - arrivals[k], (int64_t) (0.010 * sr));

            slot.releaseDueAt = groupTimestamp + chordWindowSamples + delaySamples + heldFor;
            slot.releaseWasLetRing = sustainDown || slot.sostenutoHeld;
            releases[k] = -1;
            break;
        }
    }

    pendingStrumDirection = 0;   // SPEC-SWEEP SD-5: later notes are not this stroke's

    // REALISM-B, string-interaction.md 6: the strum crosses the strings the
    // voicing mutes between its first and last; each is struck, pitchless.
    if (planned > 0 && mutedThumpLevel > 0.0)
    {
        juce::uint32 candidates = 0;
        double velocitySum = 0.0;
        int voiced = 0;

        for (int st = 0; st < numStrings; ++st)
            candidates |= (juce::uint32) 1u << (juce::uint32) st;

        for (int i = 0; i < voicing.numNotes; ++i)
        {
            const auto& note = voicing.notes[(size_t) i];

            if (note.valid)
            {
                candidates &= ~((juce::uint32) 1u << (juce::uint32) note.stringIndex);
                velocitySum += note.velocity;
                ++voiced;
            }
        }

        std::array<MutedThump, kMaxStrings> thumps {};
        const int numThumps = planMutedThumps (strikes.data(), planned, candidates, thumps.data(), (int) thumps.size());
        const double hand = (double) voicer->getPreferredPosition();

        for (int k = 0; k < numThumps; ++k)
        {
            const auto& t = thumps[(size_t) k];
            const double strike = (voiced > 0 ? velocitySum / voiced : 0.8) * t.force;

            out.addNoteOn (makeThumpEvent (t.stringIndex, strike, mutedThumpLevel,
                                           tuning->computeFrequency (t.stringIndex, hand, 0.0),
                                           blockOffset + (int) std::round (t.timeSeconds * sr), -1));
        }
    }

    juce::ignoreUnused (numSamples);
}

//==============================================================================
void MidiInterpreter::emitVoicedNote (const VoicedNote& note, int64_t timestamp,
                                      int blockOffset, int extraDelaySamples,
                                      PlayEventQueue& out) noexcept
{
    if (! note.valid || tuning == nullptr || technique == nullptr)
        return;

    const int s = juce::jlimit (0, numStrings - 1, note.stringIndex);

    // Timing jitter: a real player is never exactly on the grid.
    const double jitterMs = humanise.timingJitterMs * humanise.amount;
    const int jitterSamples = (int) (rng.nextGaussian() * jitterMs * 0.001 * sr * 0.5);

    const int offset = juce::jmax (0, blockOffset + extraDelaySamples + jitterSamples);

    // If this string is already sounding, that note ends here.
    // SPEC-SWEEP SQ-8: remember where the finger was, first - a held note
    // moved by a revoice travels along the string (string-squeak.md 2).
    const bool wasHeld = slots[(size_t) s].held && technique->isStringActive (s);
    const double heldFret = wasHeld ? technique->getStringFret (s) : -1.0;

    if (slots[(size_t) s].held)
        technique->noteEnded (s, timestamp);

    int harmonicPartial = 0;
    double slideFromFret = -1.0;

    // FEAT-ASSIST: an assisted note also learns whether a controller chose it.
    bool explicitTech = false;
    const auto tech = currentPlan != nullptr
                        ? technique->decide (s, note.fretPosition, note.velocity, timestamp + extraDelaySamples,
                                             harmonicPartial, slideFromFret, explicitTech)
                        : technique->decide (s, note.fretPosition, note.velocity,
                                             timestamp + extraDelaySamples,
                                             harmonicPartial, slideFromFret);

    // Micro-detune, refreshed per note: identity rule for realism, and the thing
    // that stops repeated notes sounding like a sampler.
    const double detune = rng.nextGaussian() * humanise.microDetuneCents * humanise.amount * 0.5;

    NoteOnEvent e;
    e.stringIndex = s;
    e.midiNote = note.midiNote;
    e.midiChannel = slots[(size_t) s].channel;
    e.fretPosition = note.fretPosition;
    e.velocity = note.velocity;
    e.technique = tech;
    e.harmonicPartial = harmonicPartial;
    e.sampleOffset = offset;
    e.slideFromFret = slideFromFret;
    e.slideSeconds = (slideFromFret >= 0.0)
                       ? technique->slideDurationFor (note.fretPosition - slideFromFret)
                       : 0.0;

    // SPEC-SWEEP SQ-8: a re-struck note whose finger never left the string
    // (it was still held) and has moved - the shift that squeaks.
    if (wasHeld && slideFromFret < 0.0 && heldFret > 0.0 && note.fretPosition > 0.0
        && std::abs (note.fretPosition - heldFret) >= 0.5)
    {
        e.shiftFromFret = heldFret;
        e.shiftSeconds = technique->slideDurationFor (note.fretPosition - heldFret);
    }

    e.strumDirection = pendingStrumDirection;   // SPEC-SWEEP SD-5

    takeChannelExpression (s);
    e.pitchHz = tuning->computeFrequency (s, note.fretPosition,
                                          getStringBendCents (s) + detune);

    /*  harmonic-realism.md 4.1 (the pitch fix): the voiced note names the
        TOUCH, as tab writes a harmonic. The string stays at its stopped
        length - open for a natural harmonic, the fretted note for artificial
        and tapped ones - and the contact selects partial n of that. It used
        to be tuned to the touch fret and then partial n isolated on top, so
        a 12th-fret natural harmonic on the low E sounded E4, not E3. */
    const bool tappedHarmonic = tech == Technique::Tap && technique->lastDecisionWasTappedHarmonic();

    if (tech == Technique::NaturalHarmonic)
    {
        e.touchFret = harmonics::tabTouchFret (note.fretPosition);
        e.fretPosition = 0.0;
        e.harmonicPartial = harmonics::partialForFret (e.touchFret);
        e.pitchHz = tuning->computeFrequency (s, 0.0, getStringBendCents (s) + detune);
    }
    else if (tech == Technique::ArtificialHarmonic || tappedHarmonic)
    {
        const int choice = tappedHarmonic ? harmonicSettings.tappedOffsetChoice
                                          : harmonicSettings.artificialOffsetChoice;
        const double offset = harmonics::offsetFretsForChoice (choice);
        e.touchFret = note.fretPosition + offset;
        e.harmonicPartial = harmonics::findNode (harmonics::touchFractionFromBridge (e.touchFret, note.fretPosition),
                                                 648.0, 2.5).partial;
    }

    if (currentPlan != nullptr)
        assistDecorate (e, tech, explicitTech, blockStart + offset);   // FEAT-ASSIST

    out.addNoteOn (e);

    slots[(size_t) s].midiNote = note.midiNote;
    slots[(size_t) s].held = true;
    slots[(size_t) s].pedalRinging = false;
    slots[(size_t) s].startedAt = timestamp;
    slots[(size_t) s].releaseDueAt = -1;
}

//==============================================================================
juce::String MidiInterpreter::getLastChordName() const
{
    std::array<int, 16> chord {};
    int count = 0;

    {
        const juce::SpinLock::ScopedLockType sl (lastChordLock);
        chord = lastChordNotes;
        count = lastChordCount;
    }

    return count > 0 ? ChordVoicer::identifyChord (chord.data(), count) : juce::String();
}

bool MidiInterpreter::isHarmonicArmed (double velocity) const noexcept
{
    return technique != nullptr && technique->isNaturalHarmonicArmed (velocity);
}

bool MidiInterpreter::emitSoundingHarmonic (int midiNote, int channel, double velocity, int64_t timestamp,
                                            int blockOffset, PlayEventQueue& out) noexcept
{
    if (tuning == nullptr || technique == nullptr || voicer == nullptr)
        return false;

    const double targetHz = midiToHz ((double) midiNote, tuning->getConcertA());

    double openHz[kMaxStrings] {};
    int maxFrets = 24;

    for (int s = 0; s < numStrings; ++s)
    {
        openHz[s] = tuning->computeFrequency (s, 0.0, 0.0);
        maxFrets = juce::jmin (maxFrets, tuning->getHighestPlayableFret (s));
    }

    const double handFret = lastMonoString >= 0 ? technique->getStringFret (lastMonoString) : 5.0;
    const auto found = harmonics::locate (targetHz, openHz, harmonicSettings.inharmonicityB,
                                          numStrings, maxFrets, handFret);

    if (found.found)
    {
        VoicedNote v;
        v.midiNote = midiNote;
        v.stringIndex = found.stringIndex;
        v.fretPosition = found.touchFret;   // the touch; emitVoicedNote stops it open
        v.velocity = velocity;
        v.valid = true;

        slots[(size_t) v.stringIndex].channel = channel;
        emitVoicedNote (v, timestamp, blockOffset, 0, out);
        return true;
    }

    /*  None found: an artificial harmonic of the note `offset` semitones down
        (4.2), so the pitch asked for is still the pitch heard. */
    const double offset = harmonics::offsetFretsForChoice (harmonicSettings.artificialOffsetChoice);
    const auto v = voicer->voiceSingleNote (midiNote - (int) std::round (offset), velocity, lastMonoString);

    if (! v.valid)
        return false;

    const bool naturalHeld = technique->isNaturalHarmonicTriggerHeld();
    const bool artificialHeld = technique->isArtificialHarmonicTriggerHeld();
    const bool velocityTrigger = technique->isHarmonicVelocityTriggerEnabled();

    technique->setNaturalHarmonicTrigger (false);
    technique->setHarmonicVelocityTriggerEnabled (false);
    technique->setArtificialHarmonicTrigger (true);

    slots[(size_t) v.stringIndex].channel = channel;
    auto played = v;
    played.midiNote = midiNote;
    emitVoicedNote (played, timestamp, blockOffset, 0, out);

    // Hand the triggers back as the controllers left them.
    technique->setArtificialHarmonicTrigger (artificialHeld);
    technique->setNaturalHarmonicTrigger (naturalHeld);
    technique->setHarmonicVelocityTriggerEnabled (velocityTrigger);
    return true;
}

//==============================================================================
void MidiInterpreter::handleNoteOff (int midiNote, int channel, int blockOffset,
                                     PlayEventQueue& out) noexcept
{
    // FEAT-ASSIST (auto-articulation.md 3.2 hand-over, 3.3, 3.8 fall).
    if (assistNoteOff (midiNote, channel, blockOffset, out))
        return;

    // The string that played this note on this channel first: a hex pickup
    // playing a unison on two strings sends the same note on two channels, and
    // releasing one must not stop the other.
    for (int s = 0; s < numStrings; ++s)
    {
        const auto& slot = slots[(size_t) s];

        if (slot.held && slot.midiNote == midiNote && slot.channel == channel)
        {
            releaseString (s, blockOffset, out);
            return;
        }
    }

    // Per-string and MPE member notes were voiced immediately on their own
    // channel. A late release for a superseded pitch must leave a unison on
    // another string sounding. Keyboard modes retain their pitch-only fallback.
    if (mode == PlayingMode::GuitarController)
        return;

    // A note still waiting in the chord window that is released before the window
    // closes was a mistake or a very short stab; let it through anyway so it sounds,
    // then release it.
    for (int s = 0; s < numStrings; ++s)
    {
        if (slots[(size_t) s].held && slots[(size_t) s].midiNote == midiNote)
        {
            releaseString (s, blockOffset, out);
            return;
        }
    }

    // Still waiting in the chord window: remembered, and ended once voiced
    // (flushChordGroup). Dropping it left the note sounding for ever.
    for (int i = 0; i < numPending; ++i)
    {
        auto& p = pending[(size_t) i];

        if (p.midiNote == midiNote && p.releasedAt < 0)
        {
            p.releasedAt = currentTimestamp;
            return;
        }
    }
}

void MidiInterpreter::leaveBendAtRelease (StringSlot& slot, bool letRing) const noexcept
{
    slot.pressure = 0.0;

    // A string left ringing keeps the pitch it was bent to, and so does the tail of an MPE
    // note: the next one there takes its own channel's wheel.
    if (! letRing && ! mpeEnabled)
        slot.bendCents = 0.0;
}

void MidiInterpreter::flushDeferredReleases (int64_t blockStartSample, int numSamples,
                                             PlayEventQueue& out) noexcept
{
    for (int s = 0; s < numStrings; ++s)
    {
        auto& slot = slots[(size_t) s];

        if (slot.releaseDueAt < 0 || ! slot.held)
            continue;

        if (slot.releaseDueAt >= blockStartSample + numSamples)
            continue;

        const int offset = juce::jlimit (0, juce::jmax (0, numSamples - 1),
                                         (int) (slot.releaseDueAt - blockStartSample));

        // The pedal that held it may have come up while the release waited.
        const bool letRing = slot.releaseWasLetRing && (sustainDown || slot.sostenutoHeld);

        NoteOffEvent e;
        e.stringIndex = s;
        e.midiNote = slot.midiNote;
        e.sampleOffset = offset;
        e.letRing = letRing;
        if (! out.addNoteOff (e))
            continue; // keep held/releaseDueAt until a later block has capacity

        slot.pedalRinging = letRing;
        slot.pedalRingingNote = slot.midiNote;
        slot.held = false;
        slot.midiNote = -1;
        leaveBendAtRelease (slot, letRing);
        slot.releaseDueAt = -1;

        if (technique != nullptr && ! letRing)
            technique->noteEnded (s, 0);
    }
}

void MidiInterpreter::releaseString (int stringIndex, int blockOffset, PlayEventQueue& out) noexcept
{
    if (! juce::isPositiveAndBelow (stringIndex, kMaxStrings))
        return;

    auto& slot = slots[(size_t) stringIndex];

    if (! slot.held)
        return;

    // The sustain pedal lets every string ring; sostenuto holds only the notes
    // that were down when the pedal was pressed.
    const bool letRing = sustainDown || slot.sostenutoHeld;

    /*  controllers.md 5: a controller with lazy note-offs sends one far too
        early. Rather than dropping it - which would leave the note hanging if no
        second one ever came - it is deferred to the earliest moment the note is
        allowed to end, and flushDeferredReleases carries it out then. */
    if (minNoteDurationMs > 0.0)
    {
        const int64_t minimumSamples = (int64_t) (minNoteDurationMs * 0.001 * sr);
        const int64_t dueAt = slot.startedAt + minimumSamples;

        if (currentTimestamp < dueAt)
        {
            slot.releaseDueAt = dueAt;
            slot.releaseWasLetRing = letRing;
            return;
        }
    }

    NoteOffEvent e;
    e.stringIndex = stringIndex;
    e.midiNote = slot.midiNote;
    e.sampleOffset = blockOffset;
    e.letRing = letRing;
    if (! out.addNoteOff (e))
    {
        // Admission failed: clearing held here would forget the only release
        // obligation while the rendered string keeps sounding. Reuse the
        // existing minimum-duration retry path on the next block.
        slot.releaseDueAt = blockStart + juce::jmax (1, blockLength);
        slot.releaseWasLetRing = letRing;
        return;
    }

    slot.pedalRinging = letRing;
    slot.pedalRingingNote = slot.midiNote;
    slot.held = false;
    slot.midiNote = -1;
    leaveBendAtRelease (slot, letRing);
    slot.releaseDueAt = -1;

    if (technique != nullptr && ! letRing)
        technique->noteEnded (stringIndex, 0);
}

//==============================================================================
void MidiInterpreter::handleController (int cc, int value, int channel,
                                        int blockOffset, PlayEventQueue& out) noexcept
{
    const double v = (double) value / 127.0;

    ControlEvent ce;
    ce.ccNumber = cc;
    ce.value = v;
    ce.sampleOffset = blockOffset;
    out.addControl (ce);

    // ---- pedals, which are not remappable -----------------------------------
    if (cc == 64)
    {
        const bool down = value >= 64;

        const bool lifting = sustainDown && ! down;
        sustainDown = down;

        // Releasing the pedal drops every string whose key is already up. This
        // loop used to only `continue`, so a note let go under the pedal rang on
        // at its open sustain for seconds after the pedal lifted (B-03/class 5).
        if (lifting)
            for (int s = 0; s < numStrings; ++s)
                releasePedalRinging (s, blockOffset, out);

        return;
    }

    if (cc == 66)
    {
        const bool down = value >= 64;

        if (down && ! sostenutoDown)
        {
            for (int s = 0; s < numStrings; ++s)
                slots[(size_t) s].sostenutoHeld = slots[(size_t) s].held;
        }
        else if (! down)
        {
            for (int s = 0; s < numStrings; ++s)
                slots[(size_t) s].sostenutoHeld = false;

            if (sostenutoDown && ! sustainDown)
                for (int s = 0; s < numStrings; ++s)
                    releasePedalRinging (s, blockOffset, out);
        }

        sostenutoDown = down;
        return;
    }

    if (cc == 123 || cc == 120)
    {
        allNotesOff (out, blockOffset);
        return;
    }

    // ---- MPE timbre ----------------------------------------------------------
    // CC 74 is the MPE Y-axis. When MPE is on it belongs to the note, not to the
    // global technique map.
    if (cc == 74 && mpeEnabled)
    {
        for (int s = 0; s < numStrings; ++s)
            if (slots[(size_t) s].channel == channel && slots[(size_t) s].held)
                slots[(size_t) s].timbre = v;

        return;
    }

    applyTarget (getCcTarget (cc), v, blockOffset, out);
}

//==============================================================================
void MidiInterpreter::applyTarget (MidiTarget target, double value, int blockOffset,
                                   PlayEventQueue& out) noexcept
{
    juce::ignoreUnused (blockOffset, out);

    if (technique == nullptr)
        return;

    switch (target)
    {
        case MidiTarget::VibratoDepth:      vibratoDepth = value; break;
        case MidiTarget::VibratoRate:       vibratoRate.control (juce::jmap (value, 3.0, 8.0)); break;
        case MidiTarget::WhammyBar:         whammyPosition = value * 2.0 - 1.0; break;
        case MidiTarget::Expression:        expressionValue = value; break;
        case MidiTarget::PickPosition:      pickPosition = value; pickPositionMoved = true; break;
        case MidiTarget::PalmMute:          technique->setPalmMuteAmount (value); break;
        case MidiTarget::MutedPick:         technique->setMutedPickAmount (value); break;
        case MidiTarget::SlideToggle:       technique->setSlideMode (value >= 0.5); break;
        case MidiTarget::SlideGuitarToggle: technique->controlSlideGuitarMode (value >= 0.5); break;
        case MidiTarget::PinchHarmonic:     technique->setPinchHarmonicTrigger (value >= 0.5); break;
        case MidiTarget::NaturalHarmonic:   technique->setNaturalHarmonicTrigger (value >= 0.5); break;
        case MidiTarget::Tap:               technique->setTapTrigger (value >= 0.5); break;
        case MidiTarget::ArtificialHarmonic: technique->setArtificialHarmonicTrigger (value >= 0.5); break;
        case MidiTarget::TappedHarmonic:    technique->setTappedHarmonicTrigger (value >= 0.5); break;

        // fingerstyle-attack.md 5: seven bands of 128/7 - Off, Pick, Finger,
        // Thumb, Thumbpick, Slap, Pop.
        case MidiTarget::RightHandTool:
            rightHandTool = juce::jlimit (0, 6, (int) (juce::jlimit (0.0, 1.0, value) * 127.0 / (128.0 / 7.0)));
            break;

        case MidiTarget::RestStroke:        restStrokeHeld = value >= 0.5; break;
        case MidiTarget::StrumSpeed:        strumSpeedMs.control (juce::jmap (value, 0.0, 30.0)); break;

        case MidiTarget::StrumDirection:
            strumDirection.control ((value < 0.33) ? StrumDirection::Down
                                  : (value < 0.66) ? StrumDirection::Up
                                                   : StrumDirection::Alternate);
            break;

        case MidiTarget::Humanize:
            humaniseAmount.control (value);
            humanise.amount = value;
            break;

        // SPEC-SWEEP (PT-21): these land on plugin parameters rather than on
        // the interpreter. The master level is read by the parameter bridge
        // every block; the macros are taken by the processor's timer.
        case MidiTarget::MasterLevel:
            masterLevel.store (juce::jlimit (0.0, 1.0, value), std::memory_order_relaxed);
            break;

        case MidiTarget::Drive:
        case MidiTarget::Tone:
        case MidiTarget::Space:
        case MidiTarget::Body:
        case MidiTarget::Attack:
            if (const int slot = macroTargetSlot (target); slot >= 0)
                macroTargets[(size_t) slot].store ((float) juce::jlimit (0.0, 1.0, value), std::memory_order_relaxed);
            break;

        case MidiTarget::PitchBend:   // SPEC-SWEEP (PT-23): a global upward bend
        {
            bendEveryString (value * bendRangeSemitones * 100.0, blockOffset, out);
            break;
        }

        case MidiTarget::None:
        case MidiTarget::NumTargets:
        default:
            break;
    }
}

//==============================================================================
void MidiInterpreter::releasePedalRinging (int stringIndex, int blockOffset, PlayEventQueue& out) noexcept
{
    auto& slot = slots[(size_t) stringIndex];

    if (! slot.pedalRinging || slot.held || slot.sostenutoHeld || sustainDown)
        return;

    NoteOffEvent e;
    e.stringIndex = stringIndex;
    e.midiNote = slot.pedalRingingNote;
    e.sampleOffset = blockOffset;
    e.letRing = false;
    out.addNoteOff (e);

    slot.pedalRinging = false;
    slot.pedalRingingNote = -1;

    if (technique != nullptr)
        technique->noteEnded (stringIndex, 0);
}

//==============================================================================
void MidiInterpreter::allNotesOff (PlayEventQueue& out, int blockOffset) noexcept
{
    numPending = 0;
    pendingLegato.active = false;   // FEAT-ASSIST
    out.addAllNotesOff (blockOffset);   // the rest of a strum still crossing

    for (int s = 0; s < numStrings; ++s)
    {
        slots[(size_t) s].sostenutoHeld = false;

        // A string a pedal was holding open is sounding too: all notes off
        // stops it as well.
        if (slots[(size_t) s].held || slots[(size_t) s].pedalRinging)
        {
            NoteOffEvent e;
            e.stringIndex = s;
            e.midiNote = slots[(size_t) s].held ? slots[(size_t) s].midiNote : slots[(size_t) s].pedalRingingNote;
            e.sampleOffset = blockOffset;
            e.letRing = false;
            out.addNoteOff (e);
        }

        slots[(size_t) s].pedalRinging = false;
        slots[(size_t) s].pedalRingingNote = -1;

        slots[(size_t) s].held = false;
        slots[(size_t) s].midiNote = -1;
        slots[(size_t) s].bendCents = 0.0;
        slots[(size_t) s].pressure = 0.0;

        if (technique != nullptr)
            technique->noteEnded (s, 0);
    }

    sustainDown = false;
    sostenutoDown = false;
    activeNoteCount = 0;
}

} // namespace luthier
