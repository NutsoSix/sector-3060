/* The ANVIL strip and pitch drop (dsp/AnvilStrip.h, dsp/Voice.h). Included by the
   unit test, after its check() helper. Next to Anvil's own source, the strip is
   also compared with Anvil's, sample by sample. */
#pragma once

#include "dsp/AnvilStrip.h"

#if __has_include("../../Anvil/Source/dsp/PadChain.h")
 #include "../../Anvil/Source/dsp/PadChain.h"
 #define ANVIL_REFERENCE 1
#endif

namespace anviltest
{
constexpr double kPi = 3.14159265358979323846;

inline std::vector<float> drumLoop (double sr, int n)
{
    std::vector<float> x ((size_t) n);
    uint32_t rng = 12345;
    for (int i = 0; i < n; ++i)
    {
        const double t = std::fmod (i / sr, 0.15);
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        x[(size_t) i] = (float) (0.8 * std::exp (-t * 30.0) * std::sin (2.0 * kPi * (60.0 + 200.0 * std::exp (-t * 60.0)) * t)
                                 + 0.3 * std::exp (-t * 80.0) * ((int32_t) rng * 4.6566e-10));
    }
    return x;
}

/* Amplitude of one frequency (Hann window). */
inline double tone (const std::vector<float>& x, double hz, double sr)
{
    double re = 0.0, im = 0.0, w = 0.0;
    const size_t n = x.size();
    for (size_t i = 0; i < n; ++i)
    {
        const double h = 0.5 - 0.5 * std::cos (2.0 * kPi * (double) i / (double) n);
        re += h * x[i] * std::cos (2.0 * kPi * hz * (double) i / sr);
        im += h * x[i] * std::sin (2.0 * kPi * hz * (double) i / sr);
        w += h;
    }
    return 2.0 * std::sqrt (re * re + im * im) / w;
}

/* Frequency from the zero crossings of a stretch of samples. */
inline double pitchOf (const std::vector<float>& x, int from, int to, double sr)
{
    double first = -1.0, last = 0.0;
    int count = 0;
    for (int i = from + 1; i < to; ++i)
        if (x[(size_t) i - 1] < 0.0f && x[(size_t) i] >= 0.0f)
        {
            const double at = i - 1 + x[(size_t) i - 1] / (double) (x[(size_t) i - 1] - x[(size_t) i]);
            if (first < 0.0) first = at; else ++count;
            last = at;
        }
    return count > 0 ? count * sr / (last - first) : 0.0;
}

inline std::vector<float> through (mpc::AnvilStrip& s, const mpc::AnvilSettings& set, const std::vector<float>& x, double sr)
{
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i)
    {
        if (i % 128 == 0)
            s.configure (set, sr);
        y[i] = s.strip (x[i]);
    }
    return y;
}
} // namespace anviltest

