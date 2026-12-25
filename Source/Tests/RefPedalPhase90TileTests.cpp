/*  The four-stage phaser renders whole tiles and works on several frames at
    once. How a host cuts its blocks must not be audible: every partition has to
    match a render that hands over one frame at a time, which takes the plain
    frame-by-frame path.
*/

#include "TestFramework.h"
#include "../ReferencePedals/Models/mxr_phase90_script.h"

#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace luthier::tests { long allocationsOnThisThread() noexcept; }

namespace
{
using luthier::reference::TimeInfo;
using luthier::reference::models::MxrPhase90Script;

enum class Entry { direct, board };

struct Stereo
{
    std::vector<double> left, right;
    long allocations = 0;   ///< Made on this thread while rendering.
};

/** Input with silence, tiny values, overloads and bad samples among the noise. */
Stereo makeInput (int frames)
{
    juce::Random random (90210);
    Stereo audio;
    for (int i = 0; i < frames; ++i)
        for (auto* channel : { &audio.left, &audio.right })
        {
            double x = 1.6 * random.nextDouble() - 0.8;
            const int section = (i / 97) % 9;
            if (section == 2) x = 0.0;
            if (section == 4) x *= 1.0e-30;
            if (section == 6) x *= 40.0;
            if (section == 7 && i % 31 == 0)
                x = i % 2 == 0 ? std::numeric_limits<double>::infinity()
                               : std::numeric_limits<double>::quiet_NaN();
            channel->push_back (x);
        }
    return audio;
}

/** Applies the control changes that fall on this frame. */
void automate (MxrPhase90Script& pedal, int frame)
{
    switch (frame)
    {
        case 200:  pedal.setParam (0, 0.9f);  break;   // speed ramp
        case 333:  pedal.setParam (3, 0.4f);  break;   // depth ramp
        case 401:  pedal.setParam (8, 0.7f);  break;   // right phase ramp
        case 777:  pedal.setEnabled (false);  break;
        case 1390: pedal.setEnabled (true);   break;
        case 1500: pedal.setParam (4, 0.3f);  break;   // wet trim ramp
        case 1801: pedal.setParam (2, 1.0f);  break;   // variant with feedback
        case 2203: pedal.setParam (12, 1.0f); break;   // mono sum
        case 2505: pedal.setParam (2, 0.0f);  break;
        case 2600: pedal.setParam (11, 1.0f); break;   // hiss
        case 2803: pedal.setParam (6, 1.0f);  break;   // tempo sync
        case 3001: pedal.reset();             break;
        default: break;
    }
}

constexpr int kEvents[] { 0, 200, 333, 401, 777, 1390, 1500, 1801, 2203, 2505, 2600, 2803, 3001 };

Stereo render (double rate, Entry entry, const std::vector<int>& partition, const Stereo& source)
{
    auto pedal = std::make_unique<MxrPhase90Script>();
    pedal->setEnabled (true);
    pedal->prepare (rate, 4096, 1);
    TimeInfo time;
    time.valid = time.playing = true;
    time.bpm = 97.0;
    pedal->setTime (time);

    Stereo audio = source;
    const int frames = (int) audio.left.size();
    const auto allocations = luthier::tests::allocationsOnThisThread();
    for (int frame = 0, turn = 0; frame < frames; ++turn)
    {
        int count = juce::jmin (partition[(size_t) turn % partition.size()], frames - frame);
        for (const int event : kEvents)
            if (event > frame)
                count = juce::jmin (count, event - frame);
        automate (*pedal, frame);
        if (entry == Entry::direct)
            pedal->process (audio.left.data() + frame, audio.right.data() + frame, count);
        else
            pedal->processForBoard (audio.left.data() + frame, audio.right.data() + frame, count);
        frame += count;
    }
    audio.allocations = luthier::tests::allocationsOnThisThread() - allocations;
    return audio;
}

double largestDifference (const Stereo& a, const Stereo& b)
{
    double largest = 0.0;
    for (size_t i = 0; i < a.left.size(); ++i)
        for (const double difference : { a.left[i] - b.left[i], a.right[i] - b.right[i] })
        {
            if (! std::isfinite (difference))
                return std::numeric_limits<double>::infinity();
            largest = juce::jmax (largest, std::abs (difference));
        }
    return largest;
}
}

LUTHIER_TEST (RefPedalPhase90Tile, everyPartitionMatchesFrameByFrame)
{
    // Fused multiply-add may be placed differently in the two paths on other
    // architectures. On x86 the arithmetic is the same and so are the bits.
   #if JUCE_INTEL
    constexpr double tolerance = 0.0;
   #else
    constexpr double tolerance = 1.0e-12;
   #endif

    const auto source = makeInput (3600);
    // 16 kHz lies below the sweep table's range and uses the circuit formula.
    for (const double rate : { 16000.0, 44100.0, 48000.0, 192000.0 })
        for (const auto entry : { Entry::direct, Entry::board })
        {
            const auto expected = render (rate, entry, { 1 }, source);
            for (const std::vector<int>& partition : std::vector<std::vector<int>> {
                     { 3 }, { 4 }, { 5 }, { 31 }, { 32 }, { 33 }, { 64 }, { 128 }, { 1, 37, 8, 100, 2 }, { 4096 } })
            {
                const auto actual = render (rate, entry, partition, source);
                const double difference = largestDifference (expected, actual);
                CHECK_MSG (difference <= tolerance,
                           juce::String (rate) + " Hz, blocks of " + juce::String (partition.front())
                               + ": largest difference " + juce::String (difference, 18));
                CHECK (actual.allocations == 0);
            }
        }
}

LUTHIER_TEST (RefPedalPhase90Tile, sharedChannelBufferMatchesTheRightOutput)
{
    const auto source = makeInput (512);
    MxrPhase90Script separate, shared;
    for (auto* pedal : { &separate, &shared })
    {
        pedal->setParam (8, 0.5f);
        pedal->setEnabled (true);
        pedal->prepare (48000.0, 512, 1);
    }
    auto left = source.left, right = source.left, both = source.left;
    separate.process (left.data(), right.data(), 512);
    shared.process (both.data(), both.data(), 512);
    CHECK (both == right);
}
