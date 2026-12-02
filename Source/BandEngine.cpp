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
    prevVoiceLow = 55; prevBass = 36; prevTop = 70; walkDir = 1;
    crashNext = false; compLayOut = false; jazzFig = 0; motifIdx = 0;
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
        // arco dell'energia: ogni sezione ha il suo livello, e nelle ultime battute si prepara la successiva
        float plan = s.energy;
        if (nextReady && barIdx >= s.length - 2)
            plan += (sec[1 - cur].energy - s.energy) * (float) (barIdx - (s.length - 3)) / 3.0f;
        target = params.intensity + (plan - 0.5f) * (0.3f + 0.7f * params.surprise);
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
    if (levelNorm > 0.15f || density > 0.0f) { silentBeats = 0; beatsSinceActive = 0; }
    else { if (silentBeats < 10000) ++silentBeats; if (beatsSinceActive < 10000) ++beatsSinceActive; }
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
    chooseFeel (s, grooveSrc);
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

//==============================================================================
// VOCABOLARIO: voicing, accompagnamento, walking, fill
//==============================================================================
namespace {

struct VoicingSet { int8_t n; int8_t iv[6][5]; int8_t len[6]; uint8_t altered; };   // altered: bitmask voicing "alterati"

// intervalli sopra la fondamentale (rootless e shell), per ogni qualità
const VoicingSet kVoicingSets[NumQualities] = {
    /* maj7 */ { 5, { { 4, 7, 11, 14 }, { 11, 14, 16, 19 }, { 4, 9, 11, 14 }, { 4, 11, 14 }, { 7, 11, 14, 16 } }, { 4, 4, 4, 3, 4 }, 0 },
    /* m7   */ { 5, { { 3, 7, 10, 14 }, { 10, 14, 15, 19 }, { 5, 10, 15, 19 }, { 3, 10, 14 }, { 10, 15, 17 } }, { 4, 4, 4, 3, 3 }, 0 },
    /* 7    */ { 6, { { 4, 9, 10, 14 }, { 10, 14, 16, 21 }, { 4, 10, 13, 21 }, { 4, 10, 15, 20 }, { 4, 10, 14 }, { 10, 16, 21 } }, { 4, 4, 4, 4, 3, 3 }, 0x0C },
    /* m7b5 */ { 3, { { 3, 6, 10, 12 }, { 10, 12, 15, 18 }, { 3, 6, 10 } }, { 4, 4, 3 }, 0 },
    /* dim7 */ { 2, { { 3, 6, 9, 12 }, { 9, 12, 15, 18 } }, { 4, 4 }, 0 },
    /* 6    */ { 3, { { 4, 7, 9, 14 }, { 9, 14, 16, 19 }, { 4, 9, 14 } }, { 4, 4, 3 }, 0 },
    /* m6   */ { 3, { { 3, 7, 9, 14 }, { 9, 14, 15, 19 }, { 3, 9, 14 } }, { 4, 4, 3 }, 0 },
    /* 9    */ { 5, { { 4, 9, 10, 14 }, { 10, 14, 16, 21 }, { 4, 10, 14, 21 }, { 4, 10, 14 }, { 10, 16, 21 } }, { 4, 4, 4, 3, 3 }, 0 },
    /* m9   */ { 4, { { 3, 7, 10, 14 }, { 10, 14, 15, 19 }, { 5, 10, 15, 19 }, { 3, 10, 14 } }, { 4, 4, 4, 3 }, 0 },
    /* sus  */ { 3, { { 5, 7, 10, 14 }, { 10, 14, 17, 19 }, { 5, 10, 14, 19 } }, { 4, 4, 4 }, 0 },
};

const int8_t kScaleMaj[7]  = { 0, 2, 4, 5, 7, 9, 11 };
const int8_t kScaleDor[7]  = { 0, 2, 3, 5, 7, 9, 10 };
const int8_t kScaleMix[7]  = { 0, 2, 4, 5, 7, 9, 10 };
const int8_t kScaleLoc[7]  = { 0, 1, 3, 5, 6, 8, 10 };
const int8_t kScaleDim[7]  = { 0, 2, 3, 5, 6, 8, 9 };
const int8_t kScaleBlues[6] = { 0, 3, 5, 6, 7, 10 };

const int8_t* scaleOf (int q)
{
    switch (q)
    {
        case Maj7: case Maj6: return kScaleMaj;
        case Min7: case Min9: case Min6: return kScaleDor;
        case Min7b5: return kScaleLoc;
        case Dim7: return kScaleDim;
        default: return kScaleMix;
    }
}

bool inScale (int pc, const Chord& c)
{
    const int8_t* sc = scaleOf (c.q);
    const int d = pcMod (pc - c.root);
    for (int i = 0; i < 7; ++i) if (sc[i] == d) return true;
    return false;
}

bool isChordTone (int pc, const Chord& c)
{
    const int d = pcMod (pc - c.root);
    return d == 0 || d == thirdOf (c.q) || d == fifthOf (c.q) || d == seventhOf (c.q);
}

// ritmi di accompagnamento su due battute (tick 0..95): tick, durata, accento
struct Hit { int8_t t, dur; float acc; };
struct Motif { int8_t n; Hit h[6]; };

const Motif kJazzMotifs[] = {
    { 2, { { 0, 10, 1.0f }, { 20, 4, 0.8f } } },                                  // Charleston
    { 2, { { 20, 16, 1.0f }, { 68, 4, 0.85f } } },                                // anticipi
    { 3, { { 8, 4, 0.75f }, { 44, 4, 1.0f }, { 68, 10, 0.9f } } },
    { 2, { { 32, 6, 0.9f }, { 80, 6, 1.0f } } },
    { 3, { { 0, 30, 1.0f }, { 56, 4, 0.8f }, { 92, 4, 0.9f } } },
    { 1, { { 44, 14, 1.0f } } },                                                  // un solo colpo, tanto spazio
    { 4, { { 20, 4, 0.9f }, { 32, 4, 0.7f }, { 68, 4, 0.9f }, { 92, 4, 1.0f } } },
    { 3, { { 12, 6, 0.8f }, { 44, 4, 1.0f }, { 72, 10, 0.9f } } },
    { 2, { { 24, 20, 0.9f }, { 92, 4, 1.0f } } },
};
const Motif kBluesMotifs[] = {
    { 4, { { 20, 3, 1.0f }, { 44, 3, 1.0f }, { 68, 3, 1.0f }, { 92, 3, 1.0f } } },   // colpi in levare
    { 2, { { 8, 3, 0.8f }, { 44, 3, 1.0f } } },
    { 3, { { 0, 22, 1.0f }, { 44, 3, 0.9f }, { 68, 3, 0.9f } } },
    { 3, { { 12, 3, 0.9f }, { 36, 3, 0.9f }, { 92, 3, 1.0f } } },
    { 2, { { 0, 40, 1.0f }, { 48, 40, 0.9f } } },                                   // tappeto
    { 4, { { 20, 3, 0.9f }, { 32, 3, 0.7f }, { 56, 3, 0.8f }, { 92, 3, 1.0f } } },
};
const Motif kFunkMotifs[] = {
    { 4, { { 6, 2, 1.0f }, { 18, 2, 0.8f }, { 54, 2, 1.0f }, { 66, 2, 0.8f } } },
    { 3, { { 9, 2, 1.0f }, { 30, 2, 0.9f }, { 57, 2, 1.0f } } },
    { 5, { { 6, 2, 1.0f }, { 15, 2, 0.7f }, { 30, 2, 0.9f }, { 54, 2, 1.0f }, { 87, 2, 0.9f } } },
    { 2, { { 0, 30, 0.8f }, { 66, 2, 1.0f } } },
    { 4, { { 3, 2, 0.9f }, { 21, 2, 0.9f }, { 42, 2, 1.0f }, { 69, 2, 0.9f } } },
};
constexpr int kNumJazzMotifs = (int) (sizeof (kJazzMotifs) / sizeof (Motif));
constexpr int kNumBluesMotifs = (int) (sizeof (kBluesMotifs) / sizeof (Motif));
constexpr int kNumFunkMotifs = (int) (sizeof (kFunkMotifs) / sizeof (Motif));

// figure di "comping" della batteria jazz su due battute
struct DHit { int8_t t; uint8_t inst; float vel; };
struct DFig { int8_t n; DHit h[4]; };
const DFig kJazzFigs[] = {
    { 2, { { 32, 1, 0.35f }, { 44, 0, 0.5f } } },
    { 2, { { 20, 1, 0.3f }, { 44, 1, 0.4f } } },
    { 3, { { 8, 0, 0.4f }, { 56, 1, 0.35f }, { 92, 1, 0.45f } } },
    { 2, { { 68, 1, 0.35f }, { 92, 0, 0.55f } } },
    { 3, { { 44, 1, 0.4f }, { 80, 1, 0.3f }, { 92, 0, 0.5f } } },
    { 3, { { 20, 1, 0.3f }, { 56, 1, 0.3f }, { 68, 1, 0.4f } } },
    { 2, { { 36, 1, 0.3f }, { 68, 0, 0.45f } } },
    { 0, {} },
};
constexpr int kNumJazzFigs = (int) (sizeof (kJazzFigs) / sizeof (DFig));

} // namespace

