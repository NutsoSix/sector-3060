#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

/**
    A real-time, allocation-free, arbitrary-ratio mono sample-rate converter.

    Uses a windowed-sinc (Blackman-Harris) low-pass kernel with a pre-computed
    phase table. The kernel cutoff follows the conversion direction, so both
    upsampling and downsampling are band-limited correctly.

    Latency is an integer number of input samples (half the kernel length) and
    the caller must report it to the host.
*/
class SincResampler
{
public:
    SincResampler() = default;

    /** Prepares the converter. Call from a non-audio thread. */
    void prepare (double inputRate, double outputRate, int maxInputBlock)
    {
        inputSampleRate  = inputRate  > 0.0 ? inputRate  : 48000.0;
        outputSampleRate = outputRate > 0.0 ? outputRate : inputSampleRate;
        ratio            = outputSampleRate / inputSampleRate;
        step             = inputSampleRate / outputSampleRate;
        bypass           = std::abs (ratio - 1.0) < 1.0e-9;

        // Anti-imaging / anti-aliasing cutoff, normalised to the input Nyquist.
        // Upsampling keeps the full input band; downsampling must band-limit to
        // the output Nyquist.
        const double cutoff = ratio < 1.0 ? ratio : 1.0;

        // 32 taps at full bandwidth; stretch the kernel as the cutoff falls so
        // that the transition band stays constant in Hz.
        halfTaps = (int) std::ceil (32.0 / cutoff);
        halfTaps = std::max (8, halfTaps);

        buildKernel (cutoff);

        const int needed = 2 * halfTaps + std::max (maxInputBlock, 1) + 32;
        int ringSize = 1;
        while (ringSize < needed)
            ringSize <<= 1;

        ring.assign ((size_t) ringSize, 0.0f);
        ringMask = (uint32_t) (ringSize - 1);

        writeCount = 0;
        nextPos    = 0.0;
        lastOutput = 0.0f;
    }

    /** Clears all history without reallocating. */
    void reset() noexcept
    {
        std::fill (ring.begin(), ring.end(), 0.0f);
        writeCount = 0;
        nextPos    = 0.0;
        lastOutput = 0.0f;
    }

    /** Converts up to maxOutput samples. Returns the number written. */
    int process (const float* input, int numInput, float* output, int maxOutput) noexcept
    {
        if (numInput <= 0 || maxOutput <= 0)
            return 0;

        if (bypass)
        {
            const int n = std::min (numInput, maxOutput);
            std::memcpy (output, input, (size_t) n * sizeof (float));
            if (n > 0)
                lastOutput = output[n - 1];
            return n;
        }

        for (int i = 0; i < numInput; ++i)
            ring[(writeCount + (uint64_t) i) & ringMask] = input[i];

        writeCount += (uint64_t) numInput;

        int produced = 0;

        while (produced < maxOutput)
        {
            const int64_t centre = (int64_t) std::floor (nextPos);

            // We need the full right-hand side of the kernel to be available.
            if (centre + halfTaps >= (int64_t) writeCount)
                break;

            const double frac = nextPos - (double) centre;

            double acc = 0.0;
            double norm = 0.0;

            const int first = -halfTaps + 1;

            for (int k = first; k <= halfTaps; ++k)
            {
                const double distance = std::abs ((double) k - frac);
                const float  h        = kernelAt (distance);

                const int64_t index = centre + k;
                const float   x     = index < 0 ? 0.0f : ring[(uint64_t) index & ringMask];

                acc  += (double) x * (double) h;
                norm += (double) h;
            }

            const float y = norm > 1.0e-12 ? (float) (acc / norm) : 0.0f;
            output[produced++] = y;
            lastOutput = y;

            nextPos += step;
        }

        return produced;
    }

    int getLatencyInInputSamples() const noexcept { return bypass ? 0 : halfTaps; }
    bool isBypass() const noexcept { return bypass; }
    double getRatio() const noexcept { return ratio; }

private:
    static constexpr int kPhases = 512;

    static double blackmanHarris (double u) noexcept
    {
        // u in [-1, 1] across the kernel
        const double pi = 3.14159265358979323846;
        return 0.35875
             + 0.48829 * std::cos (pi * u)
             + 0.14128 * std::cos (2.0 * pi * u)
             + 0.01168 * std::cos (3.0 * pi * u);
    }

    static double kernel (double t, double cutoff, int half)
    {
        if (t >= (double) half)
            return 0.0;

        const double pi = 3.14159265358979323846;
        const double x  = pi * cutoff * t;
        const double s  = t < 1.0e-9 ? 1.0 : std::sin (x) / x;

        return cutoff * s * blackmanHarris (t / (double) half);
    }

    void buildKernel (double cutoff)
    {
        const int size = halfTaps * kPhases + 2;
        table.resize ((size_t) size);

        for (int i = 0; i < size; ++i)
        {
            const double t = (double) i / (double) kPhases;
            table[(size_t) i] = (float) kernel (t, cutoff, halfTaps);
        }
    }

    float kernelAt (double distance) const noexcept
    {
        const double pos = distance * (double) kPhases;
        const int    i   = (int) pos;

        if (i >= (int) table.size() - 1)
            return 0.0f;

        const float f = (float) (pos - (double) i);
        return table[(size_t) i] + f * (table[(size_t) i + 1] - table[(size_t) i]);
    }

    std::vector<float> table;
    std::vector<float> ring;

    double inputSampleRate  = 48000.0;
    double outputSampleRate = 48000.0;
    double ratio            = 1.0;
    double step             = 1.0;
    double nextPos          = 0.0;

    int halfTaps = 32;
    uint32_t ringMask = 0;
    uint64_t writeCount = 0;
    float lastOutput = 0.0f;
    bool bypass = true;
};
