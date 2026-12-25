#include "PartLibrary.h"
#include "PartValidation.h"
#include "../../Support/AtomicFile.h"
#include "../../Support/UntrustedText.h"
#include "../../Support/ThreadProbe.h"
#include "../../Support/IrLibrary.h"
#include <mutex>

namespace luthier
{

//==============================================================================
namespace
{
    struct SlotRow { GuitarSlot slot; const char* id; PartType type; bool required; };

    const SlotRow slotRows[] =
    {
        { GuitarSlot::body,         "body",           PartType::body,      true  },
        { GuitarSlot::top,          "top",            PartType::top,       false },
        { GuitarSlot::neck,         "neck",           PartType::neck,      true  },
        { GuitarSlot::fretboard,    "fretboard",      PartType::fretboard, true  },
        { GuitarSlot::frets,        "frets",          PartType::frets,     true  },
        { GuitarSlot::nut,          "nut",            PartType::nut,       true  },
        { GuitarSlot::bridge,       "bridge",         PartType::bridge,    true  },
        { GuitarSlot::tailpiece,    "tailpiece",      PartType::tailpiece, false },
        { GuitarSlot::tuners,       "tuners",         PartType::tuners,    true  },
        { GuitarSlot::pickupNeck,   "pickups.neck",   PartType::pickup,    false },
        { GuitarSlot::pickupMiddle, "pickups.middle", PartType::pickup,    false },
        { GuitarSlot::pickupBridge, "pickups.bridge", PartType::pickup,    false },
        { GuitarSlot::wiring,       "wiring",         PartType::wiring,    true  },
        { GuitarSlot::strings,      "strings",        PartType::strings,   true  },
        { GuitarSlot::pickguard,    "pickguard",      PartType::pickguard, false },
    };

    const char* const pickupKeys[3] = { "neck", "middle", "bridge" };

    juce::var numbersToVar (const juce::Array<double>& values)
    {
        juce::Array<juce::var> out;

        for (auto v : values)
            out.add (v);

        return out;
    }

    /** Reads a guitar's own numbers. One that is not finite keeps its default. */
    struct FiniteReader
    {
        void read (const juce::var& object, const char* key, double& value)
        {
            if (object.hasProperty (key))
                value = finite (object.getProperty (key, {}), value);
        }

        juce::Array<double> readList (const juce::var& object, const char* key, double fallback)
        {
            juce::Array<double> out;

            if (auto* array = object.getProperty (key, {}).getArray())
                for (const auto& item : *array)
                    out.add (finite (item, fallback));

            return out;
        }

        double finite (const juce::var& v, double fallback)
        {
            const auto value = (double) v;

            if (std::isfinite (value))
                return value;

            replacedAny = true;
            return fallback;
        }

        bool replacedAny = false;
    };

    juce::String displayNameOf (PartType type)
    {
        auto id = juce::String (getPartTypeId (type));
        return id.substring (0, 1).toUpperCase() + id.substring (1);
    }
}

const char* getSlotId (GuitarSlot slot) noexcept
{
    for (const auto& row : slotRows)
        if (row.slot == slot)
            return row.id;

    return "";
}

PartType getSlotPartType (GuitarSlot slot) noexcept
{
    for (const auto& row : slotRows)
        if (row.slot == slot)
            return row.type;

    return PartType::numTypes;
}

bool isSlotRequired (GuitarSlot slot) noexcept
{
    for (const auto& row : slotRows)
        if (row.slot == slot)
            return row.required;

    return false;
}

//==============================================================================
//  WorkshopGuitar
//==============================================================================
GuitarSlot WorkshopGuitar::pickupSlot (int index) noexcept
{
    switch (index)
    {
        case 0:  return GuitarSlot::pickupNeck;
        case 1:  return GuitarSlot::pickupMiddle;
        default: return GuitarSlot::pickupBridge;
    }
}

int WorkshopGuitar::getStringCount (int* excess) const noexcept
{
    const auto neckStrings = get (GuitarSlot::neck) != nullptr ? (int) get (GuitarSlot::neck)->number ("strings", 6.0) : 6;
    const auto bridgeStrings = get (GuitarSlot::bridge) != nullptr ? (int) get (GuitarSlot::bridge)->number ("strings", 6.0) : 6;

    const int count = juce::jlimit (1, 12, juce::jmin (neckStrings, bridgeStrings));

    if (excess != nullptr)
        *excess = std::abs (neckStrings - bridgeStrings);

    return count;
}

juce::StringArray WorkshopGuitar::getCompatibilityWarnings() const
{
    juce::StringArray warnings;

    for (int i = 0; i < kNumGuitarSlots; ++i)
        if (const auto& part = parts[(size_t) i]; part != nullptr && ! part->suits (family))
            warnings.add ("This is a " + (part->compatibility.isEmpty() ? juce::String ("other")
                                                                        : part->compatibility[0])
                          + " " + juce::String (getPartTypeId (part->type)) + " on "
                          + (family.startsWithIgnoreCase ("a") || family.startsWithIgnoreCase ("e") ? "an " : "a ")
                          + family + " guitar. It will work; it is an unusual combination.");

    return warnings;
}

juce::var WorkshopGuitar::toVar() const
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("schema", kSchema);
    root->setProperty ("magic", kMagic);

