// OWNER: WP14
#include "mxr_phase90_script.h"
#include "../Common/TempoSync.h"
#include <functional>
#include <limits>
namespace luthier::reference::models
{
namespace
{
// E58 candidate: preserve both specified analog notch anchors without adding
// a resampling delay. Factoring AP2 keeps all four nonlinear AP1 sites.
// Seeded mismatch still perturbs each stage's fc before its prewarp.
double anchoredCoefficient(double sr,double frequency,int stage) noexcept
{
    constexpr double lower=.4142135623730950488,upper=2.4142135623730950488;
    const double u=std::tan(common::pi*frequency*lower/sr),v=std::tan(common::pi*frequency*upper/sr);
    const double s=v-u,p=u*v,r=(s+std::sqrt(std::max(0.,s*s-4*p)))*.5;
    const double pole=(stage&1) ? p/r:r;
    return (pole-1)/(pole+1);
}

// Both poles depend only on the ratio of cutoff to sample rate. Tabulate them
// on the logarithmic sweep axis so stage mismatch is a constant offset. Cubic
// interpolation retains the response near the two deep notches.
struct SweepTable
{
    static constexpr int intervals = 4096;
    static constexpr double lower = -4.0, upper = -0.85;
    static constexpr double scale = intervals / (upper - lower);
    using Poles = std::array<double, 2>;
    struct Cubic { double value, linear, quadratic, cubic; };
    std::array<std::array<Cubic, 2>, intervals> spans{};

    SweepTable()
    {
        auto polesAt = [](int index) {
            const double frequency = std::pow(10.0, lower + index / scale);
            return Poles{anchoredCoefficient(1.0, frequency, 0),
                         anchoredCoefficient(1.0, frequency, 1)};
        };
        auto previous = polesAt(-1), start = polesAt(0), end = polesAt(1);
        for (int i = 0; i < intervals; ++i)
        {
            const auto next = polesAt(i + 2);
            for (size_t p = 0; p < start.size(); ++p)
                spans[i][p] = {start[p], 0.5 * (end[p] - previous[p]),
                               0.5 * (2 * previous[p] - 5 * start[p] + 4 * end[p] - next[p]),
                               0.5 * (3 * (start[p] - end[p]) + next[p] - previous[p])};
            previous = start; start = end; end = next;
        }
    }

