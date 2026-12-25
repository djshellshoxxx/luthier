#include "GuitarProRhythm.h"

#include <algorithm>

namespace luthier
{

namespace
{
    constexpr int kLongest = 336;   // a double-dotted whole note

    std::vector<GuitarProLength> makeLengths()
    {
        struct Value { int ticks; const char* name; };
        std::vector<GuitarProLength> all;

        for (const auto& v : { Value { 192, "Whole" }, { 96, "Half" }, { 48, "Quarter" }, { 24, "Eighth" },
                               { 12, "16th" }, { 6, "32nd" }, { 3, "64th" } })
        {
            all.push_back ({ v.ticks, v.name, 0, false });

            if (v.ticks % 2 == 0)
                all.push_back ({ v.ticks * 3 / 2, v.name, 1, false });

            if (v.ticks % 4 == 0)
                all.push_back ({ v.ticks * 7 / 4, v.name, 2, false });

            all.push_back ({ v.ticks * 2 / 3, v.name, 0, true });
        }

        all.push_back ({ 1, "128th", 0, true });

        // Tried in this order: what needs no tuplet, then the longest.
        std::stable_sort (all.begin(), all.end(), [] (const GuitarProLength& a, const GuitarProLength& b)
        {
            return a.triplet != b.triplet ? ! a.triplet : a.ticks > b.ticks;
        });

        return all;
    }