void BandEngine::addChord (int tick, const Chord& c, float vel, int dur, int minLow, int maxLow)
{
    voiceChord (tick, c, vel, dur, minLow, maxLow, false);
}

// Sceglie un voicing tra varie possibilità, muovendo le voci il meno possibile e con una "melodia" in cima.
void BandEngine::voiceChord (int tick, const Chord& c, float vel, int dur, int minLow, int maxLow, bool shell)
{
    const VoicingSet& vs = kVoicingSets[c.q];
    const float alterChance = 0.15f + 0.45f * params.surprise * curIntensity;
    int bestV = 0, bestBase = 48;
    float bestCost = 1.0e9f;
    bool hasShell = false, hasFull = false;
    for (int v = 0; v < vs.n; ++v) { if (vs.len[v] == 3) hasShell = true; else hasFull = true; }
    for (int v = 0; v < vs.n; ++v)
    {
        const int len = vs.len[v];
        if (shell && hasShell && len != 3) continue;
        if (! shell && hasFull && len == 3) continue;
        if (((vs.altered >> v) & 1) && ! chance (alterChance)) continue;
        int low = 48 + c.root + vs.iv[v][0];
        while (low < minLow) low += 12;
        while (low > maxLow) low -= 12;
        const int base = low - vs.iv[v][0];
        const int top = base + vs.iv[v][len - 1];
        float cost = (float) std::abs (low - prevVoiceLow) + 0.6f * (float) std::abs (top - prevTop) + 3.0f * rand01();
        if (top > 80) cost += 6.0f;
        if (cost < bestCost) { bestCost = cost; bestV = v; bestBase = base; }
    }
    const int len = vs.len[bestV];
    for (int i = 0; i < len; ++i)
    {
        const float top = (i == len - 1) ? 1.08f : 1.0f;   // la nota in cima canta un po' di più
        addEv (tick, KeysI, bestBase + vs.iv[bestV][i], std::clamp (vel * top * (0.9f + 0.2f * rand01()), 0.05f, 1.0f), dur);
    }
    prevVoiceLow = bestBase + vs.iv[bestV][0];
    prevTop = bestBase + vs.iv[bestV][len - 1];
}

