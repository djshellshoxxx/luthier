// IPedal::extraOverridesInitialParam lets loaded extra state win over the
// first-block parameter replay. Only an opted-in model may notice it: every
// registered model must render the same bits as it does without the hook.
#include "TestFramework.h"
#include <array>
#include <cstring>
#include "../ReferencePedals/Board.h"
#include "../ReferencePedals/BoardModel.h"
#include "../ReferencePedals/ExtraState.h"
#include "../ReferencePedals/Models/boss_rc5.h"
#include "../ReferencePedals/PedalRegistry.h"
#include "../ReferencePedals/ReleaseCatalogue.h"
#include "../ReferencePedals/TopologyCompiler.h"

using namespace luthier::reference;

namespace
{
constexpr double hookRate = 48000.0;
constexpr int hookBlock = 64;

// Forwards every IPedal call except the hook, so the compiler sees the base
// class answer: exactly the board behaviour from before the hook existed.
class WithoutHook final : public IPedal
{
public:
    explicit WithoutHook (std::unique_ptr<IPedal> pedal) : inner (std::move (pedal)) { latest = this; }
    ~WithoutHook() override { if (latest == this) latest = nullptr; }

    const PedalDesc& desc() const noexcept override { return inner->desc(); }
    void prepare (double rate, int block, int policy) override { inner->prepare (rate, block, policy); }
    void setServices (const PedalServices& services) override { inner->setServices (services); }
    uint64_t getPreparedMemoryBytes() const noexcept override
    {
        const auto bytes = inner->getPreparedMemoryBytes();
        return bytes == kUnknownPreparedMemoryBytes ? bytes : bytes + sizeof (*this);
    }
    void reset() noexcept override { inner->reset(); }
    void process (double* l, double* r, int n) noexcept override { inner->process (l, r, n); }
    void processForBoard (double* l, double* r, int n) noexcept override { inner->processForBoard (l, r, n); }
    bool processWithWetResidual (double* l, double* r, double* wl, double* wr, int n) noexcept override
    { return inner->processWithWetResidual (l, r, wl, wr, n); }
    void setSidechain (const double* l, const double* r, int n) noexcept override { inner->setSidechain (l, r, n); }
    void setParam (int index, float value) noexcept override { inner->setParam (index, value); }
    float getParam (int index) const noexcept override { return inner->getParam (index); }
    void processBypass (double* l, double* r, int n) noexcept override { inner->processBypass (l, r, n); }
    void setEnabled (bool enabled) noexcept override { inner->setEnabled (enabled); }
    int getLatencySamples() const noexcept override { return inner->getLatencySamples(); }
    float getTailEnergyDb() const noexcept override { return inner->getTailEnergyDb(); }
    void setTime (const TimeInfo& time) noexcept override { inner->setTime (time); }
    void onTransport (TransportEvent event, int offset) noexcept override { inner->onTransport (event, offset); }
    void onMidi (const MidiEvent& event) noexcept override { inner->onMidi (event); }
    int drainMidiOut (MidiEvent* events, int cap) noexcept override { return inner->drainMidiOut (events, cap); }
    void onFoot (const FootEvent& event) noexcept override { inner->onFoot (event); }
    bool footControlsEngagement() const noexcept override { return inner->footControlsEngagement(); }
    bool consumeEngageToggle() noexcept override { return inner->consumeEngageToggle(); }
    PedalUiMeters readUiMeters() const noexcept override { return inner->readUiMeters(); }
    void setExpression (int jack, float value) noexcept override { inner->setExpression (jack, value); }
    bool isStateless() const noexcept override { return inner->isStateless(); }
    bool outputsDualMono() const noexcept override { return inner->outputsDualMono(); }
    void saveExtra (juce::var& extra) const override { inner->saveExtra (extra); }
    void loadExtra (const juce::var& extra) override { inner->loadExtra (extra); }