    auto* meta = new juce::DynamicObject();
    meta->setProperty ("name", name);
    meta->setProperty ("family", family);
    meta->setProperty ("body_style", bodyStyle);
    meta->setProperty ("author", author);

    juce::Array<juce::var> tagArray;
    for (const auto& t : tags) tagArray.add (t);
    meta->setProperty ("tags", tagArray);

    root->setProperty ("meta", juce::var (meta));

    auto* partsObject = new juce::DynamicObject();
    auto* pickups = new juce::DynamicObject();

    for (int i = 0; i < kNumGuitarSlots; ++i)
    {
        const auto slot = (GuitarSlot) i;
        const auto& part = parts[(size_t) i];

        const bool isPickup = getSlotPartType (slot) == PartType::pickup;

        juce::var entry;

        if (part != nullptr)
        {
            auto* ref = new juce::DynamicObject();
            ref->setProperty ("reference", part->getReferenceName());
            entry = juce::var (ref);
        }

        if (isPickup)
        {
            const int index = i - (int) GuitarSlot::pickupNeck;

            if (auto* ref = entry.getDynamicObject())
            {
                const auto& placement = placements[(size_t) index];
                ref->setProperty ("position_mm", placement.positionMm);
                ref->setProperty ("height_treble_mm", placement.heightTrebleMm);
                ref->setProperty ("height_bass_mm", placement.heightBassMm);
            }

            pickups->setProperty (pickupKeys[index], entry);
        }
        else
        {
            // file-formats.md 3: the strings entry carries its per-string overrides.
            if (slot == GuitarSlot::strings && entry.getDynamicObject() != nullptr)
            {
                juce::Array<juce::var> overrides;

                for (int s = 0; s < (int) stringOverrides.size(); ++s)
                {
                    const auto& o = stringOverrides[(size_t) s];

                    if (! o.isSet())
                        continue;

                    auto* item = new juce::DynamicObject();
                    item->setProperty ("string", s + 1);   // people count from 1 = high E
                    if (o.gaugeIn > 0.0)          item->setProperty ("gauge_in", o.gaugeIn);
                    if (o.wound >= 0)             item->setProperty ("wound", o.wound == 1);
                    if (o.material.isNotEmpty())  item->setProperty ("winding_material", o.material);
                    overrides.add (juce::var (item));
                }

                entry.getDynamicObject()->setProperty ("per_string_override", overrides);
            }

            partsObject->setProperty (getSlotId (slot), entry);
        }
    }

    partsObject->setProperty ("pickups", juce::var (pickups));
    partsObject->setProperty ("hardware_color", hardwareColour);

    auto* finishObject = new juce::DynamicObject();
    finishObject->setProperty ("type", finish.type);
    finishObject->setProperty ("color_a", finish.colourA);
    finishObject->setProperty ("color_b", finish.colourB);
    finishObject->setProperty ("burst_shape", finish.burstShape);
    finishObject->setProperty ("gloss", finish.gloss);
    finishObject->setProperty ("aging", finish.aging);
    partsObject->setProperty ("finish", juce::var (finishObject));

    root->setProperty ("parts", juce::var (partsObject));

