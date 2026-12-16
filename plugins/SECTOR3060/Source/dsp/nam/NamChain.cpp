#include "NamChain.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "NAM/dsp.h"

namespace
{
int nextPowerOfTwo (int value)
{
    int result = 1;

    while (result < value)
        result <<= 1;

    return result;
}

double trainingRateOf (const NamModelInfo& info)
{
    return info.sampleRate > 0.0 ? info.sampleRate : 48000.0;
}
} // namespace

NamChain::NamChain (std::unique_ptr<ModelEngine> engineToUse,
                    NamModelInfo info,
                    double hostSampleRate,
                    int maxBlockSize,
                    int oversampleFactorToUse)
    : engine (std::move (engineToUse)),
      modelInfo (std::move (info)),
      modelRate (modelInfo.sampleRate > 0.0 ? modelInfo.sampleRate : 48000.0),
      oversampleFactor (std::clamp (oversampleFactorToUse, 1, 4))
{
    processingRate = modelRate * (double) oversampleFactor;
    rebuild (hostSampleRate, maxBlockSize);
}

void NamChain::reconfigure (double hostSampleRate, int maxBlockSize)
{
    rebuild (hostSampleRate, maxBlockSize);
}

void NamChain::rebuild (double hostSampleRate, int maxBlockSize)
{
    hostRate = hostSampleRate > 0.0 ? hostSampleRate : 48000.0;
    maxBlock = std::max (1, maxBlockSize);

    const double upRatio = processingRate / hostRate;

    midCapacity  = (int) std::ceil ((double) maxBlock * std::max (upRatio, 1.0)) + 32;
    downCapacity = maxBlock + 64;

    midBuffer.assign ((size_t) midCapacity, 0.0f);
    downBuffer.assign ((size_t) downCapacity, 0.0f);

    up.prepare (hostRate, processingRate, maxBlock);
    down.prepare (processingRate, hostRate, midCapacity);

    const double downLatencyHost = (double) down.getLatencyInInputSamples()
                                 * (hostRate / processingRate);

    // The FIFO is primed with the CONVERTERS' warm-up latency only. An engine
    // that carries its own latency (the GPU engine's 512-sample out-FIFO)
    // already emits that many warm-up samples itself; priming for it here too
    // would shift the stream twice while reporting it once.
    const int converterLatency = up.getLatencyInInputSamples()
                                 + (int) std::lround (downLatencyHost);

    latencySamples = converterLatency
                     + (engine != nullptr ? engine->getEngineLatencySamples() : 0);

    const int needed = latencySamples + maxBlock * 2 + 64;
    fifoSize = nextPowerOfTwo (std::max (needed, 1024));
    fifoMask = (uint32_t) (fifoSize - 1);
    fifo.assign ((size_t) fifoSize, 0.0f);

    // Prime with the converter latency so the first block already contains
    // the samples the host expects at its own timeline position.
    fifoRead = 0;
    fifoWrite = (uint64_t) std::min (converterLatency, fifoSize);

    up.reset();
    down.reset();
}

void NamChain::process (float* samples, int numFrames) noexcept
{
    if (samples == nullptr || numFrames <= 0)
        return;

    if (engine == nullptr)
        return;

    const int converted = up.process (samples, numFrames, midBuffer.data(), midCapacity);

    if (converted > 0)
    {
        engine->process (midBuffer.data(), midBuffer.data(), converted);

        const int produced = down.process (midBuffer.data(), converted,
                                           downBuffer.data(), downCapacity);

        if (produced > 0)
            push (downBuffer.data(), produced);
    }

    pull (samples, numFrames);
}

void NamChain::push (const float* data, int numSamples) noexcept
{
    for (int i = 0; i < numSamples; ++i)
    {
        if (fifoWrite - fifoRead >= (uint64_t) fifoSize)
            ++fifoRead; // overflow: drop the oldest sample

        fifo[(size_t) (fifoWrite & fifoMask)] = data[i];
        ++fifoWrite;
    }
}

void NamChain::pull (float* data, int numSamples) noexcept
{
    for (int i = 0; i < numSamples; ++i)
    {
        if (fifoRead < fifoWrite)
            data[i] = fifo[(size_t) (fifoRead++ & fifoMask)];
        else
            data[i] = 0.0f;
    }
}
