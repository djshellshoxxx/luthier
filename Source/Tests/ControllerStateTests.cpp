/*  What a session, an undo and an A/B recall do with the controller profile
    (controllers.md, CT-2). The library's copy of the profile used to be applied
    again on every one of them, over the saved bend range, MPE switch, CC map and
    the Controllers page's edits. */

#include "TestFramework.h"

#include "../PluginProcessor.h"
#include "../Controllers/ControllerProfile.h"
#include "../UI/OptionsPages.h"

using namespace luthier;
using namespace luthier::tests;

namespace
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;

    void render (LuthierAudioProcessor& p, int blocks, juce::MidiBuffer midi = {})
    {
        juce::AudioBuffer<float> buffer (juce::jmax (2, p.getTotalNumOutputChannels()), kBlock);

        for (int i = 0; i < blocks; ++i)
        {
            buffer.clear();
            p.processBlock (buffer, midi);
            midi.clear();
        }
    }

    ControllerProfile libraryProfile (const char* id)
    {
        const ControllerProfileLibrary library;
        return library.getProfile (library.indexOf (id));
    }

    juce::var stateOf (LuthierAudioProcessor& p)
    {
        juce::MemoryBlock block;
        p.getStateInformation (block);
        return juce::JSON::parse (LuthierAudioProcessor::stateBlobToText (block.getData(), (int) block.getSize()));
    }

    void restore (LuthierAudioProcessor& p, const juce::var& state)
    {
        const auto json = juce::JSON::toString (state, true);
        p.setStateInformation (json.toRawUTF8(), (int) json.getNumBytesAsUTF8());
    }

    /** As a build from before the profile itself was saved wrote it. */
    juce::var withIdOnly (juce::var state)
    {
        state.getDynamicObject()->removeProperty ("controllerProfileData");
        return state;
    }

    float plain (LuthierAudioProcessor& p, const char* id)
    {
        auto* parameter = p.getState().getParameter (id);
        return parameter->convertFrom0to1 (parameter->getValue());
    }

    void setPlain (LuthierAudioProcessor& p, const char* id, float value)
    {
        auto* parameter = p.getState().getParameter (id);
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
        parameter->endChangeGesture();
    }

    MidiInterpreter& interpreter (LuthierAudioProcessor& p) { return p.getEngine().getMidiInterpreter(); }

    /** Where a full bend up on @p channel takes the string that channel plays. */
    double fullBendCents (LuthierAudioProcessor& p, int channel, int note, int stringIndex)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (channel, note, 0.8f), 0);
        midi.addEvent (juce::MidiMessage::pitchWheel (channel, 16383), 64);
        render (p, 1, midi);
        const double cents = interpreter (p).getStringBendCents (stringIndex);
        render (p, 1, [&] { juce::MidiBuffer off; off.addEvent (juce::MidiMessage::pitchWheel (channel, 8192), 0);
                            off.addEvent (juce::MidiMessage::noteOff (channel, note), 1); return off; }());
        return cents;
    }

    ControllerProfile editedMpeProfile()
    {
        auto profile = libraryProfile ("generic-mpe");
        profile.memberPitchBendSemis = 24.0;   // the library says 48
        profile.latencyMsMeasured = 8.0;
        profile.pitchDeadZoneCents = 13.0;
        profile.minimumNoteDurationMs = 35.0;
        return profile;
    }

    void checkEditedMpeProfile (TestContext& ctx, LuthierAudioProcessor& p, const juce::String& when)
    {
        render (p, 2);
        auto& interp = interpreter (p);
        CHECK_MSG (std::abs (plain (p, ParamIDs::bendRange) - 24.0f) < 0.01f,
                   when + ": the bend range parameter reads " + juce::String (plain (p, ParamIDs::bendRange)));
        CHECK_MSG (std::abs (interp.getPitchBendRange() - 24.0) < 0.01,
                   when + ": notes bend over " + juce::String (interp.getPitchBendRange()));
        CHECK_MSG (std::abs (p.getControllerStage().getLatencyMs() - 8.0) < 1.0e-9,
                   when + ": latency " + juce::String (p.getControllerStage().getLatencyMs()));
        CHECK_MSG (std::abs (interp.getPitchDeadZoneCents() - 13.0) < 1.0e-9,
                   when + ": dead zone " + juce::String (interp.getPitchDeadZoneCents()));
        CHECK_MSG (std::abs (interp.getMinimumNoteDurationMs() - 35.0) < 1.0e-9,
                   when + ": minimum note " + juce::String (interp.getMinimumNoteDurationMs()));
        CHECK_MSG (interp.isMpeEnabled() && plain (p, ParamIDs::mpeEnabled) > 0.5f, when + ": MPE went off");
        CHECK_MSG (interp.getPlayingMode() == PlayingMode::GuitarController,
                   when + ": the controller no longer plays strings by channel");
    }

    /** What a note on @p channel sounds at once it has been voiced, or 0. */
    double soundingHz (LuthierAudioProcessor& p, int channel, int note)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (channel, note, 0.8f), 0);
        render (p, 24, midi);
        double hz = 0.0;

        for (int s = 0; s < kMaxStrings; ++s)
            if (interpreter (p).getStringMidiNote (s) == note)
                hz = p.getEngine().getStringFrequency (s);

        midi.clear();
        midi.addEvent (juce::MidiMessage::noteOff (channel, note), 0);
        render (p, 24, midi);
        return hz;
    }

    /** MPE is off, so a channel is no string number: E2 is E2 on any of them. */
    void checkVoicedByPitch (TestContext& ctx, LuthierAudioProcessor& p, const juce::String& when)
    {
        render (p, 2);
        CHECK_MSG (! interpreter (p).isMpeEnabled() && plain (p, ParamIDs::mpeEnabled) < 0.5f, when + ": MPE came back on");
        CHECK_MSG ((int) interpreter (p).getPlayingMode() == (int) plain (p, ParamIDs::playingMode),
                   when + ": playing mode " + juce::String ((int) interpreter (p).getPlayingMode())
                     + ", the parameter says " + juce::String (plain (p, ParamIDs::playingMode)));

        for (const int channel : { 1, 2 })
        {
            const double hz = soundingHz (p, channel, 40);
            CHECK_MSG (std::abs (1200.0 * std::log2 (juce::jmax (1.0, hz) / 82.407)) < 50.0,
                       when + ": E2 on channel " + juce::String (channel) + " sounds at " + juce::String (hz) + " Hz");
        }
    }

    void checkCalibration (TestContext& ctx, LuthierAudioProcessor& p, const juce::String& when)
    {
        render (p, 2);
        const auto profile = p.getControllerProfile();
        CHECK_MSG (std::abs (p.getControllerStage().getLatencyMs() - 9.0) < 1.0e-9 && std::abs (profile.getEffectiveLatencyMs() - 9.0) < 1.0e-9,
                   when + ": latency " + juce::String (p.getControllerStage().getLatencyMs()));
        CHECK_MSG (std::abs (interpreter (p).getPitchDeadZoneCents() - 17.0) < 1.0e-9 && std::abs (profile.pitchDeadZoneCents - 17.0) < 1.0e-9,
                   when + ": dead zone " + juce::String (interpreter (p).getPitchDeadZoneCents()));
        CHECK_MSG (std::abs (interpreter (p).getMinimumNoteDurationMs() - 60.0) < 1.0e-9 && std::abs (profile.minimumNoteDurationMs - 60.0) < 1.0e-9,
                   when + ": minimum note " + juce::String (interpreter (p).getMinimumNoteDurationMs()));
    }

    /** The Controllers page's calibration sliders. */
    struct Sliders
    {
        explicit Sliders (ControllersPage& page)
        {
            for (auto* child : page.getChildren())
                if (auto* slider = dynamic_cast<juce::Slider*> (child))
                {
                    if (slider->getTextValueSuffix() == " cents")                                  deadZone = slider;
                    else if (slider->getTextValueSuffix() == " ms" && slider->getMaximum() < 100.0) latency = slider;
                    else if (slider->getTextValueSuffix() == " ms")                                minimumNote = slider;
                }
        }

        bool found() const { return deadZone != nullptr && latency != nullptr && minimumNote != nullptr; }
        juce::Slider* deadZone = nullptr;
        juce::Slider* latency = nullptr;
        juce::Slider* minimumNote = nullptr;
    };
}

