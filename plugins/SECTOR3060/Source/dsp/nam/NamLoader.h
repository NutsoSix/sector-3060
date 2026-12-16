#pragma once

#include <juce_core/juce_core.h>

#include <memory>

#include "NamChain.h"

struct NamLoadResult
{
    std::unique_ptr<NamChain> chain;
    /** Second independent chain for the right channel. Null when the model
        could not be parsed twice; the caller then falls back to mono. */
    std::unique_ptr<NamChain> chainRight;
    NamModelInfo info;
    juce::String path;
    juce::String error;
    /** Post-model trim that brings the file to a comparable level. */
    float outputGain = 1.0f;

    bool ok() const { return chain != nullptr && error.isEmpty(); }
};

/** Loads any NAM architecture supported by the vendored NeuralAmpModelerCore
    (WaveNet / A2, LSTM, ConvNet, Slimmable, Sequential) or a linear WAV IR.

    Both chains run on the CPU. `dualMono` asks for a second chain so the left
    and right channels keep independent model state; without it the processor
    can still run one chain per channel, but sharing state would cause crosstalk.
*/
NamLoadResult loadNamModel (const juce::File& file,
                            double hostSampleRate,
                            int maxBlockSize,
                            bool dualMono = true);
