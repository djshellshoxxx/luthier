#pragma once

/*  Body Engine (engine spec 6).

    Two implementations, both built, user-selectable per preset:

      Convolution  - partitioned FFT convolution against a measured body IR.
                     Accurate to whatever body was captured, and cheap.
      Modal        - 30 to 48 resonators built from the body's physical dimensions.
                     Costs more, but the body responds when the user changes its
                     size, wood, thickness or bracing.

    Identity rule 3: the string signal always passes through a body model. The
    "no body" path exists only as an explicit experimental toggle.
*/

#include "../Common/DspCommon.h"
#include "../Common/ConvolutionInstaller.h"
#include "../Common/LiveConvolution.h"
#include "../../Support/QualityProfile.h"
#include "../../Model/Guitar/BodyModels.h"
#include <atomic>
#include <vector>

namespace luthier
{

//==============================================================================
/** One resonator of the modal bank: a constant-peak-gain bandpass. */
class ModalResonator
{
public:
    void prepare (double sampleRate) noexcept { sr = sampleRate; reset(); }
    void reset() noexcept { filter.reset(); }

    void set (double frequencyHz, double q, double gainLinear) noexcept
    {
        freq = juce::jlimit (20.0, sr * 0.47, frequencyHz);
        qFactor = juce::jlimit (0.5, 250.0, q);
        gain = gainLinear;
        filter.setBandpass (sr, freq, qFactor);
    }

    inline double process (double x) noexcept { return filter.process (x) * gain; }

    double getFrequency() const noexcept { return freq; }
    double getQ() const noexcept { return qFactor; }
    double getGain() const noexcept { return gain; }

private:
    double sr = 44100.0, freq = 100.0, qFactor = 30.0, gain = 1.0;
    Biquad filter;
};

//==============================================================================
class BodyEngine
{
public:
    enum class Mode { Convolution, Modal, Hybrid, Bypassed };

    BodyEngine();
    ~BodyEngine();

    void prepare (double sampleRate, int maxBlockSize);
    void reset() noexcept;

    //==========================================================================
    void setMode (Mode m) noexcept;
    Mode getMode() const noexcept { return mode.load (std::memory_order_relaxed); }

    /** Rebuilds the modal bank from a body configuration. Safe to call from the
        message thread: the new bank is staged and swapped in on the audio thread. */
    void setBodyConfig (const BodyConfig& cfg);
    const BodyConfig& getBodyConfig() const noexcept { return config; }

    /*  CODEX-RTSAFETY P0: a live part swap used to call setBodyConfig on the
        audio thread, which took rebuildLock and rebuilt (and sorted) the modal
        bank there - a blocking lock and an allocation in the callback. The swap
        now splits the work the way the normal parameter path already does:
        stageBodyConfig builds the bank on the message thread, commitStagedConfig
        adopts it on the audio thread with only a bounded copy and a try-lock. */

    /** Message thread: builds and stages cfg and its modal bank without touching
        the live ones; the audio thread adopts both together at its next block, or
        in commitStagedConfig. */
    void stageBodyConfig (const BodyConfig& cfg);

    /** Message thread: the last configuration set or staged, which is where the
        body is or is about to be. getBodyConfig() is the audio thread's. */
    const BodyConfig& getStagedBodyConfig() const noexcept { return stagedConfig; }

    /** Audio thread: adopts cfg (a bounded POD copy) and swaps in the bank that
        stageBodyConfig already built - a try-lock and a fixed-size copy only, no
        rebuild and no allocation. */
    void commitStagedConfig (const BodyConfig& cfg) noexcept;

    /** Prepares a body IR off the audio thread and publishes its replacement;
        the engine keeps producing sound throughout (engine spec 13.4). */
    bool loadImpulseResponse (const juce::File& file);

    /** Loads a body IR from raw samples, used by the built-in IR bank. */
    void loadImpulseResponse (const float* samples, int numSamples, double irSampleRate);

    bool hasImpulseResponse() const noexcept { return irLoaded.load(); }
    juce::String getLoadedIrName() const { return loadedIrName; }

    //==========================================================================
    /** Dry/wet between the raw string sum and the body response, 0 to 1.
        The UI calls this "Body". */
    void setAmount (double amount) noexcept;

    /** Extra low-frequency emphasis for the air resonance, in dB. */
    void setAirResonanceGainDb (double db) noexcept;

    /** The body's air resonance, in Hz, for the current configuration.

        Read by the character engine: a dead spot is neck-body coupling, so how
        much a note loses depends on how close it is to this (character-wear 2). */
    double getAirResonanceHz() const noexcept;

    /*  environment.md 4 / body-coupling.md 3: block-rate multipliers on the
        modal bank - plate frequency, air frequency and plate Q. The resonators
        are re-designed at the next block only when one has moved by more than
        0.05 %, so 1, 1, 1 costs nothing and changes nothing. Audio thread. */
    void setRuntimeScaling (double plateFreqMul, double airFreqMul, double plateQMul, double airQMul = 1.0) noexcept;
    double getRuntimePlateScale() const noexcept { return runtimePlate; }
    double getRuntimeAirScale() const noexcept { return runtimeAir; }