//==============================================================================
LUTHIER_TEST (ControllerState, anEditedProfileSurvivesTheSession)
{
    LuthierAudioProcessor source;
    source.prepareToPlay (kSr, kBlock);
    source.applyControllerProfile (editedMpeProfile());
    checkEditedMpeProfile (ctx, source, "applied");
    const auto saved = stateOf (source);

    LuthierAudioProcessor restored;
    restored.prepareToPlay (kSr, kBlock);
    restore (restored, saved);
    checkEditedMpeProfile (ctx, restored, "reopened");
    CHECK (! restored.getUnknownHostSections().contains ("controllerProfileData"));

    // Saving again writes the same session (clap-validator state-reproducibility).
    CHECK (juce::JSON::toString (stateOf (restored), true) == juce::JSON::toString (saved, true));
}

LUTHIER_TEST (ControllerState, undoRedoAndABKeepTheEditedProfile)
{
    LuthierAudioProcessor p;
    p.prepareToPlay (kSr, kBlock);
    p.applyControllerProfile (editedMpeProfile());
    checkEditedMpeProfile (ctx, p, "applied");

    const float gain = plain (p, ParamIDs::ampGain);
    setPlain (p, ParamIDs::ampGain, gain * 0.5f);
    CHECK (p.canUndo());
    p.undo();
    CHECK_NEAR (plain (p, ParamIDs::ampGain), gain, 1.0e-3);
    checkEditedMpeProfile (ctx, p, "undo");
    p.redo();
    checkEditedMpeProfile (ctx, p, "redo");
    p.setSlotBActive (true);
    checkEditedMpeProfile (ctx, p, "B");
    p.setSlotBActive (false);
    checkEditedMpeProfile (ctx, p, "A");
}

