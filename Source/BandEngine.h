// AutoBand - motore della band: armonia, groove, improvvisazione e ascolto.
// C++17 puro: nessuna allocazione nel thread audio dopo prepare().
#pragma once
#include <atomic>
#include <cstdint>
#include <random>
#include "Synths.h"
#include "Chroma.h"
#include "Sampler.h"

namespace band {

enum Quality : uint8_t { Maj7, Min7, Dom7, Min7b5, Dim7, Maj6, Min6, Dom9, Min9, Sus4, NumQualities };

struct Chord
{
    int8_t root = 0;
    uint8_t q = Maj7;
    bool operator== (const Chord& o) const { return root == o.root && q == o.q; }
    bool operator!= (const Chord& o) const { return ! (*this == o); }
    int encode() const { return root * 16 + q; }
};

struct Bar
{
    Chord c[2];
    bool split = false;   // due accordi nella battuta (cambio sul 3° movimento)
    bool isBreak = false; // stop: la band suona solo l'1 e lascia spazio a te
};

struct Section
{
    static constexpr int kMaxBars = 12;
    Bar bars[kMaxBars];
    int length = 8;
    int key = 0;      // centro tonale attuale
    int homeKey = 0;  // tonalità "di casa" (serve al funk per tornare dal bridge)
    int id = 0;
    float intensityOffset = 0;
    // groove funk (si ripete per tutta la sezione)
    uint16_t kickMask = 1, stabMask = 0;
    int8_t riff[16] {};
    bool riffGhost[16] {};
    // "carattere" della sezione: come suona la band in questo giro
    float energy = 0.5f;          // piano dell'energia (0 = sottovoce, 1 = al massimo)
    bool breakdown = false;       // sezione svuotata (funk)
    bool brushes = false;         // jazz con le spazzole
    bool ride = true;             // ride (true) o charleston (false)
    bool crossStick = false;      // rullante col bordo
    uint8_t drumVar = 0, bassVar = 0, compA = 0, compB = 1, hatMode = 0;
    uint16_t kickMaskB = 1, stabMaskB = 0, ghostMask = 0, openMask = 0;
    int8_t riffB[16] {};
    bool riffBGhost[16] {};
};

const char* noteName (int pc);
const char* qualityName (int q);

// Stato letto dall'interfaccia (thread diverso): solo atomici.
struct UiState
{
    std::atomic<int> chord { -1 }, nextChord { -1 };
    std::atomic<int> bar { 0 }, sectionLength { 8 }, beat { 0 }, key { 0 };
    std::atomic<int> announce { 0 }, announceArg { 0 };
    std::atomic<int> sectionCount { 0 };
    std::atomic<float> intensity { 0.5f }, inputIntensity { 0.0f }, inputLevelDb { -100.0f };
    std::atomic<int> heard { -1 };          // accordo che la band sente in questo momento
    std::atomic<bool> followingChords { false };
    std::atomic<float> outputPeakDb { -100.0f };
    std::atomic<bool> playing { false };
};

class BandEngine
{
public:
    enum Style { Jazz = 0, Blues, Funk, NumStyles };
    enum Mode  { Lead = 0, Follow };
    enum Announce { None = 0, BreakNext, KeyChangeNext, FollowingYou, BreakAndKeyChange, FollowingChords, BackToLead };
    enum Inst : uint8_t { KickI, SnareI, HatC, HatO, HatFoot, RideI, CrashI, BassI, KeysI,
                          TomHi, TomMid, TomFloor, Crash2I, RideBellI, SideStick, BrushTap, BrushSwirl, RideBrush };

    struct Params
    {
        float bpm = 120.0f;
        int style = Jazz, key = 0, mode = Lead;
        float intensity = 0.5f, surprise = 0.5f, follow = 0.7f, inputGain = 1.0f;
        bool internalSound = true;
        bool sampled = true;          // usa i campioni quando sono caricati
        int bassType = 0;             // 0 automatico (contrabbasso nel jazz), 1 elettrico, 2 contrabbasso
        float humanize = 0.5f;        // 0 = a griglia, 1 = molto "umano"
    };

    enum SamplerSlot { SlotDrums = 0, SlotBass, SlotUpright, SlotKeys, NumSlots };
    Sampler& sampler (int slot) { return samplers[slot]; }

    struct MidiOut { int sampleOffset; uint8_t status, data1, data2; };

    void prepare (double sampleRate, uint32_t seed);
    void setParams (const Params& p) { params = p; }
    void start (double startBeats = 0.0);
    void stop();
    bool isPlaying() const { return playing; }

    void playerNote (int note, float velocity01);   // MIDI dal musicista
    void process (float* outL, float* outR, const float* in, int numSamples);

    int getMidiOut (const MidiOut*& out) const { out = midiOut; return numMidiOut; }

