#include "Parameters.h"
#include "ReferencePedals/PedalRegistry.h"
#include "PhysicalRange.h"
#include "DSP/Amp/MicPlacement.h"   // FEAT-MIC
#include "Rhythm/StrumGesture.h"
#include "Presets/RealismStyles.h"   // REALISM-C
#include "Jam/JamStyle.h"
#include "Jam/JamEdition.h"   // FEAT-JAM   // FEAT-JAM

#include "Support/Edition.h"   // FEAT-ASSIST: auto-articulation.md 11

namespace luthier
{

using APVTS = juce::AudioProcessorValueTreeState;

namespace ParamIDs
{
juce::String refSlot (int slot, const juce::String& suffix)
{
    return "ref_s" + juce::String (slot + 1).paddedLeft ('0', 2) + "_" + suffix;
}
const char* macroByIndex (int index) noexcept
{
    switch (index)
    {
        case 0:  return macroAttack;
        case 1:  return macroBody;
        case 2:  return macroDrive;
        case 3:  return macroTone;
        case 4:  return macroSpace;
        case 5:  return macroHumanize;
        case 6:  return macroAssignA;
        case 7:  return macroAssignB;
        default: return macroAttack;
    }
}

    juce::String pickupType (int slot)     { return "pickup" + juce::String (slot) + "_type"; }
    juce::String pickupPosition (int slot) { return "pickup" + juce::String (slot) + "_position"; }
    juce::String pickupHeight (int slot)   { return "pickup" + juce::String (slot) + "_height"; }
    juce::String pickupMagnet (int slot)   { return "pickup" + juce::String (slot) + "_magnet"; }
    juce::String pickupVolume (int slot)   { return "pickup" + juce::String (slot) + "_volume"; }
    juce::String setupNutDepth (int n)     { return "setup_nut_depth_" + juce::String (n); }

    static juce::String chainPrefix (bool post, int slot)
    {
        return (post ? "post" : "pre") + juce::String (slot);
    }

    juce::String slotType (bool post, int slot)   { return chainPrefix (post, slot) + "_type"; }
    juce::String slotBypass (bool post, int slot) { return chainPrefix (post, slot) + "_bypass"; }
    juce::String slotMix (bool post, int slot)    { return chainPrefix (post, slot) + "_mix"; }

    juce::String slotParam (bool post, int slot, int param)
    {
        return chainPrefix (post, slot) + "_p" + juce::String (param);
    }

    // ==== BEGIN TECHNIQUES params ====
    juce::String bendStringRange (int stringNumber) { return "bend_string_range_" + juce::String (stringNumber); }
    // ==== END TECHNIQUES params ====

    bool isGuitarOwned (const juce::String& id)
    {
        // writeGuitarParameters' IDs, in its order.
        static const juce::StringArray ids = []
        {
            juce::StringArray s { stringMaterial, fretless, tuningPreset, bridgeType,
                                  bodyTopWood, bodyBackWood, bodyBracing, bodyWidth, bodyDepth, bodyAge, bodyTopThick };

            for (int slot = 0; slot < PickupEngine::kMaxPickups; ++slot)
            {
                s.add (pickupType (slot));
                s.add (pickupMagnet (slot));
            }

            s.addArray (juce::StringArray { circuitVolumePot, circuitTonePot, circuitToneCap, circuitPotTaper,
                                            circuitTrebleBleed, circuitActive,
                                            setupActionTreble, setupActionBass, setupRelief, setupFretHeight });

            for (int n = 1; n <= kNumNutDepths; ++n)
                s.add (setupNutDepth (n));

            return s;
        }();

        return ids.contains (id);
    }
}

//==============================================================================
namespace
{
    class ReferenceLaneParameter final : public juce::AudioParameterFloat
    {
    public:
        ReferenceLaneParameter (const juce::String& id, const juce::String& name)
            : juce::AudioParameterFloat ({ id, 1 }, name, juce::NormalisableRange<float> (0.f, 1.f), 0.f),
              displayName (std::make_shared<const juce::String> ("-"))
        { RangeRegistry::noteDeclaration (id, 0.f, 1.f); }
        juce::String getName (int maximumLength) const override
        { const auto name = std::atomic_load (&displayName); return maximumLength > 0 ? name->substring (0, maximumLength) : *name; }
        bool isAutomatable() const override { return available.load (std::memory_order_relaxed); }
        bool publishName (const juce::String& name)
        {
            if (*std::atomic_load (&displayName) == name) return false;
            std::atomic_store (&displayName, std::make_shared<const juce::String> (name));
            available.store (name != "-", std::memory_order_relaxed); return true;
        }
    private:
        std::shared_ptr<const juce::String> displayName; // host metadata reads, message writes
        std::atomic<bool> available { false };
    };

    /*  A guitar-owned parameter (ParamIDs::isGuitarOwned): Base exactly as
        declared, plus a host default the instance may take from its startup
        guitar (GuitarOwnedParameter). Defaults are held as plain values, as
        JUCE holds them, so an advanced-range swap (RangeState::applyTo)
        renormalises them the way it renormalises every other default. */
    template <typename Base>
    class GuitarOwned final : public Base,
                              public GuitarOwnedParameter
    {
    public:
        template <typename... Args>
        explicit GuitarOwned (Args&&... args) : Base (std::forward<Args> (args)...) {}

        float getReferenceDefaultValue() const noexcept override { return normalise (referencePlain); }

        void adoptStartupValue() noexcept override
        {
            if (! adopted.exchange (true))
                hostPlain.store (plainOf (*this), std::memory_order_relaxed);
        }

    private:
        float getDefaultValue() const override { return normalise (hostPlain.load (std::memory_order_relaxed)); }

        static float plainOf (const Base& p) noexcept
        {
            if constexpr (std::is_same_v<Base, juce::AudioParameterChoice>)
                return (float) p.getIndex();
            else if constexpr (std::is_same_v<Base, juce::AudioParameterBool>)
                return p.get() ? 1.0f : 0.0f;
            else
                return p.get();
        }

        /*  Bit-identical to JUCE's own getDefaultValue() for the same plain
            value: AudioParameterFloat and AudioParameterChoice normalise it
            through convertTo0to1, AudioParameterBool's default is the 0 or 1. */
        float normalise (float plain) const noexcept
        {
            if constexpr (std::is_same_v<Base, juce::AudioParameterBool>)
                return plain;
            else
                return this->convertTo0to1 (plain);
        }

        // Read straight after Base is built: the declared default.
        const float referencePlain { plainOf (*this) };
        std::atomic<float> hostPlain { referencePlain };
        std::atomic<bool> adopted { false };
    };

    /** Param as declared, or its GuitarOwned form for a guitar-owned ID. */
    template <typename Param, typename... Args>
    std::unique_ptr<Param> makeParameter (const juce::String& id, Args&&... args)
    {
        if (ParamIDs::isGuitarOwned (id))
            return std::make_unique<GuitarOwned<Param>> (std::forward<Args> (args)...);

        return std::make_unique<Param> (std::forward<Args> (args)...);
    }

    template <typename EnumType, typename NameFn>
    juce::StringArray namesFor (int count, NameFn fn)
    {
        juce::StringArray names;

        for (int i = 0; i < count; ++i)
            names.add (fn ((EnumType) i));

        return names;
    }

    juce::ParameterID pid (const juce::String& s) { return { s, 1 }; }

    std::unique_ptr<juce::AudioParameterFloat> floatParam (const juce::String& id,
                                                           const juce::String& name,
                                                           float min, float max, float def,
                                                           float skew = 1.0f,
                                                           const juce::String& unit = {})
    {
        juce::NormalisableRange<float> range (min, max);

        if (skew != 1.0f)
            range.setSkewForCentre (min + (max - min) * skew);

        /*  advanced-ranges.md 0.1 and 1.0: a physical parameter is constructed
            on its stock range, and its stock range is the one declared here.

            The declaration stays the source of truth and is recorded rather
            than overwritten. Taking the range from the registry instead would
            make `Ranges::stockMatchesTheDeclaredRange` compare the registry
            with itself - which it did, and which let a deliberately wrong
            stock pair pass. Presets store normalised values, so that
            disagreement would silently re-map every preset ever saved. */
        RangeRegistry::noteDeclaration (id, min, max);

        /*  Text a host shows and types back (host-integration.md 3): a fixed
            number of decimals for the range - four significant places over
            its span - so value -> text -> value -> text is stable. JUCE's
            default prints seven decimals, and the float round trip of the
            seventh drifted (CLAP validator, param-conversions).
            Values are shown as numbers only; the unit is the label. */
        const int decimals = juce::jlimit (0, 6, 4 - (int) std::ceil (std::log10 (juce::jmax (1.0e-6f, max - min))));

        return makeParameter<juce::AudioParameterFloat> (
            id, pid (id), name, range, def,
            juce::AudioParameterFloatAttributes()
                .withLabel (unit)
                .withStringFromValueFunction ([decimals] (float v, int) { return juce::String (v, decimals); })
                .withValueFromStringFunction ([] (const juce::String& t) { return t.getFloatValue(); }));
    }

    /*  A resistance, shown and typed the way it is printed on a part. Declared
        through floatParam's range rules, so the stock-range record is kept. */
    std::unique_ptr<juce::AudioParameterFloat> ohmParam (const juce::String& id,
                                                         const juce::String& name,
                                                         float min, float max, float def,
                                                         float skew)
    {
        juce::NormalisableRange<float> range (min, max);
        range.setSkewForCentre (min + (max - min) * skew);

        RangeRegistry::noteDeclaration (id, min, max);

        return makeParameter<juce::AudioParameterFloat> (
            id, pid (id), name, range, def,
            juce::AudioParameterFloatAttributes()
                .withLabel ("ohm")
                .withStringFromValueFunction ([] (float v, int) { return Parameters::formatOhms (v); })
                .withValueFromStringFunction ([] (const juce::String& t) { return (float) Parameters::parseOhms (t); }));
    }

    std::unique_ptr<juce::AudioParameterChoice> choiceParam (const juce::String& id,
                                                             const juce::String& name,
                                                             const juce::StringArray& choices,
                                                             int def = 0)
    {
        return makeParameter<juce::AudioParameterChoice> (
            id, pid (id), name, choices, juce::jlimit (0, juce::jmax (0, choices.size() - 1), def));
    }

    /*  FEAT-ASSIST (auto-articulation.md 6): aa_rules is a bitmask, and a
        bitmask has no meaningful value between two settings - a snapshot
        morph switches it at the midpoint, as it does a choice. */
    struct AssistRulesParameter : juce::AudioParameterInt
    {
        using juce::AudioParameterInt::AudioParameterInt;
        bool isDiscrete() const override { return true; }
    };

    std::unique_ptr<juce::AudioParameterBool> boolParam (const juce::String& id,
                                                         const juce::String& name,
                                                         bool def)
    {
        return makeParameter<juce::AudioParameterBool> (id, pid (id), name, def);
    }
}

//==============================================================================
AutoArticulationSettings Parameters::effectiveAssistSettings (bool enabled, int style, float amountPercent,
                                                              int rules, Edition edition) noexcept
{
    // FEAT-ASSIST (auto-articulation.md 11): what Free plays for a Pro value.
    AutoArticulationSettings s;
    s.enabled = enabled;
    s.style = juce::jlimit (0, AutoArticulationStyles::kNumStyles - 1, style);
    s.amount = juce::jlimit (0.0, 1.0, (double) amountPercent / 100.0);
    s.rules = rules & AssistRule::all;

    if (edition == Edition::free)
    {
        s.style = AutoArticulationStyles::nearestFreeStyle (s.style);
        s.rules = AssistRule::all;
    }

    return s;
}

float Parameters::referenceDefault (const juce::AudioProcessorParameter& parameter) noexcept
{
    if (auto* owned = dynamic_cast<const GuitarOwnedParameter*> (&parameter))
        return owned->getReferenceDefaultValue();

    return parameter.getDefaultValue();
}

void Parameters::adoptStartupGuitarDefaults (const juce::Array<juce::AudioProcessorParameter*>& parameters) noexcept
{
    for (auto* parameter : parameters)
        if (auto* owned = dynamic_cast<GuitarOwnedParameter*> (parameter))
            owned->adoptStartupValue();
}

juce::StringArray Parameters::guitarTypeNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) GuitarType::NumTypes; ++i)
        names.add (GuitarLibrary::getName ((GuitarType) i));

    return names;
}

juce::StringArray Parameters::tuningNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) TuningPreset::NumPresets; ++i)
        names.add (TuningEngine::getTuningPresetName ((TuningPreset) i));

    return names;
}

juce::StringArray Parameters::capoNames()
{
    /*  Twelve frets, which is the range RhythmEngine's own capo already used and
        the point past which a capo stops being a capo. "Off" rather than "Fret 0"
        because a capo at the nut is not a capo, and a host showing "Fret 0" would
        read as a setting rather than as its absence. */
    juce::StringArray names { "Off" };

    for (int fret = 1; fret <= 12; ++fret)
        names.add ("Fret " + juce::String (fret));

    return names;
}

juce::StringArray Parameters::temperamentNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) Temperament::NumTemperaments; ++i)
        names.add (TuningEngine::getTemperamentName ((Temperament) i));

    return names;
}

juce::StringArray Parameters::stringMaterialNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) StringMaterial::NumMaterials; ++i)
        names.add (StringMaterials::getMaterialName ((StringMaterial) i));

    return names;
}

juce::StringArray Parameters::stringGaugeNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) StringGauge::NumGauges; ++i)
        names.add (StringMaterials::getGaugeName ((StringGauge) i));

    return names;
}

juce::StringArray Parameters::stringAgeNames()
{
    return { "Fresh", "Broken In", "Old" };
}

// environment.md 3.1 (REALISM-A): the order is the EnvProfile enum's.
juce::StringArray Parameters::envProfileNames()
{
    return { "Static", "Stage lights", "Outdoor evening", "Cold case to room",
             "Air-conditioned studio", "Humid club" };
}

juce::StringArray Parameters::pickMaterialNames()
{
    return { "Nylon Pick", "Celluloid Pick", "Delrin Pick", "Metal Pick", "Wood Pick",
             "Felt Pick", "Fingernail", "Fingertip", "Thumb", "Thumbpick", "Brush", "Slide" };
}

juce::StringArray Parameters::bodyModeNames()
{
    return { "Convolution", "Modal", "Hybrid", "No Body (Experimental)" };
}

juce::StringArray Parameters::bracingNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) Bracing::NumBracings; ++i)
        names.add (BodyModels::getBracingName ((Bracing) i));

    return names;
}

juce::StringArray Parameters::woodNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) Wood::NumWoods; ++i)
        names.add (BodyModels::getWoodName ((Wood) i));

    return names;
}

juce::StringArray Parameters::pickupTypeNames()
{
    return { "Single Coil", "Humbucker", "P90", "Piezo", "Magnetic Soundhole", "Internal Mic" };
}

juce::StringArray Parameters::magnetNames()
{
    return { "Alnico 2", "Alnico 3", "Alnico 5", "Ceramic" };
}

juce::StringArray Parameters::pickupSelectorNames()
{
    return { "Bridge", "Bridge + Middle", "Middle", "Middle + Neck", "Neck", "All", "Bridge + Neck" };
}

juce::StringArray Parameters::playingModeNames()
{
    return { "Mono / Lead", "Poly / Chord", "Guitar Controller" };
}

juce::StringArray Parameters::strumDirectionNames()
{
    return { "Down", "Up", "Alternate" };
}

juce::StringArray Parameters::vibratoShapeNames()
{
    return { "Sine", "Triangle", "Square", "Saw", "Random", "Finger" };
}

juce::StringArray Parameters::bridgeTypeNames()
{
    return { "Fixed / Hardtail", "Vintage Tremolo", "Locking Tremolo", "Transposing Tremolo", "Vintage Vibrato" };
}

juce::StringArray Parameters::ampModelNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) AmpModel::NumModels; ++i)
        names.add (AmpEngine::getModelName ((AmpModel) i));

    return names;
}

juce::StringArray Parameters::cabinetNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) CabinetType::NumCabinets; ++i)
        names.add (CabinetEngine::getCabinetName ((CabinetType) i));

    return names;
}

juce::StringArray Parameters::speakerNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) SpeakerType::NumSpeakers; ++i)
        names.add (CabinetEngine::getSpeakerName ((SpeakerType) i));

    return names;
}

juce::StringArray Parameters::micNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) MicType::NumMics; ++i)
        names.add (CabinetEngine::getMicName ((MicType) i));

    return names;
}

juce::StringArray Parameters::micPositionNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) MicPosition::NumPositions; ++i)
        names.add (CabinetEngine::getPositionName ((MicPosition) i));

    return names;
}

juce::StringArray Parameters::micDistanceNames()
{
    return { "Close", "Medium", "Far" };
}

juce::StringArray Parameters::roomSizeNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) RoomSize::NumRoomSizes; ++i)
        names.add (RoomEngine::getRoomSizeName ((RoomSize) i));

    return names;
}

juce::StringArray Parameters::roomMaterialNames()
{
    return { "Dry", "Wood", "Tile", "Stone" };
}

juce::StringArray Parameters::pedalTypeNames()
{
    juce::StringArray names;

    for (int i = 0; i < (int) PedalType::NumTypes; ++i)
        names.add (Pedal::getTypeName ((PedalType) i));

    return names;
}

juce::StringArray Parameters::oversamplingNames()
{
    return { "1x (Off)", "2x", "4x", "8x" };
}

// Orders match PotTaper, TrebleBleed and CableQuality in GuitarCircuit.h.
juce::StringArray Parameters::potTaperNames()     { return { "Audio", "Linear", "50s Wiring" }; }
juce::StringArray Parameters::trebleBleedNames()  { return { "None", "Modern RC", "Vintage Cap", "Custom" }; }
juce::StringArray Parameters::bleedModeNames()    { return { "Parallel", "Series" }; }
juce::StringArray Parameters::cableQualityNames() { return { "Studio", "Standard", "Cheap", "Vintage" }; }

// string-squeak.md 8, in its order.
juce::StringArray Parameters::squeakStyleNames()
{
    return { "Silent", "Studio (polished)", "Natural", "Folk / close-mic", "Exaggerated" };
}

juce::StringArray Parameters::setupStyleNames()
{
    juce::StringArray names;

    for (int i = 0; i < kNumSetupStyles; ++i)
        names.add (getSetupStyle (i).name);

    return names;
}

juce::StringArray Parameters::slideModeNames()
{
    // Matches SlideMode.
    return { "Bottleneck", "Lap steel", "Resonator", "Hybrid" };
}

double Parameters::defaultDampingBehind (int slideModeIndex) noexcept
{
    return (slideModeIndex == (int) SlideMode::lapSteel || slideModeIndex == (int) SlideMode::dobro) ? 1.0 : 0.55;
}

double Parameters::pickThicknessMm (double normalised) noexcept
{
    // Logarithmic across pick-noise.md 2's 0.38-3.0 mm: picks are sold in
    // steps that are roughly even ratios, not even millimetres.
    return 0.38 * std::pow (3.0 / 0.38, normalised);
}

double Parameters::pickAngleDegrees (double normalised) noexcept
{
    return 60.0 * normalised;
}

juce::String Parameters::formatOhms (double ohms)
{
    auto trimmed = [] (double v)
    {
        // Three significant figures, and no trailing zeros: "470k", "1.5M".
        auto text = juce::String (v, v < 10.0 ? 2 : (v < 100.0 ? 1 : 0));

        if (text.containsChar ('.'))
            text = text.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");

        return text;
    };

    if (ohms >= 1.0e6) return trimmed (ohms / 1.0e6) + "M";
    if (ohms >= 1.0e3) return trimmed (ohms / 1.0e3) + "k";
    return trimmed (ohms);
}

double Parameters::parseOhms (const juce::String& text)
{
    auto t = text.trim().toLowerCase().removeCharacters (" ");

    for (const char* suffix : { "ohms", "ohm", "\xce\xa9" })
        if (t.endsWith (juce::CharPointer_UTF8 (suffix)))
            t = t.dropLastCharacters ((int) juce::String (juce::CharPointer_UTF8 (suffix)).length());

    // Scale letters as a guitarist writes them: 500k, 1M, 1meg.
    double scale = 1.0;

    if (t.contains ("meg") || t.endsWithChar ('m'))
        scale = 1.0e6;
    else if (t.endsWithChar ('k'))
        scale = 1.0e3;

    return t.getDoubleValue() * scale;
}