/*  A calibration belongs to the controller on the desk, not to the sound that
    an undo step or an A/B slot holds: made after either was captured, it stays. */
LUTHIER_TEST (ControllerState, undoAndABKeepALaterCalibration)
{
    const auto calibrate = [] (LuthierAudioProcessor& p)
    {
        auto edited = p.getControllerProfile();
        edited.latencyMsMeasured = 9.0;
        edited.pitchDeadZoneCents = 17.0;
        edited.minimumNoteDurationMs = 60.0;
        p.setControllerCalibration (edited);
    };

    {
        LuthierAudioProcessor p;
        p.prepareToPlay (kSr, kBlock);
        p.applyControllerProfile (libraryProfile ("roland-gk"));
        render (p, 2);

        const float gain = plain (p, ParamIDs::ampGain);
        setPlain (p, ParamIDs::ampGain, gain * 0.5f);
        calibrate (p);
        checkCalibration (ctx, p, "calibrated");
        p.undo();
        CHECK_NEAR (plain (p, ParamIDs::ampGain), gain, 1.0e-3);
        checkCalibration (ctx, p, "undo");
        CHECK (interpreter (p).getChannelForString (2) == 13);
        p.redo();
        checkCalibration (ctx, p, "redo");
    }

    LuthierAudioProcessor p;
    p.prepareToPlay (kSr, kBlock);
    p.applyControllerProfile (libraryProfile ("roland-gk"));
    render (p, 2);
    p.setSlotBActive (true);
    calibrate (p);
    p.setSlotBActive (false);
    checkCalibration (ctx, p, "A");
    p.setSlotBActive (true);
    checkCalibration (ctx, p, "B");

    // The host's own restore is the whole session, calibration included.
    auto earlier = libraryProfile ("roland-gk");
    earlier.pitchDeadZoneCents = 11.0;
    LuthierAudioProcessor other;
    other.prepareToPlay (kSr, kBlock);
    other.applyControllerProfile (earlier);
    restore (p, stateOf (other));
    render (p, 2);
    CHECK_NEAR (interpreter (p).getPitchDeadZoneCents(), 11.0, 1.0e-9);
    CHECK_NEAR (p.getControllerStage().getLatencyMs(), earlier.getEffectiveLatencyMs(), 1.0e-9);
}

