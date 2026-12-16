#pragma once

#include <juce_core/juce_core.h>

#include <memory>
#include <vector>

#include "ModelEngine.h"

namespace nam
{
class DSP;
struct dspData;
}

/** Metadata captured while a model is loaded. */
struct NamModelInfo
{
    juce::String fileName;
    juce::String architecture;
    juce::String fileVersion;
    double sampleRate = 48000.0;
    double loudnessDb = 0.0;
    bool hasLoudness = false;

    bool isValid() const { return fileName.isNotEmpty(); }
};

/** Internal buffers for a model stage. The chain derives its alignment FIFO
    and converter capacities from this; it must agree with what the chain
    computes, so both use the shared helper below. */
int modelEngineMaxFrames (double hostSampleRate, double processingRate, int maxBlockSize);

/**
    Owns one NAM inference object and its pre-allocated double-precision
    scratch buffers. Everything here is prepared before the object is published
    to the audio thread, so process() never allocates.
*/
class NamEngine : public ModelEngine
{
public:
    NamEngine (std::unique_ptr<nam::DSP> dsp, double modelSampleRate, int maxFrames);
    ~NamEngine();

    /** Processes mono audio in place. numFrames must be <= the prepared maximum
        (larger blocks are split safely). */
    void process (const float* input, float* output, int numFrames) noexcept override;

    int getMaxFrames() const noexcept override { return maxFrames; }
    int getNumInputChannels() const noexcept override { return numInputChannels; }
    int getNumOutputChannels() const noexcept override { return numOutputChannels; }

private:
    std::unique_ptr<nam::DSP> model;
    std::vector<std::vector<double>> inputStorage;
    std::vector<std::vector<double>> outputStorage;
    std::vector<double*> inputPointers;
    std::vector<double*> outputPointers;
    int maxFrames = 0;
    int numInputChannels = 1;
    int numOutputChannels = 1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NamEngine)
};