//==============================================================================
APVTS::ParameterLayout Parameters::createLayout()
{
    APVTS::ParameterLayout layout;

    auto add = [&layout] (auto p) { layout.add (std::move (p)); };

    // --- macros ---------------------------------------------------------------
    add (floatParam (ParamIDs::macroAttack,   "Attack",   0.0f, 1.0f, 0.5f));
    add (floatParam (ParamIDs::macroBody,     "Body",     0.0f, 1.0f, 0.35f));
    add (floatParam (ParamIDs::macroDrive,    "Drive",    0.0f, 1.0f, 0.3f));
    add (floatParam (ParamIDs::macroTone,     "Tone",     0.0f, 1.0f, 0.5f));
    add (floatParam (ParamIDs::macroSpace,    "Space",    0.0f, 1.0f, 0.25f));
    add (floatParam (ParamIDs::macroHumanize, "Humanize", 0.0f, 1.0f, 0.4f));

    // The two spare macros drive nothing on their own. They exist so the
    // modulation matrix has eight macro sources, as modulation-matrix 1.7 asks,
    // and so a user can assemble a macro of their own out of routes.
    add (floatParam (ParamIDs::macroAssignA,  "Macro 7",  0.0f, 1.0f, 0.0f));
    add (floatParam (ParamIDs::macroAssignB,  "Macro 8",  0.0f, 1.0f, 0.0f));

    // --- instrument -----------------------------------------------------------
    add (choiceParam (ParamIDs::guitarType,     "Guitar",          guitarTypeNames(), 0));
    add (choiceParam (ParamIDs::tuningPreset,   "Tuning",          tuningNames(), 0));
    add (choiceParam (ParamIDs::temperament,    "Temperament",     temperamentNames(), 0));
    add (floatParam  (ParamIDs::concertA,       "Concert A",       415.0f, 466.0f, 440.0f, 0.5f, "Hz"));
    add (choiceParam (ParamIDs::capoFret,       "Capo",            capoNames(), 0));
    add (choiceParam (ParamIDs::stringMaterial, "String Material", stringMaterialNames(), 0));
    add (choiceParam (ParamIDs::stringGauge,    "String Gauge",    stringGaugeNames(), 2));
    add (choiceParam (ParamIDs::stringAge,      "String Age",      stringAgeNames(), 1));
    add (floatParam  (ParamIDs::realismDetune,  "Realism Detune",  0.0f, 20.0f, 3.0f, 0.4f, "cents"));
    add (floatParam  (ParamIDs::intonationErr,  "Intonation",      0.0f, 1.5f, 0.3f, 0.5f, "c/fret"));
    add (boolParam   (ParamIDs::tuningDrift,    "Tuning Drift",    false));
    add (boolParam   (ParamIDs::fretless,       "Fretless",        false));
    add (floatParam  (ParamIDs::fretAction,     "Fret Action",     0.5f, 4.0f, 1.6f, 0.5f, "mm"));
    add (floatParam  (ParamIDs::fretBuzz,       "Fret Buzz",       0.0f, 1.0f, 0.06f));
    add (floatParam  (ParamIDs::sustainScale,   "Sustain",         0.25f, 3.0f, 1.0f, 0.4f));
    add (floatParam  (ParamIDs::couplingAmount, "Sympathetic",     0.05f, 1.0f, 0.85f));

    // --- right hand -----------------------------------------------------------
    add (boolParam   (ParamIDs::useFingers,    "Fingers",        false));
    add (choiceParam (ParamIDs::pickMaterial,  "Pick Material",  pickMaterialNames(), 1));
    add (floatParam  (ParamIDs::pickThickness, "Pick Thickness", 0.0f, 1.0f, 0.5f));
    add (floatParam  (ParamIDs::pickAngle,     "Pick Angle",     0.0f, 1.0f, 0.35f));
    add (floatParam  (ParamIDs::pluckPosition, "Pick Position",  0.02f, 0.5f, 0.16f));
    add (floatParam  (ParamIDs::nailVsFlesh,   "Nail / Flesh",   0.0f, 1.0f, 0.5f));

    // --- string noise ---------------------------------------------------------
    add (floatParam (ParamIDs::slideNoise,   "Slide Noise",   0.0f, 1.0f, 0.35f));
    add (floatParam (ParamIDs::fretNoise,    "Fret Noise",    0.0f, 1.0f, 0.30f));
    add (floatParam (ParamIDs::releaseNoise, "Release Noise", 0.0f, 1.0f, 0.25f));
    add (floatParam (ParamIDs::bodyKnock,    "Body Knock",    0.0f, 1.0f, 0.0f));
    add (floatParam (ParamIDs::pickNoise,    "Pick Attack",   0.0f, 1.0f, 0.30f));

    // --- pick noise (pick-noise.md 7) -------------------------------------------------
    // pick_material, pick_thickness and pick_angle already exist and are
    // re-pointed rather than duplicated.
    add (floatParam (ParamIDs::pickTipRadius,    "Pick Tip Radius",    0.2f, 4.0f, 1.0f, 0.3f, "mm"));
    add (floatParam (ParamIDs::pickBevel,        "Pick Bevel",         0.0f, 1.0f, 0.2f));
    add (floatParam (ParamIDs::pickWear,         "Pick Wear",          0.0f, 1.0f, 0.1f));
    add (floatParam (ParamIDs::pickClickAmount,  "Pick Click",         0.0f, 1.0f, 0.5f));
    add (floatParam (ParamIDs::pickChirpAmount,  "Pick Chirp",         0.0f, 1.0f, 0.4f));
    add (floatParam (ParamIDs::pickScrapeAmount, "Pick Scrape",        0.0f, 1.0f, 0.25f));

    // --- finger squeak (string-squeak.md 9) -------------------------------------------
    // onboarding.md 1: the ship default amount is 0.25, not Natural's 0.35.
    add (floatParam  (ParamIDs::squeakAmount,      "Squeak",              0.0f, 1.0f, 0.25f));
    add (floatParam  (ParamIDs::squeakProbability, "Squeak Probability",  0.0f, 1.0f, 0.65f));
    add (floatParam  (ParamIDs::squeakMoisture,    "Finger Moisture",     0.0f, 1.0f, 0.35f));
    add (floatParam  (ParamIDs::squeakPressure,    "Finger Pressure",     0.0f, 1.0f, 0.5f));
    add (floatParam  (ParamIDs::squeakMinTravel,   "Squeak Min Travel",   1.0f, 4.0f, 1.5f, 1.0f, "frets"));
    add (choiceParam (ParamIDs::squeakStyle,       "Squeak Style",        squeakStyleNames(), 2));

    // --- setup and fret buzz (fret-buzz.md 7) -----------------------------------------
    // Defaults are the Player-friendly style, onboarding.md 1's ship default.
    add (floatParam  (ParamIDs::setupActionTreble,  "Action Treble",   1.0f,  3.0f, 1.6f, 1.0f, "mm"));
    add (floatParam  (ParamIDs::setupActionBass,    "Action Bass",     1.2f,  3.5f, 2.0f, 1.0f, "mm"));
    add (floatParam  (ParamIDs::setupRelief,        "Neck Relief",    -0.05f, 0.5f, 0.2f, 1.0f, "mm"));

    for (int n = 1; n <= ParamIDs::kNumNutDepths; ++n)
        add (floatParam (ParamIDs::setupNutDepth (n), "Nut Depth " + juce::String (n), 0.0f, 1.2f, 0.45f, 1.0f, "mm"));

    add (floatParam  (ParamIDs::setupFretHeight,    "Fret Height",     0.6f,  1.6f, 1.0f, 1.0f, "mm"));
    add (floatParam  (ParamIDs::setupBuzzThreshold, "Buzz Threshold",  0.0f,  1.0f, 0.35f));
    add (boolParam   (ParamIDs::setupSitarMode,     "Sitar Mode",      false));
    add (choiceParam (ParamIDs::setupStyle,         "Setup Style",     setupStyleNames(), kDefaultSetupStyle));

    // --- slide (slide-guitar.md 7) -----------------------------------------------------------
    add (choiceParam (ParamIDs::slideMode,             "Slide Mode",          slideModeNames(), (int) SlideMode::hybrid));
    add (floatParam  (ParamIDs::slidePressure,         "Slide Pressure",      0.0f,   1.0f,  0.55f));
    add (floatParam  (ParamIDs::slideSlant,            "Slide Slant",        -30.0f, 30.0f,  0.0f, 0.5f, "deg"));
    add (floatParam  (ParamIDs::slideDampingBehind,    "Slide Damping Behind", 0.0f,  1.0f,  0.55f));
    add (floatParam  (ParamIDs::slideNoiseAmount,      "Slide Noise",         0.0f,   1.0f,  0.4f));
    add (floatParam  (ParamIDs::slideClankAmount,      "Slide Clank",         0.0f,   1.0f,  0.45f));
    add (floatParam  (ParamIDs::slideIntonationAssist, "Intonation Assist",   0.0f,   1.0f,  0.15f));
    add (floatParam (ParamIDs::ampBuzz,      "Single-coil Hum", 0.0f, 1.0f, 0.12f));   // noise-floor.md 1: relabelled, same ID

    // --- body -----------------------------------------------------------------
    add (choiceParam (ParamIDs::bodyMode,      "Body Mode",     bodyModeNames(), 0));
    add (floatParam  (ParamIDs::bodyAmount,    "Body Amount",   0.0f, 1.0f, 0.35f));
    add (floatParam  (ParamIDs::bodyWidth,     "Body Size",     0.6f, 1.4f, 1.0f));
    add (floatParam  (ParamIDs::bodyDepth,     "Body Depth",    0.6f, 1.6f, 1.0f));
    add (floatParam  (ParamIDs::bodyTopThick,  "Top Thickness", 1.4f, 4.0f, 2.8f, 0.5f, "mm"));
    add (floatParam  (ParamIDs::bodySoundhole, "Sound Hole",    0.5f, 1.5f, 1.0f));
    add (choiceParam (ParamIDs::bodyBracing,   "Bracing",       bracingNames(), 0));
    add (choiceParam (ParamIDs::bodyTopWood,   "Top Wood",      woodNames(), 0));
    add (choiceParam (ParamIDs::bodyBackWood,  "Back Wood",     woodNames(), 6));
    add (floatParam  (ParamIDs::bodyAge,       "Body Age",      0.0f, 1.0f, 0.3f));
    add (floatParam  (ParamIDs::bodyAirGain,   "Air Resonance", -12.0f, 12.0f, 0.0f, 0.5f, "dB"));

    // --- pickups --------------------------------------------------------------
    add (choiceParam (ParamIDs::pickupSelector, "Pickup Selector", pickupSelectorNames(), 0));
    add (floatParam  (ParamIDs::pickupBlend,    "Pickup Blend",    0.0f, 1.0f, 0.5f));
    add (floatParam  (ParamIDs::guitarTone,     "Guitar Tone",     0.0f, 1.0f, 1.0f));
    add (floatParam  (ParamIDs::guitarVolume,   "Guitar Volume",   0.0f, 1.0f, 1.0f));
    add (boolParam   (ParamIDs::coilTap,        "Coil Tap",        false));
    add (floatParam  (ParamIDs::piezoMicBlend,  "Piezo / Mic",     0.0f, 1.0f, 0.35f));

    for (int slot = 0; slot < PickupEngine::kMaxPickups; ++slot)
    {
        const juce::String n (slot + 1);
        add (choiceParam (ParamIDs::pickupType (slot),     "Pickup " + n + " Type",     pickupTypeNames(), 0));
        // Position and height are the guitar's placement now (guitar-workshop.md 9).
        add (choiceParam (ParamIDs::pickupMagnet (slot),   "Pickup " + n + " Magnet",   magnetNames(), 2));
        add (floatParam  (ParamIDs::pickupVolume (slot),   "Pickup " + n + " Volume",   0.0f, 1.5f, 1.0f));
    }

    // --- performance ----------------------------------------------------------
    add (choiceParam (ParamIDs::playingMode,  "Playing Mode",  playingModeNames(), 1));
    add (boolParam   (ParamIDs::mpeEnabled,   "MPE",           false));
    add (floatParam  (ParamIDs::bendRange,    "Bend Range",    1.0f, 48.0f, 2.0f, 0.3f, "st"));
    add (floatParam  (ParamIDs::strumSpeed,   "Strum Speed",   0.0f, 30.0f, 9.0f, 0.5f, "ms"));
    add (choiceParam (ParamIDs::strumDir,     "Strum",         strumDirectionNames(), 0));
    add (floatParam  (ParamIDs::chordWindow,  "Chord Window",  0.0f, 20.0f, 2.0f, 0.4f, "ms"));
    add (floatParam  (ParamIDs::vibratoRate,  "Vibrato Rate",  2.0f, 10.0f, 5.2f, 0.5f, "Hz"));
    add (floatParam  (ParamIDs::vibratoDepth, "Vibrato Depth", 0.0f, 80.0f, 22.0f, 0.5f, "cents"));
    add (choiceParam (ParamIDs::vibratoShape, "Vibrato Shape", vibratoShapeNames(), 5));
    add (floatParam  (ParamIDs::legatoWindow, "Legato Window", 5.0f, 200.0f, 40.0f, 0.4f, "ms"));
    add (boolParam   (ParamIDs::slideGuitar,  "Slide Guitar",  false));
    // --- sustain: freeze and e-bow (ambiguity-resolutions 2) ------------------
    add (boolParam   (ParamIDs::ebowEnable,      "E-Bow",             false));

    add (boolParam   (ParamIDs::freezeEnable,    "Freeze",            false));
    add (floatParam  (ParamIDs::freezeCaptureMs, "Freeze Capture",   200.0f, 1000.0f, 400.0f, 1.0f, "ms"));
    add (floatParam  (ParamIDs::freezeLevel,     "Freeze Level",     -60.0f,    0.0f,  -6.0f, 1.0f, "dB"));
    add (floatParam  (ParamIDs::freezeAttackMs,  "Freeze Attack",      5.0f,  500.0f,  40.0f, 0.4f, "ms"));
    add (floatParam  (ParamIDs::freezeReleaseMs, "Freeze Release",    20.0f, 2000.0f, 300.0f, 0.4f, "ms"));
    add (floatParam  (ParamIDs::freezeLpCutoff,  "Freeze Low Pass",  200.0f, 20000.0f, 18000.0f, 0.3f, "Hz"));
    add (floatParam  (ParamIDs::freezeHpCutoff,  "Freeze High Pass",  20.0f, 2000.0f,  20.0f, 0.3f, "Hz"));

    // --- whammy ---------------------------------------------------------------
    add (choiceParam (ParamIDs::bridgeType,    "Bridge",         bridgeTypeNames(), 1));
    add (floatParam  (ParamIDs::whammyPos,     "Whammy",        -1.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::whammyDown,    "Whammy Down",    0.0f, 36.0f, 2.0f, 0.4f, "st"));
    add (floatParam  (ParamIDs::whammyUp,      "Whammy Up",      0.0f, 24.0f, 1.0f, 0.4f, "st"));
    add (floatParam  (ParamIDs::whammySprings, "Spring Noise",   0.0f, 1.0f, 0.5f));
    add (floatParam  (ParamIDs::transposeLock, "Transpose Lock", -12.0f, 12.0f, 0.0f, 0.5f, "st"));

    // --- cable ----------------------------------------------------------------
    add (boolParam  (ParamIDs::cableOn,     "Cable",        true));
    add (floatParam (ParamIDs::cableLength, "Cable Length", 0.5f, 15.0f, 3.0f, 0.4f, "m"));

    // --- guitar circuit (volume-knob-interaction.md 3) ---------------------------
    // Stock ranges are advanced-ranges.md 3.2's. Capacitors are declared in nF
    // rather than farads: a float carrying 2.2e-8 prints as "0.00" in every
    // host's automation lane, and nF is the unit on the part's own label.
    add (choiceParam (ParamIDs::cableQuality,       "Cable Quality",       cableQualityNames(), 1));
    add (ohmParam    (ParamIDs::circuitVolumePot,   "Volume Pot",          100.0e3f, 1.0e6f, 500.0e3f, 0.24f));
    add (ohmParam    (ParamIDs::circuitTonePot,     "Tone Pot",            100.0e3f, 1.0e6f, 500.0e3f, 0.24f));
    add (floatParam  (ParamIDs::circuitToneCap,     "Tone Cap",            10.0f, 100.0f, 22.0f, 0.24f, "nF"));
    add (choiceParam (ParamIDs::circuitPotTaper,    "Pot Taper",           potTaperNames(), 0));
    add (choiceParam (ParamIDs::circuitTrebleBleed, "Treble Bleed",        trebleBleedNames(), 0));
    add (ohmParam    (ParamIDs::circuitBleedR,      "Bleed Resistor",      10.0e3f, 1.0e6f, 130.0e3f, 0.2f));
    add (floatParam  (ParamIDs::circuitBleedC,      "Bleed Cap",           0.1f, 10.0f, 1.1f, 0.2f, "nF"));
    add (choiceParam (ParamIDs::circuitBleedMode,   "Bleed Wiring",        bleedModeNames(), 0));
    add (boolParam   (ParamIDs::circuitActive,      "Active Electronics",  false));
    add (ohmParam    (ParamIDs::ampInputImpedance,  "Amp Input Impedance", 220.0e3f, 1.0e6f, 1.0e6f, 0.32f));

    // --- amp ------------------------------------------------------------------
    add (choiceParam (ParamIDs::ampModel,    "Amp",       ampModelNames(), 0));
    add (floatParam  (ParamIDs::ampGain,     "Gain",      0.0f, 1.0f, 0.35f));
    add (floatParam  (ParamIDs::ampBass,     "Bass",      0.0f, 1.0f, 0.5f));
    add (floatParam  (ParamIDs::ampMid,      "Mid",       0.0f, 1.0f, 0.5f));
    add (floatParam  (ParamIDs::ampTreble,   "Treble",    0.0f, 1.0f, 0.5f));
    add (floatParam  (ParamIDs::ampPresence, "Presence",  0.0f, 1.0f, 0.4f));
    add (floatParam  (ParamIDs::ampMaster,   "Master",    0.0f, 1.0f, 0.7f));
    add (boolParam   (ParamIDs::ampBright,   "Bright",    false));
    add (boolParam   (ParamIDs::ampMidBoost, "Mid Boost", false));
    add (boolParam   (ParamIDs::ampStandby,  "Standby",   false));

    // --- cabinet --------------------------------------------------------------
    add (boolParam   (ParamIDs::cabOn,         "Cabinet",        true));
    add (choiceParam (ParamIDs::cabType,       "Cab Type",       cabinetNames(), 4));
    add (choiceParam (ParamIDs::cabSpeaker,    "Speaker",        speakerNames(), 1));
    add (floatParam  (ParamIDs::cabSpeakerAge, "Speaker Age",    0.0f, 1.0f, 0.4f));
    add (choiceParam (ParamIDs::micType,       "Mic 1",          micNames(), 0));
    add (choiceParam (ParamIDs::micPosition,   "Mic 1 Position", micPositionNames(), 1));
    add (choiceParam (ParamIDs::micDistance,   "Mic 1 Distance", micDistanceNames(), 0));
    add (boolParam   (ParamIDs::dualMic,       "Dual Mic",       false));
    add (choiceParam (ParamIDs::micType2,      "Mic 2",          micNames(), 4));
    add (choiceParam (ParamIDs::micPosition2,  "Mic 2 Position", micPositionNames(), 2));
    add (choiceParam (ParamIDs::micDistance2,  "Mic 2 Distance", micDistanceNames(), 1));
    add (floatParam  (ParamIDs::micBlend,      "Mic Blend",      0.0f, 1.0f, 0.35f));
    add (floatParam  (ParamIDs::micWidth,      "Mic Width",      0.0f, 1.0f, 0.5f));
    add (floatParam  (ParamIDs::micPhaseAlign, "Phase Align",    0.0f, 300.0f, 0.0f, 0.4f, "mm"));

    // --- room -----------------------------------------------------------------
    add (boolParam   (ParamIDs::roomOn,       "Room",          true));
    add (choiceParam (ParamIDs::roomSize,     "Room Size",     roomSizeNames(), 2));
    add (choiceParam (ParamIDs::roomMaterial, "Room Material", roomMaterialNames(), 1));
    add (floatParam  (ParamIDs::roomBlend,    "Room Blend",    0.0f, 1.0f, 0.18f));
    add (floatParam  (ParamIDs::roomDecay,    "Room Decay",    0.25f, 4.0f, 1.0f, 0.4f));
    add (floatParam  (ParamIDs::roomWidth,    "Room Width",    0.0f, 1.0f, 0.6f));

    // --- master ---------------------------------------------------------------
    add (floatParam  (ParamIDs::masterGain, "Master Gain", -60.0f, 12.0f, 0.0f, 0.75f, "dB"));
    add (boolParam   (ParamIDs::limiterOn,  "Limiter",     true));
    add (choiceParam (ParamIDs::oversample, "Oversampling", oversamplingNames(), 2));

    // --- humanisation ---------------------------------------------------------
    add (floatParam (ParamIDs::humTiming,   "Timing Jitter",     0.0f, 25.0f, 3.0f, 0.4f, "ms"));
    add (floatParam (ParamIDs::humVelocity, "Velocity Variation",0.0f, 0.5f, 0.08f));
    add (floatParam (ParamIDs::humDetune,   "Micro Detune",      0.0f, 15.0f, 2.5f, 0.4f, "cents"));
    add (floatParam (ParamIDs::humAttack,   "Attack Variation",  0.0f, 0.6f, 0.10f));
    add (floatParam (ParamIDs::humNoise,    "Noise Probability", 0.0f, 1.0f, 0.25f));
    add (floatParam (ParamIDs::humStrum,    "Strum Variation",   0.0f, 1.0f, 0.20f));

    // --- feedback and doubler --------------------------------------------------
    add (boolParam  (ParamIDs::feedbackOn,    "Feedback",           false));
    add (floatParam (ParamIDs::feedbackThres, "Feedback Threshold", 0.1f, 1.0f, 0.65f));
    add (floatParam (ParamIDs::feedbackSpeed, "Feedback Speed",     0.0f, 1.0f, 0.4f));
    add (boolParam  (ParamIDs::doublerOn,     "Doubler",            false));
    add (floatParam (ParamIDs::doublerAmount, "Doubler Amount",     0.0f, 1.0f, 0.5f));

    // --- the hidden effect ---------------------------------------------------
    add (boolParam  (ParamIDs::secretOn,       "Wolf",             false));
    add (floatParam (ParamIDs::secretRate,     "Wolf Rate",        0.02f, 8.0f, 0.35f, 0.4f, "Hz"));
    add (floatParam (ParamIDs::secretDepth,    "Wolf Depth",       0.0f, 1.0f, 0.55f));
    add (floatParam (ParamIDs::secretFeedback, "Wolf Regeneration",0.0f, 0.92f, 0.62f));
    add (floatParam (ParamIDs::secretMix,      "Wolf Mix",         0.0f, 1.0f, 0.35f));

    // --- effect slots ----------------------------------------------------------
    const auto pedalNames = pedalTypeNames();

    for (int chain = 0; chain < 2; ++chain)
    {
        const bool post = (chain == 1);
        const juce::String chainName = post ? "Post " : "Pre ";

        for (int slot = 0; slot < EffectsChain::kNumSlots; ++slot)
        {
            const juce::String label = chainName + juce::String (slot + 1);

            add (choiceParam (ParamIDs::slotType (post, slot),   label + " Type",   pedalNames, 0));
            add (boolParam   (ParamIDs::slotBypass (post, slot), label + " Bypass", false));
            add (floatParam  (ParamIDs::slotMix (post, slot),    label + " Mix",    0.0f, 1.0f, 1.0f));

            for (int p = 0; p < Pedal::kMaxParams; ++p)
                add (floatParam (ParamIDs::slotParam (post, slot, p),
                                 label + " P" + juce::String (p + 1), 0.0f, 1.0f, 0.5f));
        }
    }

    // gui-integration.md 3.3 / 3.4 (2026-09-23). Appended, never inserted: a
    // host may address automation by parameter index.
    add (floatParam  (ParamIDs::inputGain,  "Input Gain",  -24.0f, 24.0f, 0.0f, 1.0f, "dB"));
    add (floatParam  (ParamIDs::outputMix,  "Wet/Dry",     0.0f, 1.0f, 1.0f));
    add (floatParam  (ParamIDs::stereoWidth, "Stereo Width", 0.0f, 2.0f, 1.0f));
    add (floatParam  (ParamIDs::macroCharacter, "Character", 0.0f, 1.0f, 0.25f));

    // ambiguity-resolutions.md 1.2 (2026-09-23), appended likewise.
    add (floatParam  (ParamIDs::feedbackAmount,     "Feedback Amount",   0.0f, 100.0f, 0.0f, 1.0f, "%"));
    add (floatParam  (ParamIDs::feedbackDistance,   "Feedback Distance", 0.0f, 3.0f, 0.5f, 1.0f, "m"));
    add (floatParam  (ParamIDs::feedbackAngle,      "Feedback Angle", -180.0f, 180.0f, 0.0f, 1.0f, "deg"));
    add (floatParam  (ParamIDs::feedbackFocus,      "Feedback Focus",    0.0f, 100.0f, 60.0f, 1.0f, "%"));
    add (floatParam  (ParamIDs::feedbackOctaveBias, "Feedback Octave Bias", -2.0f, 2.0f, 0.0f));

    // ambiguity-resolutions.md 2.2, appended likewise.
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::ebowStringMask), "E-Bow Strings",
                                                    0, (1 << kMaxStrings) - 1, 0));
    add (floatParam  (ParamIDs::ebowIntensity, "E-Bow Intensity", 0.0f, 100.0f, 50.0f, 1.0f, "%"));
    add (choiceParam (ParamIDs::ebowHarmonic, "E-Bow Harmonic",
                      { "Fundamental", "2nd", "3rd", "4th", "5th" }, 0));

    // ambiguity-resolutions.md 5.2, appended likewise.
    add (floatParam  (ParamIDs::presetMorphPosition, "Preset Morph", 0.0f, 1.0f, 0.0f));

    // string-scraping.md 2 (2026-09-23), appended likewise.
    add (boolParam   (ParamIDs::scrapeArmed,       "Scrape Armed", false));
    add (choiceParam (ParamIDs::scrapeTrigger,     "Scrape Trigger", { "Keyswitch", "CC", "MPE Zone", "Button Only" }, 0));
    add (choiceParam (ParamIDs::scrapeDirection,   "Scrape Direction", { "Bridge to Nut", "Nut to Bridge", "Hold + Sweep" }, 0));
    add (choiceParam (ParamIDs::scrapeSweepSource, "Scrape Sweep Source",
                      { "Auto", "Mod Wheel", "Expression", "Aftertouch", "Custom CC" }, 0));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::scrapeTriggerCc), "Scrape Trigger CC", 0, 127, 85));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::scrapeSweepCc), "Scrape Sweep CC", 0, 127, 16));
    add (floatParam  (ParamIDs::scrapeStartMm,     "Scrape Start",    0.0f, 1200.0f, 200.0f, 1.0f, "mm"));
    add (floatParam  (ParamIDs::scrapeEndMm,       "Scrape End",      0.0f, 1200.0f, 900.0f, 1.0f, "mm"));
    add (floatParam  (ParamIDs::scrapeDuration,    "Scrape Duration", 100.0f, 3000.0f, 600.0f, 0.25f, "ms"));
    add (floatParam  (ParamIDs::scrapePressure,    "Scrape Pressure", 0.0f, 1.0f, 0.5f));
    add (choiceParam (ParamIDs::scrapeTool,        "Scrape Tool", { "Pick", "Nail", "Thumb" }, 0));
    add (floatParam  (ParamIDs::scrapeAngle,       "Scrape Angle", -60.0f, 60.0f, 20.0f, 1.0f, "deg"));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::scrapeStringMask), "Scrape Strings",
                                                    0, (1 << kMaxStrings) - 1, 0));
    add (floatParam  (ParamIDs::scrapeRetrigger,   "Scrape Retrigger", 0.0f, 1000.0f, 200.0f, 1.0f, "ms"));

    // strum-dynamics.md 7, appended likewise. Crossing centres on its 200 sps
    // default; misses skew toward the small values that matter.
    add (floatParam  (ParamIDs::strumCrossingSps,     "Strum Crossing",      20.0f, 800.0f, 200.0f, 0.2308f, "sps"));
    add (floatParam  (ParamIDs::strumAcceleration,    "Strum Acceleration",   0.0f, 1.0f, 0.35f));
    add (floatParam  (ParamIDs::strumUpVelocityRatio, "Up-Stroke Speed",      0.5f, 2.0f, 1.25f));
    add (floatParam  (ParamIDs::strumTilt,            "Strum Tilt",          -1.0f, 1.0f, 0.15f));
    add (floatParam  (ParamIDs::strumMissProbability, "Strum Misses",         0.0f, 1.0f, 0.04f, 0.1f));
    add (choiceParam (ParamIDs::strumStrikerDown,     "Down Striker",         getStrikerNames(), 0));
    add (choiceParam (ParamIDs::strumStrikerUp,       "Up Striker",           getStrikerNames(), 0));
    add (floatParam  (ParamIDs::chuckAmount,          "Chuck Amount",         0.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::chuckDamping,         "Chuck Damping",        0.0f, 1.0f, 0.92f));

    // bass-techniques.md 2-5, string-slap-technique.md 1: the slap (params 426-450).
    add (floatParam  (ParamIDs::slapStrength,       "Slap Strength",       0.0f, 1.0f, 0.70f));
    add (floatParam  (ParamIDs::slapPositionMm,     "Slap Position",       5.0f, 400.0f, 60.0f, 1.0f, "mm"));
    add (floatParam  (ParamIDs::slapThumbHardness,  "Thumb Hardness",      0.0f, 1.0f, 0.55f));
    add (floatParam  (ParamIDs::slapFretContact,    "Slap Fret Contact",   0.0f, 1.0f, 0.80f));
    add (floatParam  (ParamIDs::popStrength,        "Pop Strength",        0.0f, 1.0f, 0.75f));
    add (floatParam  (ParamIDs::popPositionMm,      "Pop Position",        5.0f, 400.0f, 40.0f, 1.0f, "mm"));
    add (boolParam   (ParamIDs::doubleThumpEnabled, "Double Thump", false));
    add (floatParam  (ParamIDs::doubleThumpUpRatio, "Double Thump Up Ratio", 0.0f, 1.0f, 0.65f));
    add (floatParam  (ParamIDs::ghostLevel,         "Ghost Level",         0.0f, 1.0f, 0.45f));
    add (floatParam  (ParamIDs::ghostDamping,       "Ghost Damping",       0.0f, 1.0f, 0.94f));
    add (boolParam   (ParamIDs::ghostAuto,          "Auto Ghost", true));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::ghostVelocityThreshold), "Ghost Velocity Threshold", 1, 127, 32));
    add (boolParam   (ParamIDs::slapArmed,          "Slap Armed", false));
    add (choiceParam (ParamIDs::slapType,           "Slap Type", { "Thumb Slap", "Finger Pop", "Palm Slap", "Body Tap" }, 0));
    add (choiceParam (ParamIDs::slapTrigger,        "Slap Trigger", { "Keyswitch", "CC", "MPE Zone", "Button Only", "Velocity Zone" }, 0));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::slapVelocityZone), "Slap Velocity Zone", 1, 127, 100));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::slapTriggerCc), "Slap Trigger CC", 0, 127, 86));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::slapGhostCc), "Slap Ghost CC", 0, 127, 87));
    add (floatParam  (ParamIDs::slapForce,          "Slap Force",          0.0f, 1.0f, 0.6f));
    add (floatParam  (ParamIDs::slapPalmPositionMm, "Palm Slap Position",  5.0f, 400.0f, 100.0f, 1.0f, "mm"));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::slapStringMask), "Slap Strings", 0, (1 << kMaxStrings) - 1, 0));
    add (boolParam   (ParamIDs::slapGhostMode,      "Slap Ghost Mode", false));
    add (floatParam  (ParamIDs::slapReboundGap,     "Rebound Gap",         1.0f, 500.0f, 60.0f, 0.5f, "ms"));
    add (floatParam  (ParamIDs::slapSnapBack,       "Snap-Back",           0.0f, 1.0f, 0.5f));
    add (choiceParam (ParamIDs::slapBodyPart,       "Body Tap Resonance", { "Top", "Side", "Back" }, 0));

    // ==== BEGIN MODEL-GAPS params ====
    add (floatParam  (ParamIDs::fingerAlternationVariation, "Finger Alternation", 0.0f, 1.0f, 0.25f));
    add (boolParam   (ParamIDs::restStroke,                 "Rest Stroke", true));
    add (boolParam   (ParamIDs::aux1PreCircuit,             "Aux 1 Pre-Circuit", false));
    // ==== END MODEL-GAPS params ====
    // ==== BEGIN REALISM-A params ====
    // string-aging.md 4: hours skewed so 24 h sits mid-travel; the default is the
    // old Broken In row (12 h), which is what `string_age`'s default was.
    add (floatParam  (ParamIDs::stringAgeHours,    "String Age",          0.0f, 200.0f, 12.0f, 0.12f, "h"));
    add (floatParam  (ParamIDs::stringCorrosivity, "Hand Corrosivity",    0.5f, 2.0f,   1.0f,  1.0f,  "x"));
    add (floatParam  (ParamIDs::stringAgeDetail,   "Aging Detail",        0.0f, 1.0f,   1.0f));
    add (choiceParam (ParamIDs::stringCoating,     "Coating",             { "None", "Thin", "Thick" }, 0));
    add (choiceParam (ParamIDs::stringAgeAccrual,  "Age While Playing",   { "Off", "Real time", "x10", "x100" }, 0));
    // environment.md 5
    add (floatParam  (ParamIDs::envTemperatureC,   "Ambient Temperature", 5.0f,  40.0f, 22.0f, 1.0f, "C"));
    add (floatParam  (ParamIDs::envTunedAtC,       "Tuned At",            5.0f,  40.0f, 22.0f, 1.0f, "C"));
    add (floatParam  (ParamIDs::envHumidityPct,    "Humidity",            20.0f, 85.0f, 45.0f, 1.0f, "% RH"));
    add (choiceParam (ParamIDs::envProfile,        "Session Profile",     envProfileNames(), 0));
    add (choiceParam (ParamIDs::envClock,          "Profile Clock",       { "Host timeline", "Free-running" }, 0));
    // body-coupling.md 4
    add (floatParam  (ParamIDs::bodyCouplingAmount, "Body Coupling",      0.0f, 1.0f, 1.0f));
    add (floatParam  (ParamIDs::bodyModeMassScale,  "Body Mode Mass",     0.5f, 2.0f, 1.0f, 1.0f / 3.0f, "x"));
    add (floatParam  (ParamIDs::bodyModeQScale,     "Body Mode Q",        0.5f, 2.0f, 1.0f, 1.0f / 3.0f, "x"));
    add (floatParam  (ParamIDs::bodyModeFreqScale,  "Body Mode Tuning",   0.9f, 1.1f, 1.0f, 0.5f, "x"));
    add (choiceParam (ParamIDs::bodyCouplingModes,  "Coupling Modes",     { "4", "8", "12", "16" }, 1));
    // ==== END REALISM-A params ====
    // ==== BEGIN REALISM-B params ====
    // harmonic-realism.md 5: +8. Physical rows join the pick family (PhysicalRange.cpp).
    {
        const juce::StringArray offsets { "12", "7", "5", "4", "19", "24" };
        add (floatParam  (ParamIDs::harmonicTouchPressure, "Harmonic Touch",       0.2f, 1.0f, 0.6f));
        add (floatParam  (ParamIDs::harmonicFingerWidth,   "Finger Contact Width", 1.0f, 6.0f, 2.5f, 1.0f, "mm"));
        add (floatParam  (ParamIDs::harmonicTouchTime,     "Touch Time",           20.0f, 200.0f, 70.0f, 1.0f, "ms"));
        add (floatParam  (ParamIDs::harmonicBriefTouch,    "Pinch / Tap Graze",    3.0f, 20.0f, 8.0f, 1.0f, "ms"));
        add (floatParam  (ParamIDs::pinchThumbOffsetMm,    "Thumb Offset",         2.0f, 12.0f, 6.0f, 1.0f, "mm"));
        add (choiceParam (ParamIDs::artificialHarmonicOffset, "Artificial Offset", offsets, 0));
        add (choiceParam (ParamIDs::tappedHarmonicOffset,  "Tapped Offset",        offsets, 0));
        add (choiceParam (ParamIDs::harmonicNoteMapping,   "Harmonic Notes",       { "Touch fret", "Sounding" }, 0));
    }

    // string-interaction.md 7: +7.
    add (floatParam  (ParamIDs::couplingAirAmount,   "Air Coupling",       0.0f, 1.0f, 1.0f));
    add (floatParam  (ParamIDs::palmMuteSpread,      "Palm Width",         20.0f, 60.0f, 35.0f, 1.0f, "mm"));
    add (floatParam  (ParamIDs::adjacentMuteAmount,  "Neighbour Mute",     0.0f, 1.0f, 0.6f));
    add (floatParam  (ParamIDs::releaseStaggerMs,    "Release Stagger",    0.0f, 40.0f, 12.0f, 1.0f, "ms"));
    add (floatParam  (ParamIDs::releaseStaggerBias,  "Stagger Order",     -1.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::pickupApertureScale, "Pole Aperture",      0.5f, 2.0f, 1.0f));
    add (floatParam  (ParamIDs::mutedThumpLevel,     "Muted-String Thump", 0.0f, 1.0f, 0.5f));

    // fingerstyle-attack.md 6: +14.
    add (floatParam  (ParamIDs::fingerFleshReleaseMs, "Flesh Release",   0.04f, 0.20f, 0.0723f, 1.0f, "ms"));
    add (floatParam  (ParamIDs::fingerNailReleaseMs,  "Nail Release",    0.015f, 0.06f, 0.0227f, 1.0f, "ms"));
    add (floatParam  (ParamIDs::thumbPositionOffset,  "Thumb Position", -0.05f, 0.10f, 0.04f));
    add (floatParam  (ParamIDs::restStrokeDamping,    "Rest Damping",    0.0f, 1.0f, 0.8f));
    add (choiceParam (ParamIDs::rhStroke,             "Stroke",          rhStrokeNames(), 0));
    add (choiceParam (ParamIDs::rhStyle,              "Right-Hand Style", rhStyleNames(), 0));

    for (int n = 1; n <= 6; ++n)
        add (choiceParam (ParamIDs::rhStringTool (n), "String " + juce::String (n) + " Tool", rhToolNames(), 0));

    add (floatParam  (ParamIDs::thumbPalmMute,        "Thumb Palm Mute", 0.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::hybridSnap,           "Hybrid Snap",     0.0f, 1.0f, 0.3f));
    // ==== END REALISM-B params ====
    // ==== BEGIN REALISM-C params ====
    // Every default is neutral: existing presets render as before
    // (noise-floor.md 0.5, sustain-and-decay.md 0.3, tuning-stability.md 0).
    add (choiceParam (ParamIDs::noiseMainsHz,        "Mains Region",        { "60 Hz", "50 Hz" }, 0));
    add (floatParam  (ParamIDs::noisePlayerAngle,    "Facing Angle",        0.0f, 90.0f, 0.0f, 1.0f, "deg"));
    add (floatParam  (ParamIDs::noisePlayerDistance, "Distance to Amp",     0.3f, 5.0f, 1.0f, 0.149f, "m"));
    add (floatParam  (ParamIDs::noiseFluorescent,    "Fluorescent Buzz",    0.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::noisePassiveHiss,    "Passive Hiss",        0.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::noiseCableMovement,  "Cable Movement",      0.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::noiseRadio,          "Radio Pickup",        0.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::noiseGroundLoop,     "Ground Loop",         0.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::noiseAmpHiss,        "Amp Hiss",            0.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::noiseMicrophonics,   "Microphonics",        0.0f, 1.0f, 0.0f));
    add (boolParam   (ParamIDs::noiseFloorToAux8,    "Noise Floor on Aux 8", false));
    add (choiceParam (ParamIDs::noiseFloorStyle,     "Noise Floor Style",   RealismStyles::noiseFloorStyleNames(), 0));

    add (floatParam  (ParamIDs::sustainAttackTransient, "Attack Transient", 0.0f,  1.0f,  0.0f));
    add (floatParam  (ParamIDs::sustainAttackTime,      "Attack Time",      5.0f,  80.0f, 30.0f, 1.0f, "ms"));
    add (floatParam  (ParamIDs::sustainFastShare,       "Fast Decay Share", 0.0f,  0.9f,  0.0f));
    add (floatParam  (ParamIDs::sustainFastRatio,       "Fast Decay Ratio", 0.05f, 0.5f,  0.2f));
    add (floatParam  (ParamIDs::sustainTensionMod,      "Tension Pitch",    0.0f,  1.5f,  0.0f));
    add (floatParam  (ParamIDs::sustainReleaseTime,     "Release Time",     0.0f,  60.0f, 0.0f, 1.0f, "ms"));
    add (floatParam  (ParamIDs::sustainReleaseSag,      "Release Sag",      0.0f,  8.0f,  0.0f, 1.0f, "mm"));
    add (floatParam  (ParamIDs::sustainReleaseRing,     "Release Ring",     0.0f,  0.3f,  0.0f));
    add (choiceParam (ParamIDs::sustainStyle,           "Sustain Style",    RealismStyles::sustainStyleNames(), 0));

    add (floatParam  (ParamIDs::stabilityAmount,      "Tuning Instability", 0.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::stabilitySettling,    "String Settling",    0.0f, 2.0f, 1.0f));
    add (floatParam  (ParamIDs::stabilityNutBinding,  "Nut Binding",        0.0f, 2.0f, 1.0f));
    add (floatParam  (ParamIDs::stabilityBacklash,    "Tuner Backlash",     0.0f, 2.0f, 1.0f));
    add (floatParam  (ParamIDs::stabilitySaddleCreep, "Bridge / Saddle",    0.0f, 2.0f, 1.0f));
    add (floatParam  (ParamIDs::stabilityBendMemory,  "Bend Memory",        0.0f, 2.0f, 1.0f));
    add (floatParam  (ParamIDs::stabilityCapoBias,    "Capo Bias",          0.0f, 2.0f, 1.0f));
    add (choiceParam (ParamIDs::stabilityAutoRetune,  "Auto Retune",        { "Off", "Idle", "Transport Stop", "Idle + Stop" }, 1));
    // ==== END REALISM-C params ====
    // ==== BEGIN TUNE-HELP-ONBOARDING params ====
    // tune-builder 14: read by the processor for the TUNE tab's player and
    // session (LuthierAudioProcessor::applyTuneModulation), not by the engine.
    add (floatParam  (ParamIDs::tuneFeelMod,        "Tune Feel",          -1.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::tuneTempoDrift,     "Tune Tempo Drift",  -10.0f, 10.0f, 0.0f, 1.0f, "%"));
    // ==== END TUNE-HELP-ONBOARDING params ====

    // ==== BEGIN FEAT-JAM params ====
    // jam-mode.md 10: the band's 34, appended in table order, never reordered.
    // jam_kit_tuning and jam_kit_damping are physical (RangeFamily::jam).
    add (boolParam   (ParamIDs::jamEnabled,        "Jam Enabled", false));
    add (boolParam   (ParamIDs::jamPlay,           "Jam Play", false));
    add (boolParam   (ParamIDs::jamFillNow,        "Jam Fill Now", false));
    add (choiceParam (ParamIDs::jamStyle,          "Jam Style", JamStyleLibrary::getStyleChoiceNames(), 0));
    add (choiceParam (ParamIDs::jamVariation,      "Jam Variation", { "A", "B" }, 0));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::jamIntensity), "Jam Intensity", 1, 5, 3));
    add (choiceParam (ParamIDs::jamFillEvery,      "Jam Fill Every", { "Off", "2 bars", "4 bars", "8 bars", "16 bars" }, 3));
    add (choiceParam (ParamIDs::jamFollow,         "Jam Follow", { "Tight", "Natural", "Relaxed", "Bar" }, 1));
    add (boolParam   (ParamIDs::jamPredict,        "Jam Predict", true));
    add (choiceParam (ParamIDs::jamChordSource,    "Jam Chord Source", { "Auto", "Live", "Tune" }, 0));
    add (choiceParam (ParamIDs::jamStartMode,      "Jam Start Mode", { "Auto", "Host Transport", "First Note", "Count-In", "Tap In" }, 0));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::jamCountInBars), "Jam Count In Bars", 0, 2, 1));
    add (boolParam   (ParamIDs::jamStopOnSilence,  "Jam Stop On Silence", true));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::jamSilenceBars), "Jam Silence Bars", 1, 8, 2));
    add (boolParam   (ParamIDs::jamEnding,         "Jam Ending", true));
    add (boolParam   (ParamIDs::jamDynamicsFollow, "Jam Dynamics Follow", true));
    add (floatParam  (ParamIDs::jamSwing,          "Jam Swing", -50.0f, 50.0f, 0.0f, 1.0f, "%"));
    add (floatParam  (ParamIDs::jamHumanise,       "Jam Humanise", 0.0f, 100.0f, 50.0f, 1.0f, "%"));
    add (choiceParam (ParamIDs::jamKit,            "Jam Kit", { "Studio", "Vintage", "Arena", "Jazz", "Machine" }, 0));
    add (boolParam   (ParamIDs::jamKitAuto,        "Jam Kit Auto", true));
    add (floatParam  (ParamIDs::jamKitTuning,      "Jam Kit Tuning", -6.0f, 6.0f, 0.0f, 0.5f, "st"));
    add (floatParam  (ParamIDs::jamKitDamping,     "Jam Kit Damping", 10.0f, 90.0f, 40.0f, 1.0f, "%"));
    add (floatParam  (ParamIDs::jamKitRoom,        "Jam Kit Room", 0.0f, 100.0f, 25.0f, 1.0f, "%"));
    add (floatParam  (ParamIDs::jamKitWidth,       "Jam Kit Width", 0.0f, 100.0f, 70.0f, 1.0f, "%"));
    add (choiceParam (ParamIDs::jamKitPerspective, "Jam Kit Perspective", { "Audience", "Drummer" }, 0));
    add (choiceParam (ParamIDs::jamBassVoice,      "Jam Bass Voice", { "Auto", "Finger", "Pick", "Muted Pick", "Upright" }, 0));
    add (floatParam  (ParamIDs::jamBassTone,       "Jam Bass Tone", 0.0f, 1.0f, 0.5f));
    add (floatParam  (ParamIDs::jamVolume,         "Jam Volume", -60.0f, 6.0f, -6.0f, 1.0f, "dB"));
    add (floatParam  (ParamIDs::jamBalance,        "Jam Balance", -1.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::jamDrumsPan,       "Jam Drums Pan", -1.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::jamBassPan,        "Jam Bass Pan", -1.0f, 1.0f, 0.0f));
    add (boolParam   (ParamIDs::jamDrumsMute,      "Jam Drums Mute", false));
    add (boolParam   (ParamIDs::jamBassMute,       "Jam Bass Mute", false));
    add (choiceParam (ParamIDs::jamOutput,         "Jam Output", { "Main", "Separate", "Main + Separate" }, 0));
    // ==== END FEAT-JAM params ====
    // ==== BEGIN SPEC-SWEEP params ====
    add (floatParam  (ParamIDs::snapshotMorph, "Snapshot Morph", 0.0f, 1.0f, 0.0f));   // LP-16
    // ==== END SPEC-SWEEP params ====
    // ==== BEGIN FEAT-ASSIST params ====
    // auto-articulation.md 6, appended. Not physical: no PhysicalRange. In Free
    // aa_rules is non-automatable with the " (Pro)" suffix (11).
    add (boolParam   (ParamIDs::aaEnabled, "Performance Assist", false));
    add (choiceParam (ParamIDs::aaStyle,   "Assist Style", AutoArticulationStyles::getNames(), 0));
    add (floatParam  (ParamIDs::aaAmount,  "Assist Amount", 0.0f, 100.0f, 60.0f, 1.0f, "%"));
    {
        const bool pro = Editions::isPro();
        add (std::make_unique<AssistRulesParameter> (pid (ParamIDs::aaRules),
                                                        juce::String ("Assist Rules") + (pro ? "" : Editions::kProSuffix),
                                                        0, AssistRule::all, AssistRule::all,
                                                        juce::AudioParameterIntAttributes().withAutomatable (pro)));
    }
    // ==== END FEAT-ASSIST params ====
    // ==== BEGIN FEAT-MIC params ====
    // mic-placement.md 7, in the table's order. Distances and angles are
    // PhysicalRanges in the `mic` family (PhysicalRange.cpp); these are the
    // stock declarations.
    add (floatParam  (ParamIDs::micX,          "Mic 1 X",           -1.4f, 1.4f, 0.35f, 1.0f, "u"));
    add (floatParam  (ParamIDs::micY,          "Mic 1 Y",           -1.4f, 1.4f, 0.0f,  1.0f, "u"));
    add (floatParam  (ParamIDs::micDist,       "Mic 1 Distance",     0.0f, 100.0f, 2.5f, 0.4f, "cm"));
    add (floatParam  (ParamIDs::micAngle,      "Mic 1 Angle",        0.0f, 90.0f, 0.0f,  1.0f, "deg"));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::micSpeaker), "Mic 1 Speaker", 1, 8, 1));
    add (boolParam   (ParamIDs::micRear,       "Mic 1 Rear",         false));
    add (floatParam  (ParamIDs::micX2,         "Mic 2 X",           -1.4f, 1.4f, 0.35f, 1.0f, "u"));
    add (floatParam  (ParamIDs::micY2,         "Mic 2 Y",           -1.4f, 1.4f, 0.0f,  1.0f, "u"));
    add (floatParam  (ParamIDs::micDist2,      "Mic 2 Distance",     0.0f, 100.0f, 15.0f, 0.4f, "cm"));
    add (floatParam  (ParamIDs::micAngle2,     "Mic 2 Angle",        0.0f, 90.0f, 45.0f, 1.0f, "deg"));
    add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::micSpeaker2), "Mic 2 Speaker", 1, 8, 1));
    add (boolParam   (ParamIDs::micRear2,      "Mic 2 Rear",         false));
    add (choiceParam (ParamIDs::micTofMode,    "Mic Time of Flight", { "Aligned", "Physical" }, 0));
    add (boolParam   (ParamIDs::micLevelMatch, "Mic Level Match",    true));
    add (floatParam  (ParamIDs::acMicMix,      "Pickup / Mic Mix",   0.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::acMicAlong,    "Ac Mic 1 Along",     0.0f, 4.0f, 3.6f));
    add (floatParam  (ParamIDs::acMicAcross,   "Ac Mic 1 Across",   -1.0f, 1.0f, 0.0f));
    add (floatParam  (ParamIDs::acMicDist,     "Ac Mic 1 Distance",  0.0f, 100.0f, 20.0f, 0.4f, "cm"));
    add (floatParam  (ParamIDs::acMicAngle,    "Ac Mic 1 Angle",     0.0f, 90.0f, 15.0f, 1.0f, "deg"));
    add (boolParam   (ParamIDs::acMic2On,      "Ac Mic 2",           false));
    add (floatParam  (ParamIDs::acMicAlong2,   "Ac Mic 2 Along",     0.0f, 4.0f, 1.2f));
    add (floatParam  (ParamIDs::acMicAcross2,  "Ac Mic 2 Across",   -1.0f, 1.0f, -0.4f));
    add (floatParam  (ParamIDs::acMicDist2,    "Ac Mic 2 Distance",  0.0f, 100.0f, 30.0f, 0.4f, "cm"));
    add (floatParam  (ParamIDs::acMicAngle2,   "Ac Mic 2 Angle",     0.0f, 90.0f, 0.0f,  1.0f, "deg"));
    add (floatParam  (ParamIDs::acMicBlend,    "Ac Mic Blend",       0.0f, 1.0f, 0.5f));
    // ==== END FEAT-MIC params ====
    // ==== BEGIN TECHNIQUES params ====
    // Appended (automation is indexed). Every default leaves an existing
    // preset sounding as it did: each technique is disarmed, and the slide's
    // new controls default to "no source" (engine-technique-layer.md 6).
    {
        auto intParam = [] (const char* id, const char* name, int lo, int hi, int def)
        {
            return std::make_unique<juce::AudioParameterInt> (pid (id), name, lo, hi, def);
        };

        const juce::StringArray sources { "None", "Mod Wheel", "Pitch Bend", "MPE Y", "Expression",
                                          "Custom CC", "Fretboard Drag", "Aftertouch", "MPE Z" };

        // muting-rhythm.md 3 (8)
        add (boolParam   (ParamIDs::muteArmed,         "Mute Armed", false));
        add (choiceParam (ParamIDs::muteMasterMode,    "Mute Master Mode",
                          { "Off", "Open", "Palm Mute Light", "Palm Mute Heavy", "Palm Mute Extreme",
                            "Ghost", "Chuka", "Fret Mute" }, 0));
        add (floatParam  (ParamIDs::mutePalmPosition,  "Palm Position", 5.0f, 100.0f, 35.0f, 1.0f, "mm"));
        add (floatParam  (ParamIDs::mutePalmPressure,  "Palm Pressure", 0.0f, 1.0f, 0.5f));
        add (choiceParam (ParamIDs::muteFrettingStyle, "Fretting-Hand Mute", { "Rock Spread", "Classical Fingertip" }, 0));
        add (choiceParam (ParamIDs::muteChukaSource,   "Chuka Source", { "Pattern Only", "Soft Strums" }, 1));
        add (floatParam  (ParamIDs::muteHumanise,      "Mute Humanise", 0.0f, 1.0f, 0.0f));
        add (floatParam  (ParamIDs::muteGhostVelocity, "Ghost Note Level", 0.0f, 1.0f, 0.4f));

        // two-hand-tapping.md 3 (10)
        add (boolParam   (ParamIDs::tapArmed,          "Tap Armed", false));
        add (choiceParam (ParamIDs::tapSource,         "Tap Trigger", { "MIDI Channel", "Keyswitch", "Fretboard" }, 0));
        add (intParam    (ParamIDs::tapChannel,        "Tap Channel", 1, 16, 2));
        add (floatParam  (ParamIDs::tapStrengthCurve,  "Tap Strength Curve", -1.0f, 1.0f, 0.0f));
        add (boolParam   (ParamIDs::tapAutoPullOff,    "Auto Pull-Off", true));
        add (intParam    (ParamIDs::tapHammerThreshold, "Hammer-On Threshold", 1, 127, 40));
        add (floatParam  (ParamIDs::tapFlick,          "Tap Release Flick", 0.0f, 1.0f, 0.5f));
        add (floatParam  (ParamIDs::tapDuration,       "Tap Duration", 10.0f, 2000.0f, 200.0f, 0.2f, "ms"));
        add (floatParam  (ParamIDs::tapMaxConcurrent,  "Max Taps Per String", 1.0f, 4.0f, 2.0f));
        add (boolParam   (ParamIDs::tapFretSnap,       "Tap Fret Snap", true));

        // microtonal-bends.md 2 (26)
        const juce::StringArray curves { "Linear", "Exponential", "Drawn" };
        add (boolParam   (ParamIDs::bendArmed,         "Bend Armed", false));
        add (choiceParam (ParamIDs::bendGlobalSource,  "Global Bend Source", { "Pitch Bend", "Expression", "Custom CC" }, 0));
        add (intParam    (ParamIDs::bendGlobalCc,      "Global Bend CC", 0, 127, 20));
        add (floatParam  (ParamIDs::bendGlobalRange,   "Global Bend Range", 0.0f, 2400.0f, 200.0f, 0.2f, "ct"));
        add (choiceParam (ParamIDs::bendStringSource,  "Per-String Bend Source", { "None", "MPE Pitch Bend", "MPE Y", "Custom CC" }, 2));
        add (intParam    (ParamIDs::bendStringCc,      "Per-String Bend CC", 0, 127, 21));

        for (int n = 1; n <= 6; ++n)
            add (floatParam (ParamIDs::bendStringRange (n), "Bend Range String " + juce::String (n),
                             0.0f, 1200.0f, 200.0f, 0.25f, "ct"));

        add (choiceParam (ParamIDs::bendVibratoSource, "Vibrato Source", { "Off", "LFO", "Aftertouch", "MPE Z" }, 1));
        add (floatParam  (ParamIDs::bendVibratoRate,   "Bend Vibrato Rate", 3.0f, 10.0f, 6.0f, 1.0f, "Hz"));
        add (floatParam  (ParamIDs::bendVibratoDepth,  "Bend Vibrato Depth", 5.0f, 50.0f, 20.0f, 1.0f, "ct"));
        add (floatParam  (ParamIDs::bendVibratoOnset,  "Vibrato Onset Delay", 0.0f, 1000.0f, 200.0f, 0.3f, "ms"));
        add (choiceParam (ParamIDs::bendQuantise,      "Bend Quantise",
                          { "None", "Quarter-Tone", "Semitone", "24-EDO", "22-EDO", "31-EDO", "53-EDO", "Custom Scale" }, 0));
        add (floatParam  (ParamIDs::bendSnap,          "Bend Snap Strength", 0.0f, 1.0f, 1.0f));
        add (floatParam  (ParamIDs::bendPreBendAmount, "Pre-Bend Amount", -1200.0f, 1200.0f, -200.0f, 1.0f, "ct"));
        add (choiceParam (ParamIDs::bendPreBendTrigger, "Pre-Bend Trigger", { "Keyswitch", "CC" }, 0));
        add (intParam    (ParamIDs::bendPreBendCc,     "Pre-Bend CC", 0, 127, 22));
        add (floatParam  (ParamIDs::bendPreBendRelease, "Pre-Bend Release", 10.0f, 2000.0f, 300.0f, 0.25f, "ms"));
        add (choiceParam (ParamIDs::bendCurve,         "Bend Curve", curves, 0));
        add (choiceParam (ParamIDs::bendReleaseCurve,  "Release Curve", curves, 0));

        // slide-technique-controls.md 1 (22)
        add (choiceParam (ParamIDs::slidePosSource,    "Slide Position Source",
                          { "None", "Mod Wheel", "Pitch Bend", "MPE Y", "Expression", "Custom CC", "Fretboard Drag" }, 0));
        add (intParam    (ParamIDs::slidePosCc,        "Slide Position CC", 0, 127, 16));
        add (choiceParam (ParamIDs::slidePosMode,      "Slide Position Mode", { "Absolute", "Relative" }, 0));
        add (floatParam  (ParamIDs::slidePosRange,     "Slide Relative Range", 1.0f, 24.0f, 12.0f, 1.0f, "frets"));
        add (choiceParam (ParamIDs::slideSlantSource,  "Slide Slant Source", sources, 0));
        add (intParam    (ParamIDs::slideSlantCc,      "Slide Slant CC", 0, 127, 17));
        add (choiceParam (ParamIDs::slidePressureSource, "Slide Pressure Source", sources, 0));
        add (intParam    (ParamIDs::slidePressureCc,   "Slide Pressure CC", 0, 127, 18));
        add (choiceParam (ParamIDs::slideContact,      "Slide Contact Strings", { "All Strings", "Bass 3", "Treble 3" }, 0));
        add (floatParam  (ParamIDs::slideSpeedLimit,   "Slide Speed Limit", 100.0f, 9600.0f, 4800.0f, 0.5f, "ct/s"));
        add (boolParam   (ParamIDs::slideAutoVibrato,  "Slide Auto-Vibrato", false));
        add (floatParam  (ParamIDs::slideAutoVibDepth, "Auto-Vibrato Depth", 0.0f, 50.0f, 10.0f, 1.0f, "ct"));
        add (floatParam  (ParamIDs::slideAutoVibRate,  "Auto-Vibrato Rate", 1.0f, 10.0f, 5.0f, 1.0f, "Hz"));
        add (choiceParam (ParamIDs::slideGestureTrigger, "Slide Gesture Trigger", { "Keyswitch", "CC" }, 0));
        add (intParam    (ParamIDs::slideGestureCc,    "Slide Gesture CC", 0, 127, 23));
        add (floatParam  (ParamIDs::slideGestureFrom,  "Slide Gesture From", 0.0f, 24.0f, 0.0f, 1.0f, "fret"));
        add (floatParam  (ParamIDs::slideGestureTo,    "Slide Gesture To", 0.0f, 24.0f, 12.0f, 1.0f, "fret"));
        add (floatParam  (ParamIDs::slideGestureTime,  "Slide Gesture Time", 10.0f, 5000.0f, 500.0f, 0.2f, "ms"));
        add (choiceParam (ParamIDs::slideGestureCurve, "Slide Gesture Curve", { "Linear", "Ease In", "Ease Out", "Ease In-Out" }, 3));
        add (floatParam  (ParamIDs::slideGestureSlantStart, "Gesture Slant Start", -30.0f, 30.0f, 0.0f, 1.0f, "deg"));
        add (floatParam  (ParamIDs::slideGestureSlantEnd, "Gesture Slant End", -30.0f, 30.0f, 0.0f, 1.0f, "deg"));
        add (floatParam  (ParamIDs::slideGesturePressure, "Gesture Pressure", 0.0f, 1.0f, 0.7f));
    }
    // ==== END TECHNIQUES params ====
    // ==== BEGIN FEAT-SAT params ====
    add (floatParam  (ParamIDs::fxSaturation, "Saturation", 0.0f, 100.0f, 0.0f, 1.0f, "%"));
    // ==== END FEAT-SAT params ====

    // ==== BEGIN REF-PEDALBOARD params ====
    add (boolParam (ParamIDs::refBoardEnabled, "Reference Board Enabled", false));
    add (floatParam (ParamIDs::refBoardMix, "Reference Board Mix", 0.f, 1.f, 1.f));
    add (floatParam (ParamIDs::refBoardTempoBpm, "Reference Board Tempo", 20.f, 300.f, 120.f, 1.f, "BPM"));
    for (int slot = 0; slot < reference::kMaxSlots; ++slot)
    {
        const auto name = "Reference Slot " + juce::String (slot + 1) + " ";
        add (boolParam (ParamIDs::refSlot (slot, "enabled"), name + "Enabled", true));
        for (int lane = 0; lane < reference::kMaxLaneParams; ++lane)
            add (std::make_unique<ReferenceLaneParameter> (ParamIDs::refSlot (slot, "p" + juce::String (lane + 1).paddedLeft ('0', 2)), name + "Parameter " + juce::String (lane + 1)));
        add (floatParam (ParamIDs::refSlot (slot, "in_db"), name + "Input", -12.f, 12.f, 0.f, 1.f, "dB"));
        add (floatParam (ParamIDs::refSlot (slot, "out_db"), name + "Output", -12.f, 12.f, 0.f, 1.f, "dB"));
        add (std::make_unique<juce::AudioParameterInt> (pid (ParamIDs::refSlot (slot, "pos")), name + "Position", 0, 15, slot));
    }
    // ==== END REF-PEDALBOARD params ====
    // ==== BEGIN REF-PEDALBOARD-EXTENDED params ====
    // E57: append after every original lane; existing host indices stay fixed.
    for (const auto& p : reference::extendedHostParameters)
    {
        const auto name = "Reference Board " + juce::String (p.name);
        if (p.choices) add (choiceParam (p.id, name, juce::StringArray::fromTokens (p.choices, "|", ""), (int) p.defaultValue));
        else if (p.minimum == 0 && p.maximum == 1 && p.interval == 1) add (boolParam (p.id, name, p.defaultValue >= .5f));
        else if (p.interval == 1) add (std::make_unique<juce::AudioParameterInt> (pid (p.id), name, (int) p.minimum, (int) p.maximum, (int) p.defaultValue));
        else add (floatParam (p.id, name, p.minimum, p.maximum, p.defaultValue));
    }
    // ==== END REF-PEDALBOARD-EXTENDED params ====
    return layout;
}

