/* Turns every panel control on the real processor and prints how much a pad
   hit changes: the largest change of any audible octave band in dB, and the
   change of the whole hit. Factory pad, sampled pad and captured pad, each
   without and with a NAM model on the bus.
     SECTOR3060Controls [nam 0|1] [mode 0..3]   prints the table (no arguments: all),
   exit code 1 when a control that must be heard does nothing. */
#include "PluginProcessor.h"
#include <juce_dsp/juce_dsp.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>
#include <windows.h>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace
{
constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

void pump (int ms)
{
    const auto end = GetTickCount64() + (ULONGLONG) ms;
    MSG msg;
    while (GetTickCount64() < end)
    {
        while (PeekMessageW (&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage (&msg); DispatchMessageW (&msg); }
        Sleep (5);
    }
}

std::vector<float> hit (MPC3060AudioProcessor& p, int pad, double seconds = 0.8)
{
    juce::AudioBuffer<float> buf (p.getTotalNumOutputChannels(), kBlock);
    juce::MidiBuffer midi;
    for (int b = 0; b < (int) (0.7 * kRate / kBlock); ++b) { buf.clear(); p.processBlock (buf, midi); }   // tail of the last hit
    p.triggerPad (pad, 0.9f);
    std::vector<float> out;
    for (int b = 0; b < (int) (seconds * kRate / kBlock); ++b)
    {
        buf.clear();
        p.processBlock (buf, midi);
        for (int i = 0; i < kBlock; ++i) out.push_back (buf.getSample (0, i));
    }
    return out;
}

/* Energy in dB per octave band, 40 Hz up. */
std::vector<double> bands (const std::vector<float>& s)
{
    juce::dsp::FFT fft (15);
    std::vector<float> d (2u << 15, 0.0f);
    for (size_t i = 0; i < s.size() && i < (1u << 15); ++i) d[i] = s[i];
    fft.performFrequencyOnlyForwardTransform (d.data());
    std::vector<double> e;
    for (double f = 40.0; f < 20000.0; f *= 2.0)
    {
        double sum = 1.0e-9;
        for (int k = (int) (f * 32768.0 / kRate); k < (int) (f * 2.0 * 32768.0 / kRate) && k < 16384; ++k) sum += (double) d[(size_t) k] * d[(size_t) k];
        e.push_back (10.0 * std::log10 (sum));
    }
    return e;
}

struct Change { double band = 0.0, whole = 0.0; };

Change compare (const std::vector<float>& a, const std::vector<float>& b)
{
    const auto x = bands (a), y = bands (b);
    double top = -200.0;
    for (size_t i = 0; i < x.size(); ++i) top = std::max ({ top, x[i], y[i] });
    Change c;
    for (size_t i = 0; i < x.size(); ++i)
        if (std::max (x[i], y[i]) > top - 40.0) c.band = std::max (c.band, std::abs (std::max (x[i], top - 60.0) - std::max (y[i], top - 60.0)));
    double d = 0.0, r = 1.0e-12;
    for (size_t i = 0; i < a.size(); ++i) { d += std::pow (a[i] - b[i], 2.0); r += std::pow (a[i], 2.0); }
    c.whole = std::sqrt (d / r);
    return c;
}
} // namespace

int main (int argc, char** argv)
{
    const int onlyNam = argc > 1 ? std::atoi (argv[1]) : -1, onlyMode = argc > 2 ? std::atoi (argv[2]) : -1;
    int dead = 0;
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    juce::ScopedJuceInitialiser_GUI gui;
    std::unique_ptr<juce::AudioProcessor> base (createPluginFilter());
    auto* p = dynamic_cast<MPC3060AudioProcessor*> (base.get());
    if (p == nullptr) return 1;
    p->setPlayConfigDetails (0, 2, kRate, kBlock);
    p->prepareToPlay (kRate, kBlock);

    auto set = [&] (const char* id, float v) { auto* q = p->apvts.getParameter (id); if (q == nullptr) std::printf ("no %s\n", id); else q->setValueNotifyingHost (q->convertTo0to1 (v)); };
    auto def = [&] (const char* id) { auto* q = p->apvts.getParameter (id); q->setValueNotifyingHost (q->getDefaultValue()); };

    // a sampled pad: a sung-like buzz with vowel peaks at 700 and 1200 Hz
    auto wav = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector3060_controls_vox" + juce::String (GetCurrentProcessId()) + ".wav");
    {
        juce::AudioBuffer<float> b (1, 48000);
        for (int i = 0; i < 48000; ++i)
        {
            double s = 0.0;
            for (int h = 1; h < 60; ++h)
            {
                const double f = 140.0 * h;
                const double g = 0.05 + std::exp (-std::pow ((f - 700.0) / 130.0, 2.0)) + 0.6 * std::exp (-std::pow ((f - 1200.0) / 160.0, 2.0)) + 0.3 * std::exp (-std::pow ((f - 2600.0) / 250.0, 2.0));
                s += g * std::sin (juce::MathConstants<double>::twoPi * f * i / kRate) / std::sqrt ((double) h);
            }
            b.setSample (0, i, (float) (0.15 * s));
        }
        wav.deleteFile();
        juce::WavAudioFormat f;
        std::unique_ptr<juce::OutputStream> o (wav.createOutputStream().release());
        auto w = f.createWriterFor (o, juce::AudioFormatWriterOptions().withSampleRate (kRate).withNumChannels (1).withBitsPerSample (24));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    const auto imp = p->importSampleFile (3, wav);
    std::printf ("sample on pad 4: %s\n", juce::JSON::toString (imp, true).substring (0, 160).toRawUTF8());
    pump (300);

    struct C { const char* id; float lo, hi; };
    const C controls[] = { { "formant", -12, 12 }, { "timestretch", 50, 200 }, { "punch", 0, 100 }, { "tuning", -7, 7 }, { "decay", 60, 2000 },
                           { "filter_cutoff", 1000, 20000 }, { "resonance", 0.7f, 10 }, { "drive", 0, 20 }, { "compand", 0, 100 }, { "master_clock", 20000, 48000 } };
    double noise = 0.0, noiseWhole = 0.0;   // what two equal hits differ by (free-running parts of the bus)
    auto verdict = [&] (const Change& a, const Change& b, bool must)
    {
        // A NAM model evens the level out, so a control may show in the waveform more than in a band.
        const bool nothing = std::max (a.band, b.band) < 1.0 + noise
                             && std::max (a.whole, b.whole) < 0.1 + 2.0 * noiseWhole;
        if (nothing && must) ++dead;
        return nothing ? "   <-- nothing" : "";
    };
    const char* dests[] = { "stretch", "formant", "punch", "pitch", "cutoff", "drive", "decay" };

    for (int nam = 0; nam < 2; ++nam)
    {
        if (onlyNam >= 0 && nam != onlyNam) continue;
        if (nam == 1)
        {
            p->loadNamModelFromFile (juce::File (CONTROLS_NAM_DIR).getChildFile ("wavenet_a1_standard.nam"));
            // wait until the model is heard, not only asked for
            const auto dry = hit (*p, 0);
            bool heard = false;
            for (int i = 0; i < 40 && ! heard; ++i) { pump (250); heard = compare (dry, hit (*p, 0)).whole > 0.05; }
            pump (1000);
            std::printf ("NAM model %s\n", heard ? "running" : "NOT HEARD");
            if (! heard) ++dead;
        }
        for (int mode = 0; mode < 4; ++mode)
        {
            if (onlyMode >= 0 && mode != onlyMode) continue;
            const int pad = mode == 0 ? 0 : mode == 1 ? 1 : 3;
            const char* names[] = { "factory pad 1", "factory pad 2", "sampled pad 4", "sampled pad 4, captured" };
            set ("dac_jitter", 0.0f); set ("matrix_amount", 0.0f);
            if (mode == 3) p->capturePadMemory (3);
            hit (*p, pad);
            const auto ref = hit (*p, pad);
            const auto again = compare (ref, hit (*p, pad));
            noise = again.band; noiseWhole = again.whole;
            double level = 0.0; for (float v : ref) level = std::max (level, (double) std::abs (v));
            std::printf ("\n== %s, %s   (peak %.3f, same hit twice: %.1f dB / %.2f)\n", names[mode], nam ? "NAM loaded" : "no NAM", level, again.band, again.whole);
            for (const auto& c : controls)
            {
                set (c.id, c.lo); const auto a = compare (ref, hit (*p, pad));
                set (c.id, c.hi); const auto b = compare (ref, hit (*p, pad));
                def (c.id);
                std::printf ("  %-13s low %5.1f dB / %.2f   high %5.1f dB / %.2f%s\n", c.id, a.band, a.whole, b.band, b.whole, verdict (a, b, std::string (c.id) != "filter_cutoff" || mode >= 2));
            }
            for (int d = 0; d < 7; ++d)
            {
                set ("matrix_dest", (float) d);
                set ("matrix_amount", -100.0f); const auto a = compare (ref, hit (*p, pad));
                set ("matrix_amount", 100.0f);  const auto b = compare (ref, hit (*p, pad));
                set ("matrix_amount", 0.0f);
                std::printf ("  matrix %-7s -100 %5.1f dB / %.2f   +100 %5.1f dB / %.2f%s\n", dests[d], a.band, a.whole, b.band, b.whole, verdict (a, b, true));
            }
            set ("matrix_dest", 0.0f);
        }
        p->clearPadMemory (3);
    }
    wav.deleteFile();
    std::printf ("\n%d dead control%s\n", dead, dead == 1 ? "" : "s");
    return dead == 0 ? 0 : 1;
}