// Accompagnamento delle tastiere: un ritmo su due battute, ripetuto e variato, con pause vere.
void BandEngine::compKeys (const Bar& b, float I, int style)
{
    const Section& s = sec[cur];
    const int phrasePos = barIdx % 2;
    if (phrasePos == 0)
    {
        // ogni due battute: tengo il motivo, lo cambio, oppure lascio spazio
        motifIdx = (chance (0.65f) ? s.compA : s.compB);
        if (chance (0.12f + 0.15f * params.surprise)) motifIdx = randInt (64);
        compLayOut = chance (0.08f + 0.25f * (1.0f - I) + 0.35f * playerBusy());
        if (barIdx == 0) compLayOut = false;
    }
    if (compLayOut) return;

    const Motif* lib = style == Jazz ? kJazzMotifs : style == Blues ? kBluesMotifs : kFunkMotifs;
    const int libN = style == Jazz ? kNumJazzMotifs : style == Blues ? kNumBluesMotifs : kNumFunkMotifs;
    const Motif& m = lib[motifIdx % libN];
    const float kv = (style == Funk ? 0.42f : 0.36f) + 0.32f * I;
    const int minLow = style == Funk ? 58 : 50, maxLow = style == Funk ? 69 : 61;
    const bool shell = I < 0.35f && style != Funk;
    const Chord nx = chordAt (1, 0);

    int played = 0;
    for (int k = 0; k < m.n; ++k)
    {
        int t = m.h[k].t - phrasePos * 48;
        if (t < 0 || t >= 48) continue;
        if (chance (0.12f + 0.2f * playerBusy())) continue;                    // ogni tanto salta un colpo
        if (style != Funk && chance (0.15f * params.surprise) && t >= 4 && t <= 40) t += chance (0.5f) ? 4 : -4;   // sposta di una terzina
        const int beat = t / 12;
        Chord ch = (b.split && beat >= 2) ? b.c[1] : b.c[0];
        if (t >= 44 && chance (0.7f)) ch = nx;                                  // anticipo dell'accordo dopo
        voiceChord (t, ch, kv * m.h[k].acc, m.h[k].dur, minLow, maxLow, shell);
        ++played;
    }
    // a energia alta, un colpo in più
    if (chance (0.25f * I) && style != Funk)
    {
        const int t = (randInt (4) * 12 + 8);
        voiceChord (t, (b.split && t >= 24) ? b.c[1] : b.c[0], kv * 0.8f, 4, minLow, maxLow, true);
    }
    // blues ad alta energia: tremolo in terzine sull'ultimo movimento
    if (style == Blues && I > 0.7f && chance (0.3f) && played < 3)
        for (int t = 36; t < 48; t += 4) voiceChord (t, b.split ? b.c[1] : b.c[0], kv * 0.6f, 3, minLow, maxLow, true);
    // funk: pennate "smorzate" leggere
    if (style == Funk && I > 0.6f && ! s.breakdown)
        for (int t = 3; t < 48; t += 12) if (chance (0.3f)) voiceChord (t, b.c[0], 0.18f, 1, minLow, maxLow, true);
}

// Una frase breve del Rhodes, quando lasci spazio.
void BandEngine::keysLick (const Bar& b, int startTick, bool blues)
{
    const Chord c = b.split ? b.c[1] : b.c[0];
    int note = nearestNote (c.root + (chance (0.5f) ? thirdOf (c.q) : fifthOf (c.q)), prevTop + 2, 64, 82);
    const int step = blues ? 4 : (chance (0.5f) ? 4 : 6);
    const int dir = chance (0.6f) ? -1 : 1;
    for (int t = startTick; t < 48; t += step)
    {
        addEv (t, KeysI, note, 0.42f + 0.2f * rand01(), step - 1);
        // passo successivo nella scala dell'accordo (o pentatonica blues)
        for (int k = 1; k <= 4; ++k)
        {
            const int cand = note + dir * k;
            const int d = pcMod (cand - c.root);
            bool ok = false;
            if (blues) { for (int i = 0; i < 6; ++i) if (kScaleBlues[i] == d) ok = true; }
            else ok = inScale (cand, c);
            if (ok) { note = cand; break; }
        }
    }
}

