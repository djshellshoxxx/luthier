// OWNER: WP5
#pragma once
#include "MidiTypes.h"
#include <algorithm>
#include <array>
#include <cmath>
namespace luthier::reference::midi
{
class ClockSync
{
public:
    void prepare (double rate) noexcept { *this = ClockSync {}; sr = rate > 0 ? rate : 48000; }
    void begin (const HostTransport& h, TempoSource s, double internal, int64_t start, RouteOut& out) noexcept
    {
        host = h; source = s; blockStart = start;
        internalBpm = std::isfinite (internal) ? std::clamp (internal, 20., 300.) : 120.;
        const bool valid = h.valid && std::isfinite (h.bpm) && h.bpm > 0 && std::isfinite (h.ppq);
        useHost = valid && (s == TempoSource::Host || (s == TempoSource::Auto && h.playing));
        if (previousHostPlaying && (! useHost || ! h.playing)) emit (TransportEvent::Stop, start, out);
        if (useHost)
        {
            if (h.playing && ! previousHostPlaying) emit (std::abs (h.ppq) < 1e-9 ? TransportEvent::Start : TransportEvent::Continue, start, out);
            else if (h.playing && previousHostValid && std::abs (h.ppq - expectedHostPpq) > .05) emit (TransportEvent::Locate, start, out);
            expectedHostPpq = h.ppq;
        }
        previousHostPlaying = useHost && h.playing; previousHostValid = useHost;
        finish (start, out);
    }
    void event (uint8_t status, uint8_t d1, uint8_t d2, int64_t t, RouteOut& out) noexcept
    {
        if (status == 0xfa) { armed = true; running = false; ticks = 0; located = lost = false; }
        else if (status == 0xfb) { armed = false; running = true; aligned = false; if (! useHost) emit (TransportEvent::Continue, t, out); }
        else if (status == 0xfc) { armed = false; running = false; if (! useHost) emit (TransportEvent::Stop, t, out); }
        else if (status == 0xf2 && ! running)
        { ticks = ((int64_t) d1 + ((int64_t) d2 << 7)) * 6; located = true; }
        else if (status == 0xf8)
        {
            if (lastTick >= 0 && t > lastTick)
            {
                const double d = (double) (t - lastTick);
                if (d >= sr * 60 / (300 * 24) * .5 && d <= sr * 60 / (20 * 24) * 2)
                {
                    intervals[(size_t) (intervalCount % 5)] = d; ++intervalCount;
                    auto sorted = intervals; const int count = std::min (intervalCount, 5);
                    std::sort (sorted.begin(), sorted.begin() + count);
                    const double median = sorted[(size_t) (count / 2)];
                    const double jitter = period > 0 ? std::abs (d - period) / period : 0;
                    stableTicks = jitter < .01 ? stableTicks + 1 : 0;
                    period = period <= 0 ? median : period + (intervalCount < 24 ? .3 : .05) * (median - period);
                    midiBpm = std::clamp (60 * sr / (24 * period), 20., 300.);
                }
            }
            lastTick = t; lost = false;
            if (armed) { running = true; armed = false; ticks = 0; aligned = false; if (! useHost) emit (TransportEvent::Start, t, out); }
            else if (running) { if (located) aligned = false; else ++ticks; } // the first clock after a new position is that position
            if (running) { located = false; if (activeSource == 1) followSong (t); }
        }
    }
    void finish (int64_t end, RouteOut& out) noexcept
    {
        if (lastTick >= 0 && end - lastTick >= (int64_t) (sr * .5)) { lost = true; running = false; stableTicks = 0; }
        const bool midiValid = ! lost && intervalCount >= 1;
        bool useMidi = ! useHost && midiValid && source == TempoSource::MidiClock;
        if (source == TempoSource::Auto && ! useHost && midiValid)
        {
            if (autoCandidateAt < 0) autoCandidateAt = end;
            const auto hysteresis = (int64_t) std::ceil (std::max (sr, 2 * 60 * sr / midiBpm));
            useMidi = activeSource == 1 || end - autoCandidateAt >= hysteresis;
        }
        else autoCandidateAt = -1;
        const int newSource = useHost ? 2 : useMidi ? 1 : 0;
        if (newSource != activeSource) aligned = false; // the next clock says where the song is
        activeSource = newSource;
        const double target = useHost ? host.bpm : useMidi ? midiBpm : internalBpm;
        // The canonical block time always refers to its first sample. Advancing
        // the timeline is analytic, so a tempo glide is independent of partitions.
        if (end == blockStart)
        {
            advance (end);
            if (useHost) phase = host.ppq;
            changeTempo (target, end);
            blockBpm = currentBpm; blockPpq = phase;
        }
        else { changeTempo (target, end); advance (end); }
        out.time.bpm = blockBpm;
        out.time.ppq = blockPpq;
        out.time.playing = useHost ? host.playing : useMidi && running;
        out.time.valid = true; // the internal oscillator is a valid fallback
        out.time.clockLocked = useMidi && stableTicks >= 48;
        out.time.sample = blockStart;
        if (useHost) expectedHostPpq = host.ppq + (double) (end - blockStart) * host.bpm / (60 * sr);
    }
    void setInternalTempo (double bpm, int64_t sample) noexcept
    {
        if (! std::isfinite (bpm)) return;
        internalBpm = std::clamp (bpm,20.,300.);
        if (activeSource == 0) changeTempo (internalBpm, sample);
    }
    bool isRunning() const noexcept { return running; }
    bool isLost() const noexcept { return lost; }
    static double division (int i) noexcept
    {
        constexpr double d[] { 4,2,4./3,3,1,2./3,1.5,.5,1./3,.75,.25,1./6,.375,.125,8,.75 };
        return d[std::clamp (i, 0, 15)];
    }
    double tap (int64_t t) noexcept
    {
        const bool external = source == TempoSource::Host || source == TempoSource::MidiClock
            || (source == TempoSource::Auto && (useHost || (! lost && intervalCount >= 1)));
        if (external) { tapCount = 0; lastTap = -1; return internalBpm; }
        if (lastTap < 0 || t - lastTap > sr * 2) { tapCount = 0; lastTap = t; return internalBpm; }
        const double d = (double) (t - lastTap); lastTap = t;
        if (d < sr * .2 || d > sr * 3) return internalBpm;
        if (tapCount == 3) { taps[0] = taps[1]; taps[1] = taps[2]; tapCount = 2; }
        taps[(size_t) tapCount++] = d;
        double sum = 0, weights = 0;
        for (int i = 0; i < tapCount; ++i) { sum += taps[(size_t) i] * (i + 1); weights += i + 1; }
        internalBpm = std::clamp (60 * sr * weights / sum, 20., 300.); return internalBpm;
    }
private:
    // 3.3, 3.5: the beat comes from the clocks counted since Start or the song
    // position. It jumps there once, then leans on the count, so that errors of
    // the tempo estimate do not add up and a late clock is hardly heard.
    void followSong (int64_t t) noexcept
    {
        advance (t);
        const double beat = (double) ticks / 24.;
        if (! aligned || std::abs (beat - phase) > .25) { phase = beat; aligned = true; }
        else phase += .1 * (beat - phase);
    }
    void advance (int64_t sample) noexcept
    {
        if (! phaseInitialised) { phaseSample = sample; phaseInitialised = true; return; }
        if (sample <= phaseSample) return;
        const auto rampEnd = std::min (sample, glideEnd);
        if (phaseSample < rampEnd)
        {
            const double next = glideFrom + (targetBpm - glideFrom) * (double) (rampEnd - glideStart) / (double) (glideEnd - glideStart);
            phase += (double) (rampEnd - phaseSample) * (currentBpm + next) / (120 * sr);
            currentBpm = next; phaseSample = rampEnd;
        }
        if (sample > phaseSample)
        { phase += (double) (sample - phaseSample) * currentBpm / (60 * sr); phaseSample = sample; }
    }
    void changeTempo (double value, int64_t sample) noexcept
    {
        if (! tempoInitialised) { currentBpm = targetBpm = value; tempoInitialised = true; return; }
        if (std::abs (value - targetBpm) < 1e-9) return;
        advance (sample); glideFrom = currentBpm; targetBpm = value;
        glideStart = sample; glideEnd = sample + std::max (int64_t (1), (int64_t) std::llround (sr * .05));
    }
    void emit (TransportEvent e, int64_t t, RouteOut& out) noexcept
    { if (out.nTr < kMaxRouteTransport) { out.tr[out.nTr] = e; out.trOff[out.nTr++] = (int) std::max (int64_t (0), t - blockStart); } }
    double sr = 48000, internalBpm = 120, midiBpm = 120, period = 0, expectedHostPpq = 0;
    int64_t blockStart = 0, lastTick = -1, ticks = 0, lastTap = -1;
    double currentBpm = 120, targetBpm = 120, glideFrom = 120, phase = 0, blockPpq = 0, blockBpm = 120;
    int64_t phaseSample = 0, glideStart = 0, glideEnd = 0, autoCandidateAt = -1;
    int intervalCount = 0, tapCount = 0, stableTicks = 0, activeSource = 0;
    bool phaseInitialised = false, tempoInitialised = false;
    std::array<double, 5> intervals {};
    std::array<double, 3> taps {};
    bool located = false, aligned = false; // a song position waits for its clock; phase is on the song
    bool armed = false, running = false, lost = false, useHost = false, previousHostPlaying = false, previousHostValid = false;
    HostTransport host;
    TempoSource source = TempoSource::Auto;
};
}

