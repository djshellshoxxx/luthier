#include "PresetMorph.h"
#include "../Support/ConfigChangeTracker.h"   // output-normalization.md 3.2
#include "../PluginProcessor.h"
#include "MicPlacementMigration.h"   // mic-placement.md 4

namespace luthier
{

PresetMorph::PresetMorph (LuthierAudioProcessor& p)
    : processor (p)
{
}

void PresetMorph::setEnabled (bool shouldMorph)
{
    if (enabled == shouldMorph)
        return;

    enabled = shouldMorph;
    appliedPosition = -1.0;
    loadedSide = -1;

    if (! enabled)
        return;

    // The morph starts from the sound the player has: A is it, and so is B
    // until another preset is loaded into B. Captured first: string mutes and the
    // strings' own tuning live in the engine, and the morph puts back what it stored.
    processor.getPresetManager().captureExtraState();
    const auto name = processor.getPresetManager().getCurrentPresetName();
    const auto current = processor.getPresetManager().toVar (name.isNotEmpty() ? name : juce::String ("Current"));

    if (! slots[slotA].isObject())
        setSlot (slotA, current, name.isNotEmpty() ? name : juce::String ("Current"));

    if (! slots[slotB].isObject())
        setSlot (slotB, current, name.isNotEmpty() ? name : juce::String ("Current"));
}

void PresetMorph::setSlot (Slot slot, const juce::var& presetState, const juce::String& name)
{
    slots[(size_t) slot] = presetState;
    names[(size_t) slot] = name;

    // mic-placement.md 4: an endpoint from an older file morphs from its
    // mapped continuous placement, not from wherever the mic happens to be.
    {
        auto params = slots[(size_t) slot].getProperty ("parameters", {});
        MicPlacementMigration::apply (params, processor.getState());
    }

    // The side whose structure is loaded may just have changed underneath.
    loadedSide = -1;

    if (enabled && hasBothSlots())
    {
        const double at = appliedPosition >= 0.0 ? appliedPosition : 0.0;
        appliedPosition = -1.0;
        apply (at);
    }
}

void PresetMorph::cancel()
{
    enabled = false;
    appliedPosition = -1.0;
    loadedSide = -1;
}

void PresetMorph::apply (double position)
{
    if (! enabled || ! hasBothSlots())
        return;

    // output-normalization.md 3.2: the morph has its own gain rule.
    const PerformanceWriteScope performanceWrites;

    const double b = juce::jlimit (0.0, 1.0, position);

    if (b == appliedPosition)
        return;

    // 5.1: structural state is the side the position is on. Crossing 0.5
    // loads that side's preset whole; the parameters are laid over it below.
    const int side = b >= 0.5 ? slotB : slotA;

    if (side != loadedSide)
    {
        auto& presets = processor.getPresetManager();
        // The slot's column folding stays out of it: automation can cross 0.5
        // while the user is working in those columns.
        presets.fromVar (slots[(size_t) side], false);
        presets.applyExtraState();   // the per-string tuning and gauges come with it
        processor.getParameterBridge().applyAllNow();
        loadedSide = side;
    }

    auto* fromParams = slots[slotA].getProperty ("parameters", {}).getDynamicObject();
    auto* toParams = slots[slotB].getProperty ("parameters", {}).getDynamicObject();

    if (fromParams != nullptr && toParams != nullptr)
    {
        for (auto* p : processor.getParameters())
        {
            auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (p);

            if (withId == nullptr || withId->paramID == ParamIDs::presetMorphPosition
                  || ParamIDs::isJamTransient (withId->paramID))   // FEAT-JAM
                continue;

            const juce::Identifier id (withId->paramID);
            const bool inA = fromParams->hasProperty (id), inB = toParams->hasProperty (id);

            if (! inA && ! inB)
                continue;

            // A parameter one preset does not name keeps the other's value.
            const double a = inA ? (double) fromParams->getProperty (id) : (double) toParams->getProperty (id);
            const double z = inB ? (double) toParams->getProperty (id) : a;

            double value = SnapshotBank::isDiscrete (*p) ? (side == slotB ? z : a)
                                                         : a + (z - a) * b;
            value = juce::jlimit (0.0, 1.0, value);

            if (std::abs (value - (double) withId->getValue()) > 1.0e-9)
                withId->setValueNotifyingHost ((float) value);
        }
    }

    appliedPosition = b;
}

} // namespace luthier