// Walking bass: frasi che puntano alla fondamentale dell'accordo successivo.
void BandEngine::walkBar (const Bar& b, const Chord& nx, float I, bool allowSkips)
{
    const Chord c0 = b.c[0], c1 = b.split ? b.c[1] : b.c[0];
    int n[4];
    // battere 1: la fondamentale (ogni tanto la terza)
    int first = c0.root;
    if (chance (0.12f)) first = c0.root + thirdOf (c0.q);
    n[0] = nearestNote (first, prevBass, 28, 46);

    // battere 4: nota di avvicinamento all'accordo dopo (cromatica, di scala o quinta sopra)
    const Chord& tgtC = nx;
    const int target = nearestNote (tgtC.root, n[0] + walkDir * 3, 28, 46);
    auto approach = [&] (int tgt, const Chord& cur)
    {
        const float r = rand01();
        if (r < 0.45f) return tgt + (chance (0.55f) ? -1 : 1);
        if (r < 0.8f)
        {
            for (int k = 2; k >= 1; --k) { const int up = tgt + k, dn = tgt - k; if (inScale (dn, cur)) return dn; if (inScale (up, cur)) return up; }
            return tgt - 2;
        }
        return tgt + 7 <= 48 ? tgt + 7 : tgt - 5;
    };

    if (b.split)
    {
        n[2] = nearestNote (c1.root, n[0], 28, 46);
        n[1] = approach (n[2], c0);
        n[3] = approach (target, c1);
    }
    else
    {
        n[3] = approach (target, c0);
        // battere 2 e 3: cerco la linea più cantabile tra n[0] e n[3]
        float best = 1.0e9f;
        n[1] = n[0] + 2; n[2] = n[0] + 4;
        for (int a = n[0] - 5; a <= n[0] + 5; ++a)
            for (int c = a - 5; c <= a + 5; ++c)
            {
                if (a < 28 || a > 50 || c < 28 || c > 50) continue;
                float cost = 0;
                const int s1 = std::abs (a - n[0]), s2 = std::abs (c - a), s3 = std::abs (n[3] - c);
                for (int st : { s1, s2, s3 }) cost += st == 0 ? 6.0f : st <= 2 ? 0.0f : st <= 4 ? 1.0f : 2.5f;
                cost += isChordTone (a, c0) ? 0.0f : inScale (a, c0) ? 1.0f : 3.0f;
                cost += isChordTone (c, c0) ? 0.0f : inScale (c, c0) ? 1.2f : 3.0f;
                if ((a - n[0]) * walkDir < 0) cost += 0.8f;                       // direzione della frase
                if (c == n[3]) cost += 4.0f;
                cost += 2.0f * rand01();
                if (cost < best) { best = cost; n[1] = a; n[2] = c; }
            }
    }
    for (int i = 0; i < 4; ++i) n[i] = clampBass (n[i]);

    for (int i = 0; i < 4; ++i)
    {
        const float v = (i == 0 ? 0.84f : 0.72f) * (0.85f + 0.15f * I) * (0.92f + 0.16f * rand01());
        addEv (i * 12, BassI, n[i], v, 11);
    }
    // abbellimenti: terzina "rake" sul 4, nota morta leggera
    if (allowSkips && chance (0.1f + 0.15f * I))
        addEv (44, BassI, n[3] + (n[3] < target ? 1 : -1) * (std::abs (target - n[3]) > 1 ? 1 : 0), 0.5f, 3);
    else if (allowSkips && chance (0.12f * I))
        addEv (32, BassI, n[2], 0.22f, 2);

    if (n[3] > 44) walkDir = -1; else if (n[3] < 33) walkDir = 1; else if (chance (0.25f)) walkDir = -walkDir;
    prevBass = n[3];
}

// Fill di batteria dalla posizione startTick alla fine della battuta.
// kind: 0 terzine di rullante, 1 tom in discesa, 2 sedicesimi rullante/tom (funk), 3 "bomba" jazz, 4 colpi all'unisono
void BandEngine::drumFill (int startTick, float I, int kind)
{
    const float v0 = 0.35f + 0.4f * I;
    auto tomAt = [] (float pos) { return pos < 0.25f ? SnareI : pos < 0.5f ? TomHi : pos < 0.75f ? TomMid : TomFloor; };
    auto noteOf = [] (int inst) { return inst == SnareI ? 38 : inst == TomHi ? 48 : inst == TomMid ? 45 : 41; };
    const int len = 48 - startTick;
    switch (kind)
    {
        case 0:
            for (int t = startTick; t < 48; t += 4)
                addEv (t, SnareI, 38, v0 * (0.55f + 0.45f * (float) (t - startTick) / (float) len) * (t % 12 == 0 ? 1.1f : 0.85f));
            break;
        case 1:
            for (int t = startTick; t < 48; t += (I > 0.65f ? 3 : 6))
            {
                const int inst = tomAt ((float) (t - startTick) / (float) len);
                addEv (t, (Inst) inst, noteOf (inst), v0 * (t % 6 == 0 ? 1.0f : 0.8f));
            }
            break;
        case 2:
            for (int t = startTick; t < 48; t += 3)
            {
                const bool tom = chance (0.4f);
                const int inst = tom ? tomAt ((float) (t - startTick) / (float) len) : SnareI;
                addEv (t, (Inst) inst, noteOf (inst), v0 * (t % 6 == 0 ? 1.0f : 0.7f));
            }
            break;
        case 3:
            addEv (std::max (startTick, 32), SnareI, 38, v0 * 0.9f);
            addEv (44, KickI, 36, v0 * 1.1f);
            break;
        default:
            addEv (std::max (startTick, 36), SnareI, 38, v0); addEv (std::max (startTick, 36), KickI, 36, v0);
            addEv (44, SnareI, 38, v0 * 1.1f); addEv (44, KickI, 36, v0 * 1.1f);
            break;
    }
    crashNext = true;
}