// Host metadata is computed only on the message thread and published by value.
bool updateReferenceLaneNames (APVTS& state, const std::vector<reference::PedalInstance>& instances)
{
    bool changed = false;
    for (int slot = 0; slot < reference::kMaxSlots; ++slot)
    {
        const reference::PedalInstance* instance = nullptr;
        for (const auto& p : instances) if (p.slot == slot) { instance = &p; break; }
        const auto* desc = instance ? reference::PedalRegistry::find (instance->modelId.c_str()) : nullptr;
        const auto* lanes = desc ? &reference::PedalRegistry::laneMap (desc->modelId) : nullptr;
        for (int lane = 0; lane < reference::kMaxLaneParams; ++lane)
        {
            auto* parameter = dynamic_cast<ReferenceLaneParameter*> (state.getParameter (ParamIDs::refSlot (slot, "p" + juce::String (lane + 1).paddedLeft ('0', 2))));
            if (! parameter) continue;
            const auto name = lanes && lane < lanes->numLanes ? "Slot " + juce::String (slot + 1) + " " + desc->displayName + " " + desc->params[lanes->laneToParam[lane]].label : juce::String ("-");
            changed |= parameter->publishName (name);
        }
    }
    return changed;
}

//==============================================================================
ParameterBridge::ParameterBridge (APVTS& state, LuthierEngine& e)
    : apvts (state), engine (e)
{
}

