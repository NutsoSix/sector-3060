#include "NamLoader.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>

#include "NamEngine.h"
#include "NAM/get_dsp.h"
#include "NAM/linear.h"

namespace
{
juce::String describeFailure (const juce::String& raw)
{
    if (raw.containsIgnoreCase ("No config parser registered for architecture"))
        return raw + ". This file declares an architecture that is not part of the "
                     "NAM specification, so it is not a standard NAM model.";

    if (raw.containsIgnoreCase ("expected 'head' object")
        || raw.containsIgnoreCase ("expected 'head_size'"))
        return raw + ". This file uses a non-standard WaveNet head layout, so it is "
                     "not a standard NAM model.";

    return raw;
}

std::filesystem::path toPath (const juce::File& file)
{
#if JUCE_WINDOWS
    return std::filesystem::path (file.getFullPathName().toWideCharPointer());
#else
    return std::filesystem::path (file.getFullPathName().toStdString());
#endif
}

bool looksNonStandard (const juce::String& message)
{
    return message.containsIgnoreCase ("No config parser registered for architecture")
           || message.containsIgnoreCase ("expected 'head' object")
           || message.containsIgnoreCase ("expected 'head_size'");
}

std::unique_ptr<NamChain> makeCpuChain (std::unique_ptr<nam::DSP> dsp,
                                        const NamModelInfo& info,
                                        double hostSampleRate,
                                        int maxBlockSize)
{
    const int maxFrames = modelEngineMaxFrames (hostSampleRate, info.sampleRate,
                                                maxBlockSize);

    return std::make_unique<NamChain> (
        std::make_unique<NamEngine> (std::move (dsp), info.sampleRate, maxFrames),
        info, hostSampleRate, maxBlockSize, 1);
}

float measureModelRms (NamChain& chain)
{
    constexpr int blockSize = 512;
    std::vector<float> buffer ((size_t) blockSize, 0.0f);
    double sum = 0.0;
    int count = 0;

    for (int block = 0; block < 16; ++block)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const double t = (double) (block * blockSize + i) / 48000.0;
            buffer[(size_t) i] = 0.25f * (float) std::sin (
                2.0 * juce::MathConstants<double>::pi * 220.0 * t);
        }

        chain.process (buffer.data(), blockSize);

        if (block >= 4)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                sum += (double) buffer[(size_t) i] * buffer[(size_t) i];
                ++count;
            }
        }
    }

    return count > 0 ? (float) std::sqrt (sum / (double) count) : 0.0f;
}

std::unique_ptr<nam::DSP> makeCompatDsp (const juce::File& file,
                                         double& rateOut,
                                         juce::String& versionOut)
{
    const auto parsed = juce::JSON::parse (file);

    if (! parsed.isObject())
        return nullptr;

    const auto* obj = parsed.getDynamicObject();

    if (obj == nullptr)
        return nullptr;

    const auto weightsVar = obj->getProperty ("weights");

    if (! weightsVar.isArray())
        return nullptr;

    const auto* array = weightsVar.getArray();

    if (array == nullptr || array->size() < 2)
        return nullptr;

    std::vector<float> weights;
    weights.reserve ((size_t) array->size());

    for (const auto& value : *array)
    {
        const auto f = (float) (double) value;

        if (! std::isfinite (f))
            return nullptr;

        weights.push_back (f);
    }

    double rate = 48000.0;
    const auto rateVar = obj->getProperty ("sample_rate");

    if (! rateVar.isVoid())
    {
        const auto r = (double) rateVar;

        if (r > 0.0 && std::isfinite (r))
            rate = r;
    }

    // Normalise so the largest frequency response is unity: this fallback can
    // never boost, so a bad file cannot run away with the output.
    double peakMag = 0.0;
    const int probes = 96;

    for (int p = 0; p <= probes; ++p)
    {
        const double hz = p == 0 ? 0.0
                                 : 20.0 * std::pow (1000.0, (double) p / (double) probes);
        double re = 0.0, im = 0.0;
        const double w = 2.0 * juce::MathConstants<double>::pi * hz / rate;

        for (size_t i = 0; i < weights.size(); ++i)
        {
            re += weights[i] * std::cos (w * (double) i);
            im += weights[i] * std::sin (w * (double) i);
        }

        peakMag = juce::jmax (peakMag, std::sqrt (re * re + im * im));
    }

    if (! (peakMag > 1.0e-9))
        return nullptr;

    const auto scale = (float) (1.0 / peakMag);

    for (auto& f : weights)
        f *= scale;

    versionOut = obj->getProperty ("version").toString();
    rateOut = rate;

    return std::make_unique<nam::Linear> (1, 1, (int) weights.size(), false,
                                          weights, rate);
}
} // namespace