    auto* setupObject = new juce::DynamicObject();
    setupObject->setProperty ("action_treble_mm", setup.actionTrebleMm);
    setupObject->setProperty ("action_bass_mm", setup.actionBassMm);
    setupObject->setProperty ("relief_mm", setup.reliefMm);
    setupObject->setProperty ("nut_slot_depths_mm", numbersToVar (setup.nutSlotDepthsMm));
    setupObject->setProperty ("intonation_mm", numbersToVar (setup.intonationMm));
    root->setProperty ("setup", juce::var (setupObject));

    // As a string: JSON numbers are doubles, and a 64-bit seed does not survive one.
    root->setProperty ("character_seed", juce::String ((juce::int64) seed));
    return juce::var (root);
}

juce::var WorkshopGuitar::toEmbeddedVar() const
{
    return toVarEmbedding ([] (const Part&) { return true; });
}

juce::var WorkshopGuitar::toFileVar (const PartLibrary& library) const
{
    return toVarEmbedding ([&library] (const Part& part) { return library.findUnedited (part) == nullptr; });
}

juce::var WorkshopGuitar::toVarEmbedding (const std::function<bool (const Part&)>& shouldEmbed) const
{
    auto json = toVar();

    // Each reference gains the part itself, so what comes back is what was
    // fitted: an unsaved edit, or a part this machine has never seen.
    auto embed = [&shouldEmbed] (juce::var& entry, const PartPtr& part)
    {
        if (auto* ref = entry.getDynamicObject(); ref != nullptr && part != nullptr && shouldEmbed (*part))
            ref->setProperty ("embedded", part->toVar());
    };

    auto partsObject = json.getProperty ("parts", juce::var());

    for (int i = 0; i < kNumGuitarSlots; ++i)
    {
        const auto slot = (GuitarSlot) i;

        if (getSlotPartType (slot) == PartType::pickup)
        {
            auto entry = partsObject.getProperty ("pickups", juce::var())
                                    .getProperty (pickupKeys[i - (int) GuitarSlot::pickupNeck], juce::var());
            embed (entry, parts[(size_t) i]);
        }
        else
        {
            auto entry = partsObject.getProperty (getSlotId (slot), juce::var());
            embed (entry, parts[(size_t) i]);
        }
    }

    return json;
}

bool WorkshopGuitar::save (const juce::File& destination, const PartLibrary& library) const
{
    ThreadProbe::noteFileAccess();
    return AtomicFile::replaceWithText (destination, juce::JSON::toString (toFileVar (library), false), AtomicFile::Backup::keep);
}

juce::String PartLibrary::getFamilyTemplate (const juce::String& family)
{
    // guitar-illustration.md 12.2's templates are the factory guitars they name.
    const auto f = family.toLowerCase();

    if (f == "electric")   return "Electric/Vintage Double-Cut.luthierguitar";
    if (f == "acoustic")   return "Acoustic/Grand Auditorium.luthierguitar";
    if (f == "classical")  return "Classical/Classical.luthierguitar";
    if (f == "bass")       return "Bass/P-Style Bass.luthierguitar";
    if (f == "resonator")  return "Resonator/Resonator Steel.luthierguitar";
    return {};
}