ParameterBridge::~ParameterBridge()
{
    cancelPendingUpdate();

    for (auto* p : watched)
        p->removeListener (this);
}

void ParameterBridge::parameterValueChanged (int parameterIndex, float)
{
    const auto serial = ++writeSerial;

    // Internal guitar defaults disable stamping: they must not become host
    // overrides in either the timed policy or an explicit transaction.
    if (juce::isPositiveAndBelow (parameterIndex, numLastWrite) && stampingWrites.load (std::memory_order_relaxed))
    {
        lastWrite[(size_t) parameterIndex].store (juce::jmax ((juce::uint32) 1, juce::Time::getMillisecondCounter()),
                                                  std::memory_order_relaxed);
        lastHostWriteSerial[(size_t) parameterIndex].store (serial, std::memory_order_relaxed);
    }

    // A type the player picked in the UI arrives inside a gesture (the
    // attachments wrap every edit in one); a host, a session, a preset or a
    // snapshot writes without one.
    const bool byPlayer = juce::isPositiveAndBelow (parameterIndex, numLastWrite)
                            && inGesture[(size_t) parameterIndex].load (std::memory_order_relaxed);

    if (parameterIndex == guitarTypeIndex)
        guitarTypeByPlayer.store (byPlayer, std::memory_order_relaxed);

    if (! juce::isPositiveAndBelow (parameterIndex, (int) slotOfParameter.size()))
        return;

    const int code = slotOfParameter[(size_t) parameterIndex];

    if (code < 0)
        return;

    const int which = code % 16;
    const int chain = (code / 16) / EffectsChain::kNumSlots, slot = (code / 16) % EffectsChain::kNumSlots;

    if (which == 15)
    {
        typeWritten[(size_t) chain][(size_t) slot].store (serial, std::memory_order_relaxed);
        typeByPlayer[(size_t) chain][(size_t) slot].store (byPlayer, std::memory_order_relaxed);
    }
    else
        paramsWritten[(size_t) chain][(size_t) slot].store (serial, std::memory_order_relaxed);
}

