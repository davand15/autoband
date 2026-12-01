// AutoBand - sintetizzatori semplici (batteria, basso, piano elettrico)
// C++17 puro, nessuna dipendenza: pensato per girare nel thread audio senza allocazioni.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace band {

constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kPi    = 3.14159265358979323846f;

inline float expCoef (float timeSec, double sr)
{
    return (float) std::exp (-1.0 / (std::max (1.0e-4f, timeSec) * sr));
}
inline float smoothCoef (float timeSec, double sr) { return 1.0f - expCoef (timeSec, sr); }
inline float mtof (float note) { return 440.0f * std::pow (2.0f, (note - 69.0f) / 12.0f); }
inline void wrap (float& ph) { if (ph >= 1.0f) ph -= 1.0f; }

struct Noise
{
    uint32_t s = 22222u;
    float next() { s = s * 1664525u + 1013904223u; return (float) (int32_t) s * (1.0f / 2147483648.0f); }
};

struct OnePoleHP
{
    float a = 0.9f, y = 0, xp = 0;
    void set (float fc, double sr)
    {
        const float rc = 1.0f / (kTwoPi * fc);
        const float dt = 1.0f / (float) sr;
        a = rc / (rc + dt);
    }
    float process (float x) { y = a * (y + x - xp); xp = x; return y; }
};

//==============================================================================
struct Kick
{
    double sr = 44100;
    float ph = 0, amp = 0, pitch = 0, click = 0, vel = 0, aC = 0, pC = 0, cC = 0;
    void prepare (double s) { sr = s; aC = expCoef (0.28f, s); pC = expCoef (0.035f, s); cC = expCoef (0.004f, s); }
    void trigger (float v) { amp = 1; pitch = 1; click = 1; ph = 0; vel = v; }
    float process()
    {
        if (amp < 1.0e-4f) return 0.0f;
        const float f = 48.0f + 130.0f * pitch;
        ph += f / (float) sr; wrap (ph);
        const float o = (std::sin (kTwoPi * ph) * amp + click * 0.25f) * vel;
        amp *= aC; pitch *= pC; click *= cC;
        return o;
    }
};

struct Snare
{
    double sr = 44100;
    Noise n; OnePoleHP hp;
    float ph = 0, tone = 0, noise = 0, vel = 0, tC = 0, nC = 0;
    void prepare (double s) { sr = s; hp.set (1500.0f, s); tC = expCoef (0.045f, s); nC = expCoef (0.11f, s); }
    void trigger (float v) { tone = 1; noise = 1; ph = 0; vel = v; }
    float process()
    {
        if (noise < 1.0e-4f) return 0.0f;
        ph += 185.0f / (float) sr; wrap (ph);
        const float o = (std::sin (kTwoPi * ph) * tone * 0.6f + hp.process (n.next()) * noise * 0.85f) * vel;
        tone *= tC; noise *= nC;
        return o;
    }
};

struct Hat
{
    enum Type { Closed = 0, Open, Foot };
    Noise n; OnePoleHP h1, h2;
    float amp = 0, vel = 0, c = 0, cClosed = 0, cOpen = 0, cFoot = 0;
    void prepare (double s)
    {
        h1.set (7000.0f, s); h2.set (7000.0f, s);
        cClosed = expCoef (0.035f, s); cOpen = expCoef (0.25f, s); cFoot = expCoef (0.02f, s);
    }
    void trigger (float v, int type) { amp = 1; vel = v; c = type == Closed ? cClosed : (type == Open ? cOpen : cFoot); }
    float process()
    {
        if (amp < 1.0e-4f) return 0.0f;
        const float o = h2.process (h1.process (n.next())) * amp * vel;
        amp *= c;
        return o;
    }
};

struct Ride
{
    double sr = 44100;
    Noise n; OnePoleHP hp;
    float ph[4] {}, f[4] { 487.0f, 731.0f, 1043.0f, 1529.0f };
    float amp = 0, ping = 0, vel = 0, c = 0, pc = 0;
    void prepare (double s) { sr = s; hp.set (5000.0f, s); c = expCoef (0.9f, s); pc = expCoef (0.04f, s); }
    void trigger (float v) { amp = 1; ping = 1; vel = v; }
    float process()
    {
        if (amp < 1.0e-4f) return 0.0f;
        float metal = 0;
        for (int k = 0; k < 4; ++k) { ph[k] += f[k] / (float) sr; wrap (ph[k]); metal += std::sin (kTwoPi * ph[k]); }
        const float o = (hp.process (n.next()) * (0.5f * amp + 0.9f * ping) + metal * 0.06f * amp) * vel;
        amp *= c; ping *= pc;
        return o;
    }
};