bool PartLibrary::switchFamily (const WorkshopGuitar& from, const juce::String& family,
                                WorkshopGuitar& out, juce::String& replaced) const
{
    const auto path = getFamilyTemplate (family);

    if (path.isEmpty())
        return false;

    WorkshopGuitar templ;
    LoadReport report;

    if (! loadGuitar (getFactoryGuitarsFolder().getChildFile (path), templ, report))
        return false;

    out = templ;
    out.seed = from.seed;

    int pickupsReplaced = 0;
    juce::StringArray others;

    for (int i = 0; i < kNumGuitarSlots; ++i)
    {
        const auto slot = (GuitarSlot) i;
        const auto& mine = from.parts[(size_t) i];
        const bool isPickup = slot == GuitarSlot::pickupNeck || slot == GuitarSlot::pickupMiddle
                           || slot == GuitarSlot::pickupBridge;

        if (mine != nullptr && mine->suits (templ.family))
        {
            out.parts[(size_t) i] = mine;

            if (isPickup)
            {
                const int p = slot == GuitarSlot::pickupNeck ? 0 : slot == GuitarSlot::pickupMiddle ? 1 : 2;
                out.placements[(size_t) p] = from.placements[(size_t) p];
            }

            continue;
        }

        // Replaced (or removed, where the template has nothing in this slot).
        if (mine == nullptr && templ.parts[(size_t) i] == nullptr)
            continue;

        const bool same = mine != nullptr && templ.parts[(size_t) i] != nullptr
                       && mine->name == templ.parts[(size_t) i]->name;

        if (same)
            continue;

        if (isPickup)
            ++pickupsReplaced;
        else
            others.add (juce::String (getSlotId (slot)));
    }

    // 12.1: "Family changed to Bass. Replaced parts: pickups (2), bridge, strings, ..."
    juce::StringArray list;

    if (pickupsReplaced > 0)
        list.add ("pickups (" + juce::String (pickupsReplaced) + ")");

    list.addArray (others);

    replaced = "Family changed to " + family.substring (0, 1).toUpperCase() + family.substring (1).toLowerCase() + "."
             + (list.isEmpty() ? juce::String() : " Replaced parts: " + list.joinIntoString (", ") + ".");

    return true;
}

bool WorkshopGuitar::operator== (const WorkshopGuitar& o) const
{
    if (name != o.name || family != o.family || bodyStyle != o.bodyStyle || seed != o.seed
        || hardwareColour != o.hardwareColour)
        return false;

    for (int i = 0; i < kNumGuitarSlots; ++i)
    {
        const auto& a = parts[(size_t) i];
        const auto& b = o.parts[(size_t) i];

        if ((a == nullptr) != (b == nullptr))
            return false;

        if (a != nullptr && (a->name != b->name || a->type != b->type
                             || juce::JSON::toString (a->fields) != juce::JSON::toString (b->fields)))
            return false;
    }

    for (size_t i = 0; i < placements.size(); ++i)
        if (placements[i].positionMm != o.placements[i].positionMm
            || placements[i].heightTrebleMm != o.placements[i].heightTrebleMm
            || placements[i].heightBassMm != o.placements[i].heightBassMm)
            return false;

    if (stringOverrides != o.stringOverrides)
        return false;

    return setup.actionTrebleMm == o.setup.actionTrebleMm && setup.actionBassMm == o.setup.actionBassMm
        && setup.reliefMm == o.setup.reliefMm && setup.nutSlotDepthsMm == o.setup.nutSlotDepthsMm
        && setup.intonationMm == o.setup.intonationMm
        && finish.type == o.finish.type && finish.colourA == o.finish.colourA
        && finish.colourB == o.finish.colourB && finish.burstShape == o.finish.burstShape
        && finish.gloss == o.finish.gloss && finish.aging == o.finish.aging;
}

//==============================================================================
//  PartLibrary
//==============================================================================
PartLibrary::PartLibrary() = default;

juce::File PartLibrary::getFactoryPartsFolder()   { return IrLibrary::getResourcesFolder().getChildFile ("Parts"); }
juce::File PartLibrary::getFactoryGuitarsFolder() { return IrLibrary::getResourcesFolder().getChildFile ("Guitars"); }

juce::File PartLibrary::getUserPartsFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
             .getChildFile ("Luthier").getChildFile ("Parts");
}

juce::File PartLibrary::getUserGuitarsFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
             .getChildFile ("Luthier").getChildFile ("Guitars");
}

void PartLibrary::refresh()
{
    using PartMaps = decltype (byType);

    struct FactoryCache
    {
        std::mutex mutex;
        juce::File folder;
        PartMaps parts;
        juce::StringArray errors;
        bool ready = false;
    };

    static FactoryCache cache;
    const auto factoryFolder = getFactoryPartsFolder();

    {
        std::lock_guard<std::mutex> lock (cache.mutex);

        if (! cache.ready || cache.folder != factoryFolder)
        {
            PartLibrary factory;
            factory.scanFolder (factoryFolder, true);

            // Do not permanently cache an absent/incomplete installation. A
            // later instance in the same host process can recover if Resources
            // becomes available, while a valid shipped tree is immutable until
            // the next process/plugin load.
            if (factoryFolder.isDirectory() && factory.getNumParts() > 0 && factory.scanErrors.isEmpty())
            {
                cache.folder = factoryFolder;
                cache.parts = factory.byType;
                cache.errors = factory.scanErrors;
                cache.ready = true;
            }

            byType = factory.byType;
            scanErrors = factory.scanErrors;
        }
        else
        {
            // PartPtr is shared_ptr<const Part>, so copying the maps is cheap
            // and cannot let one processor mutate another's factory objects.
            byType = cache.parts;
            scanErrors = cache.errors;
        }
    }

    // User parts are intentionally fresh every time and retain override
    // priority over the cached factory entries.
    scanFolder (getUserPartsFolder(), false);
}