void testAnvilStrip()
{
    using namespace anviltest;

   #if ANVIL_REFERENCE
    // ---- the same samples as Anvil's own strip, OVERSAMPLE off.
    struct Case { float cutoff, reso; int mode; float drive, mix, attack, sustain; };
    const Case cases[] = { { 20000, 5, 0, 6, 100, 25, 0 }, { 9000, 5, 2, 6, 100, 20, 0 }, { 12000, 10, 0, 8, 100, 35, -40 },
                           { 700, 90, 1, 30, 60, -80, 70 }, { 3000, 100, 3, 36, 100, 100, 100 }, { 16000, 0, 0, 0, 100, 0, 0 } };
    for (const double sr : { 44100.0, 48000.0, 96000.0 })
        for (const auto& c : cases)
        {
            const auto x = drumLoop (sr, 48000);
            anvil::PadChain chain;
            chain.prepare (sr);
            anvil::PadChainValues v;
            v.cutoff = c.cutoff; v.reso = c.reso; v.filterMode = c.mode; v.driveDb = c.drive;
            v.driveBlend = c.mix / 100.0f; v.transientAttack = c.attack; v.transientSustain = c.sustain;
            v.pan = -1.0f;                       // cos (0) = 1: the left channel is the strip itself
            std::vector<float> l (x.size()), r (x.size());
            for (size_t i = 0; i < x.size(); i += 128)
                chain.process (x.data() + i, l.data() + i, r.data() + i, nullptr, nullptr, nullptr, nullptr, 128, v, sr);

            mpc::AnvilSettings s;
            s.on = true;
            s.cutoff = c.cutoff; s.reso = c.reso; s.mode = (float) c.mode; s.drive = c.drive;
            s.driveMix = c.mix; s.attack = c.attack; s.sustain = c.sustain;
            mpc::AnvilStrip strip;
            strip.reset();
            const auto y = through (strip, s, x, sr);
            double worst = 0.0;
            for (size_t i = 0; i < x.size(); ++i) worst = std::max (worst, (double) std::abs (y[i] - l[i]));
            check (worst < 1.0e-6, "ANVIL strip = Anvil's own at " + std::to_string ((int) sr) + " Hz, cutoff "
                                       + std::to_string ((int) c.cutoff) + " (worst " + std::to_string (worst) + ")");
        }
   #endif

    // ---- OVERSAMPLE: the same tone, far less aliasing.
    {
        const double sr = 48000.0;
        std::vector<float> x (24000);
        for (size_t i = 0; i < x.size(); ++i) x[i] = (float) (0.5 * std::sin (2.0 * kPi * 7000.0 * (double) i / sr));
        mpc::AnvilSettings s;
        s.on = true;
        s.cutoff = 20000.0f;
        s.drive = 24.0f;
        double alias[3], main[3];
        for (int os = 0; os < 3; ++os)
        {
            s.oversample = (float) os;
            mpc::AnvilStrip strip;
            strip.reset();
            auto y = through (strip, s, x, sr);
            y.erase (y.begin(), y.begin() + 4800);
            main[os] = tone (y, 7000.0, sr);
            alias[os] = tone (y, 13000.0, sr) + tone (y, 1000.0, sr);   // 5 x and 7 x 7 kHz folded back
        }
        check (std::abs (20.0 * std::log10 (main[1] / main[0])) < 2.0 && std::abs (20.0 * std::log10 (main[2] / main[0])) < 2.0,
               "OVERSAMPLE keeps the level (" + std::to_string (main[0]) + " " + std::to_string (main[1]) + " " + std::to_string (main[2]) + ")");
        check (alias[1] < alias[0] * 0.5 && alias[2] < alias[1] * 0.5,
               "OVERSAMPLE takes the aliasing down (" + std::to_string (alias[0]) + " " + std::to_string (alias[1]) + " " + std::to_string (alias[2]) + ")");
    }

    // ---- every extreme stays finite and bounded, and the strip goes to sleep.
    for (const double sr : { 44100.0, 192000.0 })
        for (int bits = 0; bits < 64; ++bits)
        {
            mpc::AnvilSettings s;
            s.on = true;
            s.cutoff = (bits & 1) ? 20.0f : 20000.0f;
            s.reso = (bits & 2) ? 100.0f : 0.0f;
            s.mode = (float) (bits % 4);
            s.drive = (bits & 4) ? 36.0f : 0.0f;
            s.attack = (bits & 8) ? 100.0f : -100.0f;
            s.sustain = (bits & 16) ? 100.0f : -100.0f;
            s.oversample = (float) (bits % 3);
            s.blend = s.noise = (bits & 32) ? 100.0f : 0.0f;
            mpc::AnvilStrip strip;
            strip.reset();
            strip.active = true;
            strip.hit (s, 1.0f, 1.0f, 300.0f, sr);
            const auto x = drumLoop (sr, (int) (sr * 0.3));
            float peak = 0.0f;
            for (float v : x) { strip.in = v; strip.fed = true; peak = std::max (peak, std::abs (strip.tick())); }
            bool finite = std::isfinite (peak);
            int left = (int) (sr * 10.0);      // a 20 Hz filter at full resonance rings for seconds
            while (strip.active && left-- > 0) finite = finite && std::isfinite (strip.tick());
            check (finite && peak < 12.0f && ! strip.active, "ANVIL extreme " + std::to_string (bits) + ": finite, peak "
                       + std::to_string (peak) + ", stops by itself");
        }

    // ---- the mute group cuts the noise.
    {
        mpc::AnvilSettings s;
        s.on = true;
        s.blend = s.noise = 100.0f;
        auto tail = [&] (bool cut)
        {
            mpc::AnvilStrip strip;
            strip.reset();
            strip.active = true;
            strip.hit (s, 1.0f, 1.0f, 300.0f, 48000.0);
            double e = 0.0;
            for (int i = 0; i < 4800; ++i)
            {
                if (i == 480 && cut) strip.choke (48000.0);
                const float y = strip.tick();
                if (i > 960) e += (double) y * y;
            }
            return e;
        };
        check (tail (true) < tail (false) * 0.01, "a mute group cuts ANVIL's noise too");
    }

    // ---- limits, junk values, starting points.
    {
        mpc::AnvilSettings s;
        for (const auto& spec : mpc::anvilSpecs())
        {
            check (s.*(spec.value) == spec.def, std::string ("ANVIL default ") + spec.id);
            mpc::setAnvilValue (s, spec, 1.0e12);
            check (s.*(spec.value) == spec.max, std::string ("ANVIL limit ") + spec.id);
            mpc::setAnvilValue (s, spec, std::nan (""));
            check (s.*(spec.value) == spec.max, std::string ("ANVIL ignores junk ") + spec.id);
        }
        for (int i = 0; i < mpc::kAnvilStarts; ++i)
        {
            mpc::AnvilSettings p;
            mpc::applyAnvilStart (p, i);
            bool inside = p.on;
            for (const auto& spec : mpc::anvilSpecs())
                inside = inside && p.*(spec.value) >= spec.min && p.*(spec.value) <= spec.max;
            check (inside, std::string ("ANVIL start ") + mpc::anvilStarts()[(size_t) i].name);
        }
    }

    // ---- the rack: a pad keeps its strip, a strip in use is never taken.
    {
        auto rack = std::make_unique<mpc::AnvilRack<mpc::kMaxVoices>>();
        rack->reset();
        struct V { bool active; int strip; };
        std::array<V, mpc::kMaxVoices> voices {};
        for (auto& v : voices) v = { false, -1 };
        const int a = rack->claim (7, voices);
        check (rack->claim (7, voices) == a, "the same pad gets its strip back");
        bool safe = true;
        for (int hit = 0; hit < 400; ++hit)
        {
            const int strip = rack->claim (hit, voices);
            for (const auto& v : voices) safe = safe && ! (v.active && v.strip == strip);
            voices[(size_t) (hit % mpc::kMaxVoices)] = { true, strip };
        }
        check (safe, "a strip that a voice plays into is never given away");
    }
}

