/* One sound per pad (3.0): the voice's loops, pad filter and stereo. Included by the unit tests. */

namespace onepad
{
mpc::RenderContext context()
{
    mpc::RenderContext ctx;
    ctx.sampleRate = kTestRate;
    ctx.clockHz = 44100.0;
    ctx.jitterFactor = 1.0f;
    ctx.zohRead = false;
    return ctx;
}

struct Take
{
    std::vector<float> l, r;
    double rms (double from, double to, bool right = false) const
    {
        const auto& s = right ? r : l;
        double e = 0.0; int n = 0;
        for (int i = (int) (from * kTestRate); i < (int) (to * kTestRate) && i < (int) s.size(); ++i, ++n) e += (double) s[(size_t) i] * s[(size_t) i];
        return std::sqrt (e / juce::jmax (1, n));
    }
    double step (double from, double to) const
    {
        double m = 0.0;
        for (int i = 1 + (int) (from * kTestRate); i < (int) (to * kTestRate) && i < (int) l.size(); ++i) m = juce::jmax (m, (double) std::abs (l[(size_t) i] - l[(size_t) i - 1]));
        return m;
    }
};

Take play (mpc::Voice& v, double seconds)
{
    const auto ctx = context();
    v.prepareBlock (ctx);
    Take t;
    for (int i = 0; i < (int) (seconds * kTestRate); ++i)
    {
        float l = 0.0f, r = 0.0f;
        if (v.active) v.render (ctx, l, r);
        t.l.push_back (l); t.r.push_back (r);
    }
    return t;
}
}

void testOnePadLoops()
{
    // 200 Hz: a loop of whole periods must go round without a click.
    auto tone = makeLongTone (1.0, 200.0);
    const int period = (int) (kTestRate / 200.0);
    auto loop = [&] (int type, float stretch = 1.0f)
    {
        auto t = longToneTrigger (tone.get());
        t.one = true;
        t.stretchRatio = stretch;
        t.loopStart = 40 * period;
        t.loopEnd = 80 * period - 1;
        t.loopType = type;
        return t;
    };

    mpc::Voice v;
    v.trigger (longToneTrigger (tone.get()), kTestRate);
    auto once = onepad::play (v, 1.5);
    check (! v.active, "without a loop a pad still plays once");
    const double clean = once.step (0.1, 0.9);

    v.trigger (loop (0), kTestRate);
    auto held = onepad::play (v, 3.0);
    check (v.active && held.rms (2.5, 3.0) > 0.9 * once.rms (0.2, 0.7), "FORWARD holds the sound");
    check (held.step (0.1, 3.0) < 1.3 * clean, "  with no click at the seam (" + std::to_string (held.step (0.1, 3.0)) + " / " + std::to_string (clean) + ")");
    v.noteOff();
    auto tail = onepad::play (v, 0.5);
    check (! v.active && tail.rms (0.3, 0.5) < 1.0e-6, "  and lets go with the note");

    v.trigger (loop (1), kTestRate);
    held = onepad::play (v, 3.0);
    check (v.active && held.rms (2.5, 3.0) > 0.9 * once.rms (0.2, 0.7), "ALTERNATE holds the sound");

    v.trigger (loop (3), kTestRate);
    auto dwell = loop (3);
    dwell.dwellMs = 1000;
    v.trigger (dwell, kTestRate);
    held = onepad::play (v, 3.0);
    check (held.rms (1.0, 1.2) > 0.1 && held.rms (2.6, 3.0) < 1.0e-3, "DWELL: loops for its time, then plays to the end");

    // Stretched: the granular reader loops too.
    v.trigger (loop (0, 1.5f), kTestRate);
    held = onepad::play (v, 4.0);
    check (v.active && held.rms (3.5, 4.0) > 0.5 * once.rms (0.2, 0.7), "a stretched pad loops");
}

void testOnePadTone()
{
    auto tone = makeLongTone (3.0, 4000.0);
    mpc::Voice v;
    auto t = longToneTrigger (tone.get());

    // The default settings do not change a sound.
    mpc::Voice v1, v2;                               // new voices: a used one starts a fraction of a clock tick apart
    v1.trigger (t, kTestRate);
    const auto plain = onepad::play (v1, 0.5);
    t.one = true;
    v2.trigger (t, kTestRate);
    const auto same = onepad::play (v2, 0.5);
    double d = 0.0;
    for (size_t i = 0; i < plain.l.size(); ++i) d = juce::jmax (d, (double) std::abs (plain.l[i] - same.l[i]));
    check (d < 1.0e-6, "a pad at its default settings sounds as it did (" + std::to_string (d) + ")");

    t.cutoffHz = 500.0f;
    v.trigger (t, kTestRate);
    const auto dark = onepad::play (v, 0.5);
    check (dark.rms (0.2, 0.5) < 0.05 * plain.rms (0.2, 0.5), "PAD CUTOFF at 500 Hz takes a 4 kHz tone down");
    t.velCut = 1.0f; t.cutoffHz = 8000.0f; t.velocity = 0.2f; t.velocityCurve = 0.0f;
    v.trigger (t, kTestRate);
    const double soft = onepad::play (v, 0.5).rms (0.2, 0.5);
    t.velCut = 0.0f;
    v.trigger (t, kTestRate);
    check (soft < 0.6 * onepad::play (v, 0.5).rms (0.2, 0.5), "VEL > CUTOFF closes the filter for a soft hit");

    // Two sides of a stereo sound.
    mpc::SampleData st;
    st.sourceRate = kTestRate;
    st.lengthSeconds = 1.0;
    st.buffer.setSize (1, (int) kTestRate);
    st.sides.setSize (2, (int) kTestRate);
    st.sides.clear();
    for (int i = 0; i < (int) kTestRate; ++i) st.sides.setSample (1, i, 0.5f * (float) std::sin (i * 0.05));
    st.buffer.copyFrom (0, 0, st.sides, 1, 0, (int) kTestRate);
    auto side = longToneTrigger (&st);
    side.one = true;
    side.side = 0;
    v.trigger (side, kTestRate);
    auto left = onepad::play (v, 0.3);
    side.side = 1;
    v.trigger (side, kTestRate);
    auto right = onepad::play (v, 0.3);
    check (left.rms (0.1, 0.3) < 1.0e-6 && right.rms (0.1, 0.3) < 1.0e-6 && right.rms (0.1, 0.3, true) > 0.1, "a stereo pad keeps its left and right");
}
