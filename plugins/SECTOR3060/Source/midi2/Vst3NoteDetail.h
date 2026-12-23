#pragma once
// Included right after JUCE's juce_VST3Common.h, in the VST3 wrapper only (Midi2.cmake).
// Same conversion as JUCE's, plus the detail messages of NoteDetail.h.
#include "NoteDetail.h"

namespace notedetail
{
constexpr Steinberg::Vst::NoteExpressionTypeID kPressureExpression = Steinberg::Vst::kCustomStart + 1;

class DetailedEventList : public juce::MidiEventList
{
    struct OneEvent final : Steinberg::Vst::IEventList      // lives on the stack for one call
    {
        Steinberg::Vst::Event e {};
        Steinberg::int32 PLUGIN_API getEventCount() override { return 1; }
        Steinberg::tresult PLUGIN_API getEvent (Steinberg::int32, Steinberg::Vst::Event& out) override { out = e; return Steinberg::kResultOk; }
        Steinberg::tresult PLUGIN_API addEvent (Steinberg::Vst::Event&) override { return Steinberg::kResultFalse; }
        Steinberg::tresult PLUGIN_API queryInterface (const Steinberg::TUID, void** o) override { *o = nullptr; return Steinberg::kNoInterface; }
        Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
        Steinberg::uint32 PLUGIN_API release() override { return 1; }
    };

    static void expression (juce::MidiBuffer& out, int at, Steinberg::int32 id, Steinberg::Vst::NoteExpressionTypeID type, double value)
    {
        Type t;
        if      (type == Steinberg::Vst::kTuningTypeID)     t = exprTuning;
        else if (type == Steinberg::Vst::kBrightnessTypeID) t = exprTimbre;
        else if (type == kPressureExpression)               t = exprPressure;
        else return;
        write (out, at, targetId, (juce::uint32) id & kMax);
        write (out, at, t, quantise (value));
    }

public:
    static void toMidiBuffer (juce::MidiBuffer& out, Steinberg::Vst::IEventList& in)
    {
        using E = Steinberg::Vst::Event;
        const auto count = in.getEventCount();
        for (Steinberg::int32 i = 0; i < count; ++i)
        {
            OneEvent one;
            if (in.getEvent (i, one.e) != Steinberg::kResultOk) continue;
            auto& e = one.e;

            if (e.type == E::kNoteExpressionValueEvent)
            {
                expression (out, e.sampleOffset, e.noteExpressionValue.noteId, e.noteExpressionValue.typeId, e.noteExpressionValue.value);
                continue;
            }
            if (e.type == E::kNoteExpressionIntValueEvent)      // VST 3.8: the full 64-bit range
            {
                expression (out, e.sampleOffset, e.noteExpressionIntValue.noteId, e.noteExpressionIntValue.typeId,
                            (double) e.noteExpressionIntValue.value / 18446744073709551615.0);
                continue;
            }
            // a host's own SysEx must never be taken for a detail message
            if (e.type == E::kDataEvent && e.data.bytes != nullptr && isDetail (e.data.bytes, (int) e.data.size)) continue;

            if (e.type == E::kNoteOnEvent)
            {
                auto& n = e.noteOn;
                if (n.velocity > 0.0f)
                {
                    if (n.noteId != -1) write (out, e.sampleOffset, noteId, (juce::uint32) n.noteId & kMax);
                    if (n.tuning != 0.0f) write (out, e.sampleOffset, noteTuning, quantise (semisToUnit (n.tuning * 0.01)));
                    if (! isSevenBit (n.velocity))
                    {
                        write (out, e.sampleOffset, noteVelocity, quantise (n.velocity));
                        n.velocity = juce::jmax (n.velocity, 1.0f / 127.0f);     // 0 would mean note off in MIDI 1.0
                    }
                }
            }
            juce::MidiEventList::toMidiBuffer (out, one);
        }
    }
};
} // namespace notedetail

#define MidiEventList ::notedetail::DetailedEventList
