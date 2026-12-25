#include "PartValidation.h"

namespace luthier
{

namespace
{
    /*  Far past anything physical in the units parts are written in, and small
        enough that a count still fits an int and a square still fits a double. */
    constexpr double kLargest = 1.0e9;

    enum class Least { zero, aboveZero };

    struct Rule { PartType type; const char* field; Least least; };

    // The fields mapSpec takes as they are, where the sign or a zero has no
    // physical meaning. Anything else it clamps itself.
    const Rule rules[] =
    {
        { PartType::body,    "density_kg_m3",   Least::aboveZero },
        { PartType::body,    "thickness_mm",    Least::aboveZero },
        { PartType::top,     "density_kg_m3",   Least::aboveZero },
        { PartType::neck,    "scale_length_mm", Least::aboveZero },
        { PartType::neck,    "strings",         Least::aboveZero },
        { PartType::bridge,  "strings",         Least::aboveZero },
        { PartType::bridge,  "mass_g",          Least::zero },
        { PartType::pickup,  "inductance_h",    Least::aboveZero },
        { PartType::pickup,  "dc_resistance_k", Least::aboveZero },
        { PartType::pickup,  "capacitance_pf",  Least::zero },
        { PartType::wiring,  "volume_pot_ohm",  Least::aboveZero },
        { PartType::wiring,  "tone_pot_ohm",    Least::zero },
        { PartType::wiring,  "tone_cap_f",      Least::zero },
        { PartType::strings, "gauges_in",       Least::zero },   // 0 is the set's own gauge
    };

    juce::String describe (const juce::String& field, double value)
    {
        return field.replaceCharacter ('_', ' ') + " is " + juce::String (value);
    }

    bool isUsable (double value) { return std::isfinite (value) && std::abs (value) <= kLargest; }

    /** A field's numbers as Part::number and Part::numbers read them: text is no number, except in a list. */
    juce::Array<double> numbersIn (const juce::var& field)
    {
        juce::Array<double> out;

        if (field.isDouble() || field.isInt() || field.isInt64())
            out.add ((double) field);
        else if (const auto* list = field.getArray())
            for (const auto& item : *list)
                out.add ((double) item);

        return out;
    }
}

juce::String validatePart (const Part& part)
{
    if (const auto* fields = part.fields.getDynamicObject())
        for (const auto& field : fields->getProperties())
            for (const double value : numbersIn (field.value))
                if (! isUsable (value))
                    return describe (field.name.toString(), value);

    // Not a coil: mapSpec takes nothing electrical from it.
    if (part.type == PartType::pickup && part.text ("family") == "piezo")
        return {};

    for (const auto& rule : rules)
        if (rule.type == part.type)
            for (const double value : numbersIn (part.fields.getProperty (rule.field, {})))
                if (value < 0.0 || (value == 0.0 && rule.least == Least::aboveZero))
                    return describe (rule.field, value);

    return {};
}

juce::String describeUnusablePart (const juce::String& partName)
{
    return "Cannot use part " + partName + " (invalid physical parameters).";
}

//==============================================================================
bool isFinite (const DerivedAcoustics& d)
{
    auto finite = [] (auto... values) { return (std::isfinite ((double) values) && ...); };
    auto allFinite = [] (const auto& values)
    {
        return std::all_of (values.begin(), values.end(), [] (double v) { return std::isfinite (v); });
    };

    for (const auto& p : d.pickups)
        if (! finite (p.spec.position, p.spec.resistanceKOhm, p.spec.inductanceHenries, p.spec.capacitancePf,
                      p.spec.heightMm, p.spec.outputTrimDb, p.magnetPull, p.magnetDamping, p.coverLossDbAt4k,
                      p.poleBrightness, p.heightMm, p.positionMm))
            return false;

    return finite (d.spec.scaleLengthMm, d.spec.fretActionMm, d.spec.couplingAmount)
        && allFinite (d.gaugesIn) && allFinite (d.tensionNewtons) && allFinite (d.windingPitchPerMm)
        && finite (d.body.scaleWidth, d.body.scaleDepth, d.body.topThicknessMm, d.body.age, d.body.resonanceTrim,
                   d.body.airHzOverride, d.body.airQOverride, d.body.modeGainDb, d.body.topDampingDb,
                   d.body.topLossScale, d.body.backLossScale)
        && finite (d.couplingFraction, d.terminationMassG, d.sustainScale, d.fretBrightness, d.nutBrightness,
                   d.bodyGainDb, d.airResonanceHz, d.airResonanceQ, d.feedbackGain, d.finishDampingDb)
        && finite (d.tunerRatio, d.tunerStability, d.nutFriction)
        && finite (d.wiring.volumePot, d.wiring.tonePot, d.wiring.toneCap)
        && finite (d.setup.actionTreble, d.setup.actionBass, d.setup.relief, d.setup.fretHeight, d.setup.scaleLengthMm)
        && allFinite (d.setup.nutDepth);
}

} // namespace luthier