void PartLibrary::refreshFrom (const juce::File& factoryParts, const juce::File& userParts)
{
    for (auto& map : byType)
        map.clear();

    scanErrors.clear();

    // Factory first, then user: a user part of the same name replaces it (4).
    scanFolder (factoryParts, true);
    scanFolder (userParts, false);
}

void PartLibrary::scanFolder (const juce::File& root, bool factory)
{
    ThreadProbe::noteFileAccess();

    if (factory)
        ThreadProbe::factoryPartScans.fetch_add (1, std::memory_order_relaxed);
    if (! root.isDirectory())
        return;

    for (const auto& entry : juce::RangedDirectoryIterator (root, true, juce::String ("*") + Part::kExtension))
    {
        juce::String error;
        auto part = Part::load (entry.getFile(), error);

        if (part == nullptr)
        {
            scanErrors.add (error);
            continue;
        }

        part->isFactory = factory;

        // Only factory parts can be a category's fallback: a user part named
        // like a default is a user's part, not the thing to fall back to.
        if (! factory)
            part->isCategoryDefault = false;

        byType[(size_t) part->type][part->name.toLowerCase()] = part;
    }
}

juce::Array<PartPtr> PartLibrary::getParts (PartType type) const
{
    juce::Array<PartPtr> out;

    if (type != PartType::numTypes)
        for (const auto& [key, part] : byType[(size_t) type])
            out.add (part);

    return out;
}

int PartLibrary::getNumParts() const noexcept
{
    int n = 0;

    for (const auto& map : byType)
        n += (int) map.size();

    return n;
}

PartPtr PartLibrary::find (PartType type, const juce::String& name) const
{
    if (type == PartType::numTypes)
        return nullptr;

    const auto& map = byType[(size_t) type];
    const auto it = map.find (name.trim().toLowerCase());
    return it != map.end() ? it->second : nullptr;
}

juce::String PartLibrary::renamedFactoryPart (const juce::String& name)
{
    static const std::map<juce::String, juce::String> renamed {
        { "Selmer-Style Walnut Body", "Gypsy Jazz Walnut Body" },   // legacy name (trademark scan skips it)
        { "ABR-1 Tune-o-Matic", "Vintage Adjustable Bridge" },   // legacy name (trademark scan skips it)
        { "Floyd Rose Style", "Locking Double Tremolo" },   // legacy name (trademark scan skips it)
        { "Bigsby-Style Vibrato", "Vintage Arm Vibrato" },   // legacy name (trademark scan skips it)
        { "Bass BadAss-Style", "Bass High-Mass Bridge" },   // legacy name (trademark scan skips it)
        { "Kluson 15 to 1", "Vintage Keystone 15 to 1" },   // legacy name (trademark scan skips it)
        { "Firebird-Style Mini", "Chrome Mini Bar" },   // legacy name (trademark scan skips it)
        { "EMG-Style 81 Active", "Active Bridge Humbucker 10k" },   // legacy name (trademark scan skips it)
        { "EMG-Style 60 Active", "Active Neck Humbucker 10k" },   // legacy name (trademark scan skips it)
        { "Music Man-Style Ceramic Humbucker 13k", "Bass Ceramic Humbucker 13k" },   // legacy name (trademark scan skips it)
        { "Vintage Strat Wiring", "Vintage Double-Cut Wiring" },   // legacy name (trademark scan skips it)
        { "Modern Strat Wiring", "Modern Double-Cut Wiring" },   // legacy name (trademark scan skips it)
        { "Active EMG Wiring", "Active Two-Knob Wiring" },   // legacy name (trademark scan skips it)
        { "50s LP Wiring", "50s Single-Cut Wiring" },   // legacy name (trademark scan skips it)
        { "Modern LP Wiring", "Modern Single-Cut Wiring" },   // legacy name (trademark scan skips it) - SPEC-SWEEP: FC-1
    };

    const auto it = renamed.find (name);
    return it != renamed.end() ? it->second : name;
}

