#include "BandEngine.h"
#include <cmath>
#include <initializer_list>

namespace band {

static const char* kNoteNames[12] = { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
static const char* kQualNames[NumQualities] = { "maj7", "m7", "7", "m7b5", "dim7", "6", "m6", "9", "m9", "7sus4" };

const char* noteName (int pc) { return kNoteNames[((pc % 12) + 12) % 12]; }
const char* qualityName (int q) { return (q >= 0 && q < NumQualities) ? kQualNames[q] : ""; }

namespace {

constexpr int8_t kRest = -128;

inline int pcMod (int x) { return ((x % 12) + 12) % 12; }

inline Chord mk (int key, int off, Quality q)
{
    Chord c; c.root = (int8_t) pcMod (key + off); c.q = q; return c;
}

void set1 (Section& s, int b, int off, Quality q)
{
    s.bars[b].c[0] = mk (s.key, off, q);
    s.bars[b].c[1] = s.bars[b].c[0];
    s.bars[b].split = false;
}

void set2 (Section& s, int b, int o1, Quality q1, int o2, Quality q2)
{
    s.bars[b].c[0] = mk (s.key, o1, q1);
    s.bars[b].c[1] = mk (s.key, o2, q2);
    s.bars[b].split = true;
}

int thirdOf (int q)
{
    switch (q) { case Min7: case Min7b5: case Dim7: case Min6: case Min9: return 3; case Sus4: return 5; default: return 4; }
}
int fifthOf (int q) { return (q == Min7b5 || q == Dim7) ? 6 : 7; }
int seventhOf (int q)
{
    switch (q) { case Maj7: return 11; case Maj6: case Min6: case Dim7: return 9; default: return 10; }
}

// nota con classe di altezza pc più vicina a ref, riportata nell'intervallo [lo, hi]
int nearestNote (int pc, int ref, int lo, int hi)
{
    int n = ref + pcMod (pc - ref);
    if (n - ref > 6) n -= 12;
    while (n < lo) n += 12;
    while (n > hi) n -= 12;
    return n;
}

int clampBass (int n) { while (n < 28) n += 12; while (n > 50) n -= 12; return n; }

int popcount16 (uint16_t m) { int c = 0; while (m) { c += m & 1; m >>= 1; } return c; }

// voicing "rootless" da pianista jazz: intervalli sopra la fondamentale
struct Voicing { int iv[4]; };
const Voicing kVoicings[NumQualities][2] = {
    { { { 4, 7, 11, 14 } },  { { 11, 14, 16, 19 } } }, // maj7
    { { { 3, 7, 10, 14 } },  { { 10, 14, 15, 19 } } }, // m7
    { { { 4, 9, 10, 14 } },  { { 10, 14, 16, 21 } } }, // 7
    { { { 3, 6, 10, 12 } },  { { 10, 12, 15, 18 } } }, // m7b5
    { { { 3, 6, 9, 12 } },   { { 9, 12, 15, 18 } } },  // dim7
    { { { 4, 7, 9, 14 } },   { { 9, 14, 16, 19 } } },  // 6
    { { { 3, 7, 9, 14 } },   { { 9, 14, 15, 19 } } },  // m6
    { { { 4, 9, 10, 14 } },  { { 10, 14, 16, 21 } } }, // 9
    { { { 3, 7, 10, 14 } },  { { 10, 14, 15, 19 } } }, // m9
    { { { 5, 7, 10, 14 } },  { { 10, 14, 17, 19 } } }, // 7sus4
};

// profili tonali di Krumhansl-Kessler
const float kMajProfile[12] = { 6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f };
const float kMinProfile[12] = { 6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f };

float correlate (const float* h, const float* prof, int rot)
{
    float mh = 0, mp = 0;
    for (int i = 0; i < 12; ++i) { mh += h[i]; mp += prof[i]; }
    mh /= 12.0f; mp /= 12.0f;
    float num = 0, dh = 0, dp = 0;
    for (int i = 0; i < 12; ++i)
    {
        const float a = h[i] - mh, b = prof[pcMod (i - rot)] - mp;
        num += a * b; dh += a * a; dp += b * b;
    }
    const float den = std::sqrt (dh * dp);
    return den > 1.0e-9f ? num / den : 0.0f;
}

} // namespace

//==============================================================================
void BandEngine::prepare (double s, uint32_t seed)
{
    sr = s;
    rng.seed (seed);
    kick.prepare (s); snare.prepare (s); hat.prepare (s); ride.prepare (s); crash.prepare (s);
    bass.prepare (s); keys.prepare (s);
    chromaAn.prepare (s);
    for (int k = 0; k < NumSlots; ++k) samplers[k].prepare (s, seed + 101u * (uint32_t) k);
    tmpR.assign (8192, 0.0f);
    cFastA = smoothCoef (0.001f, s);
    cFastR = expCoef (0.03f, s);
    cSlow  = smoothCoef (0.25f, s);
    cMs    = smoothCoef (0.3f, s);
    playing = false; ui.playing = false;
    numEv = numOffs = numMidiOut = 0;
}

void BandEngine::start (double startBeats)
{
    activeStyle = params.style;
    activeHomeKey = params.key;
    hasHomeGroove = false;
    generateSection (sec[0], params.key, params.key, 0);
    cur = 0; nextReady = false; barIdx = 0; globalTick = 0;
    numOffs = numEv = 0;
    curIntensity = params.intensity;
    announceBarsLeft = 0; ui.announce = None;
    followKeyTarget = -1; keyCandidate = -1; keyCandidateCount = 0;
    onsetsBeat = midiOnsetsBeat = 0;
    prevVoiceLow = 55; prevBass = 36;
    followActive = followChanged = false; candidateCount = 0; ui.followingChords = false;
    genMask = GenAll; minTick = 0;

    const double spt = sr * 60.0 / (std::max (20.0f, params.bpm) * kTicksPerBeat);
    const double barPos = std::fmod (std::max (0.0, startBeats), 4.0) * kTicksPerBeat;
    int t = (int) std::floor (barPos);
    const double frac = barPos - t;
    if (frac > 1.0e-6) { t += 1; tickPhase = (1.0 - frac) * spt; }
    else tickPhase = 0.0;
    if (t >= kTicksPerBar) t = 0;
    tickInBar = t;

    playing = true; ui.playing = true;
    if (tickInBar != 0)
        beginBar();   // partenza a metà battuta (DAW): gli eventi già passati vengono saltati
}

void BandEngine::stop()
{
    playing = false; ui.playing = false;
    bass.allOff(); keys.allOff();
    for (auto& smp : samplers) smp.allNotesOff();
    numOffs = 0; numEv = 0;
    pendingAllOff = true;
    ui.chord = -1; ui.nextChord = -1; ui.announce = None;
}

void BandEngine::playerNote (int note, float vel)
{
    if (vel <= 0.0f) return;
    ++midiOnsetsBeat;
    midiVelMax = std::max (midiVelMax, vel);
    pcHist[pcMod (note)] += 0.5f + vel;
}

//==============================================================================
void BandEngine::process (float* L, float* R, const float* in, int n)
{
    numMidiOut = 0;
    if (pendingAllOff)
    {
        curSample = 0;
        for (uint8_t ch : { (uint8_t) 9, (uint8_t) 1, (uint8_t) 2 })
            pushMidi ((uint8_t) (0xB0 | ch), 123, 0);
        pendingAllOff = false;
    }

    const double spt = sr * 60.0 / (std::clamp (params.bpm, 20.0f, 400.0f) * kTicksPerBeat);

    for (int i = 0; i < n; ++i)
    {
        if (in != nullptr) analyzeSample (in[i] * params.inputGain);

        if (playing)
        {
            while (tickPhase <= 0.0 && playing)
            {
                curSample = i;
                onTick();
                tickPhase += spt;
            }
            tickPhase -= 1.0;
        }

        const float drums = kick.process() * 0.85f + snare.process() * 0.5f + hat.process() * 0.22f
                          + ride.process() * 0.16f + crash.process() * 0.18f;
        const float s = drums + bass.process() * 0.55f + keys.process() * 0.13f;
        L[i] = s;
        if (R != nullptr && R != L) R[i] = s;
    }

    // campioni (stereo), poi un limitatore morbido che non tocca i livelli normali
    float* Rw = (R != nullptr && R != L) ? R : nullptr;
    if (Rw == nullptr)
    {
        if ((int) tmpR.size() < n) tmpR.resize ((size_t) n);
        std::copy (L, L + n, tmpR.begin());
        Rw = tmpR.data();
    }
    for (auto& smp : samplers) smp.process (L, Rw, n);

    float peak = 0.0f;
    auto soft = [] (float x)
    {
        const float a = std::fabs (x);
        if (a <= 0.7f) return x;
        const float y = 0.7f + 0.3f * std::tanh ((a - 0.7f) / 0.3f);
        return x < 0 ? -y : y;
    };
    for (int i = 0; i < n; ++i)
    {
        if (Rw == tmpR.data()) L[i] = 0.5f * (L[i] + Rw[i]);
        L[i] = soft (L[i]);
        peak = std::max (peak, std::fabs (L[i]));
        if (R != nullptr && R != L) { R[i] = soft (R[i]); peak = std::max (peak, std::fabs (R[i])); }
    }
    const float pk = 20.0f * std::log10 (peak + 1.0e-9f);
    const float prev = ui.outputPeakDb.load();
    ui.outputPeakDb = pk > prev ? pk : std::max (pk, prev - 20.0f * (float) n / (float) sr);   // ricaduta 20 dB/s

    ui.inputLevelDb = 10.0f * std::log10 (msEnv + 1.0e-12f);
}

void BandEngine::analyzeSample (float x)
{
    const float a = std::fabs (x);
    fastEnv = a > fastEnv ? fastEnv + (a - fastEnv) * cFastA : fastEnv * cFastR;
    slowEnv += (a - slowEnv) * cSlow;
    msEnv += (x * x - msEnv) * cMs;
    if (refractory > 0) --refractory;
    else if (fastEnv > 0.02f && fastEnv > slowEnv * 2.2f)
    {
        if (onsetsBeat < 64) ++onsetsBeat;
        refractory = (int) (0.08 * sr);
    }
    if (chromaAn.push (x)) onChromaFrame();
}

namespace {
// come la band interpreta l'accordo che sente, in base allo stile
Chord mapHeard (int root, int type, int style)
{
    static const Quality m[3][CT_Num] = {
        { Maj6, Min7, Dom9, Min9, Maj7 },   // jazz
        { Dom7, Min7, Dom7, Min7, Maj7 },   // blues
        { Dom9, Min9, Dom9, Min9, Maj7 } }; // funk
    Chord c; c.root = (int8_t) root; c.q = m[std::clamp (style, 0, 2)][type];
    return c;
}
}

void BandEngine::onChromaFrame()
{
    const bool listen = params.mode == Follow && params.follow > 0.2f;
    if (! listen || chromaAn.energyDb < -55.0f) { ui.heard = -1; candidateCount = 0; return; }

    for (int i = 0; i < 12; ++i) pcHist[i] += chromaAn.chroma[i] * 0.15f;  // aiuta anche a capire la tonalità

    const ChordGuess g = detectChord (chromaAn.chroma, chromaAn.bass);
    if (g.root < 0 || g.score < 0.85f || g.margin < 0.03f) { ui.heard = -1; candidateCount = 0; return; }

    // un accordo vero ha almeno tre note chiare, tra cui fondamentale e terza (un assolo no)
    int strong = 0;
    for (int i = 0; i < 12; ++i) if (chromaAn.chroma[i] >= 0.35f) ++strong;
    const int third = (g.type == CT_Min || g.type == CT_Min7) ? 3 : 4;
    const float* ch = chromaAn.chroma;
    if (strong < 3 || ch[g.root] < 0.3f || ch[(g.root + third) % 12] < 0.2f || ch[(g.root + 7) % 12] < 0.15f)
    {
        ui.heard = -1; candidateCount = 0; return;
    }

    const Chord c = mapHeard (g.root, g.type, activeStyle < 0 ? params.style : activeStyle);
    ui.heard = c.encode();
    if (c == candidateChord) ++candidateCount;
    else { candidateChord = c; candidateCount = 1; }

    if (candidateCount >= 4)   // stabile per ~170 ms: lo prendiamo per buono
    {
        if (! followActive || c != followChord)
        {
            followChord = c;
            followChanged = true;
            if (! followActive)
            {
                followActive = true; ui.followingChords = true;
                ui.announce = FollowingChords; announceBarsLeft = 0;
            }
        }
        lastFollowTick = globalTick;
    }
}

Bar BandEngine::effectiveBar() const
{
    Bar b = sec[cur].bars[barIdx];
    if (followActive) { b.c[0] = b.c[1] = followChord; b.split = false; b.isBreak = false; }
    return b;
}

void BandEngine::genStyleBar (const Bar& b)
{
    const Section& s = sec[cur];
    const bool first = barIdx == 0, last = barIdx == s.length - 1;
    switch (activeStyle)
    {
        case Blues: genBluesBar (b, curIntensity, first, last); break;
        case Funk:  genFunkBar (b, curIntensity, first, last); break;
        default:    genJazzBar (b, curIntensity, first, last); break;
    }
}

// Hai cambiato accordo a metà battuta: basso e piano si rifanno da qui, la batteria continua.
void BandEngine::regenerateHarmonyFromHere()
{
    int w = 0;
    for (int k = 0; k < numEv; ++k)
    {
        const Ev& e = ev[k];
        const bool harm = e.inst == BassI || e.inst == KeysI;
        if (harm && e.tick >= tickInBar) continue;
        ev[w++] = e;
    }
    numEv = w;

    for (int k = 0; k < numOffs;)   // il piano smette subito l'accordo vecchio
    {
        if (offs[k].inst == KeysI)
        {
            if (offs[k].slot >= 0) samplers[offs[k].slot].noteOff (offs[k].stamp, curSample);
            else keys.noteOff (offs[k].stamp);
            pushMidi (0x82, offs[k].note, 0);
            offs[k] = offs[--numOffs];
        }
        else ++k;
    }

    genMask = GenHarmony; minTick = tickInBar;
    const Bar b = effectiveBar();
    if (! b.isBreak) genStyleBar (b);
    genMask = GenAll; minTick = 0;
}

//==============================================================================
void BandEngine::onTick()
{
    if (tickInBar == 0) beginBar();
    if (tickInBar % kTicksPerBeat == 0) beginBeat();

    for (int k = 0; k < numOffs;)
    {
        if (offs[k].tick <= globalTick)
        {
            const Off o = offs[k];
            if (o.slot >= 0) samplers[o.slot].noteOff (o.stamp, curSample);
            else if (o.inst == BassI) bass.noteOff (o.stamp);
            else if (o.inst == KeysI) keys.noteOff (o.stamp);
            const uint8_t ch = o.inst == BassI ? 1 : (o.inst == KeysI ? 2 : 9);
            pushMidi ((uint8_t) (0x80 | ch), o.note, 0);
            offs[k] = offs[--numOffs];
        }
        else ++k;
    }

    for (int k = 0; k < numEv; ++k)
        if (ev[k].tick == tickInBar) fire (ev[k]);

    ++tickInBar; ++globalTick;
    if (tickInBar >= kTicksPerBar) { tickInBar = 0; advanceBar(); }
}

void BandEngine::advanceBar()
{
    ++barIdx;
    if (announceBarsLeft > 0 && --announceBarsLeft == 0) ui.announce = None;

    if (barIdx >= sec[cur].length)
    {
        if (! nextReady) prepareNext();
        cur = 1 - cur; barIdx = 0; nextReady = false;
        ui.sectionCount.fetch_add (1);
        if (ui.announce.load() != FollowingYou) ui.announce = None;
    }
}

void BandEngine::beginBar()
{
    if (params.style != activeStyle || params.key != activeHomeKey)
    {
        // l'utente ha cambiato stile o tonalità: si riparte da una sezione nuova
        activeStyle = params.style; activeHomeKey = params.key; hasHomeGroove = false;
        generateSection (sec[cur], params.key, params.key, sec[cur].id + 1);
        barIdx = 0; nextReady = false; ui.announce = None; followKeyTarget = -1;
    }
    else if (followKeyTarget >= 0)
    {
        // modalità "ti seguo": il musicista è andato in un'altra tonalità
        hasHomeGroove = false;
        generateSection (sec[cur], followKeyTarget, followKeyTarget, sec[cur].id + 1);
        barIdx = 0; nextReady = false;
        ui.announceArg = followKeyTarget; ui.announce = FollowingYou; announceBarsLeft = 2;
        followKeyTarget = -1;
    }

    Section& s = sec[cur];
    if (! nextReady && barIdx >= s.length - 2) prepareNext();

    float target;
    if (params.mode == Lead)
    {
        const float arc = 0.12f * params.surprise * ((float) barIdx / (float) std::max (1, s.length - 1));
        target = params.intensity + s.intensityOffset + arc;
    }
    else
    {
        target = params.intensity * (1.0f - params.follow) + inSmooth * params.follow;
    }
    target = std::clamp (target, 0.0f, 1.0f);
    curIntensity += (target - curIntensity) * (params.mode == Lead ? 0.45f : 0.75f);
    ui.intensity = curIntensity;

    generateBarEvents();

    ui.bar = barIdx; ui.sectionLength = s.length; ui.key = s.key;
}

void BandEngine::beginBeat()
{
    ui.beat = tickInBar / kTicksPerBeat;

    const float levelDb = 10.0f * std::log10 (msEnv + 1.0e-12f);
    float levelNorm = std::clamp ((levelDb + 50.0f) / 40.0f, 0.0f, 1.0f);
    midiLevel = std::max (midiLevel * 0.6f, midiVelMax);
    midiVelMax = 0;
    levelNorm = std::max (levelNorm, midiLevel);
    const float density = std::clamp ((float) (onsetsBeat + midiOnsetsBeat) / 3.0f, 0.0f, 1.0f);
    onsetsBeat = 0; midiOnsetsBeat = 0;
    const float raw = 0.5f * levelNorm + 0.5f * density;
    inSmooth += (raw - inSmooth) * 0.35f;
    ui.inputIntensity = inSmooth;

    for (auto& h : pcHist) h *= 0.93f;
    if (params.mode == Follow && params.follow > 0.2f) detectKey();

    if (followActive)
    {
        const bool listen = params.mode == Follow && params.follow > 0.2f;
        if (! listen || globalTick - lastFollowTick > 2 * kTicksPerBar)
        {
            // niente accordi chiari da 2 battute: la band riprende la sua progressione
            followActive = false; followChanged = false; ui.followingChords = false;
            ui.announce = listen ? BackToLead : None; announceBarsLeft = listen ? 2 : 0;
        }
    }
    if (followChanged && followActive)
    {
        followChanged = false;
        regenerateHarmonyFromHere();
    }

    updateUiChords();
}

void BandEngine::detectKey()
{
    if (followActive) { keyCandidateCount = 0; return; }   // stai suonando accordi: seguiamo quelli
    float total = 0;
    for (float h : pcHist) total += h;
    if (total < 5.0f) { keyCandidateCount = 0; return; }

    float corrMaj[12], corrMin[12];
    float bestCorr = -2.0f; int bestCenter = -1;
    for (int k = 0; k < 12; ++k)
    {
        corrMaj[k] = correlate (pcHist, kMajProfile, k);
        corrMin[k] = correlate (pcHist, kMinProfile, k);
        const int centerMin = activeStyle == Jazz ? pcMod (k + 3) : k; // jazz: minore -> relativa maggiore
        if (corrMaj[k] > bestCorr) { bestCorr = corrMaj[k]; bestCenter = k; }
        if (corrMin[k] > bestCorr) { bestCorr = corrMin[k]; bestCenter = centerMin; }
    }

    const int ck = sec[cur].key;
    const float curCorr = activeStyle == Jazz ? std::max (corrMaj[ck], corrMin[pcMod (ck + 9)])
                                              : std::max (corrMaj[ck], corrMin[ck]);

    if (bestCenter != ck && bestCorr > 0.6f && bestCorr - curCorr > 0.12f)
    {
        if (bestCenter == keyCandidate) ++keyCandidateCount;
        else { keyCandidate = bestCenter; keyCandidateCount = 1; }
        if (keyCandidateCount >= 4)
        {
            followKeyTarget = bestCenter;
            keyCandidateCount = 0;
            for (auto& h : pcHist) h *= 0.5f;
        }
    }
    else keyCandidateCount = 0;
}

//==============================================================================
void BandEngine::generateSection (Section& s, int key, int homeKey, int id, const Section* grooveSrc)
{
    s.key = pcMod (key); s.homeKey = pcMod (homeKey); s.id = id;
    for (auto& b : s.bars) b = Bar();
    s.intensityOffset = params.mode == Lead ? (rand01() - 0.5f) * 0.8f * params.surprise : 0.0f;
    switch (activeStyle)
    {
        case Blues: genBluesSection (s); break;
        case Funk:  genFunkSection (s, grooveSrc); break;
        default:    genJazzSection (s); break;
    }
}

void BandEngine::genJazzSection (Section& s)
{
    s.length = 8;
    switch (randInt (6))
    {
        case 0: set1 (s,0,0,Maj7); set1 (s,1,9,Min7); set1 (s,2,2,Min7); set1 (s,3,7,Dom7);
                set1 (s,4,0,Maj7); set1 (s,5,9,Dom7); set1 (s,6,2,Min7); set1 (s,7,7,Dom7); break;
        case 1: set1 (s,0,0,Maj7); set1 (s,1,0,Maj7); set1 (s,2,2,Min7); set1 (s,3,7,Dom7);
                set2 (s,4,4,Min7,9,Dom7); set2 (s,5,2,Min7,7,Dom7); set1 (s,6,0,Maj7); set2 (s,7,2,Min7,7,Dom7); break;
        case 2: set1 (s,0,5,Maj7); set1 (s,1,5,Maj7); set1 (s,2,4,Min7); set1 (s,3,9,Dom7);
                set1 (s,4,2,Min7); set1 (s,5,7,Dom7); set1 (s,6,0,Maj7); set2 (s,7,2,Min7,7,Dom7); break;
        case 3: set1 (s,0,0,Maj7); set2 (s,1,7,Min7,0,Dom7); set1 (s,2,5,Maj7); set2 (s,3,5,Min7,10,Dom7);
                set1 (s,4,4,Min7); set1 (s,5,9,Dom7); set1 (s,6,2,Min7); set1 (s,7,7,Dom7); break;
        case 4: set1 (s,0,2,Min7); set1 (s,1,7,Dom7); set1 (s,2,0,Maj7); set1 (s,3,9,Min7);
                set1 (s,4,2,Min7); set1 (s,5,7,Dom7); set2 (s,6,4,Min7,9,Dom7); set2 (s,7,2,Min7,7,Dom7); break;
        default: set2 (s,0,11,Min7b5,4,Dom7); set1 (s,1,9,Min7); set2 (s,2,11,Min7b5,4,Dom7); set1 (s,3,9,Min7);
                 set1 (s,4,2,Min7); set1 (s,5,7,Dom7); set1 (s,6,0,Maj7); set2 (s,7,2,Min7,7,Dom7); break;
    }

    // sostituzioni: più "sorpresa" = più colori (sostituto di tritono, 6, 9)
    const float sub = 0.35f * params.surprise;
    for (int b = 0; b < s.length; ++b)
    {
        Bar& bar = s.bars[b];
        for (int h = 0; h < (bar.split ? 2 : 1); ++h)
        {
            Chord& c = bar.c[h];
            if (! chance (sub)) continue;
            switch (c.q)
            {
                case Dom7: if (chance (0.5f)) c.root = (int8_t) pcMod (c.root + 6); else c.q = Dom9; break;
                case Maj7: c.q = Maj6; break;
                case Min7: c.q = Min9; break;
                default: break;
            }
        }
        if (! bar.split) bar.c[1] = bar.c[0];
    }
}

void BandEngine::genBluesSection (Section& s)
{
    s.length = 12;
    const float sur = params.surprise;
    set1 (s,0,0,Dom7);
    if (chance (0.4f + 0.4f * sur)) set1 (s,1,5,Dom7); else set1 (s,1,0,Dom7);   // quick change
    set1 (s,2,0,Dom7);
    if (chance (0.5f * sur)) set2 (s,3,7,Min7,0,Dom7); else set1 (s,3,0,Dom7);
    set1 (s,4,5,Dom7);
    if (chance (0.5f * sur)) set2 (s,5,5,Dom7,6,Dim7); else set1 (s,5,5,Dom7);
    set1 (s,6,0,Dom7);
    if (chance (0.25f + 0.5f * sur)) { set2 (s,7,4,Min7,9,Dom7); set1 (s,8,2,Min7); set1 (s,9,7,Dom7); } // jazz blues
    else { set1 (s,7,0,Dom7); set1 (s,8,7,Dom7); set1 (s,9,5,Dom7); }
    if (chance (0.5f * sur)) set2 (s,10,0,Dom7,9,Dom7); else set1 (s,10,0,Dom7);
    if (chance (0.5f)) set2 (s,11,2,Min7,7,Dom7); else set1 (s,11,7,Dom7);
}

void BandEngine::genFunkSection (Section& s, const Section* src)
{
    s.length = 8;
    const bool bridge = s.key != s.homeKey;

    if (src != nullptr && ! bridge && chance (0.7f))
    {
        for (int b = 0; b < Section::kMaxBars; ++b) { s.bars[b] = src->bars[b]; s.bars[b].isBreak = false; }
        // trasporta se la sezione sorgente aveva un'altra tonalità
        const int shift = s.key - src->key;
        for (auto& b : s.bars) for (auto& c : b.c) c.root = (int8_t) pcMod (c.root + shift);
    }
    else
    {
        switch (bridge ? randInt (2) : randInt (4))
        {
            case 0: for (int b = 0; b < 8; ++b) set1 (s,b,0,Min7);
                    if (chance (0.6f)) { set1 (s,3,5,Dom9); set1 (s,7,5,Dom9); } break;
            case 1: for (int b = 0; b < 8; ++b) set1 (s,b,0,Dom9); break;
            case 2: for (int b = 0; b < 6; ++b) set1 (s,b,0,Min9); set1 (s,6,10,Dom9); set1 (s,7,10,Dom9); break;
            default: for (int b = 0; b < 4; ++b) set1 (s,b,0,Sus4); for (int b = 4; b < 8; ++b) set1 (s,b,0,Dom9); break;
        }
    }

    if (src != nullptr)
    {
        s.kickMask = src->kickMask; s.stabMask = src->stabMask;
        for (int i = 0; i < 16; ++i) { s.riff[i] = src->riff[i]; s.riffGhost[i] = src->riffGhost[i]; }
        return;
    }

    auto bits = [] (std::initializer_list<int> l) { uint16_t m = 0; for (int i : l) m = (uint16_t) (m | (1u << i)); return m; };
    const uint16_t kicks[] = { bits ({ 0, 6, 10 }), bits ({ 0, 3, 8, 10 }), bits ({ 0, 7, 10, 13 }), bits ({ 0, 2, 8, 11 }) };
    s.kickMask = kicks[randInt (4)];

    for (int i = 0; i < 16; ++i) { s.riff[i] = kRest; s.riffGhost[i] = false; }
    static const int8_t kickNotes[] = { 0, 0, 12, 10, 7 };
    for (int i = 0; i < 16; ++i)
        if (s.kickMask & (1u << i)) s.riff[i] = i == 0 ? 0 : kickNotes[randInt (5)];

    static const int extraPos[] = { 3, 9, 12, 14, 15, 7, 11, 5 };
    static const int8_t extraNotes[] = { 12, 10, 7, 0, 5, 12 };
    const int extras = 1 + randInt (3);
    for (int e = 0; e < extras; ++e)
    {
        const int pos = extraPos[randInt (8)];
        if (s.riff[pos] != kRest) continue;
        s.riff[pos] = extraNotes[randInt (6)];
        s.riffGhost[pos] = chance (0.4f);
    }
    s.riff[0] = 0; s.riffGhost[0] = false;

    static const int stabPos[] = { 2, 6, 10, 14, 1, 3, 7, 9, 11, 15, 4, 12 };
    s.stabMask = 0;
    const int nStabs = 3 + randInt (3);
    for (int guard = 0; popcount16 (s.stabMask) < nStabs && guard < 50; ++guard)
        s.stabMask = (uint16_t) (s.stabMask | (1u << stabPos[randInt (12)]));
}

void BandEngine::prepareNext()
{
    Section& c = sec[cur];
    Section& nx = sec[1 - cur];
    const float sur = params.surprise * (params.mode == Follow ? 0.35f : 1.0f);

    int newKey = c.key;
    bool keyChange = false;
    const Section* groove = nullptr;

    switch (activeStyle)
    {
        case Jazz:
            if (chance (0.45f * sur))
            {
                static const int o[] = { 5, 7, 2, 10, 3, 9 };
                newKey = pcMod (c.key + o[randInt (6)]); keyChange = true;
            }
            break;
        case Blues:
            if (chance (0.15f * sur)) { newKey = pcMod (c.key + 5); keyChange = true; }
            break;
        case Funk:
            if (c.key != c.homeKey)
            {
                newKey = c.homeKey; keyChange = true;                    // fine del bridge: si torna a casa
                if (hasHomeGroove && ! chance (0.5f * sur)) groove = &homeGroove;
            }
            else if (chance ((params.mode == Lead ? 0.1f : 0.0f) + 0.4f * sur))
            {
                static const int o[] = { 5, 10, 3, 7 };
                newKey = pcMod (c.homeKey + o[randInt (4)]); keyChange = true;
                homeGroove = c; hasHomeGroove = true;
            }
            else if (! chance (0.6f * sur))
            {
                groove = &c;                                             // stesso groove, la band "insiste"
            }
            break;
        default: break;
    }

    const bool brk = chance (0.3f * sur);
    const int home = activeStyle == Funk ? c.homeKey : newKey;
    generateSection (nx, newKey, home, c.id + 1, groove);

    Bar& last = c.bars[c.length - 1];
    if (keyChange && activeStyle == Jazz)
    {
        // accordo "ponte": ii-V della nuova tonalità nell'ultima battuta, così si sente arrivare
        last.split = true;
        last.c[0] = mk (newKey, 2, Min7);
        last.c[1] = mk (newKey, 7, Dom7);
    }
    if (brk && barIdx < c.length - 1) last.isBreak = true;

    nextReady = true;

    if (last.isBreak && keyChange) { ui.announceArg = newKey; ui.announce = BreakAndKeyChange; }
    else if (last.isBreak)          { ui.announce = BreakNext; }
    else if (keyChange)             { ui.announceArg = newKey; ui.announce = KeyChangeNext; }
}

//==============================================================================
Chord BandEngine::chordAt (int barOffset, int beat) const
{
    if (followActive) return followChord;
    int b = barIdx + barOffset;
    const Section* s = &sec[cur];
    if (b >= s->length)
    {
        if (! nextReady) return sec[cur].bars[0].c[0];
        b -= s->length; s = &sec[1 - cur];
        if (b >= s->length) b = s->length - 1;
    }
    const Bar& bar = s->bars[b];
    return (bar.split && beat >= 2) ? bar.c[1] : bar.c[0];
}

bool BandEngine::chordAtHalf (int half, Chord& out) const
{
    int b = barIdx + half / 2;
    const int beat = (half % 2) * 2;
    const Section* s = &sec[cur];
    if (b >= s->length)
    {
        if (! nextReady) return false;
        b -= s->length; s = &sec[1 - cur];
        if (b >= s->length) return false;
    }
    const Bar& bar = s->bars[b];
    out = (bar.split && beat >= 2) ? bar.c[1] : bar.c[0];
    return true;
}

void BandEngine::updateUiChords()
{
    if (followActive) { ui.chord = followChord.encode(); ui.nextChord = -1; return; }
    const int curHalf = (tickInBar / kTicksPerBeat) >= 2 ? 1 : 0;
    Chord c;
    if (! chordAtHalf (curHalf, c)) { ui.chord = -1; return; }
    ui.chord = c.encode();

    int nextEnc = -1;
    Chord n;
    for (int h = curHalf + 1; h < curHalf + 24; ++h)
    {
        if (! chordAtHalf (h, n)) break;
        if (n != c) { nextEnc = n.encode(); break; }
    }
    ui.nextChord = nextEnc;
}

//==============================================================================
void BandEngine::addEv (int tick, Inst inst, int note, float vel, int dur)
{
    if (numEv >= kMaxEv || tick < minTick || tick >= kTicksPerBar) return;
    const bool harm = inst == BassI || inst == KeysI;
    if (! (genMask & (harm ? GenHarmony : GenDrums))) return;
    ev[numEv++] = { (int16_t) tick, (uint8_t) inst, (uint8_t) std::clamp (note, 0, 127), vel, (int16_t) dur };
}

void BandEngine::addChord (int tick, const Chord& c, float vel, int dur, int minLow, int maxLow)
{
    int bestV = 0, bestLow = 0, bestDist = 1000;
    for (int v = 0; v < 2; ++v)
    {
        int low = 48 + c.root + kVoicings[c.q][v].iv[0];
        while (low < minLow) low += 12;
        while (low > maxLow) low -= 12;
        const int d = std::abs (low - prevVoiceLow);
        if (d < bestDist) { bestDist = d; bestV = v; bestLow = low; }
    }
    const Voicing& vo = kVoicings[c.q][bestV];
    const int base = bestLow - vo.iv[0];
    for (int i = 0; i < 4; ++i)
        addEv (tick, KeysI, base + vo.iv[i], vel * (0.9f + 0.2f * rand01()), dur);
    prevVoiceLow = bestLow;
}

void BandEngine::generateBarEvents()
{
    numEv = 0;
    const Bar b = effectiveBar();
    followChanged = false;
    if (b.isBreak) { genBreakBar (b); return; }
    genStyleBar (b);
}

void BandEngine::genBreakBar (const Bar& b)
{
    // stop sull'1, poi silenzio (con il charleston col piede per tenere il tempo) e attacco finale
    addEv (0, CrashI, 49, 0.7f);
    addEv (0, KickI, 36, 0.9f);
    const int n = nearestNote (b.c[0].root, prevBass, 28, 45);
    addEv (0, BassI, n, 0.85f, 5);
    prevBass = n;
    addChord (0, b.c[0], 0.6f, 5);
    addEv (12, HatFoot, 44, 0.45f);
    addEv (36, HatFoot, 44, 0.45f);
    addEv (40, SnareI, 38, 0.45f);
    addEv (44, SnareI, 38, 0.6f);
}

void BandEngine::genJazzBar (const Bar& b, float I, bool first, bool last)
{
    const bool twoFeel = I < 0.3f;
    const float rv = 0.6f + 0.4f * I;

    // --- batteria: ride swing, charleston su 2 e 4, comping del rullante
    if (first && I > 0.45f) addEv (0, CrashI, 49, 0.45f + 0.4f * I);
    for (int bt = 0; bt < 4; ++bt) addEv (bt * 12, RideI, 51, (bt % 2 ? 0.8f : 0.62f) * rv);
    addEv (12 + 8, RideI, 51, 0.42f * rv);
    addEv (36 + 8, RideI, 51, 0.42f * rv);
    if (I > 0.6f)
    {
        if (chance (I - 0.45f)) addEv (8, RideI, 51, 0.35f);
        if (chance (I - 0.45f)) addEv (24 + 8, RideI, 51, 0.35f);
    }
    addEv (12, HatFoot, 44, 0.5f);
    addEv (36, HatFoot, 44, 0.5f);
    if (I > 0.35f) for (int bt = 0; bt < 4; ++bt) addEv (bt * 12, KickI, 36, 0.12f);
    if (chance (I * 0.35f)) addEv (randInt (4) * 12 + 8, KickI, 36, 0.55f + 0.3f * I);
    const bool fill = last && I > 0.5f;
    for (int bt = 0; bt < (fill ? 3 : 4); ++bt)
        if (chance (0.1f + 0.3f * I)) addEv (bt * 12 + 8, SnareI, 38, 0.18f + 0.3f * rand01() * I);
    if (fill)
    {
        addEv (36, SnareI, 38, 0.45f); addEv (40, SnareI, 38, 0.55f);
        addEv (44, SnareI, 38, 0.7f);  addEv (44, KickI, 36, 0.6f);
    }

    // --- basso: walking (o "two feel" a bassa intensità)
    const Chord c0 = b.c[0], c1 = b.split ? b.c[1] : b.c[0];
    const Chord nx = chordAt (1, 0);
    if (twoFeel)
    {
        const int n0 = nearestNote (c0.root, prevBass, 28, 45);
        addEv (0, BassI, n0, 0.75f, 24);
        int n2;
        if (b.split) n2 = nearestNote (c1.root, n0, 28, 45);
        else if (chance (0.5f)) n2 = nearestNote (c0.root + fifthOf (c0.q), n0, 28, 47);
        else n2 = clampBass (nearestNote (nx.root, n0, 28, 45) + (chance (0.5f) ? 1 : -1));
        addEv (24, BassI, n2, 0.7f, 24);
        prevBass = n2;
    }
    else
    {
        int n[4];
        n[0] = nearestNote (c0.root, prevBass, 28, 45);
        if (! b.split)
        {
            const int opts1[3] = { thirdOf (c0.q), fifthOf (c0.q), 2 };
            const int o1 = opts1[randInt (3)];
            n[1] = nearestNote (c0.root + o1, n[0], 28, 48);
            const int opts2[3] = { fifthOf (c0.q), seventhOf (c0.q), thirdOf (c0.q) };
            int o2 = opts2[randInt (3)];
            if (o2 == o1) o2 = seventhOf (c0.q);
            n[2] = nearestNote (c0.root + o2, n[1], 28, 48);
            if (n[2] == n[1]) n[2] = nearestNote (c0.root, n[1], 28, 48);
        }
        else
        {
            n[2] = nearestNote (c1.root, n[0], 28, 45);
            n[1] = chance (0.5f) ? clampBass (n[2] + (chance (0.5f) ? 1 : -1))
                                 : nearestNote (c0.root + fifthOf (c0.q), n[0], 28, 47);
        }
        const int target = nearestNote (nx.root, n[2], 28, 45);
        const int r = randInt (3);
        n[3] = r == 0 ? target - 1 : (r == 1 ? target + 1 : (target + 7 <= 48 ? target + 7 : target - 5));
        if (n[3] == n[2]) n[3] = target + 1;
        n[3] = clampBass (n[3]);
        for (int i = 0; i < 4; ++i)
            addEv (i * 12, BassI, n[i], (i == 0 ? 0.82f : 0.72f) * (0.85f + 0.15f * I), 12);
        prevBass = n[3];
    }

    // --- piano: comping libero
    const float kv = 0.35f + 0.3f * I;
    if (twoFeel && chance (0.4f))
    {
        addChord (0, c0, kv, b.split ? 22 : 44);
        if (b.split) addChord (24, c1, kv, 22);
        return;
    }
    static const int cand[8] = { 0, 8, 20, 24, 32, 12, 36, 44 };
    bool used[8] = {};
    int hits = 1 + (chance (I) ? 1 : 0) + (chance (I * 0.6f) ? 1 : 0);
    if (b.split)
    {
        const int idx = chance (0.5f) ? 2 : 3; // 20 = anticipo, 24 = sul 3
        addChord (cand[idx], c1, kv, chance (0.5f) ? 5 : 12);
        used[idx] = true; --hits;
    }
    for (int h = 0; h < hits; ++h)
    {
        int idx = randInt (8);
        for (int tries = 0; used[idx] && tries < 8; ++tries) idx = (idx + 1) % 8;
        if (used[idx]) break;
        used[idx] = true;
        const int t = cand[idx];
        Chord ch = (b.split && t >= 20) ? c1 : c0;
        if (t == 44 && chance (0.5f)) ch = nx; // anticipo della battuta dopo
        addChord (t, ch, kv, chance (0.4f + 0.3f * (1.0f - I)) ? 14 : 5);
    }
}

void BandEngine::genBluesBar (const Bar& b, float I, bool first, bool last)
{
    // --- batteria: shuffle
    if (first && I > 0.4f) addEv (0, CrashI, 49, 0.45f + 0.35f * I);
    for (int bt = 0; bt < 4; ++bt)
    {
        if (I < 0.6f) { addEv (bt * 12, HatC, 42, 0.42f); addEv (bt * 12 + 8, HatC, 42, 0.26f); }
        else          { addEv (bt * 12, RideI, 51, 0.6f); addEv (bt * 12 + 8, RideI, 51, 0.4f); }
    }
    const bool fill = last && I > 0.55f;
    addEv (12, SnareI, 38, 0.45f + 0.4f * I);
    if (! fill) addEv (36, SnareI, 38, 0.45f + 0.4f * I);
    addEv (0, KickI, 36, 0.75f);
    addEv (24, KickI, 36, 0.7f);
    if (chance (I * 0.5f)) addEv (20, KickI, 36, 0.5f);
    if (chance (I * 0.4f)) addEv (44, KickI, 36, 0.45f);
    for (int bt = 0; bt < 4; ++bt) if (chance (I * 0.2f)) addEv (bt * 12 + 8, SnareI, 38, 0.13f);
    if (fill) { addEv (36, SnareI, 38, 0.5f); addEv (40, SnareI, 38, 0.6f); addEv (44, SnareI, 38, 0.75f); }

    // --- basso: walking a semiminime o boogie in ottavi shuffle
    auto bassPat = [&] (const Chord& c, int startBeat, int nBeats)
    {
        const int root = nearestNote (c.root, 36, 31, 42);
        const int th = thirdOf (c.q), fi = fifthOf (c.q);
        if (I < 0.45f)
        {
            int pat[4] = { 0, th, fi, 9 };
            if (barIdx % 2 == 1) { pat[0] = 12; pat[1] = 9; pat[2] = fi; pat[3] = th; }
            if (nBeats == 2) { pat[0] = 0; pat[1] = fi; }
            for (int i = 0; i < nBeats; ++i)
                addEv ((startBeat + i) * 12, BassI, root + pat[i], 0.75f, 11);
        }
        else
        {
            const int pat[8] = { 0, th, fi, 9, 10, 9, fi, th };
            for (int i = 0; i < nBeats * 2; ++i)
                addEv ((startBeat + i / 2) * 12 + (i % 2 ? 8 : 0), BassI, root + pat[i],
                       i % 2 ? 0.6f : 0.8f, i % 2 ? 3 : 7);
        }
    };
    if (b.split) { bassPat (b.c[0], 0, 2); bassPat (b.c[1], 2, 2); }
    else bassPat (b.c[0], 0, 4);

    // --- piano: colpi in levare
    const Chord c0 = b.c[0], c1 = b.split ? b.c[1] : b.c[0];
    const float kv = 0.35f + 0.3f * I;
    if (I < 0.3f)
    {
        addChord (0, c0, kv, b.split ? 22 : 40);
        if (b.split) addChord (24, c1, kv, 20);
        return;
    }
    addChord (20, b.split ? c1 : c0, kv, 3);
    addChord (44, c1, kv, 3);
    if (I > 0.6f) { addChord (8, c0, kv * 0.9f, 3); if (chance (0.5f)) addChord (32, c1, kv * 0.9f, 3); }
}

void BandEngine::genFunkBar (const Bar& b, float I, bool first, bool last)
{
    const Section& s = sec[cur];
    const Chord c0 = b.c[0], c1 = b.split ? b.c[1] : b.c[0];
    const bool fill = last && I > 0.5f;

    // --- batteria: sedicesimi dritti
    if (first && I > 0.4f) addEv (0, CrashI, 49, 0.5f + 0.3f * I);
    for (int i = 0; i < 16; ++i)
    {
        if (fill && i >= 12) break;
        if (I < 0.55f && (i % 2)) continue;
        const bool open = i == 14 && (barIdx % 2 == 1) && chance (0.5f);
        const float v = (i % 4 == 0) ? 0.48f : (i % 2 == 0 ? 0.36f : 0.22f);
        addEv (i * 3, open ? HatO : HatC, open ? 46 : 42, v);
    }
    addEv (12, SnareI, 38, 0.7f + 0.25f * I);
    if (! fill) addEv (36, SnareI, 38, 0.7f + 0.25f * I);
    static const int ghostPos[] = { 1, 3, 6, 7, 9, 11, 13, 15 };
    for (int p : ghostPos)
        if (! (fill && p >= 12) && chance (0.06f + 0.3f * I)) addEv (p * 3, SnareI, 38, 0.12f);
    for (int i = 0; i < 16; ++i) if (s.kickMask & (1u << i)) addEv (i * 3, KickI, 36, 0.85f);
    if (barIdx % 4 == 3 && chance (I * 0.5f)) addEv (45, KickI, 36, 0.6f);
    if (fill) for (int i = 12; i < 16; ++i) addEv (i * 3, SnareI, 38, 0.35f + 0.12f * (float) (i - 12));

    // --- basso: il riff della sezione
    for (int i = 0; i < 16; ++i)
    {
        if (s.riff[i] == kRest) continue;
        const bool onKick = (s.kickMask & (1u << i)) != 0;
        if (I < 0.25f && ! onKick) continue;
        const Chord& c = i >= 8 ? c1 : c0;
        const int root = nearestNote (c.root, 33, 28, 40);
        const bool g = s.riffGhost[i];
        addEv (i * 3, BassI, root + s.riff[i], g ? 0.35f : 0.8f, i == 0 ? 5 : (g ? 1 : 2));
    }
    if (I > 0.7f && s.riff[10] == kRest && chance (0.4f))
        addEv (30, BassI, nearestNote (c1.root, 33, 28, 40) + 12, 0.7f, 2);

    // --- piano: stab corti
    int count = 0;
    for (int i = 0; i < 16; ++i)
    {
        if (! (s.stabMask & (1u << i))) continue;
        if (I < 0.3f && count >= 2) break;
        addChord (i * 3, i >= 8 ? c1 : c0, 0.4f + 0.3f * I, 2, 58, 69);
        ++count;
    }
}

//==============================================================================
int BandEngine::samplerSlotFor (int inst) const
{
    if (! params.internalSound || ! params.sampled) return -1;
    int slot;
    switch (inst)
    {
        case BassI:
        {
            const bool upright = params.bassType == 2 || (params.bassType == 0 && activeStyle == Jazz);
            slot = upright ? SlotUpright : SlotBass;
            if (! samplers[slot].hasInstrument()) slot = upright ? SlotBass : SlotUpright;
            break;
        }
        case KeysI: slot = SlotKeys; break;
        default:    slot = SlotDrums; break;
    }
    return samplers[slot].hasInstrument() ? slot : -1;
}

void BandEngine::fire (const Ev& e)
{
    float v = std::clamp (e.vel, 0.0f, 1.0f);
    const uint8_t mv = (uint8_t) std::clamp ((int) std::lround (v * 127.0f), 1, 127);
    uint32_t stamp = 0;
    int slot = -1;

    if (params.internalSound)
    {
        slot = samplerSlotFor (e.inst);
        if (slot >= 0)
        {
            // umanizzazione: piccoli ritardi e variazioni di dinamica, diversi per strumento
            const float h = std::clamp (params.humanize, 0.0f, 1.0f);
            float maxMs = 1.0f, velVar = 0.05f;
            switch (e.inst)
            {
                case KickI: case SnareI: maxMs = 2.0f; velVar = 0.06f; break;
                case HatC: case HatO: case HatFoot: case RideI: maxMs = 5.0f; velVar = 0.10f; break;
                case BassI:  maxMs = 5.0f; velVar = 0.06f; break;
                case KeysI:  maxMs = 12.0f; velVar = 0.08f; break;
                default: break;
            }
            const int delay = (int) (rand01() * maxMs * h * 0.001f * (float) sr);
            v = std::clamp (v * (1.0f + (rand01() * 2.0f - 1.0f) * velVar * h), 0.02f, 1.0f);
            static const float slotGain[NumSlots] = { 1.0f, 0.85f, 1.0f, 0.3f };
            float gain = slotGain[slot];
            if (e.inst == HatFoot) v *= 0.7f;
            stamp = samplers[slot].noteOn (e.note, v, curSample + delay, gain);
        }
        else
        {
            switch (e.inst)
            {
                case KickI:   kick.trigger (v); break;
                case SnareI:  snare.trigger (v); break;
                case HatC:    hat.trigger (v, Hat::Closed); break;
                case HatO:    hat.trigger (v, Hat::Open); break;
                case HatFoot: hat.trigger (v * 0.6f, Hat::Foot); break;
                case RideI:   ride.trigger (v); break;
                case CrashI:  crash.trigger (v); break;
                case BassI:   stamp = bass.noteOn (e.note, v); break;
                case KeysI:   stamp = keys.noteOn (e.note, v); break;
                default: break;
            }
        }
    }

    const uint8_t ch = e.inst == BassI ? 1 : (e.inst == KeysI ? 2 : 9); // MIDI: basso ch2, piano ch3, batteria ch10
    pushMidi ((uint8_t) (0x90 | ch), e.note, mv);
    if (numOffs < kMaxOffs)
        offs[numOffs++] = { globalTick + std::max<int> (1, e.dur), e.inst, e.note, stamp, (int8_t) slot };
}

void BandEngine::pushMidi (uint8_t status, uint8_t d1, uint8_t d2)
{
    if (numMidiOut < kMaxMidi) midiOut[numMidiOut++] = { curSample, status, d1, d2 };
}

} // namespace band