void ParameterBridge::parameterGestureChanged (int parameterIndex, bool starting)
{
    if (juce::isPositiveAndBelow (parameterIndex, numLastWrite))
        inGesture[(size_t) parameterIndex].store (starting, std::memory_order_relaxed);
}

ParameterBridge::ScopedHostWriteTransaction::ScopedHostWriteTransaction (ParameterBridge& b) noexcept
    : bridge (b)
{
    if (bridge.hostWriteTransactionDepth++ == 0)
        bridge.hostWriteTransactionEpoch = bridge.writeSerial.load (std::memory_order_relaxed);
}

ParameterBridge::ScopedHostWriteTransaction::~ScopedHostWriteTransaction() noexcept
{
    --bridge.hostWriteTransactionDepth;
}

bool ParameterBridge::writtenSinceGuitarType (const juce::String& id) const noexcept
{
    const int index = parameterIndex (id);

    if (! juce::isPositiveAndBelow (index, numLastWrite) || ! juce::isPositiveAndBelow (guitarTypeIndex, numLastWrite))
        return false;

    // A player gesture is a deliberate instrument switch, even when a preset
    // restore is still inside a host-write transaction. Earlier preset writes
    // belong to the previous instrument and must never override the new one's
    // parts or string count. Serial order is stable across slow preset loads.
    if (guitarTypeByPlayer.load (std::memory_order_relaxed))
    {
        const auto writtenSerial = lastHostWriteSerial[(size_t) index].load (std::memory_order_relaxed);
        const auto guitarSerial = lastHostWriteSerial[(size_t) guitarTypeIndex].load (std::memory_order_relaxed);
        return guitarSerial != 0 && (juce::int32) (writtenSerial - guitarSerial) > 0;
    }

    if (hostWriteTransactionDepth > 0)
    {
        const auto written = lastHostWriteSerial[(size_t) index].load (std::memory_order_relaxed);
        return (juce::int32) (written - hostWriteTransactionEpoch) > 0;
    }

    /*  A host session restore may write related parameters just before the
        guitar type; in that case retain writes made within the same 250 ms
        batch. Writes older than that belong to the previous instrument. */
    constexpr juce::uint32 togetherMs = 250;
    const auto written = lastWrite[(size_t) index].load (std::memory_order_relaxed);
    const auto type = lastWrite[(size_t) guitarTypeIndex].load (std::memory_order_relaxed);

    if (written == 0 || type == 0)
        return false;

    return (int) (written - type) > - (int) togetherMs;
}

void ParameterBridge::cachePointers()
{
    pointers.clear();
    indices.clear();

    const auto& parameters = apvts.processor.getParameters();

    for (int i = 0; i < parameters.size(); ++i)
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (parameters[i]))
        {
            if (auto* ptr = apvts.getRawParameterValue (withId->paramID))
            {
                pointers.set (withId->paramID, ptr);

                // The matrix addresses destinations by parameter index, so the
                // audio thread never has to hash a string to apply modulation.
                indices.set (withId->paramID, i);
            }
        }
    }

    numAuditionValues = parameters.size();
    auditionValues = std::make_unique<std::atomic<float>[]> ((size_t) numAuditionValues);
    clearAuditionValues();

    // The audio thread's lookup table (see FastEntry).
    {
        size_t size = 1;
        while (size < (size_t) parameters.size() * 4)
            size <<= 1;

        fastTable.assign (size, FastEntry {});
        fastMask = size - 1;

        for (int i = 0; i < parameters.size(); ++i)
        {
            auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (parameters[i]);

            if (withId == nullptr)
                continue;

            const std::string id = withId->paramID.toStdString();
            const auto h = hashId (id.c_str());
            size_t slotIndex = (size_t) h & fastMask;

            while (fastTable[slotIndex].index >= 0)
                slotIndex = (slotIndex + 1) & fastMask;

            auto& e = fastTable[slotIndex];
            e.hash = h;
            e.id = id;
            e.index = i;
            e.pointer = apvts.getRawParameterValue (withId->paramID);
        }

        for (int chain = 0; chain < 2; ++chain)
            for (int slot = 0; slot < EffectsChain::kNumSlots; ++slot)
            {
                slotBypassIds[(size_t) chain][(size_t) slot] = ParamIDs::slotBypass (chain == 1, slot).toStdString();
                slotMixIds[(size_t) chain][(size_t) slot] = ParamIDs::slotMix (chain == 1, slot).toStdString();
                slotTypeIds[(size_t) chain][(size_t) slot] = ParamIDs::slotType (chain == 1, slot).toStdString();

                for (int p = 0; p < Pedal::kMaxParams; ++p)
                    slotParamIds[(size_t) chain][(size_t) slot][(size_t) p] = ParamIDs::slotParam (chain == 1, slot, p).toStdString();
            }

        for (int slot = 0; slot < PickupEngine::kMaxPickups; ++slot)
        {
            pickupTypeIds[(size_t) slot] = ParamIDs::pickupType (slot).toStdString();
            pickupMagnetIds[(size_t) slot] = ParamIDs::pickupMagnet (slot).toStdString();
            pickupVolumeIds[(size_t) slot] = ParamIDs::pickupVolume (slot).toStdString();
        }

        for (int n = 1; n <= ParamIDs::kNumNutDepths; ++n)
            nutDepthIds[(size_t) n] = ParamIDs::setupNutDepth (n).toStdString();
    }

    // The pedal slots' write order (see parameterValueChanged).
    for (auto* p : watched)
        p->removeListener (this);

    watched.clear();
    slotOfParameter.assign ((size_t) parameters.size(), -1);

    static_assert (Pedal::kMaxParams < 15, "the slot code keeps 15 for the type");

    // Every parameter reports its writes, for writtenSinceGuitarType().
    numLastWrite = parameters.size();
    lastWrite.reset (new std::atomic<juce::uint32>[(size_t) numLastWrite]);
    lastHostWriteSerial.reset (new std::atomic<juce::uint32>[(size_t) numLastWrite]);
    inGesture.reset (new std::atomic<bool>[(size_t) numLastWrite]);
    for (int i = 0; i < numLastWrite; ++i)
    {
        lastWrite[(size_t) i].store (0, std::memory_order_relaxed);
        lastHostWriteSerial[(size_t) i].store (0, std::memory_order_relaxed);
        inGesture[(size_t) i].store (false, std::memory_order_relaxed);
        parameters[i]->addListener (this);
        watched.add (parameters[i]);
    }
    guitarTypeIndex = parameterIndex (ParamIDs::guitarType);


    auto watch = [this, &parameters] (const juce::String& id, int code)
    {
        const int index = parameterIndex (id);

        if (juce::isPositiveAndBelow (index, parameters.size()))
        {
            slotOfParameter[(size_t) index] = code;
        }
    };

    for (int chain = 0; chain < 2; ++chain)
    {
        for (int slot = 0; slot < EffectsChain::kNumSlots; ++slot)
        {
            const int base = (chain * EffectsChain::kNumSlots + slot) * 16;
            watch (ParamIDs::slotType (chain == 1, slot), base + 15);

            for (int p = 0; p < Pedal::kMaxParams; ++p)
                watch (ParamIDs::slotParam (chain == 1, slot, p), base + p);
        }
    }
}

juce::uint64 ParameterBridge::hashId (const char* id) noexcept
{
    // FNV-1a.
    juce::uint64 h = 1469598103934665603ull;

    for (auto* c = id; c != nullptr && *c != 0; ++c)
        h = (h ^ (juce::uint8) *c) * 1099511628211ull;

    return h;
}

const ParameterBridge::FastEntry* ParameterBridge::find (const char* id) const noexcept
{
    if (id == nullptr || fastTable.empty())
        return nullptr;

    const auto h = hashId (id);

    for (size_t i = (size_t) h & fastMask, probes = 0; probes <= fastMask; i = (i + 1) & fastMask, ++probes)
    {
        const auto& e = fastTable[i];

        if (e.pointer == nullptr && e.index < 0)
            return nullptr;

        if (e.hash == h && e.id == id)
            return &e;
    }

    return nullptr;
}

int ParameterBridge::parameterIndex (const char* id) const noexcept
{
    if (auto* e = find (id))
        return e->index;

    return -1;
}

float ParameterBridge::baseValue (const char* id) const noexcept
{
    if (auto* ptr = raw (id))
        return ptr->load (std::memory_order_relaxed);

    return 0.0f;
}

std::atomic<float>* ParameterBridge::raw (const char* id) const noexcept
{
    if (auto* e = find (id))
        return e->pointer;

    return nullptr;
}

float ParameterBridge::withAudition (int index, float base) const noexcept
{
    if (! auditioning.load (std::memory_order_relaxed) || ! juce::isPositiveAndBelow (index, numAuditionValues))
        return base;

    const float v = auditionValues[(size_t) index].load (std::memory_order_relaxed);
    return std::isnan (v) ? base : v;
}

void ParameterBridge::setAuditionValue (const juce::String& id, float plain) noexcept
{
    const int index = parameterIndex (id);

    if (! juce::isPositiveAndBelow (index, numAuditionValues))
        return;

    auditionValues[(size_t) index].store (plain, std::memory_order_relaxed);
    auditioning.store (true, std::memory_order_relaxed);
}

void ParameterBridge::clearAuditionValues() noexcept
{
    auditioning.store (false, std::memory_order_relaxed);

    for (int i = 0; i < numAuditionValues; ++i)
        auditionValues[(size_t) i].store (std::numeric_limits<float>::quiet_NaN(), std::memory_order_relaxed);
}

float ParameterBridge::value (const char* id) const noexcept
{
    const auto* e = find (id);
    const float base = (e != nullptr && e->pointer != nullptr)
                         ? withAudition (e->index, e->pointer->load (std::memory_order_relaxed)) : 0.0f;

    if (modMatrix == nullptr || ! modMatrix->isActive())
        return base;

    return modMatrix->apply (e != nullptr ? e->index : -1, base);
}

int ParameterBridge::parameterIndex (const juce::String& id) const noexcept
{
    return indices.contains (id) ? indices[id] : -1;
}

float ParameterBridge::baseValue (const juce::String& id) const noexcept
{
    if (auto* ptr = raw (id))
        return ptr->load (std::memory_order_relaxed);

    return 0.0f;
}

std::atomic<float>* ParameterBridge::raw (const juce::String& id) const noexcept
{
    return pointers.contains (id) ? pointers[id] : nullptr;
}

float ParameterBridge::value (const juce::String& id) const noexcept
{
    const int index = parameterIndex (id);
    const float base = withAudition (index, baseValue (id));

    // The common case is a preset with no modulation at all, and it costs one
    // relaxed atomic read to find that out.
    if (modMatrix == nullptr || ! modMatrix->isActive())
        return base;

    return modMatrix->apply (index, base);
}

// ==== BEGIN FEAT-JAM params ====
JamSettings ParameterBridge::readJam() const noexcept
{
    // jam-mode 10. Read through value(), so modulation and automation apply.
    JamSettings j;
    j.enabled        = value (ParamIDs::jamEnabled) > 0.5f;
    j.play           = value (ParamIDs::jamPlay) > 0.5f;
    j.fillNow        = value (ParamIDs::jamFillNow) > 0.5f;
    j.style          = juce::roundToInt (value (ParamIDs::jamStyle));
    j.variation      = juce::roundToInt (value (ParamIDs::jamVariation));
    j.intensity      = juce::roundToInt (value (ParamIDs::jamIntensity));
    j.fillEvery      = juce::roundToInt (value (ParamIDs::jamFillEvery));
    j.follow         = juce::roundToInt (value (ParamIDs::jamFollow));
    j.predict        = value (ParamIDs::jamPredict) > 0.5f;
    j.chordSource    = juce::roundToInt (value (ParamIDs::jamChordSource));
    j.startMode      = juce::roundToInt (value (ParamIDs::jamStartMode));
    j.countInBars    = juce::roundToInt (value (ParamIDs::jamCountInBars));
    j.stopOnSilence  = value (ParamIDs::jamStopOnSilence) > 0.5f;
    j.silenceBars    = juce::roundToInt (value (ParamIDs::jamSilenceBars));
    j.ending         = value (ParamIDs::jamEnding) > 0.5f;
    j.dynamicsFollow = value (ParamIDs::jamDynamicsFollow) > 0.5f;
    j.swing          = value (ParamIDs::jamSwing);
    j.humanise       = value (ParamIDs::jamHumanise);
    j.kit            = juce::roundToInt (value (ParamIDs::jamKit));
    j.kitAuto        = value (ParamIDs::jamKitAuto) > 0.5f;
    j.kitTuning      = value (ParamIDs::jamKitTuning);
    j.kitDamping     = value (ParamIDs::jamKitDamping);
    j.kitRoom        = value (ParamIDs::jamKitRoom);
    j.kitWidth       = value (ParamIDs::jamKitWidth);
    j.perspective    = juce::roundToInt (value (ParamIDs::jamKitPerspective));
    j.bassVoice      = juce::roundToInt (value (ParamIDs::jamBassVoice));
    j.bassTone       = value (ParamIDs::jamBassTone);
    j.volumeDb       = value (ParamIDs::jamVolume);
    j.balance        = value (ParamIDs::jamBalance);
    j.drumsPan       = value (ParamIDs::jamDrumsPan);
    j.bassPan        = value (ParamIDs::jamBassPan);
    j.drumsMute      = value (ParamIDs::jamDrumsMute) > 0.5f;
    j.bassMute       = value (ParamIDs::jamBassMute) > 0.5f;
    j.output         = juce::roundToInt (value (ParamIDs::jamOutput));

    // jam-mode 15: a Free build plays the nearest Free choice and keeps the stored value.
    if constexpr (JamEdition::kIsFree)
    {
        j.style = JamEdition::nearestFree (JamEdition::Item::style, j.style);
        j.kit = JamEdition::nearestFree (JamEdition::Item::kit, j.kit);
        j.bassVoice = JamEdition::nearestFree (JamEdition::Item::bassVoice, j.bassVoice);
        j.output = JamEdition::nearestFree (JamEdition::Item::output, j.output);
        j.kitTuning = 0.0;
        j.kitDamping = 40.0;
    }

    return j;
}
// ==== END FEAT-JAM params ====

//==============================================================================
namespace
{
    /** The same few cents off on every load. */
    constexpr juce::uint64 kRealismDetuneSeed = 0x9E3779B9ull;
}

