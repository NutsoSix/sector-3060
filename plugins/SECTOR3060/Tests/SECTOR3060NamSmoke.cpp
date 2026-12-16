/* Headless smoke test for the vendored NAM inference path.
   Loads a real .nam file, runs a few blocks through both chains, and checks the
   output is finite and not silent. Run with a model path argument. */

#include "dsp/nam/NamLoader.h"

#include <cmath>
#include <iostream>
#include <vector>

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::cerr << "usage: MPC3060NamSmoke <model.nam>\n";
        return 2;
    }

    const juce::File file { juce::String (argv[1]) };

    auto result = loadNamModel (file, 48000.0, 512, true);

    if (! result.ok())
    {
        std::cerr << "load failed: " << result.error << '\n';
        return 1;
    }

    std::cout << "architecture=" << result.info.architecture
              << " modelRate=" << result.info.sampleRate
              << " latency=" << result.chain->getLatencySamples()
              << " outputGain=" << result.outputGain
              << " rightChain=" << (result.chainRight != nullptr ? "yes" : "no")
              << '\n';

    constexpr int blockSize = 512;
    std::vector<float> left ((size_t) blockSize);
    std::vector<float> right ((size_t) blockSize);

    double sum = 0.0;
    int count = 0;

    for (int block = 0; block < 32; ++block)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const double t = (double) (block * blockSize + i) / 48000.0;
            const float sample = 0.25f * (float) std::sin (
                2.0 * juce::MathConstants<double>::pi * 220.0 * t);
            left[(size_t) i] = sample;
            right[(size_t) i] = sample;
        }

        result.chain->process (left.data(), blockSize);

        if (result.chainRight != nullptr)
            result.chainRight->process (right.data(), blockSize);

        for (int i = 0; i < blockSize; ++i)
        {
            left[(size_t) i] *= result.outputGain;

            if (! std::isfinite (left[(size_t) i]))
            {
                std::cerr << "non-finite output\n";
                return 1;
            }

            sum += (double) left[(size_t) i] * left[(size_t) i];
            ++count;
        }
    }

    const double rms = std::sqrt (sum / (double) juce::jmax (1, count));
    std::cout << "rms=" << rms << '\n';

    if (! (rms > 1.0e-6))
    {
        std::cerr << "model output is silent\n";
        return 1;
    }

    std::cout << "NAM smoke test passed\n";
    return 0;
}
