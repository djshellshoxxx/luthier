/*  live-performance 7 / state-model 10: the monitor mix is saved with the
    session, and is the performer's own, so presets, undo and A/B leave it.

    Before the fix nothing saved it, and a reopened project had a silent monitor
    bus (the level defaults to -100 dB). */

#include "TestFramework.h"

#include "../PluginProcessor.h"

#include <array>
#include <cmath>

using namespace luthier;
using namespace luthier::tests;

namespace
{
    using Values = std::array<double, 8>;

    const Values kDefaults { -100.0, 0.0, 0.0, 0.0, -6.0, 0.0, 0.0, 0.0 };
    const Values kPerformer { -7.5, -0.4, -3.0, -12.0, 2.0, 4.0, -5.0, 6.5 };

    void apply (MonitorMix& m, const Values& v)
    {
        m.setLevelDb (v[0]);          m.setPan (v[1]);
        m.setMainLevelDb (v[2]);      m.setSidechainLevelDb (v[3]);
        m.setClickLevelDb (v[4]);     m.setEqLowDb (v[5]);
        m.setEqMidDb (v[6]);          m.setEqHighDb (v[7]);
    }

    void checkValues (TestContext& ctx, LuthierAudioProcessor& p, const Values& v, const juce::String& what)
    {
        auto& m = p.getMonitorMix();
        const Values got { m.getLevelDb(), m.getPan(), m.getMainLevelDb(), m.getSidechainLevelDb(),
                           m.getClickLevelDb(), m.getEqLowDb(), m.getEqMidDb(), m.getEqHighDb() };

        for (size_t i = 0; i < v.size(); ++i)
            CHECK_MSG (std::abs (got[i] - v[i]) < 1.0e-9,
                       what + ": value " + juce::String ((int) i) + " is " + juce::String (got[i])
                       + ", expected " + juce::String (v[i]));
    }

    juce::var savedState (LuthierAudioProcessor& p)
    {
        juce::MemoryBlock block;
        p.getStateInformation (block);
        return juce::JSON::parse (block.toString());
    }

    void load (LuthierAudioProcessor& p, const juce::var& state)
    {
        const auto text = juce::JSON::toString (state);
        p.setStateInformation (text.toRawUTF8(), (int) text.getNumBytesAsUTF8());
    }
}

LUTHIER_TEST (HostState, theMonitorMixSurvivesASessionRoundTrip)
{
    LuthierAudioProcessor a, b;
    apply (a.getMonitorMix(), kPerformer);

    juce::MemoryBlock block;
    a.getStateInformation (block);
    b.setStateInformation (block.getData(), (int) block.getSize());

    checkValues (ctx, b, kPerformer, "round trip");
}

LUTHIER_TEST (HostState, aSessionWithoutAMonitorKeyLoadsTheDefaults)
{
    LuthierAudioProcessor a, b;
    auto state = savedState (a);
    state.getDynamicObject()->removeProperty ("monitor");

    apply (b.getMonitorMix(), kPerformer);
    load (b, state);
    checkValues (ctx, b, kDefaults, "no key");
}

LUTHIER_TEST (HostState, outOfRangeMonitorValuesAreClamped)
{
    LuthierAudioProcessor a;
    auto state = savedState (a);
    auto* monitor = new juce::DynamicObject();

    for (const char* key : { "level", "pan", "main", "sidechain", "click", "eqLow", "eqMid", "eqHigh" })
        monitor->setProperty (key, 1000.0);

    state.getDynamicObject()->setProperty ("monitor", juce::var (monitor));
    load (a, state);
    checkValues (ctx, a, { 12.0, 1.0, 12.0, 12.0, 12.0, 18.0, 18.0, 18.0 }, "clamped");
}

LUTHIER_TEST (HostState, presetsUndoAndABLeaveTheMonitorAlone)
{
    LuthierAudioProcessor p;
    const auto preset = p.getPresetManager().toVar ("Plain");

    apply (p.getMonitorMix(), kDefaults);
    p.pushUndoState ("Before");
    p.storeToSlot (false);
    apply (p.getMonitorMix(), kPerformer);

    CHECK (p.getPresetManager().fromVar (preset));
    checkValues (ctx, p, kPerformer, "preset load");
    p.undo();
    checkValues (ctx, p, kPerformer, "undo");
    p.recallSlot (false);
    checkValues (ctx, p, kPerformer, "A/B recall");
}

LUTHIER_TEST (HostState, monitorValuesThatAreNotFiniteLoadTheDefaults)
{
    LuthierAudioProcessor p;
    auto* monitor = new juce::DynamicObject();

    for (const char* key : { "level", "pan", "main", "sidechain", "click", "eqLow", "eqMid", "eqHigh" })
        monitor->setProperty (key, std::nan (""));

    apply (p.getMonitorMix(), kPerformer);
    p.getMonitorMix().fromVar (juce::var (monitor));
    checkValues (ctx, p, kDefaults, "NaN");
}