    /** Overall output trim so that switching bodies is not a jump in level. */
    void setOutputGainDb (double db) noexcept;

    //==========================================================================
    void processBlock (juce::dsp::AudioBlock<float>& block) noexcept;

    /** Mono convenience path used by the offline renderer and the tests. */
    void processMono (double* samples, int numSamples) noexcept;

    /** Latency the convolution path adds, in samples. Reported to the host. */
    int getLatencySamples() const noexcept;

    /** The most that can be until the next prepare, whatever the mode. */
    int getMaxLatencySamples() const noexcept { return convolution.getLatency(); }

    //==========================================================================
    /*  cpu-quality-modes 2.1 / 2.3: the level's IR variant and modal cap. The
        modes that run are the eight lowest-frequency ones plus the rest by
        energy; dropped modes ramp to 0 over 20 ms before being skipped (a hard
        switch drops them at once). Audio thread. */
    void setQualityLevel (const QualityProfile& profile, bool hard) noexcept;

    /** Modes actually running (<= getNumModes()). */
    int getRunningModeCount() const noexcept { return juce::jmin (modeRunCount, numActiveModes); }

    /** The priority order the modal cap uses: indices into getModes(). */
    const int* getModePriority() const noexcept { return modePriority.data(); }

    LiveConvolution::VariantInfo getIrVariants() const noexcept { return convolution.getVariantInfo(); }

    /** Number of active modes in the modal bank. */
    int getNumModes() const noexcept { return numActiveModes; }
    const BodyMode* getModes() const noexcept { return activeModes.data(); }

private:
    void rebuildModalBank (const BodyConfig& cfg);
    void applyStagedBank() noexcept;
    void applyRuntimeScaling (bool force) noexcept;

    // setRuntimeScaling's targets and what the resonators were last set from.
    double runtimePlate = 1.0, runtimeAir = 1.0, runtimeQ = 1.0, runtimeAirQ = 1.0;
    double designedPlate = 1.0, designedAir = 1.0, designedQ = 1.0, designedAirQ = 1.0;

    double sr = 44100.0;
    int maxBlock = 512;
    bool prepared = false;

    // The message thread sets it while the engine is parked, and the audio thread reads it
    // for the latency even then.
    std::atomic<Mode> mode { Mode::Convolution };
    static_assert (std::atomic<Mode>::is_always_lock_free);
    BodyConfig config;

    // --- convolution ---------------------------------------------------------
    LiveConvolution convolution;
    std::atomic<bool> irLoaded { false };
    juce::String loadedIrName;

    /** The file behind the installed response, so a guitar rebuild that keeps
        the body does not reload it (a part swap parks the audio thread while
        it runs). Cleared by prepare() and by a response given as samples. */
    juce::File loadedIrFile;

    /** A response given as samples before prepare(), installed by prepare()
        (a file is re-read from loadedIrFile instead). */
    juce::AudioBuffer<float> pendingIr;
    double pendingIrRate = 0.0;

public:
    /** How many responses have really been loaded (cached reloads do not count). */
    int getIrLoadCount() const noexcept { return irLoadCount; }

private:
    int irLoadCount = 0;


    // --- modal ---------------------------------------------------------------
    std::array<ModalResonator, BodyModels::kMaxModes> resonators;
    std::array<BodyMode, BodyModels::kMaxModes> activeModes {};
    int numActiveModes = 0;

    std::array<BodyMode, BodyModels::kMaxModes> stagedModes {};
    int stagedCount = 0;
    BodyConfig stagedConfig;                  ///< what stagedModes was built from
    std::atomic<bool> stagedReady { false };

    std::vector<BodyMode> buildScratch;

    // --- cpu-quality-modes ----------------------------------------------------

    std::array<int, BodyModels::kMaxModes> modePriority {}, stagedPriority {};
    int modeCap = BodyModels::kMaxModes;
    int modeRunCount = BodyModels::kMaxModes;   ///< modes processed (priority order)
    int modeTarget = BodyModels::kMaxModes;     ///< where a ramp ends
    int modeRampLeft = 0, modeRampTotal = 1;

    void updateModeRun (bool hard) noexcept;
    bool modesCapped() const noexcept { return modeRunCount < numActiveModes || modeRampLeft > 0; }
    inline double runModes (double in, int sampleInBlock) noexcept;
    void advanceModeRamp (int numSamples) noexcept;

    // --- shared --------------------------------------------------------------
    Biquad airShelf;
    DCBlocker dcLeft, dcRight;
    ExpSmoother amountSmooth, gainSmooth;

    juce::AudioBuffer<float> wetBuffer;

    double airGainDb = 0.0;
    double outputGainDb = 0.0;

    juce::CriticalSection rebuildLock;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BodyEngine)
};

} // namespace luthier