    double coefficient(double position, int stage) const noexcept
    {
        const auto i = static_cast<int>(position);
        const auto& span = spans[i][stage & 1];
        const double fraction = position - i;
        return span.value + fraction * (span.linear + fraction * (span.quadratic + fraction * span.cubic));
    }
};

const SweepTable& sweepTable()
{
    static const SweepTable table;
    return table;
}

const char* const variantNames[]{"Script","Block (estimated)"};
const char* const syncNames[]{"Off","Clock"};
const char* const divNames[]{"1/1","1/2","1/4","1/8","1/8T","1/16"};
const char* const stereoModeNames[]{"Dual mono","Mono sum"};
const ParamDesc parameters[]{
    {"mxr_phase90_script_speed","SPEED","",ParamKind::Continuous,Taper::Linear,0.0f,1.0f,0.5f,1.f,0,nullptr,PF_Automatable,50.0f,-1},
    {"mxr_phase90_script_bypass","ON","",ParamKind::Toggle,Taper::Linear,0.0f,1.0f,0.0f,1.f,0,nullptr,PF_Engage,20.0f,-1},
    {"mxr_phase90_script_variant","VARIANT","",ParamKind::Enum,Taper::Linear,0.0f,1.0f,0.0f,1.f,2,variantNames,PF_Config,20.0f,-1},
    {"mxr_phase90_script_depth_trim","SWEEP DEPTH","",ParamKind::Continuous,Taper::Linear,0.0f,1.0f,1.0f,1.f,0,nullptr,PF_Automatable,20.0f,-1},
    {"mxr_phase90_script_mix_trim","WET TRIM","",ParamKind::Continuous,Taper::Linear,0.0f,1.0f,1.0f,1.f,0,nullptr,PF_Automatable,20.0f,-1},
    {"mxr_phase90_script_stage_mismatch","MISMATCH","",ParamKind::Continuous,Taper::Linear,0.0f,0.1f,0.02f,1.f,0,nullptr,PF_Ext,20.0f,-1},
    {"mxr_phase90_script_sync","SYNC","",ParamKind::Enum,Taper::Linear,0.0f,1.0f,0.0f,1.f,2,syncNames,PF_Ext,20.0f,-1},
    {"mxr_phase90_script_sync_div","DIVISION","",ParamKind::Enum,Taper::Linear,0.0f,5.0f,2.0f,1.f,6,divNames,PF_Ext,20.0f,-1},
    {"mxr_phase90_script_stereo_phase","R PHASE","deg",ParamKind::Continuous,Taper::Linear,0.0f,180.0f,0.0f,1.f,0,nullptr,PF_Automatable,20.0f,-1},
    {"mxr_phase90_script_ext_speed","EXT SPEED","CC",ParamKind::Continuous,Taper::Linear,0.0f,127.0f,64.0f,1.f,0,nullptr,PF_Automatable,5.0f,-1},
    {"mxr_phase90_script_reset_on_stomp","RESET ON STOMP","",ParamKind::Toggle,Taper::Linear,0.0f,1.0f,0.0f,1.f,0,nullptr,PF_Ext,20.0f,-1},
    {"mxr_phase90_script_noise","HISS","",ParamKind::Toggle,Taper::Linear,0.0f,1.0f,0.0f,1.f,0,nullptr,PF_Config,20.0f,-1},
    {"mxr_phase90_script_stereo_mode","STEREO MODE","",ParamKind::Enum,Taper::Linear,0,1,0,1,2,stereoModeNames,PF_Config,5,-1},
};
const PedalDesc description{"mxr-phase90-script","mxr_phase90_script_",1,"Four-Stage Phaser","Phaser",nullptr,ChannelMode::Mono,BypassMode::True,13,parameters,0,false,false,false,0,1,BypassFade::EqualPower};
}
const PedalDesc& MxrPhase90Script::descriptor() noexcept {return description;}
MxrPhase90Script::MxrPhase90Script() : PedalBase(description) {}
PreparedMemoryRequirement MxrPhase90Script::prepareMemory(double rate,int block,int policy,const float*) noexcept
{
    if(!std::isfinite(rate) || rate<8000 || rate>1000000 || block<1 || policy<0 || policy>2)return {};
    // All per-instance filter and modulation state is inline. The 256 KiB
    // immutable sweep table is shared by every instance in this binary.
    return {sizeof(MxrPhase90Script),0};
}
void MxrPhase90Script::prepare(double sampleRate,int,int)
{
    sr=sampleRate;triangleCoefficient=1-std::exp(-1/(sr*.02));fadeStep=1/(sr*.005);prepareParams(sr);oscillator.prepare(sr);noise.reset(seed);
    for (auto& spread : mismatch) spread = noise.next();
    const double g = std::tan(common::pi * common::frequency(sr, 1.6) / common::sampleRate(sr));
    highpassB = g / (1 + g);
    highpassA = (g - 1) / (g + 1);
    (void)sweepTable(); // Initialise the shared table before the first audio callback.
    updateSweepOffsets();
    reset();
}
void MxrPhase90Script::reset() noexcept
{
    states={};feedback[0]=feedback[1]=0;triangle[0]=triangle[1]=.5;
    oscillator.setPhase(0);noise.reset(seed);for(int c=0;c<2;++c)highpassInput[c]=highpassLow[c]=0;engage=enabled ? 1:0;
    coefficientClock=0;lastSpeed=lastVariant=-1;
    for(int c=0;c<2;++c)for(int k=0;k<4;++k)
    {
        allpass[k][c]=anchoredCoefficient(sr,330*std::sqrt(10.)*(1+mismatch[k]*value(5)),k);allpassStep[k][c]=0;
    }
}
void MxrPhase90Script::setEnabled(bool e) noexcept
{
    if(e && !enabled && value(10)>.5f)oscillator.setPhase(0);
    enabled=e;
}
void MxrPhase90Script::setTime(const TimeInfo& t) noexcept
{
    time=t;
    constexpr double quarters[]{4,2,1,.5,1.0/3,.25};
    // Retain current timing while bypassed, but freeze phase from every writer.
    if(enabled && value(6)>.5f && t.valid && t.playing && std::isfinite(t.ppq))oscillator.setPhase(common::TempoSync::phase(t.ppq,quarters[int(value(7))]));
}
void MxrPhase90Script::onTransport(TransportEvent event,int) noexcept
{
    if(enabled && value(6)>.5f && (event==TransportEvent::Start || event==TransportEvent::Continue))oscillator.setPhase(0);
}
void MxrPhase90Script::setExpression(int jack,float v) noexcept {if(jack==0)setParam(0,v);}
void MxrPhase90Script::updateSweepOffsets() noexcept
{
    for (size_t k = 0; k < mismatch.size(); ++k)
    {
        const double lowest = 330.0 * (1.0 + mismatch[k] * value(5)) / sr;
        sweepOffsets[k] = (std::log10(lowest) - SweepTable::lower) * SweepTable::scale;
    }
}

void MxrPhase90Script::onParamChanged(int index,float v) noexcept
{
    if (index == 5) updateSweepOffsets();
    if (index == 9) setParam(0,v/127);
}
void MxrPhase90Script::process(double* left,double* right,int n) noexcept
{
    render(left,right,n,true);
}
void MxrPhase90Script::processForBoard(double* left,double* right,int n) noexcept
{
    render(left,right,n,false);
}
void MxrPhase90Script::render(double* left,double* right,int n,bool internalBypass) noexcept
{
    if (n <= 0) return;
    constexpr double quarters[]{4,2,1,.5,1.0/3,.25};
    // Board parameter and transport changes arrive before a render slice.
    const double variant = value(2);
    const bool sync = value(6) > .5f && time.valid;
    const bool mono = value(12) > .5f;
    const bool hissEnabled = value(11) > .5f;
    const double syncRate = sync ? std::clamp(common::TempoSync::rate(time.bpm, quarters[int(value(7))]), .1, 16.) : 0.;
    const double engageTarget = enabled ? 1.0 : 0.0;
    // Direct model callers may supply shifted, overlapping channel spans.
    // Preserve the per-frame read/write order in that case.
    const std::less<double*> precedes;
    const bool partialOverlap = left != right && precedes(left, right + n) && precedes(right, left + n);

    // Audio arrays interleave the channels so that compilers can work on both at
    // once. The short loops below select between constants and stay separate on
    // purpose: a branch or a merged loop makes some compilers fall back to scalar.
    constexpr int tileSize = 32, stages = 4, lanes = 2 * stages;
    double phases[2 * tileSize], ends[2 * tileSize], lengths[2 * tileSize], ramps[2 * tileSize];
    double dry[2 * tileSize], input[2 * tileSize], signal[2 * tileSize], hiss[2 * tileSize];
    double mixes[2 * tileSize], depths[tileSize], engages[tileSize];
    // Row t holds the coefficients of stage k for frame t - k, last stage first,
    // so that each row lines up with four consecutive frames of signal.
    double coefficients[tileSize + stages - 1][lanes];
    const auto laneOf = [](int stage, int channel) { return 2 * (stages - 1 - stage) + channel; };
    double state[lanes];
    for (int k = 0; k < stages; ++k)
        for (int c = 0; c < 2; ++c)
            state[laneOf(k, c)] = states[k][c];
    const double a1 = highpassA, b0 = highpassB;
    double lastInput[]{highpassInput[0], highpassInput[1]}, lastLow[]{highpassLow[0], highpassLow[1]};
    if (!hissEnabled)
        std::fill(std::begin(hiss), std::end(hiss), 0.0);

    // softGuard() changes nothing within its limits, so test a whole tile at once.
    const auto guard = [](double* samples, int size) noexcept {
        std::int64_t outside = 0;
        for (int j = 0; j < size; ++j)
            outside |= std::abs(samples[j]) <= 16.0 ? 0 : 1;
        if (outside != 0)
            for (int j = 0; j < size; ++j)
                samples[j] = softGuard(samples[j]);
    };
    const auto flush = [](double x) { return std::abs(x) < 1e-30 ? 0.0 : x; };
    // One nonlinear all-pass step on independent lanes. The square root's argument
    // is positive for every finite y. Making that explicit lets C++ compilers
    // vectorize it without a negative-domain errno path.
    const auto allpassLane = [](double& sample, double& memory, double a) {
        const double y = a * sample + memory;
        const double next = sample - a * y;
        memory = std::abs(next) < 1e-30 ? 0 : next;
        sample = y / std::sqrt(std::abs(1 + .04 * y * y));
    };
    const auto applyStage = [&](int k, int t) {
        for (int c = 0; c < 2; ++c)
            allpassLane(signal[2 * t + c], state[laneOf(k, c)], coefficients[t + k][laneOf(k, c)]);
    };

    for (int first = 0; first < n;)
    {
        const int count = partialOverlap ? 1 : std::min(tileSize, n - first);
        // Parked controls return the same values for every frame in the tile.
        const bool parked = !isSmoothing(0) && !isSmoothing(3) && !isSmoothing(4) && !isSmoothing(8)
                         && engage == engageTarget;
        double offset = 0;
        const auto storePhase = [&](int t) {
            const double phase = oscillator.phase();
            phases[2 * t] = phase;
            phases[2 * t + 1] = phase + offset;
            if (enabled)
                oscillator.advance();
        };
        for (int t = 0; t < count; ++t)
        {
            const double speed = nextSmoothed(0);
            depths[t] = nextSmoothed(3);
            mixes[2 * t] = mixes[2 * t + 1] = nextSmoothed(4);
            offset = nextSmoothed(8) / 360;
            const bool changed = speed != lastSpeed || variant != lastVariant;
            if (changed)
            {
                lastSpeed = speed;
                lastVariant = variant;
                cachedRate = .3 * std::pow(variant > .5f ? 16 / .3 : 25, speed);
            }
            if (first + t == 0 || changed)
                oscillator.setRate(sync ? syncRate : cachedRate);
            engage += std::clamp(engageTarget - engage, -fadeStep, fadeStep);
            engages[t] = engage;
            storePhase(t);
            if (parked)
            {
                std::fill(depths + 1, depths + count, depths[0]);
                std::fill(mixes + 2, mixes + 2 * count, mixes[0]);
                std::fill(engages + 1, engages + count, engages[0]);
                while (++t < count)
                    storePhase(t);
            }
        }
        for (int j = 0; j < 2 * count; ++j)
            phases[j] -= phases[j] >= 1.0 ? 1.0 : 0.0;
        for (int j = 0; j < 2 * count; ++j)
        {
            // phase / .65 while rising, then (1 - phase) / .35.
            ends[j] = phases[j] < .65 ? 0.0 : 1.0;
            lengths[j] = phases[j] < .65 ? .65 : .35;
        }
        for (int j = 0; j < 2 * count; ++j)
            ramps[j] = std::abs(ends[j] - phases[j]) / lengths[j];

        for (int t = 0; t < count; ++t)
        {
            dry[2 * t] = left[first + t];
            dry[2 * t + 1] = right[first + t];
        }
        guard(dry, 2 * count);
        std::copy(dry, dry + 2 * count, signal);
        if (mono)
            for (int t = 0; t < count; ++t)
                signal[2 * t] = signal[2 * t + 1] = (dry[2 * t] + dry[2 * t + 1]) * .5;

        for (int t = 0; t < count; ++t)
        {
            for (int c = 0; c < 2; ++c)
                triangle[c] += (ramps[2 * t + c] - triangle[c]) * triangleCoefficient;
            if (coefficientClock == 0)
                retarget(depths[t]);
            coefficientClock = (coefficientClock + 1) & 7;
            for (int k = 0; k < stages; ++k)
                for (int c = 0; c < 2; ++c)
                    coefficients[t + k][laneOf(k, c)] = allpass[k][c] += allpassStep[k][c];
            for (int c = 0; c < 2; ++c)
            {
                // common::OnePole's highpass with local state. The input is
                // guarded and |a1| < 1, so only its denormal test can fire.
                const double x = flush(signal[2 * t + c]);
                const double low = flush(b0 * (x + lastInput[c]) - a1 * lastLow[c]);
                lastInput[c] = x;
                lastLow[c] = low;
                signal[2 * t + c] = input[2 * t + c] = flush(x - low);
            }
        }

        if (variant <= .5f && count >= stages)
        {
            // Script has no feedback, so the stages can work on consecutive frames
            // at the same time: stage k is k frames behind the first one. The
            // staggered start and finish run one stage at a time.
            constexpr int lag = stages - 1;
            for (int t = 0; t < lag; ++t)
                for (int k = 0; k < lag - t; ++k)
                    applyStage(k, t);
            for (int t = lag; t < count; ++t)
                for (int j = 0; j < lanes; ++j)
                    allpassLane(signal[2 * (t - lag) + j], state[j], coefficients[t][j]);
            for (int k = 1; k < stages; ++k)
                for (int t = count - k; t < count; ++t)
                    applyStage(k, t);
        }
        else
        {
            for (int t = 0; t < count; ++t)
            {
                // Block feeds the preceding output back into the next sample.
                if (variant > .5f)
                    for (int c = 0; c < 2; ++c)
                        signal[2 * t + c] += .35 * std::tanh(t > 0 ? signal[2 * (t - 1) + c] : feedback[c]);
                for (int k = 0; k < stages; ++k)
                    applyStage(k, t);
            }
        }
        for (int c = 0; c < 2; ++c)
            feedback[c] = signal[2 * (count - 1) + c];

        if (hissEnabled)
            for (int j = 0; j < 2 * count; ++j)
                hiss[j] = noise.next() * 1.4e-5;
        for (int j = 0; j < 2 * count; ++j)
            signal[j] = .5 * (input[j] + signal[j] * mixes[j]) + hiss[j];
        if (internalBypass && !(parked && engage == 1))
            for (int t = 0; t < count; ++t)
                if (engages[t] < 1)
                {
                    constexpr double halfPi = 1.57079632679489661923;
                    const double dryGain = std::cos(halfPi * engages[t]), wetGain = std::sin(halfPi * engages[t]);
                    for (int j = 2 * t; j < 2 * t + 2; ++j)
                        signal[j] = engages[t] <= 0 ? dry[j] : dryGain * dry[j] + wetGain * signal[j];
                }
        guard(signal, 2 * count);
        for (int t = 0; t < count; ++t)
        {
            left[first + t] = signal[2 * t];
            right[first + t] = signal[2 * t + 1];
        }
        first += count;
    }
    for (int k = 0; k < stages; ++k)
        for (int c = 0; c < 2; ++c)
            states[k][c] = state[laneOf(k, c)];
    for (int c = 0; c < 2; ++c)
    {
        highpassInput[c] = lastInput[c];
        highpassLow[c] = lastLow[c];
    }
}

void MxrPhase90Script::retarget(double depth) noexcept
{
    // Within this range the full 330–3300 Hz sweep and legal ±10% mismatch
    // stay strictly inside the interpolation table. Other rates use the circuit formula.
    const bool useTable = sr >= 32000 && sr <= 1000000;
    const auto& table = sweepTable();
    double target[4]{}, previousPosition = -1;
    for (int c = 0; c < 2; ++c)
    {
        const double position = depth * (triangle[c] - 0.5) + 0.5;
        if (position != previousPosition)
        {
            previousPosition = position;
            if (useTable)
            {
                const double sweep = position * SweepTable::scale;
                for (int k = 0; k < 4; ++k)
                    target[k] = table.coefficient(sweepOffsets[k] + sweep, k);
            }
            else
            {
                const double frequency = 330 * std::pow(10.0, position);
                for (int k = 0; k < 4; ++k)
                    target[k] = anchoredCoefficient(sr, frequency * (1 + mismatch[k] * value(5)), k);
            }
        }
        for (int k = 0; k < 4; ++k)
            allpassStep[k][c] = (target[k] - allpass[k][c]) * .125;
    }
}
}
