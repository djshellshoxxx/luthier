// OWNER: WP14
#pragma once
#include "../PedalBase.h"
#include "../Common/Lfo.h"
#include "../Common/NoiseGen.h"
#include <array>
namespace luthier::reference::models
{
// Circuit-derived behavioral prototype: values and uncertainties are recorded
// in specs/pedals/mxr-phase90-script.md; no hardware-matched claim.
class MxrPhase90Script final : public PedalBase<13>
{
public:
    MxrPhase90Script();
    static const PedalDesc& descriptor() noexcept;
    static PreparedMemoryRequirement prepareMemory(double,int,int,const float*) noexcept;
    uint64_t getPreparedMemoryBytes() const noexcept override {return sizeof(*this);}
    void prepare(double,int,int) override;
    void reset() noexcept override;
    void process(double*,double*,int) noexcept override;
    void processForBoard(double*,double*,int) noexcept override;
    void setEnabled(bool) noexcept override;
    void setServices(const PedalServices& s) override { seed=s.instanceSeed; }
    void setTime(const TimeInfo&) noexcept override;
    void onTransport(TransportEvent,int) noexcept override;
    void setExpression(int,float) noexcept override;
    double modulationPhase() const noexcept {return oscillator.phase();}
private:
    void render(double*,double*,int,bool internalBypass) noexcept;
    void onParamChanged(int,float) noexcept override;
    void updateSweepOffsets() noexcept;
    void retarget(double depth) noexcept;
    std::array<double,4> sweepOffsets{};
    common::Lfo oscillator;
    common::NoiseGen noise;
    // Stage-major [stage][channel] so both channels' stage k are adjacent.
    std::array<std::array<double,2>,4> states{};
    // common::OnePole's highpass with both channels' histories adjacent.
    double highpassA=0,highpassB=1,highpassInput[2]{},highpassLow[2]{};
    std::array<double,4> mismatch{};
    double allpass[4][2]{},allpassStep[4][2]{},triangleCoefficient=0,fadeStep=0;
    double lastSpeed=-1,lastVariant=-1,cachedRate=1;int coefficientClock=0;
    double sr=48000,triangle[2]{.5,.5},feedback[2]{},engage=1;
    uint32_t seed=1;
    bool enabled=false;
    TimeInfo time;
};
}