namespace
{
    /** Resources/Guitars/migration.json, read once. */
    const juce::var& guitarMigrationTable()
    {
        static const juce::var table = []
        {
            const auto file = PartLibrary::getFactoryGuitarsFolder().getChildFile ("migration.json");
            const auto parsed = file.existsAsFile() ? juce::JSON::parse (UntrustedText::loadFile (file)) : juce::var();
            return parsed.getProperty ("magic", {}).toString() == "luthier.guitar-migration" ? parsed : juce::var();
        }();

        return table;
    }

    juce::String lookUp (const juce::var& section, const juce::String& key)
    {
        if (auto* object = section.getDynamicObject())
            for (const auto& entry : object->getProperties())
                if (entry.name.toString().equalsIgnoreCase (key))
                    return entry.value.toString();

        return {};
    }
}

juce::String PartLibrary::migratedGuitar (const juce::String& nameOrRelativePath)
{
    const auto& table = guitarMigrationTable();
    const auto renamed = lookUp (table.getProperty ("renamed", {}), nameOrRelativePath);

    if (renamed.isNotEmpty())
        return renamed;

    // A bare name, or a path whose file name is a known guitar's.
    const auto name = nameOrRelativePath.fromLastOccurrenceOf ("/", false, false)
                                        .upToLastOccurrenceOf (".luthierguitar", false, true);

    return lookUp (table.getProperty ("names", {}), name.isNotEmpty() ? name : nameOrRelativePath);
}

int PartLibrary::getGuitarMigrationVersion()
{
    return (int) guitarMigrationTable().getProperty ("version", 0);
}

juce::String PartLibrary::renamedFactoryGuitar (const juce::String& relativePath)
{
    // The migration table first (it is what the installer updates); the two
    // renames below are the fallback when it is not installed.
    const auto renamed = lookUp (guitarMigrationTable().getProperty ("renamed", {}), relativePath);

    if (renamed.isNotEmpty())
        return renamed;

    if (relativePath.endsWithIgnoreCase ("Selmer-Style.luthierguitar"))   // legacy name (trademark scan skips it)
        return relativePath.replace ("Selmer-Style", "Gypsy Jazz");   // legacy name (trademark scan skips it)

    if (relativePath.endsWithIgnoreCase ("Superstrat Floyd.luthierguitar"))   // legacy name (trademark scan skips it)
        return relativePath.replace ("Superstrat Floyd", "Superstrat Locking");   // legacy name (trademark scan skips it)

    return relativePath;
}

PartPtr PartLibrary::resolve (const juce::String& reference, PartType expected) const
{
    // "Factory/Bodies/Alder Double-Cut.luthierpart" -> "Alder Double-Cut".
    const auto name = reference.fromLastOccurrenceOf ("/", false, false)
                               .upToLastOccurrenceOf (Part::kExtension, false, true);

    const auto wanted = name.isNotEmpty() ? name : reference;

    if (auto part = find (expected, wanted))
        return part;

    // A factory part renamed since the reference was written.
    return find (expected, renamedFactoryPart (wanted));
}

PartPtr PartLibrary::findUnedited (const Part& part) const
{
    auto own = resolve (part.getReferenceName(), part.type);

    return own != nullptr && juce::JSON::toString (own->fields) == juce::JSON::toString (part.fields) ? own : nullptr;
}

PartPtr PartLibrary::readEmbedded (const juce::var& json, PartType expected) const
{
    juce::String error;
    auto part = Part::fromVar (json, error);

    if (part == nullptr || part->type != expected)
        return nullptr;

    // Unedited: the shared library part, which knows its origin and its file.
    if (auto own = findUnedited (*part))
        return own;

    part->name = renamedFactoryPart (part->name);
    part->isCategoryDefault = false;   // an edited copy of a default is not the default
    return part;
}

