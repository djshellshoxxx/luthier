#include "AnimationPolicy.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include "../Accessibility/Accessibility.h"

namespace luthier
{

namespace
{
    constexpr int kDecorativeFullHz = 60;
    constexpr int kDecorativeLimitedHz = 30;
    constexpr int kSteppedReadoutHz = 10;
    constexpr int kStaticPollHz = 4;

    int policyAnimationMs (int normalMs) noexcept
    {
        return AnimationPolicy::get().transitionMs (normalMs);
    }
}

//==============================================================================
/*  cpu-quality-modes 6 / CQ-22: timers that only poll state are not animation.
    Each class here keeps its timer at every motion level; the reason says why
    that is not motion. Anything that moves, glows, scrolls or eases on screen
    registers with AnimationPolicy instead. */
const std::vector<std::pair<const char*, const char*>>& AnimationPolicy::getPollOnlyAllowList()
{
    static const std::vector<std::pair<const char*, const char*>> list =
    {
        { "BoardCanvas", "16 ms edge auto-scroll and reorder dwell only during an active drag; stopped on drop/cancel/hide" },
        { "BoardRoot", "10 Hz while MIDI learn or a 500 ms view-state debounce is pending; 4 Hz: notice text; no idle repaint" },
        { "LuthierAudioProcessorEditor", "4 Hz: notices, drawer requests, tooltip setting; the footer badge draws the live values" },
        { "AnimationPolicy",       "its own 4 Hz static poll, which exists so static components can stop their timers" },
        { "StringRow",             "8 Hz: note-name and tension text only when they change" },
        { "CompactRack",           "4 Hz: pedal names and bypass state" },
        { "EasyPanel",             "10 Hz: control sync and the chord-name text; nothing moves" },
        { "LivePanel",             "6 Hz: snapshot bank labels and button enables" },
        { "MidiOutPanel",          "4 Hz: routing config re-sync and capture text" },
        { "NoiseGroups",           "4 Hz: squeak-style combo text" },
        { "NotificationCentre",    "one-shot auto-dismiss timeout" },
        { "InlineNotice",          "one-shot auto-dismiss timeout" },
        { "PedalSlotComponent",    "10 Hz: rebuilds controls on a slot-type change; bypass LED state" },
        { "PracticeSetupPanel",    "2 Hz: stats, progress and runner status text" },
        { "RangeTabButton",        "4 Hz: padlock state" },
        { "SetupGroup",            "4 Hz: setup-style combo text" },
        { "SlapGroup",             "4 Hz: shows or hides with the guitar family" },
        { "SlideGroup",            "4 Hz: shows or hides with slide mode" },
        { "StrumGroup",            "5 Hz: control sync" },
        { "StringMaskSelector",    "10 Hz: E-Bow string-mask parameter sync" },
        { "WorkshopPanel",         "20 Hz: guitar-key change, spectrum worker result, audition end" },
        { "ChordAndTabPanel",      "12 Hz: records tab columns from live notes (a capture, not a display)" },
        { "Registration",          "AnimationPolicy's own API: it starts the timers it was asked to" },
        { "QualityEditorLink",     "4 Hz: feeds this editor's level into the policy and drains notices" },
        { "DecayRow",              "4 Hz: sustain-style combo text" },
        { "DecaySketch",           "4 Hz: redraws only on a parameter change" },
        { "NoiseFloorGroup",       "4 Hz: noise-floor style combo text" },
        { "PositionPad",           "10 Hz: redraws only when the player's position parameters change" },
        { "RightHandToolSelector", "4 Hz: syncs the selected tool with its parameter" },
        { "SustainShapeGroup",     "4 Hz: sustain-style combo text" },
        { "TuningStabilityGroup",  "2 Hz: capo-bias text and string count" },
        // SPEC-SWEEP classes, allow-listed at the merge with the integration branch.
        { "LuthierKnob",           "the shared 30 Hz ModArcHub: a knob repaints only when its modulation arc or learn pulse changes" },
        { "LiveActionButton",      "10 Hz: the CC assignment text of a live action" },
        { "ModRouteTable",         "4 Hz: re-reads the routes; repaints only when one changed" },
        { "MorphSetupPanel",       "6 Hz: morph slot labels and enables" },
        { "MonitorSetupPanel",     "6 Hz: monitor-mix control sync" },
        { "SearchHighlighter",     "the 900 ms pulse runs only when mayAnimate (Transition); otherwise one tick ends the static ring" },   // FEAT-SEARCH (INTEGRATE-2)
        { "SearchNavigator",       "40 ms one-shot: waits for the SLIDE group to appear after Slide Mode is switched on" },               // FEAT-SEARCH (INTEGRATE-2)
        { "MicHandle",             "closes a 200 ms nudge undo group; its 60 ms snap ease runs only when mayAnimate (Transition)" },       // FEAT-MIC (INTEGRATE-2)
        { "NormalizationCaption",  "4 Hz: shows or hides with the normalization switch; static text" }   // fix-cross
    };

    return list;
}

//==============================================================================
AnimationPolicy& AnimationPolicy::get()
{
    static AnimationPolicy instance;
    return instance;
}

AnimationPolicy::AnimationPolicy()
{
    reducedMotion = AccessibilitySettings::get().isReducedMotion();
    AccessibilitySettings::get().addChangeListener (this);
    listeningToAccessibility = true;

    // cpu-quality-modes 4: getAnimationMs delegates to transitionMs.
    AccessibilitySettings::animationMsHook.store (&policyAnimationMs);

    recompute();
}

AnimationPolicy::~AnimationPolicy()
{
    AccessibilitySettings::animationMsHook.store (nullptr);

    if (listeningToAccessibility)
        AccessibilitySettings::get().removeChangeListener (this);
}

//==============================================================================
AnimationPolicy::State AnimationPolicy::compute (bool reduced, QualityLevel level, int relief) noexcept
{
    State s;

    if (level == QualityLevel::Low || relief >= 2)
    {
        s.motion = MotionLevel::Off;
        s.readoutStepped = true;
    }
    else if (reduced)
    {
        s.motion = MotionLevel::Off;
    }
    else if (level == QualityLevel::Medium || relief == 1)
    {
        s.motion = MotionLevel::Limited;
    }

    return s;
}

int AnimationPolicy::frameRateFor (const State& s, MotionClass c, int requestedHz) noexcept
{
    requestedHz = juce::jmax (0, requestedHz);

    switch (c)
    {
        case Decorative:
            return s.motion == MotionLevel::Off     ? 0
                 : s.motion == MotionLevel::Limited ? juce::jmin (requestedHz, kDecorativeLimitedHz)
                                                    : juce::jmin (requestedHz, kDecorativeFullHz);

        case Transition:
            return s.motion == MotionLevel::Off ? 0 : requestedHz;

        case LiveReadout:
        default:
            return s.readoutStepped ? juce::jmin (requestedHz, kSteppedReadoutHz) : requestedHz;
    }
}

AnimationPolicy::State AnimationPolicy::live() const noexcept
{
    return compute (AccessibilitySettings::get().isReducedMotion(), combinedLevel, combinedRelief);
}

bool AnimationPolicy::mayAnimate (MotionClass c) const noexcept
{
    return c == LiveReadout || live().motion != MotionLevel::Off;
}

int AnimationPolicy::frameRateHz (MotionClass c, int requestedHz) const noexcept
{
    return frameRateFor (live(), c, requestedHz);
}

int AnimationPolicy::transitionMs (int requestedMs) const noexcept
{
    return live().motion == MotionLevel::Off ? 0 : juce::jmax (0, requestedMs);
}

AnimationPolicy::StringsStyle AnimationPolicy::getStringsStyle() const noexcept
{
    const auto m = live().motion;
    return m == MotionLevel::Off     ? StringsStyle::Off
         : m == MotionLevel::Limited ? StringsStyle::LowStyle
                                     : StringsStyle::Full;
}

//==============================================================================
void AnimationPolicy::setSource (const void* key, QualityLevel level, int reliefLevel)
{
    auto& s = sources[key];
    s.level = level;
    s.relief = juce::jlimit (0, 2, reliefLevel);
    recompute();
}

void AnimationPolicy::removeSource (const void* key)
{
    sources.erase (key);
    recompute();
}

void AnimationPolicy::setReliefLevel (int reliefLevel)
{
    auto& s = sources[this];
    s.relief = juce::jlimit (0, 2, reliefLevel);
    recompute();
}

void AnimationPolicy::refreshReducedMotion()
{
    reducedMotion = AccessibilitySettings::get().isReducedMotion();
    recompute();
}

void AnimationPolicy::recompute()
{
    auto level = QualityLevel::High;
    int relief = 0;

    for (const auto& [key, s] : sources)
    {
        juce::ignoreUnused (key);
        level = (QualityLevel) juce::jmax ((int) level, (int) s.level);
        relief = juce::jmax (relief, s.relief);
    }

    combinedLevel = level;
    combinedRelief = relief;
    const auto st = compute (reducedMotion, level, relief);

    if (st.motion == motion && st.readoutStepped == readoutStepped)
        return;

    motion = st.motion;
    readoutStepped = st.readoutStepped;

    listeners.call ([] (Listener& l) { l.motionPolicyChanged(); });
    updateStaticPoll();
}

void AnimationPolicy::updateStaticPoll()
{
    bool wanted = false;

    for (const auto& [c, r] : registry)
    {
        juce::ignoreUnused (c);
        wanted = wanted || r->isStaticPollWanted();
    }

    if (wanted && ! isTimerRunning())
        startTimerHz (kStaticPollHz);
    else if (! wanted && isTimerRunning())
        stopTimer();
}

void AnimationPolicy::timerCallback()
{
    // Copy first: a callback may add or remove registrations.
    std::vector<Registration*> due;

    for (const auto& [c, r] : registry)
    {
        juce::ignoreUnused (c);

        if (r->isStaticPollWanted())
            due.push_back (r);
    }

    for (auto* r : due)
        if (isRegistered (r) && r->onStaticPoll)
            r->onStaticPoll();

    updateStaticPoll();
}

bool AnimationPolicy::isRegistered (const Registration* r) const
{
    const auto range = registry.equal_range (&r->owner);

    for (auto it = range.first; it != range.second; ++it)
        if (it->second == r)
            return true;

    return false;
}

//==============================================================================
void AnimationPolicy::notePaint (const juce::Component& c) noexcept
{
    const auto range = get().registry.equal_range (&c);

    for (auto it = range.first; it != range.second; ++it)
        it->second->paints.fetch_add (1, std::memory_order_relaxed);
}

std::vector<AnimationPolicy::RegistryInfo> AnimationPolicy::getRegistry() const
{
    std::vector<RegistryInfo> out;

    for (const auto& [c, r] : registry)
    {
        RegistryInfo info;
        info.name = r->name;
        info.motionClass = r->motionClass;
        info.component = c;
        info.paints = r->paints.load (std::memory_order_relaxed);
        info.timerRunning = r->timer != nullptr && r->timer->isTimerRunning();
        info.appliedHz = r->appliedHz;
        out.push_back (info);
    }

    return out;
}

void AnimationPolicy::resetPaintCounts()
{
    for (auto& [c, r] : registry)
    {
        juce::ignoreUnused (c);
        r->paints.store (0, std::memory_order_relaxed);
    }
}

//==============================================================================
AnimationPolicy::Registration::Registration (juce::Component& o, MotionClass cls, const char* n,
                                             std::function<void()> changeFn,
                                             std::function<void()> staticPollFn)
    : owner (o), motionClass (cls), name (n),
      onPolicyChange (std::move (changeFn)), onStaticPoll (std::move (staticPollFn))
{
    auto& policy = AnimationPolicy::get();
    policy.registry.emplace (&owner, this);
    policy.addListener (this);
    showingWatcher = std::make_unique<ShowingWatcher> (*this);

    if (! policy.showingSweep.isTimerRunning())
        policy.showingSweep.startTimerHz (2);

    apply();
}

AnimationPolicy::Registration::~Registration()
{
    showingWatcher = nullptr;

    auto& policy = AnimationPolicy::get();
    policy.removeListener (this);

    const auto range = policy.registry.equal_range (&owner);

    for (auto it = range.first; it != range.second; ++it)
    {
        if (it->second == this)
        {
            policy.registry.erase (it);
            break;
        }
    }

    policy.updateStaticPoll();
}

void AnimationPolicy::Registration::startTimerHz (juce::Timer& t, int hz)
{
    timer = &t;
    requestedHz = juce::jmax (0, hz);
    apply();
}

void AnimationPolicy::Registration::stopTimer()
{
    requestedHz = 0;
    apply();
}

void AnimationPolicy::Registration::apply()
{
    const int hz = requestedHz > 0 ? AnimationPolicy::get().frameRateHz (motionClass, requestedHz) : 0;
    appliedHz = hz;

    /*  At Off a Decorative or Transition component is buffered to an image, so
        a neighbour's repaint (a meter under an overlay, say) reuses the cache
        instead of calling its paint(): it paints only when it changes itself. */
    const bool buffer = motionClass != LiveReadout && AnimationPolicy::get().getMotion() == MotionLevel::Off;

    if (buffer != buffered)
    {
        buffered = buffer;
        owner.setBufferedToImage (buffer);
    }

    /*  A component in an on-screen window that is not showing (another tab, a
        collapsed parent) has nothing to draw: its timer stops until it shows
        again (ShowingWatcher). Off-screen components - tests, an editor not yet
        attached to a window - keep the policy's rate. */
    hidden = computeHidden();

    if (timer != nullptr)
    {
        if (hz > 0 && ! hidden)
        {
            if (! timer->isTimerRunning() || timer->getTimerInterval() != juce::jmax (1, 1000 / hz))
                timer->startTimerHz (hz);
        }
        else
        {
            timer->stopTimer();
        }
    }

    AnimationPolicy::get().updateStaticPoll();
}

bool AnimationPolicy::Registration::computeHidden() const
{
    auto* top = owner.getTopLevelComponent();

    if (top != nullptr && top->isOnDesktop())
        return ! isShowingFast (owner);

    /*  A top level that is itself an editor is an editor not (yet) on the desktop:
        still being built, or hosted by a test. The owner is attached to it, not
        detached, whatever other editor windows exist (a leaked or concurrent one
        made the browser's hover timer stop, so PB-30's hover preview never began). */
    if (dynamic_cast<juce::AudioProcessorEditor*> (top) != nullptr)
        return false;

    /*  Not in any window. While an editor window is open that means detached
        from it - an overlay that is closed, a panel parked out of its viewport -
        so there is nothing to draw. With no window open (the tests, an editor
        still being built) the policy's rate stands. */
    return AnimationPolicy::isEditorWindowOpen();
}

bool AnimationPolicy::isShowingFast (const juce::Component& c)
{
    const juce::Component* top = &c;

    for (; top != nullptr; top = top->getParentComponent())
    {
        if (! top->isVisible())
            return false;

        if (top->getParentComponent() == nullptr)
            break;
    }

    auto* peer = top != nullptr ? top->getPeer() : nullptr;

    if (peer == nullptr)
        return false;

    static juce::ComponentPeer* cachedPeer = nullptr;
    static juce::uint32 checkedAt = 0;
    static bool minimised = false;
    const auto now = juce::Time::getMillisecondCounter();

    if (peer != cachedPeer || checkedAt == 0 || now - checkedAt >= 250)
    {
        cachedPeer = peer;
        checkedAt = now;
        minimised = peer->isMinimised();
    }

    return ! minimised;
}

bool AnimationPolicy::isEditorWindowOpen()
{
    // Asked once per detached registration by the sweep: the answer is held for
    // 100 ms (message thread only).
    static juce::uint32 checkedAt = 0;
    static bool open = false;
    const auto now = juce::Time::getMillisecondCounter();

    if (checkedAt != 0 && now - checkedAt < 100)
        return open;

    checkedAt = now;
    open = false;

    // A handful of desktop windows at most; the editor is the window itself in a
    // plugin host and a child or grandchild of it in the standalone app.
    std::function<bool (juce::Component&, int)> holdsEditor = [&] (juce::Component& c, int depth)
    {
        if (dynamic_cast<juce::AudioProcessorEditor*> (&c) != nullptr)
            return true;

        if (depth > 0)
            for (auto* child : c.getChildren())
                if (holdsEditor (*child, depth - 1))
                    return true;

        return false;
    };

    auto& desktop = juce::Desktop::getInstance();

    for (int i = 0; i < desktop.getNumComponents() && ! open; ++i)
        if (auto* window = desktop.getComponent (i); window != nullptr && window->isVisible() && holdsEditor (*window, 3))
            open = true;

    return open;
}

void AnimationPolicy::sweepShowing()
{
    if (registry.empty())
    {
        showingSweep.stopTimer();
        return;
    }

    // Copy first: apply() may let a callback add or remove registrations.
    std::vector<Registration*> moved;

    for (const auto& [c, r] : registry)
    {
        juce::ignoreUnused (c);

        if (r->computeHidden() != r->hidden)
            moved.push_back (r);
    }

    for (auto* r : moved)
        r->apply();
}

void AnimationPolicy::Registration::motionPolicyChanged()
{
    apply();

    if (onPolicyChange)
        onPolicyChange();
}

} // namespace luthier