    static inline WithoutHook* latest = nullptr;

private:
    std::unique_ptr<IPedal> inner;
};

// The registry factory and estimator are plain function pointers. These hold
// one pedal built from the real registry and its measured memory requirement.
std::unique_ptr<IPedal> pendingInner;
PreparedMemoryRequirement pendingMemory;

std::unique_ptr<IPedal> makeWithoutHook()
{
    if (! pendingInner)
        return {};
    return std::make_unique<WithoutHook> (std::move (pendingInner));
}
PreparedMemoryRequirement withoutHookMemory (double, int, int, const float*) noexcept { return pendingMemory; }

PedalInstance makeInstance (const PedalDesc& desc, juce::var extras)
{
    PedalInstance instance;
    instance.instanceId = juce::Uuid ("20000000000000000000000000000001");
    instance.modelId = desc.modelId;
    instance.modelRevision = desc.revision;
    instance.slot = 0;
    for (int i = 0; i < desc.numParams; ++i)
        instance.params[static_cast<size_t> (i)] = static_cast<float> (desc.params[i].defaultNormalised());
    instance.extras = std::move (extras);
    return instance;
}

struct Rendered
{
    std::vector<double> samples;
    double bpm = 0;
    juce::String extras;
    bool complete = false;
};

bool sameBits (const Rendered& a, const Rendered& b)
{
    return a.complete && b.complete && a.samples.size() == b.samples.size() && ! a.samples.empty()
        && std::memcmp (a.samples.data(), b.samples.data(), a.samples.size() * sizeof (double)) == 0
        && std::memcmp (&a.bpm, &b.bpm, sizeof (double)) == 0 && a.extras == b.extras;
}

// First block, a model edit, a host write and a republished plan, all after a load.
Rendered renderBoard (luthier::tests::TestContext& ctx, const PedalInstance& instance, const PedalDesc& desc, int blocks, bool edits)
{
    Rendered result;
    Board board;
    CHECK (board.setAssetStore (nullptr));
    board.prepare (hookRate, hookBlock);
    BoardSettings settings;
    settings.enabled = true;
    juce::String error;
    if (! board.model().replaceAll ({ instance }, settings, &error))
    {
        CHECK_MSG (false, instance.modelId + ": " + error.toStdString());
        return result;
    }

    const auto lanes = PedalRegistry::buildLaneMap (desc);
    HostAutomationSnapshot host;
    juce::MidiBuffer in, out;
    for (int block = 0; block < blocks; ++block)
    {
        if (edits && lanes.numLanes > 0 && block == blocks / 4)
            CHECK (board.model().apply (cmd::SetParam { instance.instanceId, lanes.laneToParam[0], 0.6f }));
        if (edits && lanes.numLanes > 0 && block == blocks / 2)
        {
            // Three board fields and slot zero's enable come before its lanes.
            const auto field = static_cast<size_t> (4 + lanes.numLanes - 1);
            host.values[field] = 0.35f;
            host.serials[field] = 1;
            board.setHostAutomation (host);
        }
        if (edits && block == 3 * blocks / 4)
            CHECK (board.model().apply (cmd::SetTrim { instance.instanceId, -3.f, 2.f }));

        std::array<double, hookBlock> left, right;
        for (int i = 0; i < hookBlock; ++i)
        {
            const double frame = block * hookBlock + i;
            left[static_cast<size_t> (i)] = 0.25 * std::sin (frame * 0.029);
            right[static_cast<size_t> (i)] = 0.2 * std::cos (frame * 0.047);
        }
        board.beginBlock (in, {}, hookBlock);
        board.processStereo (left.data(), right.data(), hookBlock, instance.placement);
        board.endBlock (out);
        result.samples.insert (result.samples.end(), left.begin(), left.end());
        result.samples.insert (result.samples.end(), right.begin(), right.end());
    }
    result.bpm = board.readPedalMeters (0).model.bpm;

    std::vector<PedalInstance> captured;
    board.model().snapshot (captured, settings);
    if (captured.size() == 1 && BoardState::canonicalJson (captured.front().extras, result.extras, &error))
        result.complete = true;
    CHECK_MSG (result.complete, instance.modelId + ": " + error.toStdString());

    // BoardEngine keeps the object a pedal edited in place. For a pedal that never
    // removes a field that equals the field-by-field overlay it used before.
    if (auto* pedal = WithoutHook::latest)
    {
        auto overlay = instance.extras.clone(), saved = instance.extras.clone();
        pedal->saveExtra (saved);
        if (auto* target = overlay.getDynamicObject(); target && saved.getDynamicObject())
            for (const auto& property : saved.getDynamicObject()->getProperties())
                setExactExtraProperty (*target, property.name, property.value);
        else
            overlay = saved.clone();
        juce::String expected;
        CHECK (BoardState::canonicalJson (overlay, expected, &error));
        if (instance.modelId != "boss-rc5")
            CHECK_MSG (expected == result.extras, instance.modelId + ": captured extra state changed");
    }
    return result;
}

Rendered renderWithoutHook (luthier::tests::TestContext& ctx, const PedalInstance& instance, const PedalDesc& desc, int blocks, bool edits)
{
    pendingInner = PedalRegistry::make (desc.modelId);
    pendingMemory = PedalRegistry::memoryRequirement (desc.modelId, hookRate, hookBlock, 2, instance.params.data());
    if (pendingMemory.ownedBytes != kUnknownPreparedMemoryBytes)
        pendingMemory.ownedBytes += sizeof (WithoutHook);
    const auto copy = desc; // the nested scope replaces the registry that owns desc
    PedalRegistry::TestScope scope;
    CHECK (PedalRegistry::add (copy, makeWithoutHook, withoutHookMemory));
    return renderBoard (ctx, instance, copy, blocks, edits);
}

juce::var tapExtras()
{
    juce::var extras (new juce::DynamicObject());
    extras.getDynamicObject()->setProperty ("rc5TapTempoBpm", 135.0);
    extras.getDynamicObject()->setProperty ("vendorExtension", "keep");
    return extras;
}
}