PartPtr PartLibrary::resolveAccessory (PartType type, const juce::String& name, const juce::var& embedded,
                                       juce::StringArray& problems) const
{
    auto part = readEmbedded (embedded, type);

    if (part == nullptr && name.isNotEmpty())
        part = find (type, name);

    if (part == nullptr && name.isNotEmpty())
        problems.add (displayNameOf (type) + " " + name + " not found, using factory default.");

    if (part != nullptr && validatePart (*part).isNotEmpty())
    {
        problems.add (describeUnusablePart (part->name) + " Using the factory default.");
        return nullptr;
    }

    return part;
}

PartPtr PartLibrary::getDefault (PartType type) const
{
    if (type == PartType::numTypes)
        return nullptr;

    PartPtr anyFactory;

    for (const auto& [key, part] : byType[(size_t) type])
    {
        if (part->isFactory && part->isCategoryDefault)
            return part;

        if (part->isFactory && anyFactory == nullptr)
            anyFactory = part;
    }

    return anyFactory;
}

juce::File PartLibrary::getBundledPartFile (const juce::File& guitarFile, PartType type, const juce::String& partName)
{
    return guitarFile.getSiblingFile (guitarFile.getFileNameWithoutExtension() + " parts")
                     .getChildFile (getPartCategoryFolder (type))
                     .getChildFile (juce::File::createLegalFileName (partName) + Part::kExtension);
}

bool PartLibrary::buildGuitar (const juce::var& json, WorkshopGuitar& out, LoadReport& report) const
{
    return buildGuitar (json, out, report, juce::File());
}