NamLoadResult loadNamModel (const juce::File& file,
                            double hostSampleRate,
                            int maxBlockSize,
                            bool dualMono)
{
    NamLoadResult result;
    result.path = file.getFullPathName();

    if (! file.existsAsFile())
    {
        result.error = "File not found";
        return result;
    }

    const auto extension = file.getFileExtension().toLowerCase();

    if (extension != ".nam" && extension != ".wav")
    {
        result.error = "Expected a .nam model or a linear .wav model";
        return result;
    }

    try
    {
        nam::dspData data;

        // NamEngine::Reset() pre-warms on the loader thread, so do not prewarm
        // inside get_dsp().
        auto dsp = nam::get_dsp (toPath (file), data, nam::DspLoadOptions { false });

        if (dsp == nullptr)
        {
            result.error = "The model could not be created";
            return result;
        }

        NamModelInfo info;
        info.fileName = file.getFileName();
        info.architecture = juce::String (data.architecture);
        info.fileVersion = juce::String (data.version);

        double modelRate = dsp->GetExpectedSampleRate();

        if (! (modelRate > 0.0) || ! std::isfinite (modelRate))
            modelRate = 48000.0;

        info.sampleRate = modelRate;
        info.hasLoudness = dsp->HasLoudness();

        if (info.hasLoudness)
            info.loudnessDb = dsp->GetLoudness();

        result.info = info;
        result.chain = makeCpuChain (std::move (dsp), info, hostSampleRate, maxBlockSize);

        if (dualMono)
        {
            // get_dsp() moves the weights out of dspData, so give the right
            // channel its own copy of the parsed configuration. A failure here
            // must not reject the model; the caller can fall back to mono.
            try
            {
                nam::dspData rightData = data;
                auto dspRight = nam::get_dsp (rightData, nam::DspLoadOptions { false });

                if (dspRight != nullptr)
                    result.chainRight = makeCpuChain (std::move (dspRight), info,
                                                      hostSampleRate, maxBlockSize);
            }
            catch (...)
            {
                result.chainRight.reset();
            }
        }

        if (result.chain != nullptr)
        {
            if (info.hasLoudness)
            {
                const double db = juce::jlimit (-24.0, 18.0, -18.0 - info.loudnessDb);
                result.outputGain = (float) std::pow (10.0, db / 20.0);
            }
            else
            {
                const float rms = measureModelRms (*result.chain);

                if (rms > 1.0e-6f)
                    result.outputGain = juce::jlimit (0.003f, 4.0f, 0.125f / rms);
            }
        }
    }
    catch (const std::exception& e)
    {
        const auto message = juce::String (e.what());

        if (looksNonStandard (message))
        {
            double compatRate = 48000.0;
            juce::String compatVersion;

            if (auto compat = makeCompatDsp (file, compatRate, compatVersion))
            {
                NamModelInfo info;
                info.fileName = file.getFileName();
                info.architecture = "Compat (linear FIR)";
                info.fileVersion = compatVersion.isNotEmpty() ? compatVersion
                                                              : juce::String ("?");
                info.sampleRate = compatRate;
                info.hasLoudness = false;

                result.info = info;
                result.chain = makeCpuChain (std::move (compat), info, hostSampleRate,
                                             maxBlockSize);

                if (dualMono)
                {
                    try
                    {
                        if (auto compatRight = makeCompatDsp (file, compatRate, compatVersion))
                            result.chainRight = makeCpuChain (std::move (compatRight), info,
                                                              hostSampleRate, maxBlockSize);
                    }
                    catch (...)
                    {
                        result.chainRight.reset();
                    }
                }

                if (result.chain != nullptr)
                {
                    const float rms = measureModelRms (*result.chain);

                    if (rms > 1.0e-6f)
                        result.outputGain = juce::jlimit (0.003f, 4.0f, 0.125f / rms);
                }

                return result;
            }
        }

        result.error = describeFailure (message);
    }
    catch (...)
    {
        result.error = "Unknown error while loading the model";
    }

    return result;
}