void ParameterBridge::applyToEngine() noexcept
{
    // ---- macros ---------------------------------------------------------------
    // Each macro drives several underlying parameters at once. They multiply the
    // detailed controls rather than replacing them, so Advanced mode edits survive
    // a macro move.
    const double macroAttack = value (ParamIDs::macroAttack);
    const double macroBody = value (ParamIDs::macroBody);
    const double macroDrive = value (ParamIDs::macroDrive);
    const double macroTone = value (ParamIDs::macroTone);
    const double macroSpace = value (ParamIDs::macroSpace);
    const double macroHumanize = value (ParamIDs::macroHumanize);

    // ---- instrument -----------------------------------------------------------
    engine.setAttackBrightness (macroAttack);
    engine.setPluckPosition (value (ParamIDs::pluckPosition));
    engine.setPickThickness (value (ParamIDs::pickThickness));

    // pick-noise.md 2: these two were declared and shown and never read.
    engine.setPickMaterialAndFingers ((Excitation::Material) juce::jlimit (
                                          0, (int) Excitation::Material::NumMaterials - 1,
                                          (int) value (ParamIDs::pickMaterial)),
                                      value (ParamIDs::useFingers) > 0.5f);

    {
        PickSettings pick;
        pick.thicknessMm  = Parameters::pickThicknessMm (value (ParamIDs::pickThickness));
        pick.angleDegrees = Parameters::pickAngleDegrees (value (ParamIDs::pickAngle));
        pick.tipRadiusMm  = value (ParamIDs::pickTipRadius);
        pick.bevel        = value (ParamIDs::pickBevel);
        pick.wear         = value (ParamIDs::pickWear);
        pick.clickAmount  = value (ParamIDs::pickClickAmount);
        pick.chirpAmount  = value (ParamIDs::pickChirpAmount);
        pick.scrapeAmount = value (ParamIDs::pickScrapeAmount);
        engine.setPickNoise (pick);

        SqueakSettings squeak;
        squeak.amount         = value (ParamIDs::squeakAmount);
        squeak.probability    = value (ParamIDs::squeakProbability);
        squeak.moisture       = value (ParamIDs::squeakMoisture);
        squeak.pressure       = value (ParamIDs::squeakPressure);
        squeak.minTravelFrets = value (ParamIDs::squeakMinTravel);
        engine.setSqueak (squeak);
    }

    // ---- string scraping (string-scraping.md 2) ------------------------------------
    {
        ScrapeSettings scrape;
        scrape.armed           = value (ParamIDs::scrapeArmed) > 0.5f;
        scrape.trigger         = (ScrapeTriggerSource) juce::jlimit (0, (int) ScrapeTriggerSource::numSources - 1,
                                                                      (int) value (ParamIDs::scrapeTrigger));
        scrape.direction       = (ScrapeDirection) juce::jlimit (0, (int) ScrapeDirection::numDirections - 1,
                                                                  (int) value (ParamIDs::scrapeDirection));
        scrape.sweepSource     = (ScrapeSweepSource) juce::jlimit (0, (int) ScrapeSweepSource::numSources - 1,
                                                                    (int) value (ParamIDs::scrapeSweepSource));
        scrape.triggerCc       = juce::roundToInt (value (ParamIDs::scrapeTriggerCc));
        scrape.sweepCc         = juce::roundToInt (value (ParamIDs::scrapeSweepCc));
        scrape.startPositionMm = value (ParamIDs::scrapeStartMm);
        scrape.endPositionMm   = value (ParamIDs::scrapeEndMm);
        scrape.durationMs      = value (ParamIDs::scrapeDuration);
        scrape.pressure        = value (ParamIDs::scrapePressure);
        scrape.tool            = (ScrapeTool) juce::jlimit (0, (int) ScrapeTool::numTools - 1,
                                                             (int) value (ParamIDs::scrapeTool));
        scrape.angleDegrees    = value (ParamIDs::scrapeAngle);
        scrape.stringMask      = juce::roundToInt (value (ParamIDs::scrapeStringMask));
        scrape.retriggerMs     = value (ParamIDs::scrapeRetrigger);

        // Coverage C-29: pick_scrape_amount is the scrape's level; 1 at its 0.25 default.
        scrape.level           = value (ParamIDs::pickScrapeAmount) / 0.25f;
        engine.setScrapeSettings (scrape);
    }
    engine.setPickAngle (value (ParamIDs::pickAngle));
    engine.setNailVsFlesh (value (ParamIDs::nailVsFlesh));
    // fret_action is superseded by the setup geometry below (fret-buzz.md);
    // it stays declared because host automation is indexed against the list.

    {
        SetupGeometry setup;
        setup.actionTreble  = value (ParamIDs::setupActionTreble);
        setup.actionBass    = value (ParamIDs::setupActionBass);
        setup.relief        = value (ParamIDs::setupRelief);
        setup.fretHeight    = value (ParamIDs::setupFretHeight);
        setup.buzzThreshold = value (ParamIDs::setupBuzzThreshold);
        setup.sitarMode     = value (ParamIDs::setupSitarMode) > 0.5f;

        for (int s = 0; s < SetupGeometry::kMaxStrings; ++s)
            setup.nutDepth[(size_t) s] = value (nutDepthIds[(size_t) (s % ParamIDs::kNumNutDepths + 1)].c_str());

        engine.setSetupGeometry (setup);
    }

    {
        // CC 75 picks the bar up too, so it is on when the technique says so.
        auto& tech = engine.getTechniqueEngine();
        tech.setSlideGuitarMode (value (ParamIDs::slideGuitar) > 0.5f);

        SlideSettings slide;
        slide.enabled          = tech.isSlideGuitarMode();
        slide.mode             = (SlideMode) juce::jlimit (0, (int) SlideMode::numModes - 1,
                                                           (int) value (ParamIDs::slideMode));
        slide.pressure         = value (ParamIDs::slidePressure);
        slide.slantDegrees     = value (ParamIDs::slideSlant);
        slide.dampingBehind    = value (ParamIDs::slideDampingBehind);
        slide.noiseAmount      = value (ParamIDs::slideNoiseAmount);
        slide.clankAmount      = value (ParamIDs::slideClankAmount);
        slide.intonationAssist = value (ParamIDs::slideIntonationAssist);
        engine.setSlideSettings (slide);
    }
    engine.setFretBuzzAmount (value (ParamIDs::fretBuzz));

    engine.setNoiseAmounts (value (ParamIDs::slideNoise),
                            value (ParamIDs::fretNoise),
                            value (ParamIDs::releaseNoise),
                            value (ParamIDs::bodyKnock),
                            value (ParamIDs::pickNoise));

    engine.setAmpBuzzAmount (value (ParamIDs::ampBuzz));
    engine.getCouplingMatrix().setAmount (value (ParamIDs::couplingAmount));

    // ---- body ------------------------------------------------------------------
    engine.setBodyAmount (juce::jlimit (0.0, 1.0, value (ParamIDs::bodyAmount) * (0.4 + macroBody * 1.2)));
    engine.getBodyEngine().setAirResonanceGainDb (value (ParamIDs::bodyAirGain));

    // ---- pickups ----------------------------------------------------------------
    auto& pickups = engine.getPickupEngine();
    pickups.setSelector ((PickupSelector) (int) value (ParamIDs::pickupSelector));
    pickups.setBlend (value (ParamIDs::pickupBlend));

    pickups.setPiezoMicBlend (value (ParamIDs::piezoMicBlend));

    const bool coilTap = value (ParamIDs::coilTap) > 0.5f;

    for (int slot = 0; slot < PickupEngine::kMaxPickups; ++slot)
    {
        pickups.setPickupVolume (slot, value (pickupVolumeIds[(size_t) slot].c_str()));
        pickups.setCoilTapped (slot, coilTap);
    }

    // ---- set by the structural pass too, but no reason to run one ------------------
    if (structuralInitialised)
    {
        auto moved = [] (float& last, float now) noexcept
        {
            const bool m = last != now;
            last = now;
            return m;
        };

        auto& tuning = engine.getTuningEngine();

        if (moved (lastConcertA, value (ParamIDs::concertA)))
            tuning.setConcertA (lastConcertA);

        if (moved (lastIntonation, value (ParamIDs::intonationErr)))
            for (int s = 0; s < engine.getNumStrings(); ++s)
                tuning.setIntonationSlope (s, lastIntonation);

        if (moved (lastRealismDetune, value (ParamIDs::realismDetune)))
            tuning.randomiseRealismDetune (lastRealismDetune, kRealismDetuneSeed);

        if (const bool drift = value (ParamIDs::tuningDrift) > 0.5f; drift != tuning.isDriftEnabled())
            tuning.setDriftEnabled (drift);

        if (const bool fretless = value (ParamIDs::fretless) > 0.5f; fretless != engine.isFretless())
            engine.setFretless (fretless);

        if (moved (lastSpeakerAge, value (ParamIDs::cabSpeakerAge)))
        {
            auto& cab = engine.getCabinetEngine();
            auto a = cab.getConfigA(), b = cab.getConfigB();
            a.speakerAge = b.speakerAge = lastSpeakerAge;
            cab.setConfigA (a);
            cab.setConfigB (b);
        }
    }

    // ---- performance -------------------------------------------------------------
    auto& interp = engine.getMidiInterpreter();
    // Glue: pushed on change only, so a controller profile's MPE / bend range
    // (ControllerStage::applyPending) is not overwritten every block.
    {
        const float mpe = value (ParamIDs::mpeEnabled);
        const float bend = value (ParamIDs::bendRange);

        if (mpe != lastMpeEnabled)
        {
            interp.setMpeEnabled (mpe > 0.5f);
            lastMpeEnabled = mpe;
        }

        if (bend != lastBendRange)
        {
            interp.setPitchBendRange (bend);
            lastBendRange = bend;
        }
    }
    // Strum speed and direction, humanise, vibrato rate and slide guitar are pushed
    // every block; the interpreter keeps CC 75-79 until the parameter moves (SharedSetting).
    // strum-dynamics 1.1 source 4: live chords cross at the plugin-global
    // velocity, which strum_speed (ms per string) used to set.
    interp.setStrumSpeedMs (1000.0 / juce::jmax (1.0, (double) value (ParamIDs::strumCrossingSps)));
    interp.setStrumDirection ((StrumDirection) (int) value (ParamIDs::strumDir));
    interp.setChordWindowMs (value (ParamIDs::chordWindow));

    MidiInterpreter::Humanisation hum;
    hum.timingJitterMs = value (ParamIDs::humTiming);
    hum.velocityVariation = value (ParamIDs::humVelocity);
    hum.microDetuneCents = value (ParamIDs::humDetune);
    hum.attackVariation = value (ParamIDs::humAttack);
    hum.stringNoiseProbability = value (ParamIDs::humNoise);
    hum.strumSpeedVariation = value (ParamIDs::humStrum);
    hum.amount = macroHumanize;
    interp.setHumanisation (hum);

    // SPEC-SWEEP (RE-5): one humanise source - the macro scales the rhythm
    // engine's (kit) feel too, 1 at the macro's default of 0.4.
    engine.getRhythmEngine().setHumaniseScale (interp.getHumanisation().amount / 0.4);   // CC 79 included

    // ---- strum (strum-dynamics.md 7) --------------------------------------------
    {
        auto& rhythm = engine.getRhythmEngine();

        StrumSettings strum;
        strum.crossingSps     = value (ParamIDs::strumCrossingSps);
        strum.acceleration    = value (ParamIDs::strumAcceleration);
        strum.upVelocityRatio = value (ParamIDs::strumUpVelocityRatio);
        strum.tilt            = value (ParamIDs::strumTilt);
        strum.missProbability = value (ParamIDs::strumMissProbability);
        strum.strikerDown     = (Striker) juce::jlimit (0, (int) Striker::numStrikers - 1, (int) value (ParamIDs::strumStrikerDown));
        strum.strikerUp       = (Striker) juce::jlimit (0, (int) Striker::numStrikers - 1, (int) value (ParamIDs::strumStrikerUp));
        strum.chuckAmount     = value (ParamIDs::chuckAmount);
        strum.chuckDamping    = value (ParamIDs::chuckDamping);

        // strum_evenness is the rhythm engine's own; live play follows it too.
        strum.evenness = rhythm.getStrumEvenness();

        rhythm.setStrumSettings (strum);
        interp.setStrumSettings (strum);
    }

    // ---- slap (bass-techniques.md 2-5, string-slap-technique.md 1) ---------------
    {
        SlapSettings slap;
        slap.armed                  = value (ParamIDs::slapArmed) > 0.5f;
        slap.type                   = (SlapType) juce::jlimit (0, (int) SlapType::numTypes - 1, (int) value (ParamIDs::slapType));
        slap.trigger                = (TriggerSource) juce::jlimit (0, (int) TriggerSource::numSources - 1,
                                                                    (int) value (ParamIDs::slapTrigger));
        slap.velocityZone           = juce::roundToInt (value (ParamIDs::slapVelocityZone));
        slap.triggerCc              = juce::roundToInt (value (ParamIDs::slapTriggerCc));
        slap.ghostCc                = juce::roundToInt (value (ParamIDs::slapGhostCc));
        slap.slapStrength           = value (ParamIDs::slapStrength);
        slap.slapPositionMm         = value (ParamIDs::slapPositionMm);
        slap.thumbHardness          = value (ParamIDs::slapThumbHardness);
        slap.fretContact            = value (ParamIDs::slapFretContact);
        slap.popStrength            = value (ParamIDs::popStrength);
        slap.popPositionMm          = value (ParamIDs::popPositionMm);
        slap.doubleThump            = value (ParamIDs::doubleThumpEnabled) > 0.5f;
        slap.upRatio                = value (ParamIDs::doubleThumpUpRatio);
        slap.ghostLevel             = value (ParamIDs::ghostLevel);
        slap.ghostDamping           = value (ParamIDs::ghostDamping);
        slap.ghostAuto              = value (ParamIDs::ghostAuto) > 0.5f;
        slap.ghostVelocityThreshold = juce::roundToInt (value (ParamIDs::ghostVelocityThreshold));
        slap.force                  = value (ParamIDs::slapForce);
        slap.palmPositionMm         = value (ParamIDs::slapPalmPositionMm);
        slap.stringMask             = juce::roundToInt (value (ParamIDs::slapStringMask));
        slap.ghostMode              = value (ParamIDs::slapGhostMode) > 0.5f;
        slap.reboundGapMs           = value (ParamIDs::slapReboundGap);
        slap.snapBack               = value (ParamIDs::slapSnapBack);
        slap.bodyPart               = (BodyPart) juce::jlimit (0, (int) BodyPart::numParts - 1, (int) value (ParamIDs::slapBodyPart));
        engine.setSlapSettings (slap);
    }

    // ==== BEGIN REALISM-A params ====
    {
        // string-aging.md 5
        StringAging::Inputs in;
        in.hours = value (ParamIDs::stringAgeHours);
        in.corrosivity = value (ParamIDs::stringCorrosivity);
        in.detail = value (ParamIDs::stringAgeDetail);
        in.coating = (StringCoating) juce::jlimit (0, (int) StringCoating::numCoatings - 1,
                                                   juce::roundToInt (value (ParamIDs::stringCoating)));
        in.accrual = (AgeAccrual) juce::jlimit (0, (int) AgeAccrual::numRates - 1,
                                                juce::roundToInt (value (ParamIDs::stringAgeAccrual)));
        engine.getStringAging().setInputs (in);

        // environment.md 5
        EnvironmentModel::Inputs env;
        env.temperatureC = value (ParamIDs::envTemperatureC);
        env.tunedAtC = value (ParamIDs::envTunedAtC);
        env.humidityPct = value (ParamIDs::envHumidityPct);
        env.profile = (EnvProfile) juce::jlimit (0, (int) EnvProfile::numProfiles - 1,
                                                 juce::roundToInt (value (ParamIDs::envProfile)));
        env.clock = (EnvClock) juce::jlimit (0, (int) EnvClock::numClocks - 1,
                                             juce::roundToInt (value (ParamIDs::envClock)));
        engine.getEnvironment().setInputs (env);

        // body-coupling.md 4
        engine.getBodyCoupling().setAmount (value (ParamIDs::bodyCouplingAmount));
        engine.getBodyCoupling().setModeCount (4 * (1 + juce::jlimit (0, 3, juce::roundToInt (value (ParamIDs::bodyCouplingModes)))));
        engine.setBodyModeScales (value (ParamIDs::bodyModeFreqScale), value (ParamIDs::bodyModeQScale),
                                  value (ParamIDs::bodyModeMassScale));
    }
    // ==== END REALISM-A params ====

    auto& tech = engine.getTechniqueEngine();
    tech.setLegatoWindowMs (value (ParamIDs::legatoWindow));

    engine.setVibratoRate (value (ParamIDs::vibratoRate));
    engine.setVibratoDepthCents (value (ParamIDs::vibratoDepth));
    // vibrato_shape's choices are vibratoShapeNames() in Lfo::Shape order
    // (Sine, Triangle, Square, Saw, Random, Finger); it was never pushed before.
    engine.setVibratoShape ((Lfo::Shape) juce::jlimit (0, (int) Lfo::Shape::FingerVibrato,
                                                       juce::roundToInt (value (ParamIDs::vibratoShape))));
    {
        EBowSettings ebow;
        ebow.enabled = value (ParamIDs::ebowEnable) > 0.5f;
        ebow.stringMask = juce::roundToInt (value (ParamIDs::ebowStringMask));
        ebow.intensity = value (ParamIDs::ebowIntensity) * 0.01;
        ebow.harmonic = 1 + juce::roundToInt (value (ParamIDs::ebowHarmonic));
        engine.setEBow (ebow);
    }

    // ---- freeze (ambiguity-resolutions 2.1) ------------------------------------
    auto& freeze = engine.getFreezeOverlay();

    // Capture length is read before the enable, so a rising edge this block
    // captures the window length the user actually has dialled in.
    freeze.setCaptureMs (value (ParamIDs::freezeCaptureMs));
    freeze.setLevelDb   (value (ParamIDs::freezeLevel));
    freeze.setAttackMs  (value (ParamIDs::freezeAttackMs));
    freeze.setReleaseMs (value (ParamIDs::freezeReleaseMs));
    freeze.setLowpassHz (value (ParamIDs::freezeLpCutoff));
    freeze.setHighpassHz (value (ParamIDs::freezeHpCutoff));
    freeze.setEnabled   (value (ParamIDs::freezeEnable) > 0.5f);

    // ---- whammy ---------------------------------------------------------------
    auto& wham = engine.getWhammyEngine();
    wham.setRange (value (ParamIDs::whammyDown), value (ParamIDs::whammyUp));
    wham.setSpringAmount (value (ParamIDs::whammySprings));
    engine.setWhammyKnob (value (ParamIDs::whammyPos));

    const int transposeLock = juce::roundToInt (value (ParamIDs::transposeLock));
    wham.setTransposeLock (transposeLock);
    wham.setTransposeLockEnabled (transposeLock != 0);

    // ---- guitar circuit (volume-knob-interaction.md) ------------------------------
    {
        CircuitComponents circuit;

        circuit.volume = value (ParamIDs::guitarVolume);

        // The Tone macro turns the guitar's own tone control as well as the amp.
        circuit.tone = juce::jlimit (0.0, 1.0, value (ParamIDs::guitarTone) * (0.45 + macroTone * 1.1));

        circuit.volumePot = value (ParamIDs::circuitVolumePot);
        circuit.tonePot   = value (ParamIDs::circuitTonePot);
        circuit.toneCap   = value (ParamIDs::circuitToneCap) * 1.0e-9;
        circuit.taper     = (PotTaper) (int) value (ParamIDs::circuitPotTaper);

        // The values as marked: getLiveCircuitComponents ages the pot and the
        // cap (character-wear.md 5), once and by the character amount.

        circuit.bleed            = (TrebleBleed) (int) value (ParamIDs::circuitTrebleBleed);
        circuit.bleedResistance  = value (ParamIDs::circuitBleedR);
        circuit.bleedCapacitance = value (ParamIDs::circuitBleedC) * 1.0e-9;
        circuit.bleedSeries      = (int) value (ParamIDs::circuitBleedMode) == 1;

        circuit.active = value (ParamIDs::circuitActive) > 0.5f;

        circuit.cableOn           = value (ParamIDs::cableOn) > 0.5f;
        circuit.cableLength       = value (ParamIDs::cableLength);
        circuit.cableQuality      = (CableQuality) (int) value (ParamIDs::cableQuality);
        circuit.ampInputImpedance = value (ParamIDs::ampInputImpedance);

        engine.setCircuitControls (circuit);
    }

    // ---- amp -------------------------------------------------------------------
    auto& ampEngine = engine.getAmpEngine();

    // Drive macro pushes the amp gain on top of its own control.
    // The Drive macro pushes on top of the knob. It stays inside the stock
    // travel unless the knob itself is already past it (advanced ranges).
    {
        const double knob = value (ParamIDs::ampGain);
        ampEngine.setGain (juce::jlimit (0.0, juce::jmax (1.0, knob), knob + macroDrive * 0.55));
    }
    ampEngine.setBass (value (ParamIDs::ampBass));
    ampEngine.setMid (value (ParamIDs::ampMid));

    // Tone macro tilts treble against bass, the way a single tone knob should.
    {
        const double knob = value (ParamIDs::ampTreble);
        ampEngine.setTreble (juce::jlimit (juce::jmin (0.0, knob), juce::jmax (1.0, knob),
                                           knob + (macroTone - 0.5) * 0.5));
    }
    ampEngine.setPresence (value (ParamIDs::ampPresence));
    ampEngine.setMaster (value (ParamIDs::ampMaster));
    ampEngine.setBrightSwitch (value (ParamIDs::ampBright) > 0.5f);
    ampEngine.setMidBoost (value (ParamIDs::ampMidBoost) > 0.5f);
    ampEngine.setStandby (value (ParamIDs::ampStandby) > 0.5f);

    // ---- cabinet ----------------------------------------------------------------
    auto& cab = engine.getCabinetEngine();
    cab.setEnabled (value (ParamIDs::cabOn) > 0.5f);
    cab.setDualMicEnabled (value (ParamIDs::dualMic) > 0.5f);
    cab.setMicBlend (value (ParamIDs::micBlend));
    cab.setStereoWidth (value (ParamIDs::micWidth));
    cab.setPhaseAlignMm (value (ParamIDs::micPhaseAlign));

    // ---- room --------------------------------------------------------------------
    auto& roomEngine = engine.getRoomEngine();
    roomEngine.setEnabled (value (ParamIDs::roomOn) > 0.5f);

    // Space macro drives the room blend and the post-chain reverb sends together.
    roomEngine.setRoomBlend (juce::jlimit (0.0, 1.0, value (ParamIDs::roomBlend) + macroSpace * 0.45));
    roomEngine.setDecayScale (value (ParamIDs::roomDecay));
    roomEngine.setWidth (value (ParamIDs::roomWidth));

    // ---- master ------------------------------------------------------------------
    // SPEC-SWEEP (PT-21): CC 11 (master level) scales the master gain; its
    // square is the usual expression-pedal taper, and 0 bottoms out at -60 dB.
    {
        const double level = engine.getMidiInterpreter().getMasterLevel();
        const double levelDb = level >= 1.0 ? 0.0 : juce::Decibels::gainToDecibels (level * level, -60.0);
        engine.getMasterBus().setGainDb (value (ParamIDs::masterGain) + levelDb);
    }
    engine.setInputGainDb (value (ParamIDs::inputGain));
    engine.setOutputMix (value (ParamIDs::outputMix));
    engine.setStereoWidth (value (ParamIDs::stereoWidth));

    // The character macro is the character-wear amount (character-wear.md 0.3),
    // so the CHARACTER tab's amount and Easy's macro are one control.
    engine.getCharacterEngine().setAmount (value (ParamIDs::macroCharacter));
    engine.getMasterBus().setLimiterEnabled (value (ParamIDs::limiterOn) > 0.5f);

    // ---- feedback and doubler ------------------------------------------------------
    {
        FeedbackSettings fb;
        fb.amount = value (ParamIDs::feedbackAmount) * 0.01;
        fb.distanceMetres = value (ParamIDs::feedbackDistance);
        fb.angleDegrees = value (ParamIDs::feedbackAngle);
        fb.focus = value (ParamIDs::feedbackFocus) * 0.01;
        fb.octaveBias = juce::roundToInt (value (ParamIDs::feedbackOctaveBias));
        engine.setFeedback (fb);
    }
    // doubler_on / doubler_amount: kept for saved automation. The doubler is the
    // post-amp Doubler pedal now (ambiguity-resolutions 3); see PresetManager.

    // ---- the hidden effect ---------------------------------------------------------
    auto& wolf = engine.getSecretEffect();
    wolf.setEnabled (value (ParamIDs::secretOn) > 0.5f);
    wolf.setRate (value (ParamIDs::secretRate));
    wolf.setDepth (value (ParamIDs::secretDepth));
    wolf.setFeedback (value (ParamIDs::secretFeedback));
    wolf.setMix (value (ParamIDs::secretMix));

    // ---- pedal parameters -----------------------------------------------------------
    for (int chain = 0; chain < 2; ++chain)
    {
        const bool post = (chain == 1);
        auto& fx = post ? engine.getPostEffects() : engine.getPreEffects();

        for (int slot = 0; slot < EffectsChain::kNumSlots; ++slot)
        {
            // Under the chain's swap lock: the message thread may be replacing
            // this slot's pedal right now.
            std::array<float, Pedal::kMaxParams> params {};

            for (int p = 0; p < Pedal::kMaxParams; ++p)
                params[(size_t) p] = value (slotParamIds[(size_t) chain][(size_t) slot][(size_t) p].c_str());

            fx.applySlotState (slot, value (slotBypassIds[(size_t) chain][(size_t) slot].c_str()) > 0.5f,
                               value (slotMixIds[(size_t) chain][(size_t) slot].c_str()), params.data(), Pedal::kMaxParams);
        }
    }

    // ==== BEGIN MODEL-GAPS params ====
    {
        BassFingerstyleSettings fingers;
        fingers.alternationVariation = value (ParamIDs::fingerAlternationVariation);
        fingers.restStroke = value (ParamIDs::restStroke) > 0.5f;
        engine.setBassFingerstyle (fingers);
        engine.setAuxDiPreCircuit (value (ParamIDs::aux1PreCircuit) > 0.5f);
    }
    // ==== END MODEL-GAPS params ====
    // ==== BEGIN REALISM-C params ====
    // noise-floor.md 4.5: the settings once per block; the region drives the
    // pickups' hum and the noise floor together.
    {
        NoiseFloorSettings nf;
        nf.mainsHz        = (int) value (ParamIDs::noiseMainsHz) == 1 ? 50.0 : 60.0;
        nf.angleDegrees   = value (ParamIDs::noisePlayerAngle);
        nf.distanceMetres = value (ParamIDs::noisePlayerDistance);
        nf.fluorescent    = value (ParamIDs::noiseFluorescent);
        nf.passiveHiss    = value (ParamIDs::noisePassiveHiss);
        nf.cableMovement  = value (ParamIDs::noiseCableMovement);
        nf.radio          = value (ParamIDs::noiseRadio);
        nf.groundLoop     = value (ParamIDs::noiseGroundLoop);
        nf.ampHiss        = value (ParamIDs::noiseAmpHiss);
        nf.microphonics   = value (ParamIDs::noiseMicrophonics);
        nf.toAux8         = value (ParamIDs::noiseFloorToAux8) > 0.5f;
        engine.setNoiseFloorSettings (nf);
        engine.getNoiseFloor().setHumForMeter (value (ParamIDs::ampBuzz));
        engine.getPickupEngine().setMainsFrequency (nf.mainsHz);
    }

    // sustain-and-decay.md 7: the shape, set at block rate.
    {
        StringEngine::SustainShape shape;
        shape.attackTransient   = value (ParamIDs::sustainAttackTransient);
        shape.attackTimeSeconds = value (ParamIDs::sustainAttackTime) * 0.001;
        shape.fastShare         = value (ParamIDs::sustainFastShare);
        shape.fastRatio         = value (ParamIDs::sustainFastRatio);
        shape.tensionMod        = value (ParamIDs::sustainTensionMod);
        shape.releaseSeconds    = value (ParamIDs::sustainReleaseTime) * 0.001;
        shape.releaseSagMm      = value (ParamIDs::sustainReleaseSag);
        shape.releaseRing       = value (ParamIDs::sustainReleaseRing);

        // 4: +25 c in stock, +50 c in advanced. A value past its stock end is
        // only reachable with the strings family unlocked.
        shape.advanced = shape.tensionMod > 1.5 || shape.attackTransient > 1.0 || shape.fastShare > 0.9;
        engine.setSustainShape (shape);
    }

    // tuning-stability.md 4.
    {
        StabilitySettings st;
        st.amount      = value (ParamIDs::stabilityAmount);
        st.settling    = value (ParamIDs::stabilitySettling);
        st.nutBinding  = value (ParamIDs::stabilityNutBinding);
        st.backlash    = value (ParamIDs::stabilityBacklash);
        st.saddleCreep = value (ParamIDs::stabilitySaddleCreep);
        st.bendMemory  = value (ParamIDs::stabilityBendMemory);
        st.capoBias    = value (ParamIDs::stabilityCapoBias);
        st.autoRetune  = (AutoRetune) juce::jlimit (0, (int) AutoRetune::numModes - 1,
                                                    (int) value (ParamIDs::stabilityAutoRetune));
        engine.getStabilityModel().setSettings (st);
    }
    // ==== END REALISM-C params ====

    // ==== BEGIN FEAT-ASSIST params ====
    // auto-articulation.md 4.2 / 11: the four parameters, with Free's
    // effective values (a Pro style plays as its nearest Free one, the rules
    // are all on). The stored values are never rewritten (editions.md 5.1).
    engine.setAutoArticulation (Parameters::effectiveAssistSettings (
        value (ParamIDs::aaEnabled) > 0.5f, (int) value (ParamIDs::aaStyle),
        value (ParamIDs::aaAmount), (int) value (ParamIDs::aaRules), Editions::current()));
    // ==== END FEAT-ASSIST params ====
    // ==== BEGIN FEAT-MIC params ====
    // mic-placement.md 5: placement is continuous and block-rate, through
    // value() so the mod matrix applies. It never reloads an IR.
    {
        const auto placement = [this] (const char* x, const char* y, const char* d, const char* a,
                                       const char* speaker, const char* rear) noexcept
        {
            // A float parameter holds 0.35 as 0.34999999: quantised far below
            // anything audible, the anchor lands exactly on the anchor, and the
            // stage is bit-transparent there (mic-placement.md 0.2).
            const auto q = [] (double v, double step) noexcept { return std::round (v / step) * step; };

            MicPlacement p;
            p.x = q (value (x), 1.0e-5);
            p.y = q (value (y), 1.0e-5);
            p.distCm = q (value (d), 1.0e-4);
            p.angleDeg = q (value (a), 1.0e-4);
            p.speaker = juce::jlimit (1, 8, (int) std::lround (value (speaker)));
            p.rear = value (rear) > 0.5f;
            return p;
        };

        const auto p1 = placement (ParamIDs::micX, ParamIDs::micY, ParamIDs::micDist, ParamIDs::micAngle,
                                   ParamIDs::micSpeaker, ParamIDs::micRear);
        const auto p2 = placement (ParamIDs::micX2, ParamIDs::micY2, ParamIDs::micDist2, ParamIDs::micAngle2,
                                   ParamIDs::micSpeaker2, ParamIDs::micRear2);

        const auto tof = value (ParamIDs::micTofMode) > 0.5f ? TofMode::Physical : TofMode::Aligned;
        const bool levelMatch = value (ParamIDs::micLevelMatch) > 0.5f;
        const bool roomOn = value (ParamIDs::roomOn) > 0.5f;
        const auto material = (RoomMaterial) juce::jlimit (0, (int) RoomMaterial::NumMaterials - 1,
                                                           (int) value (ParamIDs::roomMaterial));

        cab.setMicPlacement (0, p1);
        cab.setMicPlacement (1, p2);
        cab.setTimeOfFlightMode (tof);
        cab.setLevelMatch (levelMatch);
        cab.setRoomMaterialForFloor (material, roomOn);

        auto& ac = engine.getAcousticMicModel();
        ac.setPlacement (0, { value (ParamIDs::acMicAlong), value (ParamIDs::acMicAcross),
                              value (ParamIDs::acMicDist), value (ParamIDs::acMicAngle) });
        ac.setPlacement (1, { value (ParamIDs::acMicAlong2), value (ParamIDs::acMicAcross2),
                              value (ParamIDs::acMicDist2), value (ParamIDs::acMicAngle2) });
        ac.setMicType (0, (MicType) juce::jlimit (0, (int) MicType::NumMics - 1, (int) value (ParamIDs::micType)));
        ac.setMicType (1, (MicType) juce::jlimit (0, (int) MicType::NumMics - 1, (int) value (ParamIDs::micType2)));
        ac.setSecondMicOn (value (ParamIDs::acMic2On) > 0.5f);
        ac.setBlend (value (ParamIDs::acMicBlend));
        ac.setTimeOfFlightMode (tof);
        ac.setLevelMatch (levelMatch);
        ac.setFloorReflectivity (MicPlacementModel::floorRhoFor ((int) material, roomOn));

        const double mix = juce::jlimit (0.0, 1.0, (double) value (ParamIDs::acMicMix));
        engine.setAcousticMicMix (mix);

        // The room hears what the close mics hear: their blend-weighted distance.
        double closeM = MicPlacementModel::kAnchorDistCm * 0.01;

        if (engine.getGuitarSpec().category == GuitarCategory::Acoustic)
        {
            closeM += mix * (ac.getWeightedDistanceM() - closeM);
        }
        else if (value (ParamIDs::cabOn) > 0.5f)
        {
            const double blend = value (ParamIDs::dualMic) > 0.5f ? (double) value (ParamIDs::micBlend) : 0.0;
            closeM = 0.01 * ((1.0 - blend) * p1.distCm + blend * p2.distCm);
        }

        roomEngine.setCloseMicDistance (closeM);
    }
    // ==== END FEAT-MIC params ====
    // ==== BEGIN TECHNIQUES params ====
    {
        auto choice = [this] (const char* id, int count) { return juce::jlimit (0, count - 1, juce::roundToInt (value (id))); };
        auto integer = [this] (const char* id) { return juce::roundToInt (value (id)); };

        // muting-rhythm.md 3
        MuteSettings mute;
        mute.armed          = value (ParamIDs::muteArmed) > 0.5f;
        mute.masterMode     = choice (ParamIDs::muteMasterMode, (int) MuteType::numTypes + 1) - 1;   // 0 is Off
        mute.palmPositionMm = value (ParamIDs::mutePalmPosition);
        mute.palmPressure   = value (ParamIDs::mutePalmPressure);
        mute.frettingStyle  = (FrettingMuteStyle) choice (ParamIDs::muteFrettingStyle, (int) FrettingMuteStyle::numStyles);
        mute.chukaSource    = (ChukaSource) choice (ParamIDs::muteChukaSource, (int) ChukaSource::numSources);
        mute.humanise       = value (ParamIDs::muteHumanise);
        mute.ghostVelocity  = value (ParamIDs::muteGhostVelocity);
        engine.setMuteSettings (mute);
        engine.getTechniqueLayer().mute.setChuckDamping (value (ParamIDs::chuckDamping));

        // two-hand-tapping.md 3
        TapSettings tap;
        tap.armed             = value (ParamIDs::tapArmed) > 0.5f;
        tap.source            = (TapSource) choice (ParamIDs::tapSource, (int) TapSource::numSources);
        tap.channel           = integer (ParamIDs::tapChannel);
        tap.strengthCurve     = value (ParamIDs::tapStrengthCurve);
        tap.autoPullOff       = value (ParamIDs::tapAutoPullOff) > 0.5f;
        tap.hammerOnThreshold = integer (ParamIDs::tapHammerThreshold);
        tap.lateralFlick      = value (ParamIDs::tapFlick);
        tap.defaultDurationMs = value (ParamIDs::tapDuration);
        tap.maxConcurrent     = integer (ParamIDs::tapMaxConcurrent);
        tap.fretSnap          = value (ParamIDs::tapFretSnap) > 0.5f;
        engine.setTapSettings (tap);

        // 5: armed, left-hand legato within 150 ms under the threshold is a
        // hammer-on or pull-off. Disarmed, the legato rules are as they were.
        auto& legato = engine.getTechniqueEngine();
        legato.setLegatoVelocityThreshold (tap.armed ? tap.hammerOnThreshold / 127.0 : 0.63);

        legato.setHammerOnWindowMs (tap.armed ? TapSettings::kHammerOnWindowMs : 0.0);

        // microtonal-bends.md 2
        BendSettings bend;
        bend.armed = value (ParamIDs::bendArmed) > 0.5f;

        static const ControlSource globalSources[] = { ControlSource::pitchBend, ControlSource::expression, ControlSource::customCc };
        bend.globalSource     = globalSources[choice (ParamIDs::bendGlobalSource, 3)];
        bend.globalCc         = integer (ParamIDs::bendGlobalCc);
        bend.globalRangeCents = value (ParamIDs::bendGlobalRange);
        bend.stringSource     = (StringBendSource) choice (ParamIDs::bendStringSource, (int) StringBendSource::numSources);
        bend.stringCcBase     = integer (ParamIDs::bendStringCc);

        static const juce::String rangeIds[6] = { ParamIDs::bendStringRange (1), ParamIDs::bendStringRange (2),
                                                  ParamIDs::bendStringRange (3), ParamIDs::bendStringRange (4),
                                                  ParamIDs::bendStringRange (5), ParamIDs::bendStringRange (6) };

        for (int n = 0; n < kMaxStrings; ++n)
            bend.stringRangeCents[(size_t) n] = value (rangeIds[juce::jlimit (0, 5, n)]);

        bend.vibratoSource     = (VibratoSource) choice (ParamIDs::bendVibratoSource, (int) VibratoSource::numSources);
        bend.vibratoRateHz     = value (ParamIDs::bendVibratoRate);
        bend.vibratoDepthCents = value (ParamIDs::bendVibratoDepth);
        bend.vibratoOnsetMs    = value (ParamIDs::bendVibratoOnset);
        bend.quantise          = (BendQuantise) choice (ParamIDs::bendQuantise, (int) BendQuantise::numModes);
        bend.snap              = value (ParamIDs::bendSnap);
        bend.preBendCents      = value (ParamIDs::bendPreBendAmount);
        bend.preBendOnCc       = choice (ParamIDs::bendPreBendTrigger, 2) == 1;
        bend.preBendCc         = integer (ParamIDs::bendPreBendCc);
        bend.preBendReleaseMs  = value (ParamIDs::bendPreBendRelease);
        bend.bendCurve         = (BendCurve) choice (ParamIDs::bendCurve, (int) BendCurve::numCurves);
        bend.releaseCurve      = (BendCurve) choice (ParamIDs::bendReleaseCurve, (int) BendCurve::numCurves);
        engine.setBendSettings (bend);

        // slide-technique-controls.md 1
        SlideControlSettings sc;
        sc.positionSource  = (ControlSource) choice (ParamIDs::slidePosSource, 7);
        sc.positionCc      = integer (ParamIDs::slidePosCc);
        sc.relative        = choice (ParamIDs::slidePosMode, 2) == 1;
        sc.relativeRangeFrets = value (ParamIDs::slidePosRange);
        sc.slantSource     = (ControlSource) choice (ParamIDs::slideSlantSource, (int) ControlSource::numSources);
        sc.slantCc         = integer (ParamIDs::slideSlantCc);
        sc.pressureSource  = (ControlSource) choice (ParamIDs::slidePressureSource, (int) ControlSource::numSources);
        sc.pressureCc      = integer (ParamIDs::slidePressureCc);
        sc.contactMask     = slideContactMaskFor (choice (ParamIDs::slideContact, 3), engine.getNumStrings());
        sc.speedLimitCentsPerSecond = value (ParamIDs::slideSpeedLimit);
        sc.autoVibrato     = value (ParamIDs::slideAutoVibrato) > 0.5f;
        sc.autoVibratoDepthCents = value (ParamIDs::slideAutoVibDepth);
        sc.autoVibratoRateHz = value (ParamIDs::slideAutoVibRate);
        sc.gestureOnCc     = choice (ParamIDs::slideGestureTrigger, 2) == 1;
        sc.gestureCc       = integer (ParamIDs::slideGestureCc);
        sc.gesture.fromFret = value (ParamIDs::slideGestureFrom);
        sc.gesture.toFret  = value (ParamIDs::slideGestureTo);
        sc.gesture.durationMs = value (ParamIDs::slideGestureTime);
        sc.gesture.curve   = (SlideCurve) choice (ParamIDs::slideGestureCurve, (int) SlideCurve::numCurves);
        sc.gesture.slantStartDegrees = value (ParamIDs::slideGestureSlantStart);
        sc.gesture.slantEndDegrees = value (ParamIDs::slideGestureSlantEnd);
        sc.gesture.pressure = value (ParamIDs::slideGesturePressure);
        engine.setSlideControls (sc);
    }
    // ==== END TECHNIQUES params ====
    // ==== BEGIN FEAT-SAT params ====
    // fx_saturation: the pre-amp effects' closing soft-clip stage (Saturation.h).
    engine.setSaturation (value (ParamIDs::fxSaturation) * 0.01f);
    // ==== END FEAT-SAT params ====

    // ---- structural change detection ---------------------------------------------
    const bool structural = readStructuralValues() || ! structuralInitialised;

    if (structural)
        structuralPending.store (true, std::memory_order_release);

    // ==== BEGIN REALISM-B params ====
    {
        // harmonic-realism.md 5.
        HarmonicTouchSettings touch;
        touch.pressure      = value (ParamIDs::harmonicTouchPressure);
        touch.fingerWidthMm = value (ParamIDs::harmonicFingerWidth);
        touch.touchSeconds  = value (ParamIDs::harmonicTouchTime) * 0.001;
        touch.briefSeconds  = value (ParamIDs::harmonicBriefTouch) * 0.001;
        touch.thumbOffsetMm = value (ParamIDs::pinchThumbOffsetMm);
        engine.setHarmonicTouch (touch);

        MidiInterpreter::HarmonicSettings mapping;
        mapping.artificialOffsetChoice = juce::roundToInt (value (ParamIDs::artificialHarmonicOffset));
        mapping.tappedOffsetChoice     = juce::roundToInt (value (ParamIDs::tappedHarmonicOffset));
        mapping.soundingPitch          = value (ParamIDs::harmonicNoteMapping) > 0.5f;

        for (int s = 0; s < kMaxStrings; ++s)
            mapping.inharmonicityB[s] = engine.getString (s).getPhysical().inharmonicityB;

        engine.getMidiInterpreter().setHarmonicSettings (mapping);

        // fingerstyle-attack.md 6.
        RightHandSettings hand;
        hand.fleshReleaseMs      = value (ParamIDs::fingerFleshReleaseMs);
        hand.nailReleaseMs       = value (ParamIDs::fingerNailReleaseMs);
        hand.thumbPositionOffset = value (ParamIDs::thumbPositionOffset);
        hand.restStrokeDamping   = value (ParamIDs::restStrokeDamping);
        hand.stroke = (RhStroke) juce::jlimit (0, (int) RhStroke::numStrokes - 1, juce::roundToInt (value (ParamIDs::rhStroke)));
        hand.style  = (RhStyle) juce::jlimit (0, (int) RhStyle::numStyles - 1, juce::roundToInt (value (ParamIDs::rhStyle)));

        for (int n = 1; n <= 6; ++n)
            hand.stringTool[(size_t) (n - 1)] = (RhTool) juce::jlimit (0, (int) RhTool::numTools - 1,
                                                                       juce::roundToInt (value (ParamIDs::rhStringTool (n))));

        hand.thumbPalmMute = value (ParamIDs::thumbPalmMute);
        hand.hybridSnap    = value (ParamIDs::hybridSnap);

        // Reused from bass-techniques.md 11 when that spec's parameters exist.
        if (raw (ParamIDs::fingerAlternationVariation) != nullptr)
            hand.alternationVariation = value (ParamIDs::fingerAlternationVariation);

        if (raw (ParamIDs::bassRestStroke) != nullptr)
            hand.bassRestStroke = value (ParamIDs::bassRestStroke) > 0.5f;

        engine.setRightHand (hand);

        // string-interaction.md 7.
        StringInteractionSettings interaction;
        interaction.airAmount          = value (ParamIDs::couplingAirAmount);
        interaction.palmSpreadMm       = value (ParamIDs::palmMuteSpread);
        interaction.adjacentMute       = value (ParamIDs::adjacentMuteAmount);
        interaction.releaseStaggerMs   = value (ParamIDs::releaseStaggerMs);
        interaction.releaseStaggerBias = value (ParamIDs::releaseStaggerBias);
        interaction.apertureScale      = value (ParamIDs::pickupApertureScale);
        interaction.mutedThumpLevel    = value (ParamIDs::mutedThumpLevel);

        // 3's fretting style: muting-rhythm.md's when it lands; until then a
        // classical right hand means classical, arched fingers.
        interaction.frettingStyle = hand.style == RhStyle::classical ? 0.1 : 1.0;
        engine.setStringInteraction (interaction);
    }
    // ==== END REALISM-B params ====

    // ==== BEGIN SPEC-SWEEP params ====
    // snapshot_morph (LP-16) is read by LuthierAudioProcessor::updateSnapshotMorph
    // on the message thread; the morph writes parameters, so it cannot run here.
    // ==== END SPEC-SWEEP params ====
}

