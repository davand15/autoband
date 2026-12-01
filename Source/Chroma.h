// AutoBand - ascolto armonico: cromagramma dall'audio e riconoscimento degli accordi.
// C++17 puro, nessuna allocazione dopo prepare().
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <iterator>

namespace band {

class ChromaAnalyzer
{
public:
    static constexpr int N = 4096;      // finestra FFT (campioni decimati, ~340 ms)
    static constexpr int Hop = 512;     // un'analisi ogni ~43 ms

    float chroma[12] {};   // energia per classe di altezza (normalizzata, max = 1)
    float bass[12] {};     // idem, solo registro grave (radice dell'accordo)
    float energyDb = -120.0f;

    void prepare (double sampleRate)
    {
        D = std::max (1, (int) std::lround (sampleRate / 11500.0));
        dsr = sampleRate / D;
        designLowpass (0.4 * dsr);
        for (int i = 0; i < N; ++i)
            window[i] = 0.5f - 0.5f * std::cos (2.0f * 3.14159265f * (float) i / (float) (N - 1));
        for (int i = 0; i < N / 2; ++i)
        {
            const double a = -2.0 * 3.14159265358979 * i / N;
            twRe[i] = (float) std::cos (a); twIm[i] = (float) std::sin (a);
        }
        int bits = 0; while ((1 << bits) < N) ++bits;
        for (int i = 0; i < N; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            bitrev[i] = r;
        }
        reset();
    }

    void reset()
    {
        std::fill (std::begin (ring), std::end (ring), 0.0f);
        std::fill (std::begin (chroma), std::end (chroma), 0.0f);
        std::fill (std::begin (bass), std::end (bass), 0.0f);
        writePos = 0; decimCount = 0; hopCount = 0;
        z1a = z2a = z1b = z2b = 0;
        energyDb = -120.0f;
    }

    // Restituisce true quando è pronta una nuova analisi.
    bool push (float x)
    {
        // due biquad passa-basso in cascata prima della decimazione
        float y = biquad (x, z1a, z2a);
        y = biquad (y, z1b, z2b);
        if (++decimCount < D) return false;
        decimCount = 0;

        ring[writePos] = y;
        writePos = (writePos + 1) % N;
        if (++hopCount < Hop) return false;
        hopCount = 0;
        analyze();
        return true;
    }

private:
    int D = 4;
    double dsr = 12000.0;
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1a = 0, z2a = 0, z1b = 0, z2b = 0;
    float ring[N] {};
    int writePos = 0, decimCount = 0, hopCount = 0;
    float window[N] {}, re[N] {}, im[N] {}, mag[N / 2] {};
    float twRe[N / 2] {}, twIm[N / 2] {};
    int bitrev[N] {};
    static constexpr int kMaxPeaks = 96;
    float peakF[kMaxPeaks] {}, peakW[kMaxPeaks] {};

    void designLowpass (double fc)
    {
        const double w0 = 2.0 * 3.14159265358979 * fc / (dsr * D);
        const double cw = std::cos (w0), sw = std::sin (w0);
        const double alpha = sw / (2.0 * 0.7071);
        const double a0 = 1.0 + alpha;
        b0 = (float) ((1.0 - cw) / 2.0 / a0);
        b1 = (float) ((1.0 - cw) / a0);
        b2 = b0;
        a1 = (float) (-2.0 * cw / a0);
        a2 = (float) ((1.0 - alpha) / a0);
    }

    float biquad (float x, float& z1, float& z2)
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

    void fft()
    {
        for (int i = 0; i < N; ++i)
            if (i < bitrev[i]) { std::swap (re[i], re[bitrev[i]]); std::swap (im[i], im[bitrev[i]]); }
        for (int len = 2; len <= N; len <<= 1)
        {
            const int half = len >> 1, step = N / len;
            for (int i = 0; i < N; i += len)
                for (int j = 0; j < half; ++j)
                {
                    const float wr = twRe[j * step], wi = twIm[j * step];
                    const int a = i + j, b = a + half;
                    const float tr = re[b] * wr - im[b] * wi;
                    const float ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr; im[a] += ti;
                }
        }
    }

