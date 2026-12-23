// Loads a built .vst3 the way a DAW does and plays it through the VST3 interfaces, with
// velocities and note expression a juce::MidiBuffer cannot carry.
//   <name>Vst3NoteTest new.vst3 [old.vst3]             a synth with per-note expression
//   <name>Vst3NoteTest --pads new.vst3 [old.vst3]      a drum sampler: velocity only
// With a second plugin: plain MIDI 1.0 notes, bends and pressure must render the same samples.
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstnoteexpression.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstphysicalui.h"
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
using namespace Steinberg;
using namespace Steinberg::Vst;

static int failures = 0;
static void check (bool ok, const char* what) { std::printf ("  %s  %s\n", ok ? "PASS" : "FAIL", what); if (! ok) ++failures; }

#define NO_COM tresult PLUGIN_API queryInterface (const TUID, void** o) override { *o = nullptr; return kNoInterface; } \
               uint32 PLUGIN_API addRef() override { return 1; } uint32 PLUGIN_API release() override { return 1; }
struct Events final : IEventList
{
    std::vector<Event> v; NO_COM
    int32 PLUGIN_API getEventCount() override { return (int32) v.size(); }
    tresult PLUGIN_API getEvent (int32 i, Event& e) override { e = v[(size_t) i]; return kResultOk; }
    tresult PLUGIN_API addEvent (Event& e) override { v.push_back (e); return kResultOk; }
    Event& add (int at, uint16 type) { Event e {}; e.sampleOffset = at; e.type = type; v.push_back (e); return v.back(); }
    void on (int at, int ch, int key, float vel, int id = -1) { auto& e = add (at, Event::kNoteOnEvent); e.noteOn = { (int16) ch, (int16) key, 0.0f, vel, 0, id }; }
    void off (int at, int ch, int key, int id = -1) { auto& e = add (at, Event::kNoteOffEvent); e.noteOff = { (int16) ch, (int16) key, 0.0f, id, 0.0f }; }
    void poly (int at, int ch, int key, float p) { auto& e = add (at, Event::kPolyPressureEvent); e.polyPressure = { (int16) ch, (int16) key, p, -1 }; }
    void expr (int at, int id, NoteExpressionTypeID t, double x) { auto& e = add (at, Event::kNoteExpressionValueEvent); e.noteExpressionValue = { t, id, x }; }
};
struct Queue final : IParamValueQueue
{
    ParamID id = 0; double value = 0; NO_COM
    ParamID PLUGIN_API getParameterId() override { return id; }
    int32 PLUGIN_API getPointCount() override { return 1; }
    tresult PLUGIN_API getPoint (int32, int32& o, ParamValue& x) override { o = 0; x = value; return kResultOk; }
    tresult PLUGIN_API addPoint (int32, ParamValue, int32&) override { return kResultFalse; }
};
struct Changes final : IParameterChanges
{
    std::vector<Queue> q; NO_COM
    int32 PLUGIN_API getParameterCount() override { return (int32) q.size(); }
    IParamValueQueue* PLUGIN_API getParameterData (int32 i) override { return &q[(size_t) i]; }
    IParamValueQueue* PLUGIN_API addParameterData (const ParamID&, int32&) override { return nullptr; }
    void set (ParamID id, double v) { Queue x; x.id = id; x.value = v; q.push_back (x); }
};

struct Plugin
{
    HMODULE lib = nullptr; IComponent* comp = nullptr; IAudioProcessor* proc = nullptr; IEditController* ctl = nullptr; IMidiMapping* map = nullptr;
    HostApplication host; bool ok = false; Changes first;