bool PartLibrary::buildGuitar (const juce::var& json, WorkshopGuitar& out, LoadReport& report, const juce::File& guitarFile) const
{
    if (json.getProperty ("magic", juce::var()).toString() != WorkshopGuitar::kMagic)
    {
        report.errors.add ("not a Luthier guitar (no \"luthier.guitar\" marker)");
        return false;
    }

    WorkshopGuitar g;

    const auto meta = json.getProperty ("meta", juce::var());
    g.name = meta.getProperty ("name", "Untitled").toString();
    g.family = meta.getProperty ("family", "electric").toString();
    g.bodyStyle = meta.getProperty ("body_style", juce::var()).toString();
    g.author = meta.getProperty ("author", juce::var()).toString();

    if (auto* tags = meta.getProperty ("tags", juce::var()).getArray())
        for (const auto& t : *tags)
            g.tags.add (t.toString());

    const auto partsObject = json.getProperty ("parts", juce::var());
    FiniteReader reader;

    for (int i = 0; i < kNumGuitarSlots; ++i)
    {
        const auto slot = (GuitarSlot) i;
        const auto type = getSlotPartType (slot);
        const bool isPickup = type == PartType::pickup;
        const int pickupIndex = i - (int) GuitarSlot::pickupNeck;

        const auto entry = isPickup ? partsObject.getProperty ("pickups", juce::var())
                                                 .getProperty (pickupKeys[pickupIndex], juce::var())
                                    : partsObject.getProperty (getSlotId (slot), juce::var());

        if (entry.isVoid() || ! entry.isObject())
        {
            // An empty optional slot is legal - zero pickups is an acoustic.
            if (isSlotRequired (slot))
            {
                g.parts[(size_t) i] = getDefault (type);
                report.missing.add (displayNameOf (type) + " not specified, using factory default.");
            }

            continue;
        }

        const auto reference = entry.getProperty ("reference", juce::var()).toString();

        // A preset's embedded override carries the part itself, and the override wins (8).
        auto part = readEmbedded (entry.getProperty ("embedded", juce::var()), type);

        if (part == nullptr)
            part = resolve (reference, type);

        const auto shownName = reference.fromLastOccurrenceOf ("/", false, false)
                                        .upToLastOccurrenceOf (Part::kExtension, false, true);

        if (part == nullptr && guitarFile != juce::File())
        {
            const auto bundled = getBundledPartFile (guitarFile, type, shownName);
            juce::String error;

            if (bundled.existsAsFile())
            {
                if (auto beside = Part::load (bundled, error); beside == nullptr)
                    report.errors.add (error);
                else if (beside->type == type)
                {
                    beside->isCategoryDefault = false;
                    part = beside;
                }
            }
        }

        // error-recovery.md 5: a damaged part is replaced, and the rest of the guitar loads.
        if (const auto reason = part != nullptr ? validatePart (*part) : juce::String(); reason.isNotEmpty())
        {
            report.missing.add (describeUnusablePart (part->name) + " Using the factory default.");
            report.errors.add (part->name + ": " + reason);
            part = getDefault (type);
        }
        else if (part == nullptr)
        {
            part = getDefault (type);

            report.missing.add (displayNameOf (type) + " " + (shownName.isNotEmpty() ? shownName : reference)
                                + " not found, using factory default.");
        }

        g.parts[(size_t) i] = part;

        if (slot == GuitarSlot::strings)
            if (auto* overrides = entry.getProperty ("per_string_override", juce::var()).getArray())
                for (const auto& item : *overrides)
                {
                    const int s = (int) item.getProperty ("string", 0) - 1;

                    if (! juce::isPositiveAndBelow (s, (int) g.stringOverrides.size()))
                        continue;

                    auto& o = g.stringOverrides[(size_t) s];
                    o.gaugeIn = juce::jlimit (0.0, 0.2, reader.finite (item.getProperty ("gauge_in", 0.0), 0.0));
                    o.wound = item.hasProperty ("wound") ? ((bool) item.getProperty ("wound", false) ? 1 : 0) : -1;
                    o.material = item.getProperty ("winding_material", juce::var()).toString();
                }

        if (isPickup)
        {
            auto& placement = g.placements[(size_t) pickupIndex];
            reader.read (entry, "position_mm", placement.positionMm);
            reader.read (entry, "height_treble_mm", placement.heightTrebleMm);
            reader.read (entry, "height_bass_mm", placement.heightBassMm);
        }
    }

    g.hardwareColour = partsObject.getProperty ("hardware_color", "nickel").toString();

    const auto finish = partsObject.getProperty ("finish", juce::var());
    g.finish.type = finish.getProperty ("type", g.finish.type).toString();
    g.finish.colourA = finish.getProperty ("color_a", g.finish.colourA).toString();
    g.finish.colourB = finish.getProperty ("color_b", g.finish.colourB).toString();
    g.finish.burstShape = finish.getProperty ("burst_shape", g.finish.burstShape).toString();
    reader.read (finish, "gloss", g.finish.gloss);
    reader.read (finish, "aging", g.finish.aging);

    const auto setup = json.getProperty ("setup", juce::var());
    reader.read (setup, "action_treble_mm", g.setup.actionTrebleMm);
    reader.read (setup, "action_bass_mm", g.setup.actionBassMm);
    reader.read (setup, "relief_mm", g.setup.reliefMm);
    g.setup.nutSlotDepthsMm = reader.readList (setup, "nut_slot_depths_mm", 0.5);
    g.setup.intonationMm = reader.readList (setup, "intonation_mm", 0.0);

    if (reader.replacedAny)
        report.missing.add ("Some setup values of " + g.name + " could not be read. Using the defaults for them.");

    g.seed = (juce::uint64) json.getProperty ("character_seed", 0).toString().getLargeIntValue();

    g.getStringCount (&report.stringExcess);
    report.warnings.addArray (g.getCompatibilityWarnings());

    out = g;
    return true;
}

bool PartLibrary::loadGuitar (const juce::File& file, WorkshopGuitar& out, LoadReport& report) const
{
    ThreadProbe::noteFileAccess();
    juce::var json;
    const auto result = juce::JSON::parse (UntrustedText::loadFile (file), json);

    if (result.failed())
    {
        report.errors.add (file.getFileName() + ": " + result.getErrorMessage());
        return false;
    }

    return buildGuitar (json, out, report, file);
}

juce::Array<juce::File> PartLibrary::getGuitarFiles() const
{
    juce::Array<juce::File> files;

    for (const auto& root : { getFactoryGuitarsFolder(), getUserGuitarsFolder() })
        if (root.isDirectory())
            for (const auto& entry : juce::RangedDirectoryIterator (root, true, juce::String ("*") + WorkshopGuitar::kExtension))
                files.add (entry.getFile());

    return files;
}

} // namespace luthier
