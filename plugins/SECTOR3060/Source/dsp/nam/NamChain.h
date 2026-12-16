#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "ModelEngine.h"
#include "NamEngine.h"
#include "SincResampler.h"

/**
    A complete mono NAM processing chain at the host sample rate.

    The model stage (a ModelEngine — the CPU NAM core or the experimental GPU
    LSTM engine) normally runs at its native (training) sample rate. An optional
    oversampling factor runs it above that rate to reduce aliasing; the tradeoff
    is that the model's sample-domain time constants shift, so it is an explicit
    HQ mode rather than a transparent upgrade. Audio is converted up, processed,
    converted back down by two windowed-sinc converters, and re-aligned through a
    small power-of-two FIFO. The reported latency is the sum of both converter
    latencies plus the engine's own fixed latency, expressed in host samples,
    and the FIFO is pre-filled with that many zeros so the output stream stays
    sample-aligned with the input.

    Everything is allocated in the constructor / reconfigure(), which must be
    called from a non-audio thread. process() never allocates.
*/
class NamChain
{
public:
    NamChain (std::unique_ptr<ModelEngine> engineToUse,
              NamModelInfo info,
              double hostSampleRate,
              int maxBlockSize,
              int oversampleFactor = 1);

    /** Rebuilds only the converters/FIFO for a new host rate or block size.
        The NAM model itself is untouched (it keeps running at its configured
        processing rate) and does not need to be reset. Call only while audio
        is stopped. */
    void reconfigure (double hostSampleRate, int maxBlockSize);

    /** Processes exactly numFrames samples in place. */
    void process (float* samples, int numFrames) noexcept;

    int getLatencySamples() const noexcept { return latencySamples; }
    const NamModelInfo& getInfo() const noexcept { return modelInfo; }
    double getHostSampleRate() const noexcept { return hostRate; }
    double getModelSampleRate() const noexcept { return modelRate; }
    double getProcessingSampleRate() const noexcept { return processingRate; }
    int getOversamplingFactor() const noexcept { return oversampleFactor; }

    /** The model stage, for engine-specific status and failure polling. */
    ModelEngine* getEngine() const noexcept { return engine.get(); }

private:
    void rebuild (double hostSampleRate, int maxBlockSize);
    void push (const float* data, int numSamples) noexcept;
    void pull (float* data, int numSamples) noexcept;

    std::unique_ptr<ModelEngine> engine;
    SincResampler up;
    SincResampler down;

    std::vector<float> midBuffer;
    std::vector<float> downBuffer;
    std::vector<float> fifo;

    NamModelInfo modelInfo;
    double hostRate = 48000.0;
    double modelRate = 48000.0;
    double processingRate = 48000.0;
    int oversampleFactor = 1;

    int maxBlock = 0;
    int midCapacity = 0;
    int downCapacity = 0;
    int latencySamples = 0;
    int fifoSize = 0;
    uint32_t fifoMask = 0;
    uint64_t fifoRead = 0;
    uint64_t fifoWrite = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NamChain)
};