LUTHIER_TEST (RefPedalExtraOverrideHook, everyRegisteredModelRendersTheSameBitsAsWithoutTheHook)
{
    PedalRegistry::TestScope registry;
    PedalRegistry::registerAll();
    std::vector<PedalDesc> models;
    for (const auto* desc : PedalRegistry::all())
        models.push_back (*desc);
    CHECK (models.size() >= 2);

    juce::Random random (0x5ca1ab1e);
    for (const auto& desc : models)
        for (int variation = 0; variation < 4; ++variation)
        {
            auto instance = makeInstance (desc, variation % 2 == 0 ? juce::var() : tapExtras());
            if (variation >= 2)
                for (int i = 0; i < desc.numParams; ++i)
                    if (! desc.params[i].has (PF_Engage) && desc.params[i].kind != ParamKind::Trigger
                        && desc.params[i].kind != ParamKind::Momentary)
                        instance.params[static_cast<size_t> (i)] = random.nextFloat();

            const auto label = instance.modelId + " variation " + std::to_string (variation);
            const auto actual = renderBoard (ctx, instance, desc, 96, true);
            const auto before = renderWithoutHook (ctx, instance, desc, 96, true);
            CHECK_MSG (sameBits (actual, before), label + ": the hook changed the render");
        }
}

LUTHIER_TEST (RefPedalExtraOverrideHook, noRegisteredModelOptsInAndEveryInitialValueIsReplayed)
{
    PedalRegistry::TestScope registry;
    PedalRegistry::registerAll();
    BoardSettings settings;
    settings.enabled = true;
    for (const auto* desc : PedalRegistry::all())
    {
        PedalPool pool;
        CHECK (pool.setAssetStore (nullptr));
        pool.prepare (hookRate, hookBlock);
        juce::String error;
        const auto instance = makeInstance (*desc, tapExtras());
        const auto plan = TopologyCompiler::compile ({ instance }, settings, pool, 7, nullptr, error);
        CHECK_MSG (plan && plan->slots[0], instance.modelId + ": " + error.toStdString());
        if (! plan || ! plan->slots[0])
            continue;
        for (int i = 0; i < desc->numParams; ++i)
        {
            CHECK_MSG (! plan->slots[0]->pedal->extraOverridesInitialParam (i), juce::String (desc->params[i].id));
            CHECK_MSG (plan->slots[0]->modelParamSerials[static_cast<size_t> (i)] == 0, juce::String (desc->params[i].id));
        }
    }
}

// Positive control: the comparison above must be able to see the hook act.
LUTHIER_TEST (RefPedalExtraOverrideHook, comparisonDetectsTheOneModelThatOptsIn)
{
    using luthier::reference::models::BossRc5;
    PedalRegistry::TestScope registry;
    CHECK (PedalRegistry::add (BossRc5::descriptor(), +[] () -> std::unique_ptr<IPedal>
        { return std::make_unique<BossRc5>(); }, &BossRc5::prepareMemory));
    const auto desc = BossRc5::descriptor();
    auto instance = makeInstance (desc, tapExtras());
    instance.params[BossRc5::SyncClock] = 1;
    instance.params[BossRc5::RhythmOn] = 1;

    const auto actual = renderBoard (ctx, instance, desc, 750, false);
    const auto before = renderWithoutHook (ctx, instance, desc, 750, false);
    CHECK (actual.complete && before.complete);
    CHECK_NEAR (actual.bpm, 135.0, 1e-9);
    CHECK_NEAR (before.bpm, 120.0, 1e-3);
    CHECK (actual.samples != before.samples);
    CHECK (! sameBits (actual, before));

    // Without saved tap tempo there is nothing to override, so nothing differs.
    instance.extras = juce::var();
    CHECK (sameBits (renderBoard (ctx, instance, desc, 750, true), renderWithoutHook (ctx, instance, desc, 750, true)));
}

LUTHIER_TEST (RefPedalExtraOverrideHook, tapTempoLooperStaysOutOfTheRegistryAndCatalogue)
{
    PedalRegistry::TestScope registry;
    PedalRegistry::registerAll();
    CHECK (PedalRegistry::find ("boss-rc5") == nullptr);
    CHECK (PedalRegistry::make ("boss-rc5") == nullptr);
    CHECK (! ReleaseCatalogue::offers ("boss-rc5"));
    for (const auto* desc : PedalRegistry::all())
        CHECK (! juce::String (desc->paramPrefix).startsWith ("boss_rc5"));
}