/*  A hex pickup bends by each string's own range, not by the bend_range
    parameter, so that is the number that has to come back. */
LUTHIER_TEST (ControllerState, aHexPickupsStringBendComesBack)
{
    auto profile = libraryProfile ("roland-gk");   // 24 semitones, high E on channel 11
    profile.pitchBendSemis = 12.0;

    for (auto& routing : profile.perString)
        if (routing.channel > 0)
            routing.pitchBendSemis = 12.0;

    LuthierAudioProcessor p;
    p.prepareToPlay (kSr, kBlock);
    p.applyControllerProfile (profile);
    render (p, 2);
    CHECK_NEAR (fullBendCents (p, 13, 55, 2), 1200.0, 1.0);
    const auto saved = stateOf (p);

    setPlain (p, ParamIDs::ampGain, plain (p, ParamIDs::ampGain) * 0.5f);
    p.undo();
    render (p, 2);
    CHECK (interpreter (p).getChannelForString (2) == 13);
    CHECK_NEAR (fullBendCents (p, 13, 55, 2), 1200.0, 1.0);

    for (const bool idOnly : { false, true })
    {
        LuthierAudioProcessor restored;
        restored.prepareToPlay (kSr, kBlock);
        const auto copy = juce::JSON::parse (juce::JSON::toString (saved, true));
        restore (restored, idOnly ? withIdOnly (copy) : copy);
        render (restored, 2);
        CHECK (restored.getControllerProfileId() == "roland-gk");
        CHECK_NEAR (plain (restored, ParamIDs::bendRange), 12.0, 0.01);
        CHECK_NEAR (fullBendCents (restored, 13, 55, 2), 1200.0, 1.0);
    }
}

/*  bend_range stops at 48; profiles and the page's stepper go to 96. */
LUTHIER_TEST (ControllerState, aRangeWiderThanTheParameterIsNotClamped)
{
    auto profile = libraryProfile ("generic-mpe");
    profile.memberPitchBendSemis = 96.0;

    LuthierAudioProcessor source;
    source.prepareToPlay (kSr, kBlock);
    source.applyControllerProfile (profile);
    render (source, 2);
    CHECK_NEAR (interpreter (source).getPitchBendRange(), 96.0, 0.01);

    LuthierAudioProcessor restored;
    restored.prepareToPlay (kSr, kBlock);
    restore (restored, stateOf (source));
    render (restored, 2);
    CHECK_NEAR (interpreter (restored).getPitchBendRange(), 96.0, 0.01);
    CHECK_NEAR (plain (restored, ParamIDs::bendRange), 48.0, 0.01);
}

/*  The bend knob and the MPE switch moved after the profile was chosen. */
LUTHIER_TEST (ControllerState, theSavedParametersWinOverTheProfile)
{
    LuthierAudioProcessor source;
    source.prepareToPlay (kSr, kBlock);
    source.applyControllerProfile (libraryProfile ("roli-seaboard"));
    render (source, 2);
    setPlain (source, ParamIDs::bendRange, 24.0f);
    setPlain (source, ParamIDs::mpeEnabled, 0.0f);
    render (source, 2);
    CHECK (! interpreter (source).isMpeEnabled());
    const auto saved = stateOf (source);

    LuthierAudioProcessor restored;
    restored.prepareToPlay (kSr, kBlock);
    restore (restored, saved);
    render (restored, 2);
    CHECK_NEAR (plain (restored, ParamIDs::bendRange), 24.0, 0.01);
    CHECK_NEAR (interpreter (restored).getPitchBendRange(), 24.0, 0.01);
    CHECK (plain (restored, ParamIDs::mpeEnabled) < 0.5f && ! interpreter (restored).isMpeEnabled());
    CHECK (juce::JSON::toString (stateOf (restored), true) == juce::JSON::toString (saved, true));

    // Selecting the profile again is what puts its own values back.
    restored.applyControllerProfile (libraryProfile ("roli-seaboard"));
    render (restored, 2);
    CHECK (interpreter (restored).isMpeEnabled());
    CHECK_NEAR (interpreter (restored).getPitchBendRange(), 48.0, 0.01);
}

