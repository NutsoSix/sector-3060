#pragma once

#include "Params.h"

#include <array>
#include <atomic>
#include <cstddef>

/* =============================================================================
   NAM Matrix destination memory (v1.2.0).

   The seven matrix destinations each hold the amount the user last dialled.
   The live value still travels through the frozen `matrix_dest` and
   `matrix_amount` parameters, so host automation keeps working; this store only
   supplies the value that is restored when the user switches destination.

   The sequencer that used to live here is gone: the SEQ chip now opens the NAM
   Matrix page and the waveform canvas edits this table directly.
   ============================================================================= */

namespace mpc
{
struct NamMatrix
{
    static constexpr int kDestinations = 7;
    static constexpr float kDefaultAmount = 35.0f;

    /* The message thread edits this table while the audio thread reads it from
       triggerVoice(), so each amount is atomic. Plain relaxed ordering is
       enough: a destination amount is an independent scalar, not a pointer or
       a multi-field invariant. */
    NamMatrix() noexcept { reset(); }

    std::array<std::atomic<float>, (size_t) kDestinations> amounts;

    static int clampDest (int dest) noexcept
    {
        return juce::jlimit (0, kDestinations - 1, dest);
    }

    static float clampAmount (float amount) noexcept
    {
        return juce::jlimit (-100.0f, 100.0f, amount);
    }

    void reset() noexcept
    {
        for (auto& amount : amounts)
            amount.store (kDefaultAmount, std::memory_order_relaxed);
    }

    float amount (int dest) const noexcept
    {
        return amounts[(size_t) clampDest (dest)].load (std::memory_order_relaxed);
    }

    void setAmount (int dest, float amount) noexcept
    {
        amounts[(size_t) clampDest (dest)].store (clampAmount (amount),
                                                 std::memory_order_relaxed);
    }

    void copyFrom (const float* source, int count) noexcept
    {
        if (source == nullptr)
            return;

        for (int i = 0; i < kDestinations; ++i)
            setAmount (i, source[i < count ? i : 0]);
    }

    /* CSV form: "35,35,35,35,35,35,35". Empty input resets the table. */
    juce::String encode() const
    {
        juce::String text;

        for (int i = 0; i < kDestinations; ++i)
        {
            if (i > 0)
                text << ",";

            text << juce::String (amount (i), 2);
        }

        return text;
    }

    void decode (const juce::String& text)
    {
        if (text.isEmpty())
        {
            reset();
            return;
        }

        auto tokens = juce::StringArray::fromTokens (text, ",", "");
        tokens.removeEmptyStrings();

        for (int i = 0; i < kDestinations; ++i)
        {
            if (i < tokens.size())
                setAmount (i, tokens[i].getFloatValue());
            else
                setAmount (i, kDefaultAmount);
        }
    }
};
} // namespace mpc
