#include "TestFramework.h"
#include "../ReferencePedals/Board.h"
#include "../ReferencePedals/BoardModel.h"
#include "../ReferencePedals/PedalRegistry.h"
#include "../ReferencePedals/PedalPool.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

using namespace luthier::reference;

namespace
{
constexpr int blockSize = 64;
constexpr double rate = 48000.0;

enum class FirstWrite { none, model, host };

using StereoBlock = std::array<std::array<double, blockSize>, 2>;

std::vector<StereoBlock> renderFirstWrite (luthier::tests::TestContext& ctx, const PedalInstance& instance,
                                          const BoardSettings& settings, const PedalDesc& descriptor, FirstWrite source)
{
    Board board;
    CHECK (board.setAssetStore (nullptr));
    board.prepare (rate, blockSize);
    juce::String error;
    if (! board.model().replaceAll ({ instance }, settings, &error))
    {
        CHECK_MSG (false, instance.modelId + ": " + error.toStdString());
        return {};
    }

    const auto lanes = PedalRegistry::buildLaneMap (descriptor);
    HostAutomationSnapshot host;
    for (int lane = 0; lane < lanes.numLanes; ++lane)
    {
        const auto param = lanes.laneToParam[lane];
        const float value = instance.params[static_cast<size_t> (param)] < 0.5f ? 0.75f : 0.25f;
        if (source == FirstWrite::model)
            CHECK_MSG (board.model().apply (cmd::SetParam { instance.instanceId, param, value }), instance.modelId);
        if (source == FirstWrite::host)
        {
            // Three board fields, followed by slot zero's enable and its parameter lanes.
            const auto field = static_cast<size_t> (4 + lane);
            host.values[field] = value;
            host.serials[field] = 1;
        }
    }
    board.setHostAutomation (host);

    // Same non-silent stereo input and instance seed for all three independent boards.
    std::vector<StereoBlock> audio (64);
    juce::MidiBuffer input, output;
    bool finite = true;
    for (size_t block = 0; block < audio.size(); ++block)
    {
        auto& stereo = audio[block];
        for (int i = 0; i < blockSize; ++i)
        {
            const auto frame = static_cast<double> (block * blockSize + static_cast<size_t> (i));
            stereo[0][static_cast<size_t> (i)] = 0.25 * std::sin (frame * 0.031);
            stereo[1][static_cast<size_t> (i)] = 0.19 * std::cos (frame * 0.043);
        }
        board.beginBlock (input, {}, blockSize);
        board.processStereo (stereo[0].data(), stereo[1].data(), blockSize, instance.placement);
        board.endBlock (output);
        for (const auto& channel : stereo)
            finite = finite && std::all_of (channel.begin(), channel.end(), [] (double sample) { return std::isfinite (sample); });
    }
    CHECK_MSG (finite, instance.modelId + ": nonfinite render");
    CHECK_MSG (board.readPedalMeters (0).present, instance.modelId);
    return audio;
}

bool sameSamples (const std::vector<StereoBlock>& lhs, const std::vector<StereoBlock>& rhs)
{
    if (lhs.size() != rhs.size() || lhs.empty()) return false;
    for (size_t block = 0; block < lhs.size(); ++block)
        for (size_t channel = 0; channel < 2; ++channel)
            if (std::memcmp (lhs[block][channel].data(), rhs[block][channel].data(), blockSize * sizeof (double)) != 0)
                return false;
    return true;
}

// Outside the Board on purpose: a fresh Board runtime replays every non-engage
// parameter on its first block anyway, so two Board renders cannot differ by it.
std::vector<StereoBlock> renderPooled (luthier::tests::TestContext& ctx, const PedalInstance& instance,
                                       const PedalDesc& descriptor, bool writeAgain)
{
    PedalPool pool;
    CHECK (pool.setAssetStore (nullptr));
    pool.prepare (rate, blockSize);
    juce::String error;
    const auto runtime = pool.acquire (instance, error);
    CHECK_MSG (runtime != nullptr, instance.modelId + ": " + error.toStdString());
    if (! runtime) return {};

    if (writeAgain)
        for (int i = 0; i < descriptor.numParams; ++i)
            if (! descriptor.params[i].has (PF_Engage))
                runtime->writeParam (i, instance.params[static_cast<size_t> (i)]);

    // Long enough for a default delay time to reach the output.
    std::vector<StereoBlock> audio (512);
    for (size_t block = 0; block < audio.size(); ++block)
    {
        auto& stereo = audio[block];
        for (int i = 0; i < blockSize; ++i)
        {
            const auto frame = static_cast<double> (block * blockSize + static_cast<size_t> (i));
            stereo[0][static_cast<size_t> (i)] = 0.25 * std::sin (frame * 0.031);
            stereo[1][static_cast<size_t> (i)] = 0.19 * std::cos (frame * 0.043);
        }
        runtime->pedal->process (stereo[0].data(), stereo[1].data(), blockSize);
    }
    return audio;
}
}

LUTHIER_TEST (RefPedalRegisteredReplay, hostWritesMatchModelWritesAndRepeatedWritesAreInert)
{
    PedalRegistry::TestScope registry;
    PedalRegistry::registerAll();
    const auto descriptors = PedalRegistry::all();
    CHECK (! descriptors.empty());
    BoardSettings settings;
    settings.enabled = true;

    for (const auto* desc : descriptors)
    {
        PedalInstance instance;
        instance.instanceId = juce::Uuid ("10000000000000000000000000000001");
        instance.modelId = desc->modelId;
        instance.modelRevision = desc->revision;
        instance.slot = 0;
        for (int i = 0; i < desc->numParams; ++i)
            instance.params[static_cast<size_t> (i)] = static_cast<float> (desc->params[i].defaultNormalised());
        instance.extras = new juce::DynamicObject();
        instance.extras.getDynamicObject()->setProperty ("unrecognisedKey", 135.0);

        const auto once = renderPooled (ctx, instance, *desc, false);
        const auto twice = renderPooled (ctx, instance, *desc, true);
        CHECK_MSG (sameSamples (once, twice), instance.modelId + ": writing the saved values again changed the audio");

        if (PedalRegistry::buildLaneMap (*desc).numLanes == 0) continue;
        const auto untouched = renderFirstWrite (ctx, instance, settings, *desc, FirstWrite::none);
        const auto model = renderFirstWrite (ctx, instance, settings, *desc, FirstWrite::model);
        const auto host = renderFirstWrite (ctx, instance, settings, *desc, FirstWrite::host);
        CHECK_MSG (sameSamples (model, host), instance.modelId + ": model and host rendered different samples");
        CHECK_MSG (! sameSamples (model, untouched), instance.modelId + ": parameter changes had no audible effect");
    }
}