    void analyze()
    {
        double ms = 0;
        for (int i = 0; i < N; ++i)
        {
            const float s = ring[(writePos + i) % N];
            ms += (double) s * s;
            re[i] = s * window[i];
            im[i] = 0.0f;
        }
        energyDb = (float) (10.0 * std::log10 (ms / N + 1.0e-12));
        fft();

        float maxMag = 1.0e-12f;
        for (int k = 0; k < N / 2; ++k)
        {
            mag[k] = std::sqrt (re[k] * re[k] + im[k] * im[k]);
            maxMag = std::max (maxMag, mag[k]);
        }

        // 1) trova i picchi dello spettro
        int np = 0;
        const int kmin = std::max (2, (int) (40.0 * N / dsr));
        const int kmax = std::min (N / 2 - 2, (int) (2000.0 * N / dsr));
        for (int k = kmin; k <= kmax && np < kMaxPeaks; ++k)
        {
            const float m = mag[k];
            if (m < 0.03f * maxMag || m <= mag[k - 1] || m < mag[k + 1]) continue;
            // interpolazione parabolica per la frequenza esatta del picco
            const float a = mag[k - 1], b = m, cc = mag[k + 1];
            const float den = a - 2.0f * b + cc;
            const float p = std::fabs (den) > 1.0e-12f ? 0.5f * (a - cc) / den : 0.0f;
            const float f = (float) ((k + p) * dsr / N);
            if (f < 40.0f) continue;
            peakF[np] = f;
            peakW[np] = std::log1p (100.0f * m / maxMag);
            ++np;
        }

        // 2) le armoniche 3, 5 e 6 di una nota più grave e forte non sono note suonate: attenuale
        for (int j = 0; j < np; ++j)
            for (int i = 0; i < j; ++i)
            {
                if (peakW[i] < 0.6f * peakW[j]) continue;
                const float r = peakF[j] / peakF[i];
                for (int h : { 3, 5, 6 })
                    if (std::fabs (r - (float) h) < 0.015f * (float) h) { peakW[j] *= 0.35f; break; }
            }

        // 3) proietta sulle 12 classi di altezza
        float c[12] {}, bs[12] {};
        for (int j = 0; j < np; ++j)
        {
            const float f = peakF[j];
            const float midi = 69.0f + 12.0f * std::log2 (f / 440.0f);
            const float nearest = std::round (midi);
            const float dev = std::fabs (midi - nearest);
            if (dev > 0.35f) continue;                      // troppo stonato: rumore
            const int pc = (((int) nearest % 12) + 12) % 12;
            const float w = peakW[j] * (1.0f - dev);
            if (f < 160.0f) bs[pc] += w;
            if (f >= 75.0f) c[pc] += w / (1.0f + f / 900.0f); // favorisce le fondamentali
        }

        float mc = 1.0e-9f, mb = 1.0e-9f;
        for (int i = 0; i < 12; ++i) { mc = std::max (mc, c[i]); mb = std::max (mb, bs[i]); }
        for (int i = 0; i < 12; ++i)
        {
            chroma[i] = 0.4f * chroma[i] + 0.6f * (c[i] / mc);
            bass[i]   = 0.5f * bass[i]   + 0.5f * (bs[i] / mb);
        }
    }
};

// Riconoscimento accordo: confronto con modelli (triadi e settime) in tutte le 12 tonalità.
struct ChordGuess { int root = -1; int type = -1; float score = 0, margin = 0; };

enum ChordType { CT_Maj = 0, CT_Min, CT_Dom7, CT_Min7, CT_Maj7, CT_Num };

inline ChordGuess detectChord (const float* chroma, const float* bass)
{
    static const int tmpl[CT_Num][4] = { { 0, 4, 7, -1 }, { 0, 3, 7, -1 }, { 0, 4, 7, 10 }, { 0, 3, 7, 10 }, { 0, 4, 7, 11 } };
    float norm = 0;
    for (int i = 0; i < 12; ++i) norm += chroma[i] * chroma[i];
    norm = std::sqrt (norm) + 1.0e-9f;

    ChordGuess best, second;
    for (int t = 0; t < CT_Num; ++t)
    {
        int n = 0;
        for (int j = 0; j < 4; ++j) if (tmpl[t][j] >= 0) ++n;
        for (int r = 0; r < 12; ++r)
        {
            float dot = 0;
            for (int j = 0; j < n; ++j) dot += chroma[(r + tmpl[t][j]) % 12];
            float s = dot / (norm * std::sqrt ((float) n));
            if (n == 4) s -= 0.05f;                       // a parità, meglio la triade (le armoniche "inventano" settime)
            s += 0.12f * bass[r];                         // la nota più grave indica la radice
            if (s > best.score)
            {
                if (best.root != r) second = best;
                best.root = r; best.type = t; best.score = s;
            }
            else if (s > second.score && r != best.root)
            {
                second.root = r; second.type = t; second.score = s;
            }
        }
    }
    best.margin = best.score - second.score;
    return best;
}

} // namespace band