void BandEngine::crashIn (float I)
{
    const bool two = chance (0.35f);
    addEv (0, two ? Crash2I : CrashI, two ? 57 : 49, 0.5f + 0.4f * I);
    addEv (0, KickI, 36, 0.75f + 0.2f * I);
    crashNext = false;
}

// Il "carattere" di una sezione: energia prevista e scelte di arrangiamento.
void BandEngine::chooseFeel (Section& s, const Section* src)
{
    static const float plan[8] = { 0.4f, 0.55f, 0.7f, 0.85f, 0.45f, 0.6f, 0.9f, 0.3f };
    s.energy = params.mode == Lead ? std::clamp (plan[s.id % 8] + (rand01() - 0.5f) * 0.14f, 0.0f, 1.0f) : 0.5f;
    const float e = s.energy;
    s.breakdown = activeStyle == Funk && params.mode == Lead && e < 0.35f && chance (0.5f + 0.4f * params.surprise);
    s.brushes = activeStyle == Jazz && e < 0.42f && params.bpm < 170.0f && chance (0.7f);
    s.ride = ! (activeStyle == Jazz && ! s.brushes && e < 0.55f && chance (0.35f));
    s.crossStick = activeStyle != Jazz && e < 0.4f && chance (0.5f);
    s.drumVar = (uint8_t) randInt (3);
    s.hatMode = (uint8_t) (e < 0.4f ? 2 : e < 0.7f ? (chance (0.5f) ? 0 : 1) : 1);

    switch (activeStyle)
    {
        case Jazz:
            s.bassVar = (uint8_t) (e < 0.38f ? 1 : 0);
            s.compA = (uint8_t) randInt (kNumJazzMotifs);
            s.compB = (uint8_t) randInt (kNumJazzMotifs);
            break;
        case Blues:
            s.bassVar = (uint8_t) (e < 0.35f ? 3 : e < 0.6f ? (chance (0.5f) ? 0 : 2) : (chance (0.5f) ? 0 : 1));
            s.compA = (uint8_t) randInt (kNumBluesMotifs);
            s.compB = (uint8_t) randInt (kNumBluesMotifs);
            s.ride = e > 0.62f;
            break;
        default:
        {
            s.compA = (uint8_t) randInt (kNumFunkMotifs);
            s.compB = (uint8_t) randInt (kNumFunkMotifs);
            if (src != nullptr)
            {
                s.kickMaskB = src->kickMaskB; s.ghostMask = src->ghostMask; s.openMask = src->openMask; s.stabMaskB = src->stabMaskB;
                for (int i = 0; i < 16; ++i) { s.riffB[i] = src->riffB[i]; s.riffBGhost[i] = src->riffBGhost[i]; }
                s.compA = src->compA; s.compB = src->compB;
                break;
            }
            // seconda battuta del groove: variazione della prima
            s.kickMaskB = s.kickMask;
            static const int kickVar[] = { 3, 7, 9, 11, 13, 14 };
            s.kickMaskB = (uint16_t) (s.kickMaskB ^ (1u << kickVar[randInt (6)]));
            s.kickMaskB |= 1u;
            for (int i = 0; i < 16; ++i) { s.riffB[i] = s.riff[i]; s.riffBGhost[i] = s.riffGhost[i]; }
            for (int i = 0; i < 16; ++i)
                if ((s.kickMaskB & (1u << i)) && ! (s.kickMask & (1u << i)) && s.riffB[i] == -128) s.riffB[i] = chance (0.5f) ? 12 : 7;
            if (chance (0.6f)) { s.riffB[14] = 10; s.riffB[15] = 11; s.riffBGhost[14] = false; }   // risalita verso l'1
            static const int ghostCand[] = { 1, 3, 6, 7, 9, 11, 13, 15 };
            s.ghostMask = 0;
            const int ng = 2 + randInt (4);
            for (int k = 0; k < ng; ++k) s.ghostMask = (uint16_t) (s.ghostMask | (1u << ghostCand[randInt (8)]));
            static const int openCand[] = { 2, 6, 10, 14, 15, 7 };
            s.openMask = (uint16_t) (1u << openCand[randInt (6)]);
            s.stabMaskB = s.stabMask ^ (uint16_t) (1u << (randInt (8) * 2 + 1));
            break;
        }
    }
}

//==============================================================================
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
    addEv (0, chance (0.5f) ? CrashI : Crash2I, chance (0.5f) ? 49 : 57, 0.7f);
    addEv (0, KickI, 36, 0.9f);
    const int n = nearestNote (b.c[0].root, prevBass, 28, 45);
    addEv (0, BassI, n, 0.85f, 5);
    prevBass = n;
    addChord (0, b.c[0], 0.6f, 5);
    addEv (12, HatFoot, 44, 0.45f);
    addEv (36, HatFoot, 44, 0.45f);
    if (chance (0.5f)) drumFill (36, 0.6f, activeStyle == Funk ? 2 : 0);
    else { addEv (40, SnareI, 38, 0.45f); addEv (44, SnareI, 38, 0.6f); crashNext = true; }
}