/* The pitch drop on a sample, straight and through the grain engine. */
void testAnvilPitchDrop()
{
    using namespace anviltest;
    auto sample = std::make_unique<mpc::SampleData>();
    const double sr = kTestRate;
    {
        juce::AudioBuffer<float> b (1, (int) (sr * 2.0));
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, (float) (0.5 * std::sin (2.0 * kPi * 400.0 * i / sr)));
        sample = makeLongTone (2.0);
        for (int i = 0; i < juce::jmin (sample->numSamples(), b.getNumSamples()); ++i)
            sample->buffer.setSample (0, i, b.getSample (0, i));
    }

    auto play = [&] (float drop, float ms, float stretch, int strip, bool pitched)
    {
        auto t = longToneTrigger (sample.get());
        t.stretchRatio = stretch;
        t.pitchSemis = pitched ? -5.0f : 0.0f;
        t.strip = strip;
        t.dropSemis = drop;
        t.dropMs = ms;
        mpc::Voice v;
        v.trigger (t, sr);
        mpc::RenderContext ctx;
        ctx.sampleRate = sr;
        ctx.clockHz = ctx.nativeClockHz;
        ctx.jitterFactor = 1.0f;
        ctx.zohRead = false;
        std::vector<float> y;
        for (int i = 0; i < (int) (sr * 0.6); ++i)
        {
            if (i % 256 == 0) v.prepareBlock (ctx);
            if (strip >= 0)
                y.push_back (v.renderToStrip());
            else
            {
                float l = 0.0f, r = 0.0f;
                v.render (ctx, l, r);
                y.push_back (l);
            }
        }
        return y;
    };

    for (const float stretch : { 1.0f, 1.5f })
    {
        const std::string how = stretch == 1.0f ? "straight" : "stretched";
        const auto plain = play (0.0f, 20.0f, stretch, -1, false);
        const auto up = play (12.0f, 400.0f, stretch, 0, false);
        const auto down = play (-12.0f, 400.0f, stretch, 0, false);
        auto at = [&] (const std::vector<float>& x, double from, double to) { return pitchOf (x, (int) (from * sr), (int) (to * sr), sr); };
        const double p0 = at (plain, 0.03, 0.06), u0 = at (up, 0.03, 0.06), d0 = at (down, 0.03, 0.06);
        // The grain engine joins grains without matching phase, so a pure tone reads a little off there.
        check (std::abs (p0 - 400.0) < (stretch == 1.0f ? 1.0 : 40.0), "no drop, " + how + ": " + std::to_string (p0) + " Hz");
        // exp (-6.9 t / 0.4 s) at 45 ms = 0.46: 584 Hz above, 308 Hz below, plus the 0.2 % impact left.
        check (std::abs (u0 - 584.0) < 35.0, "DROP +12 st on its way, " + how + ": " + std::to_string (u0) + " Hz");
        check (std::abs (d0 - 308.0) < 35.0, "DROP -12 st on its way, " + how + ": " + std::to_string (d0) + " Hz");
        const double u1 = at (up, 0.5, 0.58);
        check (std::abs (u1 - at (plain, 0.5, 0.58)) < 5.0, "DROP lands on the pad's pitch, " + how + ": " + std::to_string (u1) + " Hz");
        // Largest step, as gain-free share of the peak; the plain hit sets the measure.
        auto roughest = [] (const std::vector<float>& x)
        {
            float step = 0.0f, peak = 0.0f;
            for (size_t i = 200; i < x.size(); ++i) { step = std::max (step, std::abs (x[i] - x[i - 1])); peak = std::max (peak, std::abs (x[i])); }
            return step / std::max (1.0e-9f, peak);
        };
        const float plainStep = roughest (plain), upStep = roughest (up), downStep = roughest (down);
        check (upStep < plainStep * 2.2f && downStep < plainStep * 1.3f, "no click in the drop, " + how + " (" + std::to_string (plainStep)
                   + " plain, " + std::to_string (upStep) + " up, " + std::to_string (downStep) + " down)");
    }

    // A strip changes level and pan only: the hit itself is the plain one times its velocity.
    {
        const auto plain = play (0.0f, 20.0f, 1.0f, -1, true);
        const auto fed = play (0.0f, 20.0f, 1.0f, 0, true);
        double a = 0.0, b = 0.0;
        for (size_t i = (size_t) (sr * 0.2); i < plain.size(); ++i) { a += (double) plain[i] * plain[i]; b += (double) fed[i] * fed[i]; }
        check (std::abs (std::sqrt (a / b) - std::cos (kPi / 4.0)) < 0.01, "the strip gets the hit before level and pan");
    }
}