    UiState ui;

private:
    struct Ev { int16_t tick; uint8_t inst; uint8_t note; float vel; int16_t dur; };
    struct Off { int64_t tick; uint8_t inst; uint8_t note; uint32_t stamp; int8_t slot; };

    static constexpr int kTicksPerBeat = 12, kTicksPerBar = 48;
    static constexpr int kMaxEv = 512, kMaxOffs = 256, kMaxMidi = 1024;

    Params params;
    double sr = 44100.0;
    std::mt19937 rng { 1234u };
    float rand01() { return (float) ((rng() >> 8) * (1.0 / 16777216.0)); }
    int randInt (int n) { return std::min (n - 1, (int) (rand01() * (float) n)); }
    bool chance (float p) { return rand01() < p; }

    bool playing = false;
    Section sec[2];
    int cur = 0;
    bool nextReady = false;
    int barIdx = 0, tickInBar = 0;
    double tickPhase = 0;
    int64_t globalTick = 0;
    int activeStyle = -1, activeHomeKey = -1;
    float curIntensity = 0.5f;
    int announceBarsLeft = 0;
    Section homeGroove;          // il groove funk "di casa", per tornarci dopo il bridge
    bool hasHomeGroove = false;

    Ev ev[kMaxEv]; int numEv = 0;
    Off offs[kMaxOffs]; int numOffs = 0;
    MidiOut midiOut[kMaxMidi]; int numMidiOut = 0;
    int curSample = 0;
    bool pendingAllOff = false;

    int prevVoiceLow = 55, prevBass = 36, prevTop = 70, walkDir = 1;
    bool crashNext = false, compLayOut = false;
    int jazzFig = 0, motifIdx = 0, silentBeats = 100, beatsSinceActive = 1000, phraseBars = 0;

    // ascolto
    float fastEnv = 0, slowEnv = 0, msEnv = 0;
    float cFastA = 0, cFastR = 0, cSlow = 0, cMs = 0;
    int refractory = 0, onsetsBeat = 0, midiOnsetsBeat = 0;
    float midiVelMax = 0, midiLevel = 0, inSmooth = 0;
    float pcHist[12] {};
    int keyCandidate = -1, keyCandidateCount = 0, followKeyTarget = -1;

    // ascolto armonico (accordi dalla chitarra)
    ChromaAnalyzer chromaAn;
    Chord candidateChord, followChord;
    int candidateCount = 0;
    bool followActive = false, followChanged = false;
    int64_t lastFollowTick = 0;

    // rigenerazione parziale: filtri su addEv
    enum GenMask { GenDrums = 1, GenHarmony = 2, GenAll = 3 };
    int genMask = GenAll, minTick = 0;

    Sampler samplers[NumSlots];
    std::vector<float> tmpR;
    int samplerSlotFor (int inst) const;

    Kick kick; Snare snare; Hat hat; Ride ride; Crash crash; Bass bass; Keys keys;

    // flusso temporale
    void onTick();
    void beginBar();
    void beginBeat();
    void advanceBar();

    // composizione
    void generateSection (Section& s, int key, int homeKey, int id, const Section* grooveSrc = nullptr);
    void genJazzSection (Section& s);
    void genBluesSection (Section& s);
    void genFunkSection (Section& s, const Section* grooveSrc);
    void prepareNext();
    void generateBarEvents();
    void genJazzBar (const Bar& b, float I, bool first, bool last);
    void genBluesBar (const Bar& b, float I, bool first, bool last);
    void genFunkBar (const Bar& b, float I, bool first, bool last);
    void genBreakBar (const Bar& b);

    // vocabolario musicale
    void chooseFeel (Section& s, const Section* grooveSrc);
    void drumFill (int startTick, float I, int kind);
    void crashIn (float I);
    void walkBar (const Bar& b, const Chord& next, float I, bool allowSkips);
    void compKeys (const Bar& b, float I, int styleMotifs);
    void keysLick (const Bar& b, int startTick, bool blues);
    void voiceChord (int tick, const Chord& c, float vel, int dur, int minLow, int maxLow, bool shell);
    bool playerPaused() const { return silentBeats >= 2 && silentBeats <= 16 && beatsSinceActive < 40; }
    float playerBusy() const { return std::clamp ((inSmooth - 0.35f) * 2.0f, 0.0f, 1.0f); }

    Chord chordAt (int barOffset, int beat) const;
    bool chordAtHalf (int half, Chord& out) const;
    void updateUiChords();

    void addEv (int tick, Inst inst, int note, float vel, int dur = 1);
    void addChord (int tick, const Chord& c, float vel, int dur, int minLow = 50, int maxLow = 61);
    void fire (const Ev& e);
    void pushMidi (uint8_t status, uint8_t d1, uint8_t d2);

    void analyzeSample (float x);
    void detectKey();
    void onChromaFrame();
    void regenerateHarmonyFromHere();
    Bar effectiveBar() const;
    void genStyleBar (const Bar& b);
};

} // namespace band