//------------------------------------------------------------------------------ JAZZ
void BandEngine::genJazzBar (const Bar& b, float I, bool first, bool last)
{
    const Section& s = sec[cur];
    const bool phraseEnd = (barIdx % 4) == 3;
    const float nextEnergy = nextReady ? sec[1 - cur].energy : s.energy;

    if (genMask & GenDrums)
    {
        if (crashNext || (first && I > 0.5f && chance (0.6f))) crashIn (I);
        const float rv = 0.55f + 0.45f * I;

        if (s.brushes)
        {
            // spazzole: giro sulla pelle sui movimenti forti, colpi su 2 e 4, terzine leggere
            addEv (0, BrushSwirl, 39, 0.5f + 0.2f * I);
            addEv (24, BrushSwirl, 39, 0.45f + 0.2f * I);
            addEv (12, BrushTap, 40, 0.55f * rv + 0.15f);
            addEv (36, BrushTap, 40, 0.55f * rv + 0.15f);
            if (chance (0.6f)) addEv (20, BrushTap, 40, 0.25f);
            if (chance (0.6f)) addEv (44, BrushTap, 40, 0.28f);
            if (I > 0.35f) for (int bt = 0; bt < 4; ++bt) addEv (bt * 12, RideBrush, 59, 0.3f * rv);
        }
        else if (s.ride)
        {
            // ride: lo "spang-a-lang", con varianti
            const int var = (s.drumVar + (barIdx % 4 == 2 ? 1 : 0)) % 3;
            for (int bt = 0; bt < 4; ++bt) addEv (bt * 12, RideI, 51, (bt % 2 ? 0.8f : 0.6f) * rv);
            if (var != 1 || barIdx % 2 == 0) addEv (20, RideI, 51, 0.42f * rv);
            addEv (44, RideI, 51, 0.42f * rv);
            if (var == 1 && chance (0.5f)) addEv (32, RideI, 51, 0.35f * rv);
            if (var == 2 || I > 0.7f) { if (chance (0.5f + 0.3f * I)) addEv (8, RideI, 51, 0.3f); if (chance (0.4f + 0.3f * I)) addEv (32, RideI, 51, 0.3f); }
            if (barIdx % 4 == 0 && I > 0.75f && chance (0.4f)) addEv (0, RideBellI, 53, 0.5f);
        }
        else
        {
            // primo chorus "sul charleston": bacchetta sui piatti chiusi
            for (int bt = 0; bt < 4; ++bt) addEv (bt * 12, HatC, 42, (bt % 2 ? 0.5f : 0.38f) * rv);
            addEv (20, HatC, 42, 0.3f * rv); addEv (44, HatC, 42, 0.3f * rv);
        }
        if (s.ride || s.brushes) { addEv (12, HatFoot, 44, 0.5f); addEv (36, HatFoot, 44, 0.5f); }

        if (! s.brushes)
        {
            if (I > 0.42f) for (int bt = 0; bt < 4; ++bt) addEv (bt * 12, KickI, 36, 0.09f);   // cassa "piuma"
            // comping di rullante e cassa: figure su due battute
            if (barIdx % 2 == 0) jazzFig = chance (0.25f + 0.6f * I) ? randInt (kNumJazzFigs) : kNumJazzFigs - 1;
            const DFig& f = kJazzFigs[jazzFig];
            for (int k = 0; k < f.n; ++k)
            {
                const int t = f.h[k].t - (barIdx % 2) * 48;
                if (t < 0 || t >= 48 || (phraseEnd && t >= 36)) continue;
                const Inst inst = f.h[k].inst ? SnareI : KickI;
                addEv (t, inst, inst == SnareI ? 38 : 36, f.h[k].vel * (0.7f + 0.6f * I));
            }
            for (int bt = 0; bt < 4; ++bt) if (chance (0.08f + 0.15f * I)) addEv (bt * 12 + 8, SnareI, 38, 0.13f);   // note fantasma
            if (s.crossStick && I < 0.4f) addEv (36, SideStick, 37, 0.4f);
        }

        // fine frase: preparo la frase dopo
        const bool bigger = last && nextEnergy > s.energy + 0.1f;
        if ((phraseEnd || last) && chance (0.25f + 0.45f * I + (last ? 0.25f : 0.0f) - 0.3f * playerBusy()))
        {
            if (s.brushes) { addEv (40, BrushTap, 40, 0.4f); addEv (44, BrushTap, 40, 0.5f); }
            else if (bigger) drumFill (24, std::max (I, 0.6f), chance (0.5f) ? 1 : 0);
            else drumFill (I < 0.5f ? 32 : 36, I, I < 0.5f ? 3 : (chance (0.5f) ? 0 : 1));
            if (s.brushes) crashNext = false;
        }
    }

    // basso: two-feel nelle sezioni tranquille, walking nelle altre
    const Chord c0 = b.c[0], c1 = b.split ? b.c[1] : b.c[0];
    const Chord nx = chordAt (1, 0);
    if (s.bassVar == 1 || I < 0.25f)
    {
        const int n0 = nearestNote (c0.root, prevBass, 28, 45);
        addEv (0, BassI, n0, 0.78f, 22);
        int n2;
        if (b.split) n2 = nearestNote (c1.root, n0, 28, 45);
        else if (chance (0.45f)) n2 = nearestNote (c0.root + fifthOf (c0.q), n0, 28, 47);
        else n2 = clampBass (nearestNote (nx.root, n0, 28, 45) + (chance (0.5f) ? 1 : -1));
        addEv (24, BassI, n2, 0.72f, chance (0.3f) ? 10 : 22);
        if (chance (0.25f)) addEv (44, BassI, clampBass (nearestNote (nx.root, n2, 28, 45) + (chance (0.5f) ? 1 : -1)), 0.55f, 3);
        prevBass = n2;
    }
    else walkBar (b, nx, I, true);

    // piano: accompagnamento, e una frase quando lasci spazio
    if (playerPaused() && phraseEnd && chance (0.55f)) keysLick (b, 24, false);
    else compKeys (b, I, Jazz);
}