bool ParameterBridge::readStructuralValues() noexcept
{
    auto changed = [] (int& cached, int current) noexcept
    {
        if (cached == current)
            return false;

        cached = current;
        return true;
    };

    bool structural = false;

    structural |= changed (lastGuitarType,     (int) value (ParamIDs::guitarType));
    structural |= changed (lastTuning,         (int) value (ParamIDs::tuningPreset));
    structural |= changed (lastStringMaterial, (int) value (ParamIDs::stringMaterial));
    structural |= changed (lastStringGauge,    (int) value (ParamIDs::stringGauge));
    // string-aging.md 1: string_age is inert after load (the loader maps it to
    // string_age_hours); it no longer rebuilds the strings. (REALISM-A)
    structural |= changed (lastBodyMode,       (int) value (ParamIDs::bodyMode));
    structural |= changed (lastBracing,        (int) value (ParamIDs::bodyBracing));
    structural |= changed (lastTopWood,        (int) value (ParamIDs::bodyTopWood));
    structural |= changed (lastBackWood,       (int) value (ParamIDs::bodyBackWood));
    structural |= changed (lastAmpModel,       (int) value (ParamIDs::ampModel));
    structural |= changed (lastCabType,        (int) value (ParamIDs::cabType));
    structural |= changed (lastSpeaker,        (int) value (ParamIDs::cabSpeaker));
    structural |= changed (lastMicType,        (int) value (ParamIDs::micType));
    // mic-placement.md 4: the legacy position and distance are no longer
    // structural. Only the Acoustic DI, which has no speaker to place a mic
    // on, still voices itself from them (FEAT-MIC decision).
    const bool legacyMicStructural = (lastCabType == (int) CabinetType::AcousticDI);
    structural |= changed (lastMicPos,         (int) value (ParamIDs::micPosition)) && legacyMicStructural;
    structural |= changed (lastMicDist,        (int) value (ParamIDs::micDistance)) && legacyMicStructural;
    structural |= changed (lastMicType2,       (int) value (ParamIDs::micType2));
    structural |= changed (lastMicPos2,        (int) value (ParamIDs::micPosition2)) && legacyMicStructural;
    structural |= changed (lastMicDist2,       (int) value (ParamIDs::micDistance2)) && legacyMicStructural;
    structural |= changed (lastRoomSize,       (int) value (ParamIDs::roomSize));
    structural |= changed (lastRoomMaterial,   (int) value (ParamIDs::roomMaterial));
    structural |= changed (lastBridgeType,     (int) value (ParamIDs::bridgeType));
    structural |= changed (lastPlayingMode,    (int) value (ParamIDs::playingMode));
    structural |= changed (lastTemperament,    (int) value (ParamIDs::temperament));
    structural |= changed (lastCapoFret,       (int) value (ParamIDs::capoFret));
    structural |= changed (lastOversample,     (int) value (ParamIDs::oversample));

    for (int slot = 0; slot < PickupEngine::kMaxPickups; ++slot)
    {
        structural |= changed (lastPickupType[slot],   (int) value (pickupTypeIds[(size_t) slot].c_str()));
        structural |= changed (lastPickupMagnet[slot], (int) value (pickupMagnetIds[(size_t) slot].c_str()));
    }

    for (int chain = 0; chain < 2; ++chain)
        for (int slot = 0; slot < EffectsChain::kNumSlots; ++slot)
            structural |= changed (lastSlotType[chain][slot],
                                   (int) value (slotTypeIds[(size_t) chain][(size_t) slot].c_str()));

    return structural;
}