    explicit Plugin (std::string path)
    {
        if (GetFileAttributesA (path.c_str()) & FILE_ATTRIBUTE_DIRECTORY)
            path += "\\Contents\\x86_64-win\\" + path.substr (path.find_last_of ("\\/") + 1);
        lib = LoadLibraryA (path.c_str());
        if (lib == nullptr) { std::printf ("cannot load %s\n", path.c_str()); return; }
        if (auto init = (bool (PLUGIN_API*)()) GetProcAddress (lib, "InitDll")) init();
        auto* f = ((IPluginFactory* (PLUGIN_API*)()) GetProcAddress (lib, "GetPluginFactory"))();
        for (int32 i = 0; i < f->countClasses(); ++i)
        {
            PClassInfo c; f->getClassInfo (i, &c);
            if (std::strcmp (c.category, kVstAudioEffectClass) == 0) f->createInstance (c.cid, INLINE_UID_OF (IComponent), (void**) &comp);
        }
        if (comp == nullptr) return;
        comp->initialize (static_cast<IHostApplication*> (&host));
        TUID cc; comp->getControllerClassId (cc);
        f->createInstance (cc, INLINE_UID_OF (IEditController), (void**) &ctl);
        if (ctl == nullptr) return;
        ctl->initialize (static_cast<IHostApplication*> (&host));
        IConnectionPoint *a = nullptr, *b = nullptr;
        comp->queryInterface (INLINE_UID_OF (IConnectionPoint), (void**) &a); ctl->queryInterface (INLINE_UID_OF (IConnectionPoint), (void**) &b);
        if (a != nullptr && b != nullptr) { a->connect (b); b->connect (a); }
        comp->queryInterface (INLINE_UID_OF (IAudioProcessor), (void**) &proc);
        ctl->queryInterface (INLINE_UID_OF (IMidiMapping), (void**) &map);
        ProcessSetup ps { kRealtime, kSample32, 256, 48000.0 };
        proc->setupProcessing (ps);
        comp->activateBus (kAudio, kOutput, 0, true); comp->activateBus (kEvent, kInput, 0, true);
        comp->setActive (true); proc->setProcessing (true);
        ok = map != nullptr;
    }
    ~Plugin() { if (proc) { proc->setProcessing (false); comp->setActive (false); } if (ctl) ctl->terminate(); if (comp) comp->terminate(); }   // the library stays loaded

    ParamID find (const char* title)
    {
        for (int32 i = 0; i < ctl->getParameterCount(); ++i)
        {
            ParameterInfo pi {}; ctl->getParameterInfo (i, pi);
            std::string t; for (int k = 0; k < 127 && pi.title[k] != 0; ++k) t += (char) pi.title[k];
            if (t == title) return pi.id;
        }
        return kNoParamId;
    }
    bool set (const char* title, double norm) { const auto id = find (title); if (id == kNoParamId) { std::printf ("no parameter '%s'\n", title); return false; } ctl->setParamNormalized (id, norm); first.set (id, norm); return true; }
    void cc (Changes& c, int ch, int number, double v) { ParamID id; if (map->getMidiControllerAssignment (0, (int16) ch, (CtrlNumber) number, id) == kResultOk) c.set (id, v); }

    using Fill = std::function<void (int, Events&, Changes&)>;
    std::vector<float> run (int blocks, const Fill& fill)
    {
        std::vector<float> out, l (256), r (256);
        for (int b = 0; b < blocks; ++b)
        {
            Events e; Changes c = first; first.q.clear(); fill (b, e, c);
            float* ch[2] { l.data(), r.data() };
            AudioBusBuffers ob {}; ob.numChannels = 2; ob.channelBuffers32 = ch;
            ProcessContext pc {}; pc.sampleRate = 48000.0; pc.state = ProcessContext::kPlaying;
            ProcessData d {}; d.processMode = kRealtime; d.symbolicSampleSize = kSample32; d.numSamples = 256;
            d.numOutputs = 1; d.outputs = &ob; d.inputEvents = &e; d.inputParameterChanges = &c; d.processContext = &pc;
            proc->process (d);
            for (int i = 0; i < 256; ++i) { out.push_back (l[(size_t) i]); out.push_back (r[(size_t) i]); }
        }
        return out;
    }
};

static double tone (const std::vector<float>& x, double note)
{
    const int n = 24000; const size_t s = x.size() / 2 - n; const double w = 2.0 * 3.14159265358979 * 440.0 * std::pow (2.0, (note - 69.0) / 12.0) / 48000.0;
    double re = 0, im = 0;
    for (int i = 0; i < n; ++i) { const double h = (0.5 - 0.5 * std::cos (2.0 * 3.14159265358979 * i / n)) * (x[2 * (s + (size_t) i)] + x[2 * (s + (size_t) i) + 1]); re += h * std::cos (w * i); im += h * std::sin (w * i); }
    return std::sqrt (re * re + im * im) / n;
}
static double energy (const std::vector<float>& x) { double s = 0; for (size_t i = x.size() / 2; i < x.size(); ++i) s += (double) x[i] * x[i]; return s; }