//------------------------------------------------------------------------------ BLUES
void BandEngine::genBluesBar (const Bar& b, float I, bool first, bool last)
{
    const Section& s = sec[cur];
    const bool phraseEnd = (barIdx % 4) == 3;

    if (genMask & GenDrums)
    {
        if (crashNext || (first && I > 0.4f)) crashIn (I);
        const float hv = 0.36f + 0.25f * I;
        for (int bt = 0; bt < 4; ++bt)
        {
            if (s.ride) { addEv (bt * 12, RideI, 51, 0.6f * (0.7f + 0.4f * I)); addEv (bt * 12 + 8, RideI, 51, 0.38f); }
            else if (s.hatMode == 2 && I < 0.45f) addEv (bt * 12, HatC, 42, hv * (bt % 2 ? 1.1f : 0.9f));
            else { addEv (bt * 12, HatC, 42, hv * (bt % 2 ? 1.1f : 0.95f)); addEv (bt * 12 + 8, HatC, 42, hv * 0.6f); }
        }
        if (! s.ride && I > 0.55f && barIdx % 2 == 1 && chance (0.5f)) addEv (44, HatO, 46, 0.35f);

        const bool fill = (last || (phraseEnd && chance (0.3f + 0.3f * I))) && I > 0.3f;
        const Inst back = s.crossStick ? SideStick : SnareI;
        const int backNote = s.crossStick ? 37 : 38;
        addEv (12, back, backNote, 0.45f + 0.4f * I);
        if (! fill) addEv (36, back, backNote, 0.45f + 0.4f * I);
        addEv (0, KickI, 36, 0.78f);
        addEv (24, KickI, 36, 0.7f);
        if (s.drumVar == 1 || chance (I * 0.45f)) addEv (20, KickI, 36, 0.5f);
        if (s.drumVar == 2 && chance (0.6f)) addEv (44, KickI, 36, 0.45f);
        for (int bt = 0; bt < 4; ++bt) if (chance (0.05f + 0.2f * I)) addEv (bt * 12 + 4, SnareI, 38, 0.11f);   // fantasma in terzina
        if (fill) drumFill (last ? 24 : 36, I, chance (0.5f) ? 0 : 1);
    }

    // basso: walking, boogie, Chicago o due note per battuta, a seconda del giro
    const Chord nx = chordAt (1, 0);
    auto pattern = [&] (const Chord& c, int startBeat, int nBeats)
    {
        const int root = nearestNote (c.root, 36, 31, 42);
        const int th = thirdOf (c.q), fi = fifthOf (c.q), se = seventhOf (c.q) == 11 ? 10 : seventhOf (c.q);
        switch (s.bassVar)
        {
            case 1: // boogie in ottavi shuffle
            {
                const int up[8] = { 0, th, fi, 9, se, 9, fi, th };
                for (int i = 0; i < nBeats * 2; ++i)
                    addEv ((startBeat + i / 2) * 12 + (i % 2 ? 8 : 0), BassI, root + up[(i + startBeat * 2) % 8],
                           i % 2 ? 0.58f : 0.8f, i % 2 ? 3 : 7);
                break;
            }
            case 2: // Chicago: fondamentale ripetuta, quinta, sesta
            {
                const int q[4] = { 0, 0, fi, 9 };
                for (int i = 0; i < nBeats; ++i)
                {
                    addEv ((startBeat + i) * 12, BassI, root + q[(i + startBeat) % 4], 0.8f, 7);
                    if (chance (0.35f * I)) addEv ((startBeat + i) * 12 + 8, BassI, root + q[(i + startBeat) % 4], 0.45f, 3);
                }
                break;
            }
            case 3: // due note: fondamentale e quinta
                addEv (startBeat * 12, BassI, root, 0.8f, nBeats * 12 - 2);
                if (nBeats == 4) addEv (24, BassI, root + (chance (0.5f) ? fi : fi - 12), 0.7f, 20);
                break;
            default: break;
        }
    };
    if (s.bassVar == 0) walkBar (b, nx, I, true);
    else if (b.split) { pattern (b.c[0], 0, 2); pattern (b.c[1], 2, 2); }
    else pattern (b.c[0], 0, 4);

    if (playerPaused() && phraseEnd && chance (0.6f)) keysLick (b, 24, true);
    else compKeys (b, I, Blues);
}