//==============================================================================
void ParameterBridge::adoptPedalTypesFromParameters()
{
    for (int chain = 0; chain < 2; ++chain)
    {
        const bool post = (chain == 1);
        auto& fx = post ? engine.getPostEffects() : engine.getPreEffects();

        for (int slot = 0; slot < EffectsChain::kNumSlots; ++slot)
        {
            const int type = juce::jlimit (0, (int) PedalType::NumTypes - 1,
                                           (int) value (ParamIDs::slotType (post, slot)));

            // Recorded as seen, so the structural path does not treat it as a
            // fresh pick and write the defaults.
            lastSlotType[chain][slot] = type;

            // editions.md 5.1.2: a Pro pedal type is bypassed in Free (plays as None).
            const auto effective = (PedalType) edition::effectivePedalIndex (type);

            if (fx.getSlotType (slot) != effective)
            {
                fx.setSlotType (slot, effective);
                pushSlotParameters (post, slot);
            }
        }
    }
}

void ParameterBridge::pushSlotParameters (bool post, int slot)
{
    // A pedal built after this block's parameter pass would otherwise run at
    // its constructor defaults until the next one.
    auto& fx = post ? engine.getPostEffects() : engine.getPreEffects();

    if (auto* pedal = fx.getPedal (slot))
        for (int p = 0; p < juce::jmin (pedal->getNumParameters(), Pedal::kMaxParams); ++p)
            pedal->setParameterNormalised (p, value (ParamIDs::slotParam (post, slot, p)));
}

//==============================================================================
namespace
{
    /** Runs the fade hooks around the outermost structural pass only: a guitar
        load inside a preset load re-enters applyAllNow. Message thread. */
    struct StructuralFade
    {
        StructuralFade (int& depthIn, const std::function<void()>& before, const std::function<void()>& afterIn)
            : depth (depthIn), after (afterIn)
        {
            if (depth++ == 0 && before != nullptr)
                before();
        }

        ~StructuralFade()
        {
            if (--depth == 0 && after != nullptr)
                after();
        }

        int& depth;
        const std::function<void()>& after;
    };
}

void ParameterBridge::handleAsyncUpdate()
{
    const StructuralFade fade (structuralDepth, beforeStructuralChange, afterStructuralChange);
    const juce::ScopedLock sl (engineLock);
    const LuthierEngine::ScopedAudioExclusion excluded (engine);
    applyStructural();
    structureGeneration.fetch_add (1, std::memory_order_acq_rel);
    structuralPending.store (false);

    if (onStructureApplied != nullptr)
        onStructureApplied();
}

void ParameterBridge::applyAllNow()
{
    const StructuralFade fade (structuralDepth, beforeStructuralChange, afterStructuralChange);
    const juce::ScopedLock sl (engineLock);
    const LuthierEngine::ScopedAudioExclusion excluded (engine);
    structuralInitialised = false;

    // A preset, a reset or an undo: every knob is where it says, whatever CC 75-79 did.
    engine.getMidiInterpreter().releaseControllerSettings();
    engine.getTechniqueEngine().releaseControllerSettings();

    applyToEngine();
    cancelPendingUpdate();
    applyStructural();
    structureGeneration.fetch_add (1, std::memory_order_acq_rel);
    structuralPending.store (false);

    if (onStructureApplied != nullptr)
        onStructureApplied();
}

void ParameterBridge::applyOverGuitar()
{
    // A type picked but not loaded yet, or about to be written by a family
    // switch, is a load of its own, and its pass does all of this. Reading the
    // selections now would have it load the guitar just replaced.
    if (edition::effectiveGuitarIndex ((int) value (ParamIDs::guitarType)) != (int) engine.getGuitarType())
        return;

    // The parts have just put the guitar in its own tuning. Nobody retuned it.
    engine.getStabilityModel().beginStructuralApply();
    applyToEngine();
    applyStructural();
    structuralPending.store (false);
}

void ParameterBridge::readBodyDimensions (BodyConfig& cfg) const noexcept
{
    cfg.scaleWidth = value (ParamIDs::bodyWidth);
    cfg.scaleDepth = value (ParamIDs::bodyDepth);
    cfg.topThicknessMm = value (ParamIDs::bodyTopThick);
    cfg.soundHoleScale = value (ParamIDs::bodySoundhole);
    cfg.age = value (ParamIDs::bodyAge);
}

void ParameterBridge::followBodyControls()
{
    // A structural pass on its way reads them all itself.
    if (! structuralInitialised || structuralPending.load (std::memory_order_acquire))
        return;

    const auto now = engine.getBodyEngine().getStagedBodyConfig();
    auto wanted = now;
    readBodyDimensions (wanted);

    auto moved = [] (double a, double b) { return std::abs (a - b) > 1.0e-3; };

    if (moved (now.scaleWidth, wanted.scaleWidth) || moved (now.scaleDepth, wanted.scaleDepth)
        || moved (now.topThicknessMm, wanted.topThicknessMm) || moved (now.soundHoleScale, wanted.soundHoleScale)
        || moved (now.age, wanted.age))
        engine.restageBody (wanted);
}

void ParameterBridge::applyStructural()
{
    const bool firstTime = ! structuralInitialised;
    structuralInitialised = true;

    // Loading a guitar type resets a lot of downstream state, so it goes first and
    // the explicit parameters below then override whatever it set.
    // editions.md 5.1.3 / 7.5: Free plays the nearest Free guitar for a Pro
    // choice; the stored value stays (effectiveGuitarIndex is the identity in Pro).
    const int effectiveGuitar = edition::effectiveGuitarIndex (lastGuitarType);

    if (firstTime || effectiveGuitar != (int) engine.getGuitarType())
    {
        const auto type = (GuitarType) juce::jlimit (0, (int) GuitarType::NumTypes - 1, effectiveGuitar);

        // A new guitar's own tuning on the way to the player's is no retune.
        engine.getStabilityModel().beginStructuralApply();

        if (onLoadGuitarType == nullptr || ! onLoadGuitarType (type))
            engine.setGuitarType (type);

        // The guitar's parts are in the parameters now, and what was being tried
        // on the last one is not.
        readStructuralValues();
    }

    engine.setTuningPreset ((TuningPreset) juce::jlimit (0, (int) TuningPreset::NumPresets - 1, lastTuning));

    engine.getTuningEngine().setTemperament (
        (Temperament) juce::jlimit (0, (int) Temperament::NumTemperaments - 1, lastTemperament));
    lastConcertA = value (ParamIDs::concertA);
    engine.getTuningEngine().setConcertA (lastConcertA);

    /*  ambiguity-resolutions 4.5. The choice index is the fret, because entry 0
        is "Off" and entry n is "Fret n" - so no mapping table can drift out of
        step with the names. */
    engine.getTuningEngine().setCapoFret ((int) value (ParamIDs::capoFret));
    engine.getTuningEngine().setDriftEnabled (value (ParamIDs::tuningDrift) > 0.5f);

    lastIntonation = value (ParamIDs::intonationErr);

    for (int s = 0; s < engine.getNumStrings(); ++s)
        engine.getTuningEngine().setIntonationSlope (s, lastIntonation);

    lastRealismDetune = value (ParamIDs::realismDetune);
    engine.getTuningEngine().randomiseRealismDetune (lastRealismDetune, kRealismDetuneSeed);

    engine.setStringMaterial ((StringMaterial) juce::jlimit (0, (int) StringMaterial::NumMaterials - 1, lastStringMaterial));
    engine.setStringGauge ((StringGauge) juce::jlimit (0, (int) StringGauge::NumGauges - 1, lastStringGauge));
    engine.setFretless (value (ParamIDs::fretless) > 0.5f);

    // ---- body ------------------------------------------------------------------
    {
        auto cfg = engine.getBodyEngine().getBodyConfig();
        cfg.bracing = (Bracing) juce::jlimit (0, (int) Bracing::NumBracings - 1, lastBracing);
        cfg.topWood = (Wood) juce::jlimit (0, (int) Wood::NumWoods - 1, lastTopWood);
        cfg.backWood = (Wood) juce::jlimit (0, (int) Wood::NumWoods - 1, lastBackWood);
        cfg.sideWood = cfg.backWood;
        readBodyDimensions (cfg);
        engine.getBodyEngine().setBodyConfig (cfg);
        engine.rebuildBodyCoupling();   // body-coupling.md 3: one body, two views (REALISM-A)

        const int mode = juce::jlimit (0, 3, lastBodyMode);
        engine.getBodyEngine().setMode (mode == 0 ? BodyEngine::Mode::Convolution
                                      : mode == 1 ? BodyEngine::Mode::Modal
                                      : mode == 2 ? BodyEngine::Mode::Hybrid
                                                  : BodyEngine::Mode::Bypassed);

        if (mode == 0 || mode == 2)
            engine.reloadBodyIr();
    }

    // ---- pickups ----------------------------------------------------------------
    for (int slot = 0; slot < PickupEngine::kMaxPickups; ++slot)
    {
        const auto type = (PickupType) juce::jlimit (0, (int) PickupType::NumTypes - 1, lastPickupType[slot]);

        /*  A parts guitar's pickup - its L, R, C, placement, cover - stands
            unless the pickup type has been changed away from the part's;
            then the type's defaults stand in, at the part's placement
            (guitar-workshop.md 9: placement is the guitar's, not a parameter). */
        PickupSpec pspec;

        if (engine.isWorkshopGuitar() && slot < 3)
        {
            const auto& part = engine.getPartsPickup (slot);

            if (part.type == type)
            {
                pspec = part;
            }
            else
            {
                pspec = PickupSpec::makeDefault (type, part.position);
                pspec.heightMm = part.heightMm;
            }
        }
        else
        {
            pspec = PickupSpec::makeDefault (type, engine.getGuitarSpec().pickupPositions[juce::jmin (slot, 2)]);
        }

        pspec.magnet = (MagnetType) juce::jlimit (0, (int) MagnetType::NumMagnets - 1, lastPickupMagnet[slot]);
        pspec.coilTapped = value (ParamIDs::coilTap) > 0.5f;

        engine.getPickupEngine().setPickupSpec (slot, pspec);
    }

    // ---- hardware -----------------------------------------------------------------
    engine.getWhammyEngine().setBridgeType (
        (WhammyEngine::BridgeType) juce::jlimit (0, (int) WhammyEngine::BridgeType::NumTypes - 1, lastBridgeType));

    engine.getMidiInterpreter().setPlayingMode (
        (PlayingMode) juce::jlimit (0, (int) PlayingMode::NumModes - 1, lastPlayingMode));

    engine.getAmpEngine().setModel (
        (AmpModel) juce::jlimit (0, (int) AmpModel::NumModels - 1, edition::effectiveAmpIndex (lastAmpModel)));   // editions 5.1.3

    // ---- cabinet -------------------------------------------------------------------
    {
        CabinetConfig a;
        a.cabinet = (CabinetType) juce::jlimit (0, (int) CabinetType::NumCabinets - 1, lastCabType);
        a.speaker = (SpeakerType) juce::jlimit (0, (int) SpeakerType::NumSpeakers - 1, lastSpeaker);
        a.mic = (MicType) juce::jlimit (0, (int) MicType::NumMics - 1, lastMicType);
        a.position = (MicPosition) juce::jlimit (0, (int) MicPosition::NumPositions - 1, lastMicPos);
        a.distance = (MicDistance) juce::jlimit (0, (int) MicDistance::NumDistances - 1, lastMicDist);
        a.speakerAge = lastSpeakerAge = value (ParamIDs::cabSpeakerAge);
        engine.getCabinetEngine().setConfigA (a);

        CabinetConfig b = a;
        b.mic = (MicType) juce::jlimit (0, (int) MicType::NumMics - 1, lastMicType2);
        b.position = (MicPosition) juce::jlimit (0, (int) MicPosition::NumPositions - 1, lastMicPos2);
        b.distance = (MicDistance) juce::jlimit (0, (int) MicDistance::NumDistances - 1, lastMicDist2);
        engine.getCabinetEngine().setConfigB (b);

        engine.reloadCabinetIrs();
    }

    // ---- room ----------------------------------------------------------------------
    engine.getRoomEngine().setRoomSize ((RoomSize) juce::jlimit (0, (int) RoomSize::NumRoomSizes - 1, lastRoomSize));
    engine.getRoomEngine().setMaterial ((RoomMaterial) juce::jlimit (0, (int) RoomMaterial::NumMaterials - 1, lastRoomMaterial));

    // ---- oversampling ----------------------------------------------------------------
    {
        const int factors[4] = { 1, 2, 4, 8 };
        engine.setOversamplingFactor (factors[juce::jlimit (0, 3, lastOversample)]);
    }

    // ---- pedal types --------------------------------------------------------------------
    for (int chain = 0; chain < 2; ++chain)
    {
        const bool post = (chain == 1);
        auto& fx = post ? engine.getPostEffects() : engine.getPreEffects();

        for (int slot = 0; slot < EffectsChain::kNumSlots; ++slot)
        {
            const auto type = (PedalType) edition::effectivePedalIndex (   // editions 5.1.2
                juce::jlimit (0, (int) PedalType::NumTypes - 1, lastSlotType[chain][slot]));

            if (fx.getSlotType (slot) != type)
            {
                fx.setSlotType (slot, type);

                // A pedal whose settings were written with it (a preset, a
                // snapshot, a morph) keeps them; one the player has just picked
                // starts at its own defaults, written back into the parameters
                // so the UI and the preset agree with what is loaded.
                // Only a player's pick in the UI starts at the pedal's defaults;
                // a host, session, preset or snapshot writes type and settings
                // together, in whatever order its events arrive.
                const bool settingsCameWithIt = ! typeByPlayer[(size_t) chain][(size_t) slot].load (std::memory_order_relaxed)
                                              || paramsWritten[(size_t) chain][(size_t) slot].load (std::memory_order_relaxed)
                                                   > typeWritten[(size_t) chain][(size_t) slot].load (std::memory_order_relaxed);

                if (settingsCameWithIt)
                    pushSlotParameters (post, slot);
                else if (auto* pedal = fx.getPedal (slot))
                {
                    for (int p = 0; p < juce::jmin (pedal->getNumParameters(), Pedal::kMaxParams); ++p)
                    {
                        const auto& d = pedal->getParameterDescriptor (p);
                        const float norm = (float) d.toNormalised (d.defaultValue);

                        if (auto* param = apvts.getParameter (ParamIDs::slotParam (post, slot, p)))
                            param->setValueNotifyingHost (norm);
                    }
                }
            }
        }
    }

    // Anything that depends on the string physics has to be recomputed last.
    engine.refreshStringPhysics();

    // ==== BEGIN REALISM-C params ====
    // tuning-stability.md 7: a preset's own tuning changes are applied by now;
    // later ones are the player's, and events again.
    engine.getStabilityModel().endStructuralApply();
    // ==== END REALISM-C params ====
}

} // namespace luthier
