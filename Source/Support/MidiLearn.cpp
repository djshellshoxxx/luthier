#include "MidiLearn.h"
#include "UntrustedText.h"
#include "BoundedMidi.h"

namespace luthier
{

MidiLearnManager::MidiLearnManager (juce::AudioProcessorValueTreeState& state)
    : apvts (state)
{
    // SPEC-SWEEP (UW-29): the user's global mappings are there from the start.
    loadGlobalMappings();

    const juce::ScopedLock sl (lock);
    mergeGlobalMappings();
    rebuildLookup();
}

MidiLearnManager::~MidiLearnManager()
{
    stopTimer();
    cancelPendingUpdate();
}

void MidiLearnManager::timerCallback()
{
    // The CC the audio thread caught is mapped here; the timer runs only while
    // learning (or until the caught CC is mapped).
    handleAsyncUpdate();

    if (! learning.load() && learnedCc.load() < 0)
        stopTimer();
}

//==============================================================================
void MidiLearnManager::startLearning (const juce::String& parameterId)
{
    {
        const juce::ScopedLock sl (lock);
        learningParameter = parameterId;
    }

    waitingSinceMs = juce::Time::getMillisecondCounter();   // SPEC-SWEEP: ER-38
    refusedSource.store (-1);
    learning.store (true);

    // performance-budget.md 0.5: posting a message from the audio thread takes
    // the message queue's lock, so the message thread polls instead.
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
        startTimerHz (30);

    sendChangeMessage();
}

void MidiLearnManager::cancelLearning()
{
    learning.store (false);

    {
        const juce::ScopedLock sl (lock);
        learningParameter.clear();
    }

    sendChangeMessage();
}

void MidiLearnManager::setArmed (bool shouldBeArmed)
{
    const bool wasArmed = armed.exchange (shouldBeArmed);

    if (shouldBeArmed && ! wasArmed)
        waitingSinceMs = juce::Time::getMillisecondCounter();   // SPEC-SWEEP: ER-38

    /*  Disarming cancels a learn in flight, and does so even when the arm flag was
        already clear.

        That case is the normal one rather than an edge: claimArmedLearn spends the
        arm and starts the learn, so by the time the user presses Escape or toggles
        the header button off, `armed` is false and `learning` is true. Keying this
        off the flag changing would leave the plugin waiting for a CC with nothing
        on screen saying so, and the next stray knob on the user's controller would
        map itself to whatever they last clicked.

        The editor therefore must not call setArmed(false) merely to take its arm
        overlay down after a successful claim; it hides the overlay directly. */
    if (! shouldBeArmed && learning.load())
        cancelLearning();

    if (wasArmed != shouldBeArmed)
        sendChangeMessage();
}

bool MidiLearnManager::claimArmedLearn (const juce::String& parameterId)
{
    if (! armed.load() || parameterId.isEmpty())
        return false;

    armed.store (false);
    startLearning (parameterId);

    // startLearning already broadcasts, so the header sees both changes at once.
    return true;
}

bool MidiLearnManager::expireIfIdle (juce::uint32 nowMs)
{
    // SPEC-SWEEP: ER-38. A learn that caught its CC has already disarmed.
    if (! armed.load() && ! learning.load())
        return false;

    if (nowMs - waitingSinceMs < kArmTimeoutMs)
        return false;

    setArmed (false);   // cancels a learn in flight as well
    return true;
}

juce::String MidiLearnManager::getLearningParameterId() const
{
    const juce::ScopedLock sl (lock);
    return learningParameter;
}

//==============================================================================
void MidiLearnManager::rebuildLookup() noexcept
{
    refusedSource.store (-1);   // the map has changed, so the refusal is old news

    // Message thread, under `lock`. The table is built aside and swapped in
    // under the spin lock, so the audio thread waits at most for the swap.
    auto fresh = std::make_unique<LookupTable>();
    std::array<int, kNumSources> count {};
    std::vector<std::pair<int, LookupEntry>> driven;

    for (const auto& m : mappings)
    {
        if (! juce::isPositiveAndBelow (m.ccNumber, kNumSources))
            continue;

        auto* parameter = apvts.getParameter (m.parameterId);

        if (parameter == nullptr || count[(size_t) m.ccNumber] >= kMaxTargetsPerSource)
            continue;

        ++count[(size_t) m.ccNumber];
        driven.push_back ({ m.ccNumber, { parameter, m.channel, m.rangeMin, m.rangeMax, m.inverted } });
    }

    for (size_t key = 0; key < count.size(); ++key)
        fresh->first[key + 1] = fresh->first[key] + count[key];

    fresh->entries.resize (driven.size());
    auto next = fresh->first;

    for (const auto& [key, entry] : driven)
        fresh->entries[(size_t) next[(size_t) key]++] = entry;

    const juce::SpinLock::ScopedLockType sl (tableLock);
    lookup.swap (fresh);   // the old table is freed after the lock is released
}

void MidiLearnManager::handleAsyncUpdate()
{
    const int cc = learnedCc.exchange (-1);

    if (cc < 0)
        return;

    const auto target = getLearningParameterId();

    if (target.isNotEmpty() && ! hasRoomFor (target, cc))
        refusedSource.store (cc);
    else if (target.isNotEmpty())
    {
        if (onBeforeLearn != nullptr)   // action-and-undo.md 3.12: the learn is one undo entry
            onBeforeLearn (target, cc);

        addMapping (target, cc);
    }

    cancelLearning();
}

bool MidiLearnManager::hasRoomFor (const juce::String& parameterId, int ccNumber) const
{
    const juce::ScopedLock sl (lock);
    int others = 0;

    for (const auto& m : mappings)
        if (m.ccNumber == ccNumber && m.parameterId != parameterId)
            ++others;

    return others < kMaxTargetsPerSource;
}

bool MidiLearnManager::addMapping (const juce::String& parameterId, int ccNumber, int channel)
{
    if (! juce::isPositiveAndBelow (ccNumber, kNumSources) || parameterId.isEmpty())   // SPEC-SWEEP IR-4
        return false;

    {
        const juce::ScopedLock sl (lock);

        if (! hasRoomFor (parameterId, ccNumber))
            return false;

        // One parameter has one source; the source keeps its other targets.
        for (int i = mappings.size(); --i >= 0;)
            if (mappings[i].parameterId == parameterId)
                mappings.remove (i);

        Mapping m;
        m.parameterId = parameterId;
        m.ccNumber = ccNumber;
        m.channel = channel;
        mappings.add (m);

        rebuildLookup();
    }

    sendChangeMessage();
    return true;
}

void MidiLearnManager::removeMappingForParameter (const juce::String& parameterId)
{
    loadGlobalMappings();   // another instance may have written the file
    bool changedGlobals = false;

    {
        const juce::ScopedLock sl (lock);

        for (int i = mappings.size(); --i >= 0;)
            if (mappings.getReference (i).parameterId == parameterId)
            {
                changedGlobals |= eraseGlobalCopies (mappings.getReference (i));
                mappings.remove (i);
            }

        rebuildLookup();
    }

    if (changedGlobals)
        saveGlobalMappings();

    sendChangeMessage();
}

void MidiLearnManager::removeMappingForCc (int ccNumber)
{
    loadGlobalMappings();
    bool changedGlobals = false;

    {
        const juce::ScopedLock sl (lock);

        for (int i = mappings.size(); --i >= 0;)
            if (mappings.getReference (i).ccNumber == ccNumber)
            {
                changedGlobals |= eraseGlobalCopies (mappings.getReference (i));
                mappings.remove (i);
            }

        // The source now belongs to something else, so masked entries go too.
        for (int i = globalMappings.size(); --i >= 0;)
            if (globalMappings.getReference (i).ccNumber == ccNumber)
            {
                globalMappings.remove (i);
                changedGlobals = true;
            }

        rebuildLookup();
    }

    if (changedGlobals)
        saveGlobalMappings();

    sendChangeMessage();
}

void MidiLearnManager::clearAllMappings()
{
    loadGlobalMappings();

    {
        const juce::ScopedLock sl (lock);
        mappings.clear();
        mergeGlobalMappings();
        rebuildLookup();
    }

    sendChangeMessage();
}

void MidiLearnManager::forgetAllMappings()
{
    {
        const juce::ScopedLock sl (lock);
        mappings.clear();
        globalMappings.clear();
        rebuildLookup();
    }

    saveGlobalMappings();
    sendChangeMessage();
}

int MidiLearnManager::getNumGlobalMappings() const
{
    const juce::ScopedLock sl (lock);
    return globalMappings.size();
}

bool MidiLearnManager::isStoredGlobally (const Mapping& m) const
{
    for (const auto& g : globalMappings)
        if (g.parameterId == m.parameterId && g.ccNumber == m.ccNumber)
            return true;

    return false;
}

bool MidiLearnManager::isGlobalCopyOf (const Mapping& g, const Mapping& m) noexcept
{
    // A session-only mapping may mask a global one for the same control on
    // another source: that one is not what is being removed.
    return g.parameterId == m.parameterId && (m.global || g.ccNumber == m.ccNumber);
}

bool MidiLearnManager::eraseGlobalCopies (const Mapping& m)
{
    bool erased = false;

    for (int i = globalMappings.size(); --i >= 0;)
        if (isGlobalCopyOf (globalMappings.getReference (i), m))
        {
            globalMappings.remove (i);
            erased = true;
        }

    return erased;
}

//==============================================================================
int MidiLearnManager::getCcForParameter (const juce::String& parameterId) const
{
    const juce::ScopedLock sl (lock);

    for (const auto& m : mappings)
        if (m.parameterId == parameterId)
            return m.ccNumber;

    return -1;
}

juce::String MidiLearnManager::getParameterForCc (int ccNumber) const
{
    const juce::ScopedLock sl (lock);

    for (const auto& m : mappings)
        if (m.ccNumber == ccNumber)
            return m.parameterId;

    return {};
}

int MidiLearnManager::getNumMappings() const
{
    const juce::ScopedLock sl (lock);
    return mappings.size();
}

MidiLearnManager::Mapping MidiLearnManager::getMapping (int index) const
{
    const juce::ScopedLock sl (lock);

    if (juce::isPositiveAndBelow (index, mappings.size()))
        return mappings.getReference (index);

    return {};
}

void MidiLearnManager::setMappingRange (const juce::String& parameterId, double min, double max, bool inverted)
{
    loadGlobalMappings();
    bool changedGlobals = false;

    {
        const juce::ScopedLock sl (lock);

        for (auto& m : mappings)
        {
            if (m.parameterId == parameterId)
            {
                m.rangeMin = juce::jlimit (0.0, 1.0, min);
                m.rangeMax = juce::jlimit (0.0, 1.0, max);
                m.inverted = inverted;

                if (m.global)
                    for (auto& g : globalMappings)
                        if (g.parameterId == parameterId)
                        {
                            g = m;
                            changedGlobals = true;
                        }
            }
        }

        rebuildLookup();
    }

    if (changedGlobals)
        saveGlobalMappings();

    sendChangeMessage();
}

//==============================================================================
void MidiLearnManager::processMidi (juce::MidiBuffer& midi, juce::MidiBuffer& scratch) noexcept
{
    if (learning.load (std::memory_order_relaxed))
    {
        // The event the const overload will learn: the first one it does not skip.
        int learnedIndex = -1, index = 0;
        const bool notes = learnNotes.load (std::memory_order_relaxed);

        for (const auto metadata : midi)
        {
            const auto message = BoundedMidi::inspect (metadata);   // RT-SAFETY P1: no SysEx heap copy
            double unused = 0.0;
            const int key = sourceKeyFor (message, unused, notes);

            if (key >= 0 && ! (key == 64 || key == 66 || key == 123 || key == 120)
                  && ! (key >= kNoteBase && ! message.isNoteOn()))
            {
                learnedIndex = index;
                break;
            }

            ++index;
        }

        if (learnedIndex >= 0)
        {
            processMidi (static_cast<const juce::MidiBuffer&> (midi));   // learns it, maps the rest

            scratch.clear();
            index = 0;

            for (const auto metadata : midi)
                if (index++ != learnedIndex)
                    scratch.addEvent (metadata.data, metadata.numBytes, metadata.samplePosition);

            midi.clear();

            for (const auto metadata : scratch)
                midi.addEvent (metadata.data, metadata.numBytes, metadata.samplePosition);

            scratch.clear();
            return;
        }
    }

    processMidi (static_cast<const juce::MidiBuffer&> (midi));
}

void MidiLearnManager::processMidi (const juce::MidiBuffer& midi) noexcept
{
    bool isLearningNow = learning.load (std::memory_order_relaxed);
    const bool notes = learnNotes.load (std::memory_order_relaxed);

    for (const auto metadata : midi)
    {
        const auto message = BoundedMidi::inspect (metadata);   // RT-SAFETY P1: no SysEx heap copy

        // SPEC-SWEEP (IR-4): CCs, program changes, pressure, poly aftertouch
        // and (when allowed) notes, each under its own source key.
        double value = 0.0;
        const int cc = sourceKeyFor (message, value, notes);

        if (cc < 0)
            continue;

        if (isLearningNow)
        {
            // Pedals and the standard performance controllers are skipped while
            // learning: a player nudging the sustain pedal should not silently
            // steal the mapping they were about to make. A note is learned from
            // its note-on, never its note-off.
            if (cc == 64 || cc == 66 || cc == 123 || cc == 120
                  || (cc >= kNoteBase && ! message.isNoteOn()))
                continue;

            // Mapping mutates the array, so it cannot happen here; the message
            // thread's poll (timerCallback) does it. No triggerAsyncUpdate: posting
            // a message takes a lock (performance-budget.md 0.5).
            if (juce::isPositiveAndBelow (cc, kNumSources))
                learnedCc.store (cc);

            learning.store (false, std::memory_order_relaxed);
            isLearningNow = false;   // the rest of the block maps as usual
            continue;
        }

        if (! juce::isPositiveAndBelow (cc, kNumSources))
            continue;

        // Copied out, so the parameters are written with the lock released.
        std::array<LookupEntry, kMaxTargetsPerSource> targets;
        int numTargets = 0;

        {
            const juce::SpinLock::ScopedTryLockType sl (tableLock);

            if (! sl.isLocked())
                continue;   // mid-rebuild: this one message is dropped

            for (int i = lookup->first[(size_t) cc]; i < lookup->first[(size_t) cc + 1]; ++i)
                targets[(size_t) numTargets++] = lookup->entries[(size_t) i];
        }

        for (int i = 0; i < numTargets; ++i)
        {
            const auto& m = targets[(size_t) i];

            if (m.channel != 0 && m.channel != message.getChannel())
                continue;

            double scaled = m.rangeMin + (m.rangeMax - m.rangeMin) * value;

            if (m.inverted)
                scaled = m.rangeMax - (scaled - m.rangeMin);

            m.parameter->setValueNotifyingHost ((float) juce::jlimit (0.0, 1.0, scaled));
        }
    }
}

//==============================================================================
// SPEC-SWEEP (UW-29)
namespace
{
    juce::File& globalFileOverride()
    {
        static juce::File file;
        return file;
    }
}

juce::File MidiLearnManager::getGlobalMappingsFile()
{
    if (globalFileOverride() != juce::File())
        return globalFileOverride();

    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
             .getChildFile ("Luthier").getChildFile ("config").getChildFile ("midi-global.json");
}

void MidiLearnManager::setGlobalMappingsFileForTesting (const juce::File& file)
{
    globalFileOverride() = file;
}

void MidiLearnManager::loadGlobalMappings()
{
    const auto file = getGlobalMappingsFile();
    const juce::ScopedLock sl (lock);
    globalMappings.clear();

    if (! file.existsAsFile())
        return;

    const auto parsed = juce::JSON::parse (UntrustedText::loadFile (file));   // kept: getArray points into it

    if (auto* array = parsed.getArray())
        for (const auto& item : *array)
            if (auto* obj = item.getDynamicObject())
            {
                Mapping m;
                m.parameterId = obj->getProperty ("parameter").toString();
                m.ccNumber = (int) obj->getProperty ("cc");
                m.channel = (int) obj->getProperty ("channel");
                m.rangeMin = obj->hasProperty ("min") ? (double) obj->getProperty ("min") : 0.0;
                m.rangeMax = obj->hasProperty ("max") ? (double) obj->getProperty ("max") : 1.0;
                m.inverted = obj->getProperty ("inverted");
                m.global = true;

                if (m.parameterId.isNotEmpty() && juce::isPositiveAndBelow (m.ccNumber, kNumSources))
                    globalMappings.add (m);
            }
}

void MidiLearnManager::saveGlobalMappings() const
{
    juce::Array<juce::var> array;

    {
        const juce::ScopedLock sl (lock);

        for (const auto& m : globalMappings)
        {
            auto* obj = new juce::DynamicObject();
            obj->setProperty ("parameter", m.parameterId);
            obj->setProperty ("cc", m.ccNumber);
            obj->setProperty ("channel", m.channel);
            obj->setProperty ("min", m.rangeMin);
            obj->setProperty ("max", m.rangeMax);
            obj->setProperty ("inverted", m.inverted);
            array.add (juce::var (obj));
        }
    }

    const auto file = getGlobalMappingsFile();
    file.getParentDirectory().createDirectory();
    file.replaceWithText (juce::JSON::toString (juce::var (array)));
}

void MidiLearnManager::mergeGlobalMappings (const std::bitset<kNumSources>& claimed)
{
    for (const auto& g : globalMappings)
    {
        bool taken = claimed[(size_t) g.ccNumber];

        for (const auto& m : mappings)
            taken = taken || m.parameterId == g.parameterId;

        if (! taken && apvts.getParameter (g.parameterId) != nullptr)
            mappings.add (g);
    }
}

void MidiLearnManager::setMappingGlobal (const juce::String& parameterId, bool isGlobal)
{
    loadGlobalMappings();

    {
        const juce::ScopedLock sl (lock);

        for (int i = globalMappings.size(); --i >= 0;)
            if (globalMappings.getReference (i).parameterId == parameterId)
                globalMappings.remove (i);

        for (auto& m : mappings)
            if (m.parameterId == parameterId)
            {
                m.global = isGlobal;

                if (isGlobal)
                    globalMappings.add (m);
            }
    }

    saveGlobalMappings();
    sendChangeMessage();
}

bool MidiLearnManager::isMappingGlobal (const juce::String& parameterId) const
{
    const juce::ScopedLock sl (lock);

    for (const auto& m : mappings)
        if (m.parameterId == parameterId)
            return m.global;

    return false;
}

bool MidiLearnManager::findGlobalCopy (const juce::String& parameterId, Mapping& copy)
{
    loadGlobalMappings();   // another instance may have written the file
    const juce::ScopedLock sl (lock);

    for (const auto& m : mappings)
        if (m.parameterId == parameterId)
            for (const auto& g : globalMappings)
                if (isGlobalCopyOf (g, m))
                {
                    copy = g;
                    return true;
                }

    return false;
}

void MidiLearnManager::restoreGlobalCopy (const Mapping& copy)
{
    loadGlobalMappings();

    {
        const juce::ScopedLock sl (lock);

        for (int i = globalMappings.size(); --i >= 0;)
            if (globalMappings.getReference (i).parameterId == copy.parameterId)
                globalMappings.remove (i);

        globalMappings.add (copy);
    }

    saveGlobalMappings();
}

//==============================================================================
// SPEC-SWEEP (IR-4)
int MidiLearnManager::sourceKeyFor (const juce::MidiMessage& m, double& value, bool includeNotes) noexcept
{
    if (m.isController())
    {
        value = (double) m.getControllerValue() / 127.0;
        return m.getControllerNumber();
    }

    if (m.isProgramChange())
    {
        value = 1.0;   // a program change is a press: it sets the top of the range
        return kProgramBase + m.getProgramChangeNumber();
    }

    if (m.isChannelPressure())
    {
        value = (double) m.getChannelPressureValue() / 127.0;
        return kChannelPressure;
    }

    if (m.isAftertouch())
    {
        value = (double) m.getAfterTouchValue() / 127.0;
        return kPolyBase + m.getNoteNumber();
    }

    if (includeNotes && (m.isNoteOn() || m.isNoteOff()))
    {
        value = m.isNoteOn() ? 1.0 : 0.0;
        return kNoteBase + m.getNoteNumber();
    }

    return -1;
}

juce::String MidiLearnManager::describeSource (int key)
{
    if (juce::isPositiveAndBelow (key, 128))
        return "CC " + juce::String (key);

    if (key >= kProgramBase && key < kChannelPressure)
        return "Program " + juce::String (key - kProgramBase);

    if (key == kChannelPressure)
        return "Pressure";

    if (key >= kPolyBase && key < kNoteBase)
        return "Poly AT " + juce::MidiMessage::getMidiNoteName (key - kPolyBase, true, true, 4);

    if (key >= kNoteBase && key < kNumSources)
        return "Note " + juce::MidiMessage::getMidiNoteName (key - kNoteBase, true, true, 4);

    return {};
}

//==============================================================================
juce::var MidiLearnManager::toVar() const
{
    const juce::ScopedLock sl (lock);

    juce::Array<juce::var> array;

    for (const auto& m : mappings)
    {
        auto* obj = new juce::DynamicObject();
        obj->setProperty ("parameter", m.parameterId);
        obj->setProperty ("cc", m.ccNumber);
        obj->setProperty ("channel", m.channel);
        obj->setProperty ("min", m.rangeMin);
        obj->setProperty ("max", m.rangeMax);
        obj->setProperty ("inverted", m.inverted);

        if (m.global)
            obj->setProperty ("global", true);   // SPEC-SWEEP UW-29

        array.add (juce::var (obj));
    }

    return array;
}

void MidiLearnManager::fromVar (const juce::var& data)
{
    loadGlobalMappings();

    {
        const juce::ScopedLock sl (lock);
        mappings.clear();
        std::bitset<kNumSources> claimed;

        if (auto* array = data.getArray())
        {
            for (const auto& item : *array)
            {
                if (auto* obj = item.getDynamicObject())
                {
                    Mapping m;
                    m.parameterId = obj->getProperty ("parameter").toString();

                    // SPEC-SWEEP: FF-26 - file-formats.md 2 spells it `param`.
                    if (m.parameterId.isEmpty())
                        m.parameterId = obj->getProperty ("param").toString();
                    m.ccNumber = (int) obj->getProperty ("cc");
                    m.channel = (int) obj->getProperty ("channel");
                    m.rangeMin = obj->hasProperty ("min") ? (double) obj->getProperty ("min") : 0.0;
                    m.rangeMax = obj->hasProperty ("max") ? (double) obj->getProperty ("max") : 1.0;
                    m.inverted = obj->getProperty ("inverted");

                    // SPEC-SWEEP UW-29: the user's file, not the saved state,
                    // says what is global, so a removed one stays removed.
                    m.global = isStoredGlobally (m);

                    if (m.parameterId.isNotEmpty() && juce::isPositiveAndBelow (m.ccNumber, kNumSources))
                    {
                        mappings.add (m);

                        // A copy of a global mapping does not claim its source.
                        if (! (m.global && (bool) obj->getProperty ("global")))
                            claimed.set ((size_t) m.ccNumber);
                    }
                }
            }
        }

        mergeGlobalMappings (claimed);   // SPEC-SWEEP UW-29: under what the loaded state maps
        rebuildLookup();
    }

    sendChangeMessage();
}

} // namespace luthier