//------------------------------------------------------------------------------ FUNK
void BandEngine::genFunkBar (const Bar& b, float I, bool first, bool last)
{
    const Section& s = sec[cur];
    const Chord c0 = b.c[0], c1 = b.split ? b.c[1] : b.c[0];
    const bool second = (barIdx % 2) == 1;
    const bool phraseEnd = (barIdx % 4) == 3;
    const uint16_t kick = second ? s.kickMaskB : s.kickMask;

    if (genMask & GenDrums)
    {
        if (crashNext || (first && I > 0.45f && ! s.breakdown)) crashIn (I);
        const bool fill = ! s.breakdown && (last || (phraseEnd && chance (0.3f + 0.4f * I - 0.3f * playerBusy())));
        const int fillStart = last && I > 0.55f ? 24 : 36;

        // charleston: ottavi, sedicesimi o semiminime; aperture fisse per sezione
        for (int i = 0; i < 16; ++i)
        {
            if (fill && i * 3 >= fillStart) break;
            if (s.breakdown && (i % 4)) continue;
            if (s.hatMode == 0 && (i % 2)) continue;
            if (s.hatMode == 2 && (i % 4) && ! (s.openMask & (1u << i))) continue;
            const bool open = (s.openMask & (1u << i)) && (second || chance (0.4f));
            const float v = (i % 4 == 0) ? 0.5f : (i % 2 == 0 ? 0.36f : 0.24f);
            addEv (i * 3, open ? HatO : HatC, open ? 46 : 42, v * (0.9f + 0.2f * I));
        }
        if (! s.breakdown)
        {
            const Inst back = s.crossStick ? SideStick : SnareI;
            addEv (12, back, s.crossStick ? 37 : 38, 0.72f + 0.25f * I);
            if (! (fill && fillStart <= 36)) addEv (36, back, s.crossStick ? 37 : 38, 0.72f + 0.25f * I);
            for (int i = 0; i < 16; ++i)
                if ((s.ghostMask & (1u << i)) && ! (fill && i * 3 >= fillStart) && chance (0.5f + 0.4f * I)) addEv (i * 3, SnareI, 38, 0.12f);
        }
        for (int i = 0; i < 16; ++i) if (kick & (1u << i)) { if (! (fill && i * 3 >= fillStart && i % 4)) addEv (i * 3, KickI, 36, 0.85f); }
        if (fill) drumFill (fillStart, I, 2);
    }

    // basso: riff a due battute; a fine frase una piccola risalita o le ottave
    const int8_t* riff = second ? s.riffB : s.riff;
    const bool* ghost = second ? s.riffBGhost : s.riffGhost;
    const bool bassFill = phraseEnd && chance (0.4f + 0.3f * I);
    for (int i = 0; i < 16; ++i)
    {
        if (riff[i] == -128) continue;
        if (bassFill && i >= 13) break;
        const bool onKick = (kick & (1u << i)) != 0;
        if ((I < 0.25f || s.breakdown) && ! onKick) continue;
        const Chord& c = i >= 8 ? c1 : c0;
        const int root = nearestNote (c.root, 33, 28, 40);
        const bool g = ghost[i];
        addEv (i * 3, BassI, root + riff[i], g ? 0.35f : 0.8f, i == 0 ? 5 : (g ? 1 : 2));
    }
    if (bassFill)
    {
        const Chord nx = chordAt (1, 0);
        const int tgt = nearestNote (nx.root, 36, 30, 42);
        if (chance (0.5f)) { addEv (39, BassI, tgt - 3, 0.7f, 2); addEv (42, BassI, tgt - 2, 0.72f, 2); addEv (45, BassI, tgt - 1, 0.78f, 2); }
        else { const int r = nearestNote (c1.root, 33, 28, 40); addEv (39, BassI, r + 12, 0.75f, 1); addEv (42, BassI, r, 0.4f, 1); addEv (45, BassI, r + 12, 0.8f, 1); }
    }

    // tastiere: stab del groove o, nelle sezioni vuote, un accordo lungo ogni due battute
    if (s.breakdown)
    {
        if (! second) voiceChord (0, c0, 0.32f + 0.2f * I, 80, 55, 66, false);
        return;
    }
    if (chance (0.5f))
    {
        const uint16_t stabs = second ? s.stabMaskB : s.stabMask;
        int count = 0;
        for (int i = 0; i < 16; ++i)
        {
            if (! (stabs & (1u << i))) continue;
            if ((I < 0.3f && count >= 2) || chance (0.1f + 0.25f * playerBusy())) continue;
            voiceChord (i * 3, i >= 8 ? c1 : c0, 0.4f + 0.3f * I, 2, 58, 69, false);
            ++count;
        }
    }
    else compKeys (b, I, Funk);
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
                case KickI: case SnareI: case SideStick: maxMs = 2.0f; velVar = 0.06f; break;
                case TomHi: case TomMid: case TomFloor: maxMs = 3.0f; velVar = 0.08f; break;
                case BrushTap: case BrushSwirl: case RideBrush: case RideBellI: maxMs = 6.0f; velVar = 0.12f; break;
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
            if (e.inst == BrushTap || e.inst == BrushSwirl || e.inst == RideBrush) gain *= 2.5f;   // le spazzole sono registrate piano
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
                case CrashI: case Crash2I: crash.trigger (v); break;
                case TomHi: case TomMid: case TomFloor: kick.trigger (v * 0.7f); break;
                case RideBellI: ride.trigger (v); break;
                case RideBrush: ride.trigger (v * 0.5f); break;
                case SideStick: snare.trigger (v * 0.5f); break;
                case BrushTap:  snare.trigger (v * 0.4f); break;
                case BrushSwirl: hat.trigger (v * 0.3f, Hat::Open); break;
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