/*  Every factory preset stores MPE off, so loading one under an MPE controller
    turns the switch off and voices its notes by pitch. Bringing that sound back
    left the interpreter reading the channels as strings instead. */
LUTHIER_TEST (ControllerState, mpeSwitchedOffByAPresetStaysVoicedByPitch)
{
    LuthierAudioProcessor p;
    p.prepareToPlay (kSr, kBlock);
    p.applyControllerProfile (libraryProfile ("generic-mpe"));
    render (p, 2);
    CHECK (interpreter (p).getPlayingMode() == PlayingMode::GuitarController);

    CHECK (p.loadPresetAsUserAction (p.getPresetManager().indexOfPreset ("Germanium Fuzz Lead")));
    CHECK_NEAR (plain (p, ParamIDs::playingMode), (double) PlayingMode::Poly, 0.01);
    checkVoicedByPitch (ctx, p, "preset loaded");

    const auto saved = stateOf (p);
    setPlain (p, ParamIDs::ampGain, plain (p, ParamIDs::ampGain) * 0.5f);
    p.undo();
    checkVoicedByPitch (ctx, p, "undo");
    p.redo();
    checkVoicedByPitch (ctx, p, "redo");
    p.setSlotBActive (true);
    checkVoicedByPitch (ctx, p, "B");
    p.setSlotBActive (false);
    checkVoicedByPitch (ctx, p, "A");

    LuthierAudioProcessor reopened;
    reopened.prepareToPlay (kSr, kBlock);
    restore (reopened, saved);
    checkVoicedByPitch (ctx, reopened, "reopened");
    CHECK (reopened.getControllerProfileId() == "generic-mpe");

    // A session that saved only the id, with a bend range of the preset's own.
    setPlain (p, ParamIDs::bendRange, 7.0f);
    LuthierAudioProcessor older;
    older.prepareToPlay (kSr, kBlock);
    restore (older, withIdOnly (stateOf (p)));
    checkVoicedByPitch (ctx, older, "reopened from the id");
}

LUTHIER_TEST (ControllerState, theSavedCcMapWinsOverTheProfiles)
{
    LuthierAudioProcessor source;
    source.prepareToPlay (kSr, kBlock);
    source.applyControllerProfile (libraryProfile ("roli-seaboard"));
    render (source, 2);
    CHECK (interpreter (source).getCcTarget (74) == MidiTarget::WhammyBar);
    interpreter (source).setCcTarget (20, MidiTarget::Drive);        // as a preset's midiMap sets it
    interpreter (source).setCcTarget (74, MidiTarget::VibratoRate);

    LuthierAudioProcessor restored;
    restored.prepareToPlay (kSr, kBlock);
    restore (restored, stateOf (source));
    render (restored, 2);
    CHECK (interpreter (restored).getCcTarget (20) == MidiTarget::Drive);
    CHECK (interpreter (restored).getCcTarget (74) == MidiTarget::VibratoRate);
}

/*  Sessions from builds that saved only the id. Loading a preset puts MPE and
    the bend range back to their defaults under a chosen profile, and reopening
    such a session has always brought the profile's own values back. */
