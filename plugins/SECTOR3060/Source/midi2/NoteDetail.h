#pragma once
// Note detail beyond MIDI 1.0: fine velocity, note tuning and per-note expression.
//
// VST3 hosts deliver these as floating point values. JUCE turns every event into a
// 7-bit MIDI message, so Vst3NoteDetail.h puts what would be lost into small private
// messages right in front of the note they belong to. They are 8 bytes long, which a
// juce::MidiMessage stores without allocating, and anything that does not know them
// ignores them (SysEx, manufacturer 7D "non-commercial").
//
// The Reader also understands CC 88, the MIDI 1.0 High Resolution Velocity Prefix.
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <cmath>

namespace notedetail
{
enum Type : juce::uint8
{
    noteId = 0x50,      // of the next note on (low 28 bits)
    noteVelocity,       // of the next note on, 0..1
    noteTuning,         // of the next note on, 0..1 = -120..+120 semitones
    targetId,           // the note the next expression value belongs to
    exprTuning,         // 0..1 = -120..+120 semitones
    exprPressure,       // 0..1
    exprTimbre,         // 0..1
    lastType = exprTimbre
};

constexpr int kSize = 8;
constexpr juce::uint32 kMax = 0x0fffffffu;     // 28 bits

inline juce::uint32 quantise (double v)   { return (juce::uint32) std::llround (juce::jlimit (0.0, 1.0, v) * (double) kMax); }
inline double       toUnit (juce::uint32 v) { return (double) v / (double) kMax; }
inline double       semisToUnit (double st) { return st / 240.0 + 0.5; }
inline float        unitToSemis (double u)  { const double st = 240.0 * (u - 0.5); return std::abs (st) < 1.0e-5 ? 0.0f : (float) st; }

inline bool isDetail (const juce::uint8* d, int n)
{
    return n == kSize && d[0] == 0xf0 && d[1] == 0x7d && d[2] >= noteId && d[2] <= lastType && d[7] == 0xf7;
}

inline void write (juce::MidiBuffer& b, int sample, Type t, juce::uint32 v)
{
    const juce::uint8 m[kSize] { 0xf0, 0x7d, t, (juce::uint8) ((v >> 21) & 0x7f), (juce::uint8) ((v >> 14) & 0x7f),
                                 (juce::uint8) ((v >> 7) & 0x7f), (juce::uint8) (v & 0x7f), 0xf7 };
    b.addEvent (m, kSize, sample);
}

// A velocity MIDI 1.0 can express exactly needs no detail: it stays bit for bit what it was.
inline bool isSevenBit (double velocity)
{
    const double k = velocity * 127.0;
    return std::abs (k - std::round (k)) < 1.0e-3;
}

struct Note  { float velocity = 0.0f; int id = -1; float tuning = 0.0f; bool fine = false; };
struct Expression { Type type = exprTuning; int id = -1; double value = 0.0; };

class Reader
{
public:
    void reset() { pending = {}; hasVelocity = false; target = -1; lsb.fill (-1); }

    // True when the bytes were a detail message; `expr` is set when it was an expression value.
    bool read (const juce::uint8* d, int n, juce::Optional<Expression>& expr)
    {
        expr = {};
        if (! isDetail (d, n)) return false;
        const juce::uint32 v = ((juce::uint32) d[3] << 21) | ((juce::uint32) d[4] << 14) | ((juce::uint32) d[5] << 7) | d[6];
        switch ((Type) d[2])
        {
            case noteId:       pending.id = (int) v; break;
            case noteVelocity: pending.velocity = (float) toUnit (v); hasVelocity = true; break;
            case noteTuning:   pending.tuning = unitToSemis (toUnit (v)); break;
            case targetId:     target = (int) v; break;
            case exprTuning: case exprPressure: case exprTimbre:
                expr = Expression { (Type) d[2], target, toUnit (v) }; break;
        }
        return true;
    }

    void velocityPrefix (int channel, int value) { lsb[(size_t) (channel & 15)] = value; }   // CC 88

    // The details collected for this note on; they are used up by it.
    Note take (const juce::MidiMessage& noteOn)
    {
        Note r = pending;
        auto& fineBits = lsb[(size_t) (noteOn.getChannel() & 15)];
        r.velocity = noteOn.getFloatVelocity();
        if (hasVelocity)           { r.velocity = pending.velocity; r.fine = true; }
        else if (fineBits > 0)     { r.velocity = juce::jmin (1.0f, (float) (noteOn.getVelocity() * 128 + fineBits) / 16256.0f); r.fine = true; }
        fineBits = -1;
        pending = {};
        hasVelocity = false;
        return r;
    }

private:
    Note pending;
    bool hasVelocity = false;
    int target = -1;
    std::array<int, 16> lsb = [] { std::array<int, 16> a; a.fill (-1); return a; }();
};
} // namespace notedetail
