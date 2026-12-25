// OWNER: WP14
#include "mxr_phase90_script.h"
#include "../Common/TempoSync.h"
#include <functional>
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
    for (auto& filter : highpass) filter.setLowpass(sr, 1.6);
    (void)sweepTable(); // Initialise the shared table before the first audio callback.
    updateSweepOffsets();
    reset();
}
void MxrPhase90Script::reset() noexcept
{
    states={};feedback[0]=feedback[1]=0;triangle[0]=triangle[1]=.5;
    oscillator.setPhase(0);noise.reset(seed);for(auto& f:highpass)f.reset();engage=enabled ? 1:0;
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
    if (index == 0) speedJustWritten = true;
    // A restore writes every control, SPEED and then EXT SPEED, before anything
    // renders. An EXT SPEED still at its default there was never used and must
    // not replace the saved SPEED. Moved live, 64 is a position like any other.
    if (index == 9 && ! (speedJustWritten && getParam(9) == desc().params[9].defaultNormalised()))
    {
        setParam(0,v/127);
        speedJustWritten = false;
    }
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
    speedJustWritten = false;
    constexpr double quarters[]{4,2,1,.5,1.0/3,.25};
    // Board parameter and transport changes arrive before a render slice.
    const double variant = value(2);
    const bool sync = value(6) > .5f && time.valid;
    const bool mono = value(12) > .5f;
    const bool hissEnabled = value(11) > .5f;
    const double syncRate = sync ? std::clamp(common::TempoSync::rate(time.bpm, quarters[int(value(7))]), .1, 16.) : 0.;
    const auto& table = sweepTable();
    // Within this range the full 330–3300 Hz sweep and legal ±10% mismatch
    // stay strictly inside the interpolation table. Other rates use the circuit formula.
    const bool useTable = sr >= 32000 && sr <= 1000000;
    using Stereo = std::array<double, 2>;
    struct Frame
    {
        Stereo dry, input, signal;
        double mix, engage, dryGain, wetGain;
    };
    constexpr int tileSize = 16;
    // Direct model callers may supply shifted, overlapping channel spans.
    // Preserve the per-frame read/write order in that case.
    const std::less<double*> precedes;
    const bool partialOverlap = left != right && precedes(left, right + n) && precedes(right, left + n);
    const int batchSize = partialOverlap ? 1 : tileSize;
    Frame frames[tileSize];
    Stereo coefficients[4][tileSize];

    auto applyStage = [&](int stage, int t) {
        for (int c = 0; c < 2; ++c)
        {
            const double sample = frames[t].signal[c];
            const double a = coefficients[stage][t][c];
            const double y = a * sample + states[stage][c];
            const double state = sample - a * y;
            states[stage][c] = std::abs(state) < 1e-30 ? 0 : state;
            // The argument is positive for every finite y. Making that explicit
            // lets C++ compilers vectorize sqrt without a negative-domain errno path.
            frames[t].signal[c] = y / std::sqrt(std::abs(1 + .04 * y * y));
        }
    };

    for (int first = 0; first < n;)
    {
        const int count = std::min(batchSize, n - first);
        for (int t = 0; t < count; ++t)
        {
            const int i = first + t;
            const double speed = nextSmoothed(0), depth = nextSmoothed(3);
            const double mix = nextSmoothed(4), offset = nextSmoothed(8) / 360;
            const bool changed = speed != lastSpeed || variant != lastVariant;
            if (changed)
            {
                lastSpeed = speed;
                lastVariant = variant;
                cachedRate = .3 * std::pow(variant > .5f ? 16 / .3 : 25, speed);
            }
            if (i == 0 || changed)
                oscillator.setRate(sync ? syncRate : cachedRate);
            engage += std::clamp((enabled ? 1.0 : 0.0) - engage, -fadeStep, fadeStep);
            auto& frame = frames[t];
            frame.mix = mix;
            frame.engage = engage;
            if (internalBypass && engage > 0 && engage < 1)
            {
                constexpr double halfPi = 1.57079632679489661923;
                frame.dryGain = std::cos(halfPi * engage);
                frame.wetGain = std::sin(halfPi * engage);
            }
            frame.dry = {softGuard(left[i]), softGuard(right[i])};
            double target[4]{}, previousPosition = -1;
            for (int c = 0; c < 2; ++c)
            {
                double phase = oscillator.phase() + c * offset;
                if (phase >= 1.0)
                    phase -= 1.0;
                const double tri = phase < .65 ? phase / .65 : (1 - phase) / .35;
                triangle[c] += (tri - triangle[c]) * triangleCoefficient;
                if (coefficientClock == 0)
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
                const double in = mono ? (frame.dry[0] + frame.dry[1]) * .5 : frame.dry[c];
                frame.input[c] = highpass[c].highpass(in);
                frame.signal[c] = frame.input[c];
            }
            for (int stage = 0; stage < 4; ++stage)
                for (int c = 0; c < 2; ++c)
                    coefficients[stage][t][c] = allpass[stage][c] += allpassStep[stage][c];
            coefficientClock = (coefficientClock + 1) & 7;
            if (enabled)
                oscillator.advance();
        }

        if (variant <= .5f)
        {
            // Script has no feedback. Run each stage across the tile before
            // starting the next, keeping independent nonlinear operations in flight.
            for (int stage = 0; stage < 4; ++stage)
                for (int t = 0; t < count; ++t)
                    applyStage(stage, t);
            for (int c = 0; c < 2; ++c)
                feedback[c] = frames[count - 1].signal[c];
        }
        else
        {
            // Block feeds the preceding output back into the next sample.
            for (int t = 0; t < count; ++t)
            {
                for (int c = 0; c < 2; ++c)
                    frames[t].signal[c] += .35 * std::tanh(feedback[c]);
                for (int stage = 0; stage < 4; ++stage)
                    applyStage(stage, t);
                for (int c = 0; c < 2; ++c)
                    feedback[c] = frames[t].signal[c];
            }
        }

        double* outputs[]{left, right};
        for (int t = 0; t < count; ++t)
        {
            const auto& frame = frames[t];
            for (int c = 0; c < 2; ++c)
            {
                const double hiss = hissEnabled ? noise.next() * 1.4e-5 : 0;
                const double wet = .5 * (frame.input[c] + frame.signal[c] * frame.mix) + hiss;
                double output = wet;
                if (internalBypass && frame.engage < 1)
                    output = frame.engage <= 0 ? frame.dry[c] : frame.dryGain * frame.dry[c] + frame.wetGain * wet;
                outputs[c][first + t] = softGuard(output);
            }
        }
        first += count;
    }
}
}