LUTHIER_TEST (ControllerState, anOldSessionStillReopensOnItsProfile)
{
    LuthierAudioProcessor source;
    source.prepareToPlay (kSr, kBlock);
    source.applyControllerProfile (libraryProfile ("roli-seaboard"));
    render (source, 2);

    for (const char* id : { ParamIDs::mpeEnabled, ParamIDs::bendRange })
        source.getState().getParameter (id)->setValueNotifyingHost (source.getState().getParameter (id)->getDefaultValue());

    interpreter (source).resetCcMapToDefaults();

    LuthierAudioProcessor restored;
    restored.prepareToPlay (kSr, kBlock);
    restore (restored, withIdOnly (stateOf (source)));
    render (restored, 2);
    CHECK (restored.getControllerProfileId() == "roli-seaboard");
    CHECK (interpreter (restored).isMpeEnabled() && plain (restored, ParamIDs::mpeEnabled) > 0.5f);
    CHECK_NEAR (interpreter (restored).getPitchBendRange(), 48.0, 0.01);
    CHECK (interpreter (restored).getCcTarget (74) == MidiTarget::WhammyBar);
}

/*  An older build keeps a section it does not know (HI-24), so a session it
    saved after another controller was picked carries the previous one's data. */
LUTHIER_TEST (ControllerState, profileDataLeftBehindByAnOlderBuildIsIgnored)
{
    LuthierAudioProcessor source;
    source.prepareToPlay (kSr, kBlock);
    source.applyControllerProfile (libraryProfile ("roland-gk"));
    render (source, 2);
    auto state = stateOf (source);
    state.getDynamicObject()->setProperty ("controllerProfileData", editedMpeProfile().toVar());

    LuthierAudioProcessor restored;
    restored.prepareToPlay (kSr, kBlock);
    restore (restored, state);
    render (restored, 2);
    CHECK (restored.getControllerProfileId() == "roland-gk");
    CHECK (! interpreter (restored).isMpeEnabled());
    CHECK (interpreter (restored).getChannelForString (0) == 11);
}

//==============================================================================
/*  The Controllers page: its sliders are part of what the session saves, and a
    page opened later shows them. */
LUTHIER_TEST (ControllerState, theControllersPageEditsAreSavedAndShown)
{
    LuthierAudioProcessor source;
    source.prepareToPlay (kSr, kBlock);

    {
        ControllersPage page (source);
        Sliders sliders (page);
        CHECK (sliders.found());

        if (! sliders.found())
            return;

        // No profile chosen: calibrating is not a reason to switch MPE off.
        setPlain (source, ParamIDs::mpeEnabled, 1.0f);
        sliders.deadZone->setValue (6.0, juce::sendNotificationSync);
        render (source, 2);
        CHECK (interpreter (source).isMpeEnabled() && plain (source, ParamIDs::mpeEnabled) > 0.5f);
        CHECK_NEAR (interpreter (source).getPitchDeadZoneCents(), 6.0, 1.0e-9);

        const ControllerProfileLibrary library;
        for (auto* child : page.getChildren())
            if (auto* box = dynamic_cast<juce::ComboBox*> (child))
                box->setSelectedId (library.indexOf ("roland-gk") + 1, juce::sendNotificationSync);

        CHECK (source.getControllerProfileId() == "roland-gk");
        render (source, 2);

        page.getBendRangeStepper().setValue (12.0, juce::sendNotificationSync);
        sliders.deadZone->setValue (17.0, juce::sendNotificationSync);
        sliders.minimumNote->setValue (60.0, juce::sendNotificationSync);
        sliders.latency->setValue (9.0, juce::sendNotificationSync);
        render (source, 2);
        page.refresh();   // the editor's timer

        CHECK_NEAR (sliders.deadZone->getValue(), 17.0, 1.0e-9);
        CHECK_NEAR (sliders.minimumNote->getValue(), 60.0, 1.0e-9);
        CHECK_NEAR (sliders.latency->getValue(), 9.0, 1.0e-9);
        CHECK_NEAR (interpreter (source).getPitchDeadZoneCents(), 17.0, 1.0e-9);
        CHECK_NEAR (interpreter (source).getMinimumNoteDurationMs(), 60.0, 1.0e-9);
        CHECK_NEAR (source.getControllerStage().getLatencyMs(), 9.0, 1.0e-9);
    }

    LuthierAudioProcessor restored;
    restored.prepareToPlay (kSr, kBlock);
    restore (restored, stateOf (source));
    render (restored, 2);
    CHECK_NEAR (interpreter (restored).getPitchDeadZoneCents(), 17.0, 1.0e-9);
    CHECK_NEAR (interpreter (restored).getMinimumNoteDurationMs(), 60.0, 1.0e-9);
    CHECK_NEAR (restored.getControllerStage().getLatencyMs(), 9.0, 1.0e-9);
    CHECK_NEAR (fullBendCents (restored, 13, 55, 2), 1200.0, 1.0);

    ControllersPage reopened (restored);
    const auto shown = reopened.getEditedProfile();
    CHECK (shown.id == "roland-gk");
    CHECK_NEAR (shown.pitchDeadZoneCents, 17.0, 1.0e-9);
    CHECK_NEAR (shown.minimumNoteDurationMs, 60.0, 1.0e-9);
    CHECK_NEAR (shown.getEffectiveLatencyMs(), 9.0, 1.0e-9);
    CHECK_NEAR (shown.pitchBendSemis, 12.0, 1.0e-9);
}