struct Crash
{
    Noise n; OnePoleHP h1, h2;
    float amp = 0, vel = 0, c = 0;
    void prepare (double s) { h1.set (3000.0f, s); h2.set (3000.0f, s); c = expCoef (1.4f, s); }
    void trigger (float v) { amp = 1; vel = v; }
    float process()
    {
        if (amp < 1.0e-4f) return 0.0f;
        const float o = h2.process (h1.process (n.next())) * amp * vel;
        amp *= c;
        return o;
    }
};

//==============================================================================
// Basso monofonico: dente di sega filtrato + fondamentale sinusoidale
struct Bass
{
    double sr = 44100;
    float ph = 0, freq = 55, vel = 0, amp = 0, decEnv = 0, fenv = 0;
    float att = 0, rel = 0, dec = 0, fC = 0;
    float lp = 0, bp = 0;
    bool gate = false;
    uint32_t stamp = 0, cur = 0;

    void prepare (double s)
    {
        sr = s; att = smoothCoef (0.003f, s); rel = smoothCoef (0.04f, s);
        dec = expCoef (0.9f, s); fC = expCoef (0.12f, s);
        lp = bp = 0;
    }
    uint32_t noteOn (int note, float v)
    {
        freq = mtof ((float) note); vel = v; gate = true; decEnv = 1.0f; fenv = 1.0f;
        cur = ++stamp; return cur;
    }
    void noteOff (uint32_t s) { if (s == cur) gate = false; }
    void allOff() { gate = false; }

    float process()
    {
        const float target = gate ? decEnv : 0.0f;
        amp += (target - amp) * (target > amp ? att : rel);
        if (amp < 1.0e-5f && ! gate) return 0.0f;

        decEnv = 0.55f + (decEnv - 0.55f) * dec;
        fenv *= fC;

        ph += freq / (float) sr; wrap (ph);
        const float saw = 2.0f * ph - 1.0f;

        const float fc = std::min (2500.0f, 140.0f + 200.0f * vel + 1400.0f * fenv * vel);
        const float f = 2.0f * std::sin (kPi * fc / (float) sr);
        const float damp = 1.2f;
        lp += f * bp;
        const float hp = saw - lp - damp * bp;
        bp += f * hp;

        return (lp * 0.7f + std::sin (kTwoPi * ph) * 0.55f) * amp * vel;
    }
};

//==============================================================================
// Piano elettrico in FM (tipo Rhodes), polifonico
struct Keys
{
    struct Voice
    {
        float ph = 0, freq = 0, vel = 0, level = 0, decEnv = 0, idx = 0;
        bool gate = false, active = false;
        uint32_t stamp = 0;
    };
    static constexpr int kVoices = 16;
    Voice v[kVoices];
    double sr = 44100;
    float att = 0, rel = 0, dec = 0, idxC = 0;
    uint32_t stampCounter = 0;

    void prepare (double s)
    {
        sr = s; att = smoothCoef (0.002f, s); rel = smoothCoef (0.12f, s);
        dec = expCoef (2.2f, s); idxC = expCoef (0.3f, s);
        for (auto& x : v) x = Voice();
    }
    uint32_t noteOn (int note, float vel)
    {
        int best = -1; float bestLevel = 1.0e9f;
        for (int i = 0; i < kVoices; ++i)
        {
            if (! v[i].active) { best = i; break; }
            const float l = v[i].level * (v[i].gate ? 2.0f : 1.0f);
            if (l < bestLevel) { bestLevel = l; best = i; }
        }
        Voice& x = v[best];
        x.freq = mtof ((float) note); x.vel = vel; x.gate = true; x.active = true;
        x.decEnv = 1.0f; x.idx = 1.0f; x.stamp = ++stampCounter;
        return x.stamp;
    }
    void noteOff (uint32_t s) { for (auto& x : v) if (x.active && x.stamp == s) x.gate = false; }
    void allOff() { for (auto& x : v) x.gate = false; }

    float process()
    {
        float out = 0;
        for (auto& x : v)
        {
            if (! x.active) continue;
            const float target = x.gate ? x.decEnv : 0.0f;
            x.level += (target - x.level) * (target > x.level ? att : rel);
            x.decEnv *= dec;
            x.idx *= idxC;
            if ((! x.gate && x.level < 1.0e-4f) || x.decEnv < 1.0e-3f) { x.active = false; x.level = 0; continue; }

            x.ph += x.freq / (float) sr; wrap (x.ph);
            const float I = 0.25f + 2.2f * x.idx * x.vel;
            const float s = std::sin (kTwoPi * x.ph + I * std::sin (kTwoPi * x.ph));
            out += s * x.level * x.vel;
        }
        return out;
    }
};

} // namespace band
