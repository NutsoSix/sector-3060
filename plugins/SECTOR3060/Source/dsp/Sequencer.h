#pragma once

#include "Params.h"

#include <array>
#include <cstdint>

namespace mpc
{
struct SeqStep
{
    bool    on = false;
    uint8_t velocity = 100;
};

struct Pattern
{
    int length = 16;
    int bank = 0;
    std::array<std::array<SeqStep, 16>, kNumPads> steps {};
};

/* 16-step pattern per bank. The plate has no step-grid DOM controls, so the
   waveform canvas doubles as the step editor: the SEQ chip starts playback
   (left click) and toggles edit mode (right click). The selected pad is the
   track and the active bank selects the pattern. */
class Sequencer
{
public:
    Sequencer() { resetPattern(); }

    void resetPattern()
    {
        for (int b = 0; b < 4; ++b)
        {
            patterns[(size_t) b] = Pattern {};
            patterns[(size_t) b].length = 16;
            patterns[(size_t) b].bank = b;
        }

        auto& pattern = patterns[0];
        auto set = [&pattern] (int pad, int step, int vel)
        {
            auto& s = pattern.steps[(size_t) pad][(size_t) step];
            s.on = true;
            s.velocity = (uint8_t) juce::jlimit (0, 127, vel);
        };

        // pad 0 kick, pad 4 snare, pad 8 closed hat, pad 2 sub, pad 15 crash.
        set (0, 0, 122); set (0, 3, 96); set (0, 6, 110); set (0, 10, 104); set (0, 14, 108);
        set (4, 4, 116); set (4, 12, 120);
        for (int i = 0; i < 16; i += 2)
            set (8, i, i % 4 == 0 ? 96 : 78);
        set (2, 7, 92);
        set (10, 6, 84);
        set (15, 0, 88);

        activeBank = 0;
        currentStep = 0;
    }

    void setBank (int bank) noexcept
    {
        activeBank = juce::jlimit (0, 3, bank);
        patterns[(size_t) activeBank].bank = activeBank;
    }

    int getBank() const noexcept { return activeBank; }

    Pattern& getPattern() noexcept { return patterns[(size_t) activeBank]; }
    const Pattern& getPattern() const noexcept { return patterns[(size_t) activeBank]; }

    Pattern& getPattern (int bank) noexcept
    {
        return patterns[(size_t) juce::jlimit (0, 3, bank)];
    }

    const Pattern& getPattern (int bank) const noexcept
    {
        return patterns[(size_t) juce::jlimit (0, 3, bank)];
    }

    void setStep (int pad, int step, bool on, int velocity) noexcept
    {
        if (pad < 0 || pad >= kNumPads || step < 0 || step >= 16)
            return;

        auto& pattern = getPattern();
        auto& s = pattern.steps[(size_t) pad][(size_t) step];
        s.on = on;
        s.velocity = (uint8_t) juce::jlimit (0, 127, velocity);
    }

    void setLength (int length) noexcept { getPattern().length = juce::jlimit (1, 16, length); }
    int getLength() const noexcept { return getPattern().length; }

    int getCurrentStep() const noexcept { return currentStep; }
    void setCurrentStep (int step) noexcept { currentStep = juce::jlimit (0, 15, step); }

    void resetPlayback() noexcept
    {
        currentStep = 0;
        lastHostStep = -1;
        samplesToNextStep = 0.0;
    }

    /* Advances at 16th-note boundaries. Returns the step index that starts in
       this block and its sample offset, or -1 when no boundary falls here. */
    int stepBoundary (bool hostPlaying, double ppqStart, double ppqEnd,
                      double bpm, double sampleRate, int numSamples,
                      int& offsetSamples) noexcept
    {
        (void) sampleRate;
        const int length = getPattern().length;
        if (length <= 0)
            return -1;

        if (hostPlaying)
        {
            const double stepLen = 0.25; // quarter of a beat in PPQ
            const int first = (int) std::floor (ppqStart / stepLen) + 1;

            for (int s = first; (double) s * stepLen < ppqEnd; ++s)
            {
                const double boundary = (double) s * stepLen;
                const double seconds = (boundary - ppqStart) * 60.0 / juce::jmax (20.0, bpm);
                offsetSamples = (int) juce::jlimit (0.0, (double) juce::jmax (0, numSamples - 1),
                                                    std::round (seconds * sampleRate));

                const int index = ((s % length) + length) % length;
                if (index != lastHostStep % juce::jmax (1, length))
                {
                    lastHostStep = s;
                    currentStep = index;
                    return index;
                }
            }

            return -1;
        }

        // Internal fallback clock (no host playhead).
        if (samplesToNextStep <= 0.0)
            samplesToNextStep = (60.0 / juce::jmax (20.0, bpm)) * 0.25 * sampleRate;

        samplesToNextStep -= (double) numSamples;

        if (samplesToNextStep <= 0.0)
        {
            samplesToNextStep += (60.0 / juce::jmax (20.0, bpm)) * 0.25 * sampleRate;
            currentStep = (currentStep + 1) % juce::jmax (1, getPattern().length);
            offsetSamples = 0;
            return currentStep;
        }

        return -1;
    }

    /* Swing: odd 16ths are delayed by (swing - 50) / 50 of a 16th (§7). */
    static int swingOffsetSamples (int stepIndex, float swingPct, double bpm, double sampleRate) noexcept
    {
        if ((stepIndex % 2) == 0)
            return 0;

        const double amount = juce::jlimit (0.0, 0.5, (double) (swingPct - 50.0f) / 50.0);
        const double sixteenth = (60.0 / juce::jmax (20.0, bpm)) * 0.25;
        return (int) std::lround (amount * sixteenth * sampleRate);
    }

private:
    std::array<Pattern, 4> patterns {};
    int activeBank = 0;
    int currentStep = 0;
    int lastHostStep = -1;
    double samplesToNextStep = 0.0;
};
} // namespace mpc
