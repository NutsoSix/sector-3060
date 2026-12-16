#include "NamEngine.h"

#include <algorithm>
#include <cstring>

#include "NAM/dsp.h"

int modelEngineMaxFrames (double hostSampleRate, double processingRate, int maxBlockSize)
{
    return std::max (256, (int) std::ceil ((double) std::max (maxBlockSize, 1)
                                           * (processingRate / std::max (hostSampleRate, 1.0)))) + 32;
}

NamEngine::NamEngine (std::unique_ptr<nam::DSP> dsp, double modelSampleRate, int maxFramesToUse)
    : model (std::move (dsp)),
      maxFrames (std::max (1, maxFramesToUse))
{
    jassert (model != nullptr);

    numInputChannels  = juce::jlimit (1, 2, model->NumInputChannels());
    numOutputChannels = juce::jlimit (1, 2, model->NumOutputChannels());

    inputStorage.resize ((size_t) numInputChannels);
    outputStorage.resize ((size_t) numOutputChannels);
    inputPointers.resize ((size_t) numInputChannels);
    outputPointers.resize ((size_t) numOutputChannels);

    for (auto& channel : inputStorage)
        channel.assign ((size_t) maxFrames, 0.0);

    for (auto& channel : outputStorage)
        channel.assign ((size_t) maxFrames, 0.0);

    for (int ch = 0; ch < numInputChannels; ++ch)
        inputPointers[(size_t) ch] = inputStorage[(size_t) ch].data();

    for (int ch = 0; ch < numOutputChannels; ++ch)
        outputPointers[(size_t) ch] = outputStorage[(size_t) ch].data();

    // Reset() also pre-warms the model. Must be called from a background thread.
    model->Reset (modelSampleRate, maxFrames);
}

NamEngine::~NamEngine() = default;

void NamEngine::process (const float* input, float* output, int numFrames) noexcept
{
    if (model == nullptr || numFrames <= 0)
        return;

    int done = 0;

    while (done < numFrames)
    {
        const int n = std::min (maxFrames, numFrames - done);

        // Copy into double precision first: this also makes in-place processing
        // safe and keeps NAM's native NAM_SAMPLE (double) path untouched.
        for (int ch = 0; ch < numInputChannels; ++ch)
        {
            auto& dst = inputStorage[(size_t) ch];
            for (int i = 0; i < n; ++i)
                dst[(size_t) i] = (double) input[done + i];
        }

        model->process (inputPointers.data(), outputPointers.data(), n);

        const auto& src = outputStorage[0];
        for (int i = 0; i < n; ++i)
            output[done + i] = (float) src[(size_t) i];

        done += n;
    }
}
