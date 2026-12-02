// Linux comparison probe. Stdout is native-endian IEEE 754 binary64.
#include "Source/ReferencePedals/Models/mxr_phase90_script.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

namespace
{
using namespace luthier::reference;
static_assert (sizeof (double) == 8 && std::numeric_limits<double>::is_iec559);

class SeededInput
{
public:
    double next()
    {
        state = 1664525u * state + 1013904223u;
        return static_cast<double> (state) / 4294967296.0;
    }

private:
    std::uint32_t state = 73;
};

enum class Entry { direct, board };

bool writeValues (const double* values, std::size_t count)
{
    if (std::fwrite (values, sizeof (double), count, stdout) == count)
        return true;

    std::perror ("Writing phaser stream");
    return false;
}

bool renderCase (double rate, Entry entry, float stereoPhase)
{
    constexpr std::array<int, 7> sizes { 1, 4, 16, 37, 64, 512, 2048 };
    constexpr int maxBlock = 2048;
    models::MxrPhase90Script pedal;
    pedal.setEnabled (true);
    pedal.setParam (8, stereoPhase);
    pedal.prepare (rate, maxBlock, 1);

    SeededInput input;
    std::array<double, maxBlock> left{}, right{};
    for (int block = 0; block < 96; ++block)
    {
        const int count = sizes[static_cast<std::size_t> (block) % sizes.size()];
        if (block == 20) pedal.setParam (2, 1);   // Block variant
        if (block == 23) pedal.setParam (6, 1);   // Tempo sync
        if (block == 35) pedal.setParam (12, 1);  // Mono sum
        if (block == 66) pedal.setParam (11, 1);  // Hiss

        if (block % 5 == 0)
        {
            const auto parameter = static_cast<int> (input.next() * 13);
            pedal.setParam (parameter, static_cast<float> (input.next()));
            pedal.setExpression (0, static_cast<float> (input.next()));
            pedal.setEnabled (input.next() > 0.2);
        }

        TimeInfo time;
        time.valid = time.playing = true;
        time.ppq = 0.13 * block;
        time.bpm = 83.0 + block;
        pedal.setTime (time);

        for (int i = 0; i < count; ++i)
        {
            // Silent blocks still advance the same two draws per frame.
            left[i] = 2.0 * input.next() - 1.0;
            right[i] = 2.0 * input.next() - 1.0;
            if (block % 17 == 0)
                left[i] = right[i] = 0.0;
        }

        if (entry == Entry::direct)
            pedal.process (left.data(), right.data(), count);
        else
            pedal.processForBoard (left.data(), right.data(), count);

        const double phase = pedal.modulationPhase();
        for (int i = 0; i < count; ++i)
            if (! std::isfinite (left[i]) || ! std::isfinite (right[i]))
            {
                std::fprintf (stderr, "Non-finite audio at %.0f Hz, block %d, sample %d\n", rate, block, i);
                return false;
            }

        if (! std::isfinite (phase))
        {
            std::fprintf (stderr, "Non-finite oscillator phase at %.0f Hz, block %d\n", rate, block);
            return false;
        }

        if (! writeValues (left.data(), count) || ! writeValues (right.data(), count)
            || ! writeValues (&phase, 1))
            return false;
    }
    return true;
}
}

int main()
{
    for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
        for (auto entry : { Entry::direct, Entry::board })
            for (float phase : { 0.0f, 0.5f, 1.0f })
                if (! renderCase (rate, entry, phase))
                    return 1;

    // A short final write can fail only when stdio flushes its buffer.
    if (std::fflush (stdout) != 0 || std::ferror (stdout) != 0)
    {
        std::perror ("Flushing phaser stream");
        return 1;
    }
    return 0;
}