/*  An open page while the host, an undo or an A/B recall changes the controller
    in use: it wrote the old one's numbers into the new one at the next edit. */
LUTHIER_TEST (ControllerState, anOpenPageFollowsTheControllerInUse)
{
    LuthierAudioProcessor p;
    p.prepareToPlay (kSr, kBlock);
    p.applyControllerProfile (libraryProfile ("generic-mpe"));

    ControllersPage page (p);
    Sliders sliders (page);
    CHECK (sliders.found() && page.getEditedProfile().id == "generic-mpe");

    if (! sliders.found())
        return;

    LuthierAudioProcessor other;
    other.prepareToPlay (kSr, kBlock);
    auto pickup = libraryProfile ("roland-gk");
    pickup.minimumNoteDurationMs = 33.0;
    other.applyControllerProfile (pickup);
    restore (p, stateOf (other));
    page.refresh();   // the editor's timer
    CHECK (page.getEditedProfile().id == "roland-gk");

    // An edit writes what it moved; the typical latency shown is no measurement.
    sliders.deadZone->setValue (17.0, juce::sendNotificationSync);
    const auto inUse = p.getControllerProfile();
    CHECK (inUse.id == "roland-gk");
    CHECK_NEAR (inUse.pitchDeadZoneCents, 17.0, 1.0e-9);
    CHECK_NEAR (inUse.minimumNoteDurationMs, 33.0, 1.0e-9);
    CHECK_NEAR (inUse.getEffectiveLatencyMs(), pickup.getEffectiveLatencyMs(), 1.0e-9);
    CHECK_MSG (inUse.latencyMsMeasured < 0.0, "measured " + juce::String (inUse.latencyMsMeasured) + " ms");

    // The same controller with another bend range: SAVE writes the one in use.
    CHECK_NEAR (page.getBendRangeStepper().getValue(), pickup.pitchBendSemis, 1.0e-9);
    setPlain (p, ParamIDs::ampGain, plain (p, ParamIDs::ampGain) * 0.5f);
    page.getBendRangeStepper().setValue (12.0, juce::sendNotificationSync);
    p.undo();
    page.refresh();
    CHECK_NEAR (page.getEditedProfile().pitchBendSemis, p.getControllerProfile().pitchBendSemis, 1.0e-9);
    CHECK_NEAR (page.getBendRangeStepper().getValue(), pickup.pitchBendSemis, 1.0e-9);

    // The player's own choice still goes through.
    const ControllerProfileLibrary library;
    for (auto* child : page.getChildren())
        if (auto* box = dynamic_cast<juce::ComboBox*> (child))
            box->setSelectedId (library.indexOf ("roli-seaboard") + 1, juce::sendNotificationSync);

    page.refresh();
    CHECK (p.getControllerProfileId() == "roli-seaboard" && page.getEditedProfile().id == "roli-seaboard");
}