    struct Raw { int start, end; const ScoreNote* note; };
}

std::vector<GuitarProLength> GuitarProRhythm::split (int ticks)
{
    static const auto lengths = makeLengths();

    // For every total, the length to begin with so that the fewest follow.
    static const auto firstOf = []
    {
        std::array<int, kLongest + 1> first {}, count {};

        for (int n = 1; n <= kLongest; ++n)
        {
            count[(size_t) n] = kLongest;

            for (int i = 0; i < (int) lengths.size(); ++i)
                if (const int t = lengths[(size_t) i].ticks; t <= n && count[(size_t) (n - t)] + 1 < count[(size_t) n])
                {
                    count[(size_t) n] = count[(size_t) (n - t)] + 1;
                    first[(size_t) n] = i;
                }
        }

        return first;
    }();

    std::vector<GuitarProLength> out;

    for (; ticks > kLongest; ticks -= 192)
        out.push_back (lengths[(size_t) firstOf[192]]);

    while (ticks > 0)
    {
        out.push_back (lengths[(size_t) firstOf[(size_t) ticks]]);
        ticks -= out.back().ticks;
    }

    std::stable_sort (out.begin(), out.end(), [] (const GuitarProLength& a, const GuitarProLength& b) { return a.ticks > b.ticks; });
    return out;
}

std::vector<GuitarProBar> GuitarProRhythm::plan (const ScoreTrack& track, int firstMeasure, int lastMeasure)
{
    lastMeasure = juce::jmin (lastMeasure, (int) track.measures.size() - 1);

    if (firstMeasure < 0 || lastMeasure < firstMeasure)
        return {};

    std::vector<GuitarProBar> bars ((size_t) (lastMeasure - firstMeasure + 1));
    std::vector<std::array<std::vector<Raw>, GuitarProBar::numVoices>> raw (bars.size());

    for (size_t b = 0; b < bars.size(); ++b)
    {
        const auto& measure = track.measures[(size_t) firstMeasure + b];
        bars[b].ticks = juce::jmax (1, juce::roundToInt (measure.timeSignatureNumerator * 4.0 * kTicksPerBeat
                                                           / juce::jmax (1, measure.timeSignatureDenominator)));

        for (size_t v = 0; v < measure.voices.size(); ++v)
            for (const auto& note : measure.voices[v].notes)
            {
                const int length = juce::jmax (1, juce::roundToInt (juce::jlimit (0.0, 100000.0, note.durationBeats) * kTicksPerBeat));
                int start = juce::jlimit (0, bars[b].ticks, juce::roundToInt (note.startBeat * kTicksPerBeat));
                const bool early = start == bars[b].ticks && b + 1 < bars.size();

                if (early)
                    start = 0;

                raw[early ? b + 1 : b][juce::jmin (v, (size_t) GuitarProBar::numVoices - 1)].push_back ({ start, start + length, &note });
            }
    }

    for (size_t b = 0; b < bars.size(); ++b)
        for (size_t v = 0; v < (size_t) GuitarProBar::numVoices; ++v)
        {
            auto& from = raw[b][v];
            auto& beats = bars[b].voices[v];

            std::stable_sort (from.begin(), from.end(), [] (const Raw& a, const Raw& c) { return a.start < c.start; });

            for (const auto& r : from)
            {
                const bool together = ! beats.empty() && r.start <= beats.back().start
                                        && std::none_of (beats.back().notes.begin(), beats.back().notes.end(),
                                                         [&r] (const ScoreNote* n) { return n->stringIndex == r.note->stringIndex; });

                if (together)
                {
                    beats.back().notes.push_back (r.note);
                    beats.back().end = juce::jmax (beats.back().end, r.end);
                    continue;
                }

                // A string struck twice inside one tick takes the next one.
                const int start = beats.empty() ? r.start : juce::jmax (r.start, beats.back().start + 1);
                beats.push_back ({ start, juce::jmax (start + 1, r.end), { r.note } });
            }

            for (size_t i = 0; i < beats.size(); ++i)
            {
                const int limit = i + 1 < beats.size() ? beats[i + 1].start : bars[b].ticks;

                // A gap too short to be a rest is the hand moving on.
                if (beats[i].end > limit - 3 && (i + 1 < beats.size() || beats[i].end <= limit))
                    beats[i].end = limit;
            }
        }

    // What rings over a bar line goes on in the voice of the next bar that leaves it
    // the most room. A tie stays in its voice, so that voice takes its number.
    for (size_t b = 0; b < bars.size(); ++b)
    {
        std::array<bool, GuitarProBar::numVoices> taken {};
        std::array<int, GuitarProBar::numVoices> becomes {};   // the next bar's voice that is renumbered to this one
        becomes.fill (-1);

        for (int number = 0; number < GuitarProBar::numVoices; ++number)
        {
            auto& voice = bars[b].voices[(size_t) number];

            if (voice.empty() || voice.back().end <= bars[b].ticks)
                continue;

            auto& last = voice.back();
            const int rest = last.end - bars[b].ticks;
            last.end = juce::jmax (last.start + 1, bars[b].ticks);

            if (b + 1 >= bars.size())
                continue;

            int best = -1, room = 0;

            for (int v = 0; v < GuitarProBar::numVoices; ++v)
            {
                const auto& next = bars[b + 1].voices[(size_t) v];
                const int free = next.empty() ? rest : next.front().start;

                if (! taken[(size_t) v] && juce::jmin (free, rest) > room)
                {
                    best = v;
                    room = juce::jmin (free, rest);
                }
            }

            if (best < 0)
                continue;

            taken[(size_t) best] = true;
            becomes[(size_t) number] = best;
            last.tiedOut = true;
            auto& next = bars[b + 1].voices[(size_t) best];
            next.insert (next.begin(), GuitarProBeat { 0, room, last.notes, true, false });
        }

        if (b + 1 >= bars.size() || std::none_of (taken.begin(), taken.end(), [] (bool t) { return t; }))
            continue;

        for (const bool sameNumber : { true, false })
            for (int number = 0; number < GuitarProBar::numVoices; ++number)
                for (int v = 0; v < GuitarProBar::numVoices && becomes[(size_t) number] < 0; ++v)
                    if (! taken[(size_t) v] && (v == number || ! sameNumber))
                    {
                        becomes[(size_t) number] = v;
                        taken[(size_t) v] = true;
                    }

        auto renumbered = bars[b + 1].voices;

        for (int number = 0; number < GuitarProBar::numVoices; ++number)
            renumbered[(size_t) number] = std::move (bars[b + 1].voices[(size_t) becomes[(size_t) number]]);

        bars[b + 1].voices = std::move (renumbered);
    }

    return bars;
}

} // namespace luthier
