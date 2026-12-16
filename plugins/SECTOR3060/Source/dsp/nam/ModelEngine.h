#pragma once

#include <juce_core/juce_core.h>

/**
    The model stage of a NamChain: float in, float out, at the model's
    processing rate.

    Two implementations exist. NamEngine wraps the vendored NAM core on the
    CPU; GpuLstmEngine runs single-channel LSTM models on a D3D12 device. The
    chain treats them identically: everything around the model (resampling,
    oversampling, alignment FIFO, latency reporting) keeps working either way.

    process() never allocates and is called from the audio thread only.
    Construction and destruction happen on a background or message thread.
*/
class ModelEngine
{
public:
    virtual ~ModelEngine() = default;

    /** Processes numFrames samples. numFrames may exceed getMaxFrames(); the
        implementation must split internally. */
    virtual void process (const float* input, float* output, int numFrames) noexcept = 0;

    /** The largest block the implementation prepared internal buffers for.
        Larger calls are still valid, they are simply split. */
    virtual int getMaxFrames() const noexcept = 0;

    virtual int getNumInputChannels() const noexcept = 0;
    virtual int getNumOutputChannels() const noexcept = 0;

    /** Fixed latency the implementation adds to the signal, in samples at its
        own rate. The chain folds this into its reported latency and primes its
        alignment FIFO accordingly. */
    virtual int getEngineLatencySamples() const noexcept { return 0; }

    /** True once a runtime failure made the engine output silence (device
        removal, a wedged driver). The processor polls this and rebuilds on the
        CPU. */
    virtual bool isFailed() const noexcept { return false; }

    /** "cpu" or "gpu". Used for UI status only. */
    virtual const char* engineKind() const noexcept { return "cpu"; }

    /** Human-readable one-line description for the UI, empty when the engine
        has nothing interesting to say. */
    virtual juce::String describeEngine() const { return {}; }
};