// A busy MIDI 1.0 performance: every velocity, two channels, bends, pressure, pedal.
static std::vector<float> performance (Plugin& p)
{
    return p.run (1500, [&] (int b, Events& e, Changes& c)
    {
        const int k = b / 10;
        if (b % 10 == 0) e.on (b % 256, k % 3, 36 + (k * 7) % 60, (float) (1 + (k * 11) % 127) / 127.0f, k);
        if (b % 10 == 8) e.off (b % 256, k % 3, 36 + (k * 7) % 60, k);
        if (b % 37 == 0) p.cc (c, k % 3, kPitchBend, 0.5 + 0.5 * std::sin (b * 0.1));
        if (b % 41 == 0) p.cc (c, 0, kAfterTouch, (b % 5) / 5.0);
        if (b % 53 == 0) e.poly (5, k % 3, 36 + (k * 7) % 60, (b % 7) / 7.0f);
        if (b % 97 == 0) p.cc (c, 0, 64, (b / 97) % 2 ? 1.0 : 0.0);
        if (b % 61 == 0) p.cc (c, 0, 1, (b % 9) / 9.0);
    });
}

static int pads (int argc, char** argv)
{
    auto hit = [] (Plugin& p, float vel, int key) { return p.run (60, [&] (int b, Events& e, Changes&) { if (b == 4) e.on (0, 0, key, vel, 1); }); };
    auto rms = [] (const std::vector<float>& x) { double s = 0; for (auto v : x) s += (double) v * v; return std::sqrt (s); };
    std::puts ("[1] Fine velocity on the pads, through the VST3");
    std::vector<double> e;
    for (int i = 0; i <= 8; ++i) { Plugin p (argv[2]); if (! p.ok) return 2; e.push_back (rms (hit (p, (float) ((64.0 + i / 8.0) / 127.0), 36))); }
    Plugin p2 (argv[2]); const double again = rms (hit (p2, 64.0f / 127.0f, 36));
    bool rising = true; for (size_t i = 1; i < e.size(); ++i) rising = rising && e[i] > e[i - 1];
    for (auto x : e) std::printf ("    %.6f", x); std::printf ("\n    velocity 64 again: %.6f\n", again);
    check (rising, "seven levels between velocity 64 and 65");
    if (argc > 3)
    {
        std::puts ("[2] MIDI 1.0 playing against the older version");
        std::vector<float> r[3];
        for (int i = 0; i < 3; ++i) { Plugin p (argv[i == 0 ? 2 : 3]); if (! p.ok) return 2; r[i] = performance (p); }
        float same = 0, diff = 0, peak = 0;
        for (size_t i = 0; i < r[0].size(); ++i) { diff = std::fmax (diff, std::fabs (r[0][i] - r[1][i])); same = std::fmax (same, std::fabs (r[1][i] - r[2][i])); peak = std::fmax (peak, std::fabs (r[1][i])); }
        std::printf ("    peak %.3f, old against itself %.9f, new against old %.9f\n", peak, same, diff);
        check (peak > 0.05f, "not silent");
        check (diff <= same, same == 0.0f ? "identical, sample for sample" : "differs no more than the old version does from itself");
    }
    return 0;
}

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    if (argc > 2 && std::strcmp (argv[1], "--pads") == 0)
    {
        CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED);
        if (const int r = pads (argc, argv); r != 0) TerminateProcess (GetCurrentProcess(), (UINT) r);
        std::printf (failures == 0 ? "ALL PASSED\n" : "%d FAILED\n", failures);
        std::fflush (stdout);
        TerminateProcess (GetCurrentProcess(), failures == 0 ? 0u : 1u);
    }
    if (argc < 2) { std::puts ("usage: new.vst3 [old.vst3]"); return 2; }
    CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED);

    auto open = [&] (bool perNote) { auto p = std::make_unique<Plugin> (argv[1]); if (! p->ok) std::exit (2);
        p->set ("Analog Drift", 0); p->set ("Stereo Spread", 0); p->set ("DCO 2 Volume", 0); p->set ("Per-Note Expression", perNote ? 1 : 0); return p; };

    std::puts ("[1] What the host is told");
    {
        auto p = open (false);
        INoteExpressionController* n = nullptr; INoteExpressionPhysicalUIMapping* u = nullptr;
        p->ctl->queryInterface (INLINE_UID_OF (INoteExpressionController), (void**) &n);
        p->ctl->queryInterface (INLINE_UID_OF (INoteExpressionPhysicalUIMapping), (void**) &u);
        check (n != nullptr && n->getNoteExpressionCount (0, 0) == 3, "three note expressions");
        NoteExpressionTypeInfo t {}; bool found = false;
        for (int i = 0; n != nullptr && i < 3; ++i) if (n->getNoteExpressionInfo (0, 0, i, t) == kResultOk && t.typeId == kTuningTypeID) found = t.valueDesc.defaultValue == 0.5;
        check (found, "tuning is one of them, centred");
        PhysicalUIMap m[3] { { kPUIXMovement, 0 }, { kPUIYMovement, 0 }, { kPUIPressure, 0 } }; PhysicalUIMapList l { 3, m };
        check (u != nullptr && u->getPhysicalUIMapping (0, 0, l) == kResultOk && m[0].noteExpressionTypeID == kTuningTypeID && m[1].noteExpressionTypeID == kBrightnessTypeID && m[2].noteExpressionTypeID > kCustomStart, "MPE axes are mapped");
        if (n) n->release(); if (u) u->release();
    }

    std::puts ("[2] Fine velocity through the VST3");
    {
        std::vector<double> e;
        for (int i = 0; i <= 8; ++i)
        {
            auto p = open (false); p->set ("Velocity > VCA1", 1.0); p->set ("VCA 1 Level", 0.0);
            e.push_back (energy (p->run (40, [&] (int b, Events& ev, Changes&) { if (b == 0) ev.on (0, 0, 60, (float) ((64.0 + i / 8.0) / 127.0), 1); })));
        }
        bool rising = true; for (size_t i = 1; i < e.size(); ++i) rising = rising && e[i] > e[i - 1];
        for (auto x : e) std::printf ("    %.6f", x); std::puts ("");
        check (rising, "seven levels between velocity 64 and 65");
        auto p = open (false); p->set ("Velocity > VCA1", 0.5);
        check (energy (p->run (40, [&] (int b, Events& ev, Changes&) { if (b == 0) ev.on (0, 0, 60, 0.002f, 1); })) > 1.0e-6, "the softest velocities still start a note");
    }

    std::puts ("[3] Per-note expression through the VST3");
    {
        auto play = [&] (Plugin& p) { return p.run (170, [&] (int b, Events& e, Changes&)
            { if (b == 0) { e.on (0, 0, 60, 0.8f, 101); e.on (0, 0, 67, 0.8f, -7); } if (b == 4) e.expr (3, -7, kTuningTypeID, 0.5 - 2.0 / 240.0); }); };
        auto a = open (true); auto x = play (*a);
        check (tone (x, 65) > 10 * tone (x, 67) && tone (x, 60) > 10 * tone (x, 58), "on: tuning moves its own note only (also with a negative note id)");
        auto b = open (false); x = play (*b);
        check (tone (x, 67) > 10 * tone (x, 65), "off: ignored");
        auto c = open (true);
        x = c->run (170, [&] (int bl, Events& e, Changes& ch) { if (bl == 0) { e.on (0, 1, 60, 0.8f, 1); e.on (0, 2, 67, 0.8f, 2); } if (bl == 4) c->cc (ch, 1, kPitchBend, 0.5 + 0.5 * 3.0 / 48.0); });
        check (tone (x, 63) > 10 * tone (x, 60) && tone (x, 67) > 10 * tone (x, 70), "on: MPE channel bend moves its own note only");
    }

    if (argc > 2)
    {
        std::puts ("[4] MIDI 1.0 playing against the older version");
        for (int pressureToFilter = 0; pressureToFilter < 2; ++pressureToFilter)
        {
            std::vector<float> r[3];
            for (int i = 0; i < 3; ++i)
            {
                Plugin p (argv[i == 0 ? 1 : 2]); if (! p.ok) return 2;
                p.set ("Velocity > VCA1", 0.9); p.set ("VCA 1 Level", 0.1); if (pressureToFilter) { p.set ("Pressure > VCF Freq", 0.9); p.set ("VCF Lever 1", 1.0); }
                r[i] = performance (p);
            }
            float same = 0, diff = 0, peak = 0;
            for (size_t i = 0; i < r[0].size(); ++i) { diff = std::fmax (diff, std::fabs (r[0][i] - r[1][i])); same = std::fmax (same, std::fabs (r[1][i] - r[2][i])); peak = std::fmax (peak, std::fabs (r[1][i])); }
            std::printf ("    peak %.3f, old against itself %.9f, new against old %.9f\n", peak, same, diff);
            check (same == 0.0f && peak > 0.05f, "the comparison is repeatable and not silent");
            check (diff == 0.0f, pressureToFilter ? "identical with pressure and bend on the filter" : "identical, sample for sample");
        }
    }
    std::printf (failures == 0 ? "ALL PASSED\n" : "%d FAILED\n", failures);
    std::fflush (stdout);
    TerminateProcess (GetCurrentProcess(), failures == 0 ? 0u : 1u);
}
