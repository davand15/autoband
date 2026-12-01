// AutoBand - lettore di campioni (sottoinsieme di SFZ) in C++ puro.
// Nessuna allocazione nel thread audio. Il caricamento dei file audio è delegato a una funzione
// esterna (JUCE nel plugin, ffmpeg nei test), così il motore resta indipendente.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace band {

struct SampleData
{
    std::vector<float> data;   // interleaved
    int channels = 1;
    int64_t frames = 0;
    double sampleRate = 44100.0;
    int64_t loopStart = -1, loopEnd = -1;   // dal file (smpl), se presenti
};

using SampleLoader = std::function<std::shared_ptr<SampleData> (const std::string& path)>;

struct Region
{
    int lokey = 0, hikey = 127, keycenter = 60, lovel = 1, hivel = 127;
    float lorand = 0.0f, hirand = 1.0f;
    int group = 0, offBy = 0;
    float ampVeltrack = 1.0f, volumeDb = 0.0f, tuneCents = 0.0f, pan = 0.0f;
    float attack = 0.001f, hold = 0.0f, decay = 0.0f, sustain = 1.0f, release = 0.05f;
    enum Loop { NoLoop, OneShot, LoopContinuous } loop = NoLoop;
    int64_t loopStart = -1, loopEnd = -1;
    std::shared_ptr<SampleData> sample;
};

class SfzInstrument
{
public:
    std::vector<Region> regions;
    std::string name, error;

    // Legge un file .sfz (header <control>/<global>/<master>/<group>/<region>, #define, opcode usati
    // dal pacchetto AutoBand e dalla maggior parte degli SFZ semplici).
    static std::unique_ptr<SfzInstrument> load (const std::string& sfzPath, const SampleLoader& loader);
    static std::unique_ptr<SfzInstrument> parse (const std::string& text, const std::string& baseDir,
                                                 const SampleLoader& loader);
    bool empty() const { return regions.empty(); }
};

class Sampler
{
public:
    static constexpr int kVoices = 96;

    void prepare (double sampleRate, uint32_t seed);
    void setInstrument (SfzInstrument* inst) { pending.store (inst); }   // il vecchio resta a chi lo possiede
    bool hasInstrument() const { return current != nullptr || pending.load() != nullptr; }

    // offset: campioni dall'inizio del blocco corrente (anche oltre la fine: viene riportato)
    uint32_t noteOn (int note, float velocity01, int offset, float gain = 1.0f);
    void noteOff (uint32_t stamp, int offset);
    void allNotesOff();

    // Somma l'uscita in L/R (non azzera i buffer).
    void process (float* L, float* R, int n);

private:
    struct Voice
    {
        const Region* r = nullptr;
        double pos = 0, inc = 1;
        float gl = 0, gr = 0;
        float env = 0; int stage = 0;          // 0 attack 1 hold 2 decay 3 sustain 4 release 5 fast
        float stageTime = 0;
        int delay = 0, releaseAt = -1;
        uint32_t stamp = 0;
        bool active = false;
    };

    double sr = 44100.0;
    std::mt19937 rng { 7u };
    std::atomic<SfzInstrument*> pending { nullptr };
    SfzInstrument* current = nullptr;
    Voice voices[kVoices];
    uint32_t stampCounter = 0;
    float fastCoef = 0.99f;

    Voice* allocVoice();
    void startVoice (Voice& v, const Region& r, int note, float vel, int offset, float gain, uint32_t stamp);
};

} // namespace band
