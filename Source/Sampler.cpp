#include "Sampler.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

namespace band {

namespace {

std::string trim (const std::string& s)
{
    size_t a = s.find_first_not_of (" \t\r\n"), b = s.find_last_not_of (" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr (a, b - a + 1);
}

int noteValue (const std::string& sIn)
{
    std::string s = trim (sIn);
    if (s.empty()) return 0;
    if (std::isdigit ((unsigned char) s[0]) || s[0] == '-') return std::atoi (s.c_str());
    static const int base[7] = { 9, 11, 0, 2, 4, 5, 7 };   // a b c d e f g
    const char c = (char) std::tolower ((unsigned char) s[0]);
    if (c < 'a' || c > 'g') return 0;
    int n = base[c - 'a'];
    size_t i = 1;
    if (i < s.size() && s[i] == '#') { ++n; ++i; }
    else if (i < s.size() && (s[i] == 'b' || s[i] == 'B') && i + 1 < s.size()) { --n; ++i; }
    const int oct = std::atoi (s.c_str() + i);
    return n + 12 * (oct + 1);
}

std::string joinPath (const std::string& a, const std::string& b)
{
    if (b.size() > 1 && (b[0] == '/' || b[1] == ':')) return b;
    if (a.empty()) return b;
    const char last = a.back();
    return (last == '/' || last == '\\') ? a + b : a + "/" + b;
}

std::string dirOf (const std::string& p)
{
    const size_t i = p.find_last_of ("/\\");
    return i == std::string::npos ? std::string() : p.substr (0, i);
}

using Opcodes = std::map<std::string, std::string>;

void applyOpcode (Region& r, const std::string& k, const std::string& v)
{
    auto f = [&v] { return (float) std::atof (v.c_str()); };
    if      (k == "key")             { r.lokey = r.hikey = r.keycenter = noteValue (v); }
    else if (k == "lokey")           r.lokey = noteValue (v);
    else if (k == "hikey")           r.hikey = noteValue (v);
    else if (k == "pitch_keycenter") r.keycenter = noteValue (v);
    else if (k == "lovel")           r.lovel = std::atoi (v.c_str());
    else if (k == "hivel")           r.hivel = std::atoi (v.c_str());
    else if (k == "lorand")          r.lorand = f();
    else if (k == "hirand")          r.hirand = f();
    else if (k == "group")           r.group = std::atoi (v.c_str());
    else if (k == "off_by")          r.offBy = std::atoi (v.c_str());
    else if (k == "amp_veltrack")    r.ampVeltrack = f() / 100.0f;
    else if (k == "volume")          r.volumeDb = f();
    else if (k == "tune")            r.tuneCents = f();
    else if (k == "transpose")       r.tuneCents += 100.0f * f();
    else if (k == "pan")             r.pan = std::clamp (f() / 100.0f, -1.0f, 1.0f);
    else if (k == "ampeg_attack")    r.attack = std::max (0.0005f, f());
    else if (k == "ampeg_hold")      r.hold = f();
    else if (k == "ampeg_decay")     r.decay = f();
    else if (k == "ampeg_sustain")   r.sustain = std::clamp (f() / 100.0f, 0.0f, 1.0f);
    else if (k == "ampeg_release")   r.release = std::max (0.005f, f());
    else if (k == "loop_start")      r.loopStart = (int64_t) std::atoll (v.c_str());
    else if (k == "loop_end")        r.loopEnd = (int64_t) std::atoll (v.c_str());
    else if (k == "loop_mode")
    {
        if (v == "one_shot") r.loop = Region::OneShot;
        else if (v == "loop_continuous" || v == "loop_sustain") r.loop = Region::LoopContinuous;
        else r.loop = Region::NoLoop;
    }
}

} // namespace

std::unique_ptr<SfzInstrument> SfzInstrument::load (const std::string& path, const SampleLoader& loader)
{
    std::ifstream in (path, std::ios::binary);
    if (! in)
    {
        auto e = std::make_unique<SfzInstrument>();
        e->error = "file non trovato: " + path;
        return e;
    }
    std::stringstream ss; ss << in.rdbuf();
    return parse (ss.str(), dirOf (path), loader);
}

std::unique_ptr<SfzInstrument> SfzInstrument::parse (const std::string& textIn, const std::string& baseDir,
                                                     const SampleLoader& loader)
{
    auto inst = std::make_unique<SfzInstrument>();

    // 1) togli i commenti, applica i #define
    std::string text;
    std::map<std::string, std::string> defs;
    {
        std::istringstream ls (textIn);
        std::string line;
        while (std::getline (ls, line))
        {
            const size_t c = line.find ("//");
            if (c != std::string::npos) line = line.substr (0, c);
            std::string t = trim (line);
            if (t.rfind ("#define", 0) == 0)
            {
                std::istringstream ds (t.substr (7));
                std::string name, value; ds >> name >> value;
                if (! name.empty()) defs[name] = value;
                continue;
            }
            if (t.rfind ("#include", 0) == 0) continue;   // non usato dal pacchetto AutoBand
            text += line + "\n";
        }
        for (const auto& d : defs)
        {
            size_t p = 0;
            while ((p = text.find (d.first, p)) != std::string::npos) { text.replace (p, d.first.size(), d.second); p += d.second.size(); }
        }
    }

    // 2) scorri header e opcode. I valori finiscono al prossimo "nome=" o "<".
    Opcodes control, global, master, group, cur;
    std::string level;
    std::vector<Opcodes> regionOps;
    auto flush = [&] { if (level == "region") regionOps.push_back (cur); };

    size_t i = 0;
    const size_t n = text.size();
    while (i < n)
    {
        if (std::isspace ((unsigned char) text[i])) { ++i; continue; }
        if (text[i] == '<')
        {
            const size_t e = text.find ('>', i);
            if (e == std::string::npos) break;
            flush();
            level = text.substr (i + 1, e - i - 1);
            if (level == "global")      { global.clear(); master.clear(); group.clear(); }
            else if (level == "master") { master.clear(); group.clear(); }
            else if (level == "group")  { group.clear(); }
            if (level == "region")
            {
                cur = control;
                for (auto* o : { &global, &master, &group }) for (auto& kv : *o) cur[kv.first] = kv.second;
            }
            i = e + 1;
            continue;
        }
        // opcode
        const size_t eq = text.find ('=', i);
        if (eq == std::string::npos) break;
        std::string key = trim (text.substr (i, eq - i));
        size_t vEnd = eq + 1;
        // il valore arriva fino all'inizio del prossimo opcode o header
        size_t scan = eq + 1;
        size_t valEnd = n;
        while (scan < n)
        {
            if (text[scan] == '<' || text[scan] == '\n') { valEnd = scan; break; }
            if (std::isspace ((unsigned char) text[scan]))
            {
                size_t w = scan; while (w < n && (text[w] == ' ' || text[w] == '\t')) ++w;
                size_t k = w; while (k < n && (std::isalnum ((unsigned char) text[k]) || text[k] == '_')) ++k;
                if (k < n && text[k] == '=' && k > w) { valEnd = scan; break; }
            }
            ++scan;
        }
        vEnd = valEnd;
        const std::string value = trim (text.substr (eq + 1, vEnd - eq - 1));
        Opcodes* target = level == "control" ? &control : level == "global" ? &global
                        : level == "master" ? &master : level == "group" ? &group : &cur;
        (*target)[key] = value;
        i = vEnd;
    }
    flush();

    // 3) costruisci le regioni e carica i campioni (condivisi se ripetuti)
    std::map<std::string, std::shared_ptr<SampleData>> cache;
    for (const auto& ops : regionOps)
    {
        auto it = ops.find ("sample");
        if (it == ops.end()) continue;
        Region r;
        for (const auto& kv : ops) applyOpcode (r, kv.first, kv.second);
        std::string rel = it->second;
        std::replace (rel.begin(), rel.end(), '\\', '/');
        auto dp = ops.find ("default_path");
        if (dp != ops.end()) { std::string d = dp->second; std::replace (d.begin(), d.end(), '\\', '/'); rel = joinPath (d, rel); }
        const std::string full = joinPath (baseDir, rel);
        auto c = cache.find (full);
        if (c == cache.end())
        {
            auto s = loader ? loader (full) : nullptr;
            c = cache.emplace (full, s).first;
            if (! s && inst->error.empty()) inst->error = "campione non leggibile: " + full;
        }
        r.sample = c->second;
        if (! r.sample || r.sample->frames <= 0) continue;
        if (r.loop == Region::LoopContinuous && r.loopEnd <= 0 && r.sample->loopEnd > 0)
        {
            r.loopStart = r.sample->loopStart; r.loopEnd = r.sample->loopEnd;
        }
        if (r.loop == Region::LoopContinuous && (r.loopEnd <= r.loopStart || r.loopEnd <= 0)) r.loop = Region::NoLoop;
        r.loopEnd = std::min<int64_t> (r.loopEnd, r.sample->frames - 1);
        inst->regions.push_back (std::move (r));
    }
    return inst;
}

//==============================================================================
void Sampler::prepare (double sampleRate, uint32_t seed)
{
    sr = sampleRate;
    rng.seed (seed);
    fastCoef = (float) std::exp (-1.0 / (0.008 * sr));
    for (auto& v : voices) v = Voice();
}

Sampler::Voice* Sampler::allocVoice()
{
    Voice* best = nullptr;
    float bestScore = 1.0e9f;
    for (auto& v : voices)
    {
        if (! v.active) return &v;
        const float score = v.env * (v.stage >= 4 ? 0.3f : 1.0f);
        if (score < bestScore) { bestScore = score; best = &v; }
    }
    return best;
}

void Sampler::startVoice (Voice& v, const Region& r, int note, float vel, int offset, float gain, uint32_t stamp)
{
    v = Voice();
    v.r = &r;
    v.active = true;
    v.stamp = stamp;
    v.delay = std::max (0, offset);
    const double semis = (note - r.keycenter) + r.tuneCents / 100.0;
    v.inc = std::pow (2.0, semis / 12.0) * r.sample->sampleRate / sr;
    const float vt = r.ampVeltrack;
    const float velGain = (1.0f - vt) + vt * vel * vel;
    const float g = gain * velGain * std::pow (10.0f, r.volumeDb / 20.0f);
    const float pan = std::clamp (r.pan, -1.0f, 1.0f);
    v.gl = g * std::sqrt (0.5f * (1.0f - pan)) * 1.41421356f;
    v.gr = g * std::sqrt (0.5f * (1.0f + pan)) * 1.41421356f;
}

uint32_t Sampler::noteOn (int note, float vel01, int offset, float gain)
{
    SfzInstrument* inst = current;
    if (inst == nullptr) return 0;
    const int vel = std::clamp ((int) std::lround (vel01 * 127.0f), 1, 127);
    const float rnd = std::uniform_real_distribution<float> (0.0f, 0.99999f) (rng);
    const uint32_t stamp = ++stampCounter;
    for (const auto& r : inst->regions)
    {
        if (note < r.lokey || note > r.hikey || vel < r.lovel || vel > r.hivel) continue;
        if (rnd < r.lorand || rnd >= r.hirand) continue;
        if (r.group != 0)   // choke: chi ha off_by == questo gruppo si zittisce
            for (auto& v : voices)
                if (v.active && v.r->offBy == r.group && v.delay <= offset) { v.stage = 5; }
        if (Voice* v = allocVoice()) startVoice (*v, r, note, std::clamp (vel01, 0.0f, 1.0f), offset, gain, stamp);
    }
    return stamp;
}

void Sampler::noteOff (uint32_t stamp, int offset)
{
    if (stamp == 0) return;
    for (auto& v : voices)
        if (v.active && v.stamp == stamp && v.r->loop != Region::OneShot)
            v.releaseAt = std::max (0, offset);
}

void Sampler::allNotesOff()
{
    for (auto& v : voices) if (v.active) v.stage = 5;
}

void Sampler::process (float* L, float* R, int n)
{
    if (SfzInstrument* p = pending.exchange (nullptr))
    {
        current = p;
        for (auto& v : voices) v.active = false;   // le voci puntavano allo strumento vecchio
    }
    if (current == nullptr) return;

    const float dt = 1.0f / (float) sr;
    for (auto& v : voices)
    {
        if (! v.active) continue;
        const Region& r = *v.r;
        const SampleData& s = *r.sample;
        const float* d = s.data.data();
        const int ch = s.channels;
        int start = 0;
        if (v.delay >= n) { v.delay -= n; if (v.releaseAt >= 0) v.releaseAt = std::max (0, v.releaseAt - n); continue; }
        start = v.delay; v.delay = 0;

        const bool looping = r.loop == Region::LoopContinuous && r.loopEnd > r.loopStart;
        const double loopLen = looping ? (double) (r.loopEnd - r.loopStart) : 0.0;
        const float relCoef = std::exp (-dt / (r.release * 0.25f));
        const float decCoef = r.decay > 0 ? std::exp (-dt / (r.decay * 0.25f)) : 0.0f;

        for (int i = start; i < n; ++i)
        {
            if (v.releaseAt >= 0 && i >= v.releaseAt) { if (v.stage < 4) v.stage = 4; v.releaseAt = -1; }

            // inviluppo
            switch (v.stage)
            {
                case 0: v.env += dt / r.attack; if (v.env >= 1.0f) { v.env = 1.0f; v.stage = 1; v.stageTime = 0; } break;
                case 1: v.stageTime += dt; if (v.stageTime >= r.hold) v.stage = (r.decay > 0 ? 2 : 3); break;
                case 2: v.env = r.sustain + (v.env - r.sustain) * decCoef; break;
                case 3: break;
                case 4: v.env *= relCoef; break;
                default: v.env *= fastCoef; break;
            }
            if (v.stage >= 4 && v.env < 1.0e-4f) { v.active = false; break; }

            // lettura con interpolazione cubica (Hermite)
            const int64_t ip = (int64_t) v.pos;
            if (! looping && ip >= s.frames - 1) { v.active = false; break; }
            const float fr = (float) (v.pos - (double) ip);
            auto at = [&] (int64_t k, int c) -> float
            {
                if (looping && k > r.loopEnd) k = r.loopStart + (k - r.loopStart) % (r.loopEnd - r.loopStart + 1);
                if (k < 0) k = 0;
                if (k >= s.frames) k = s.frames - 1;
                return d[k * ch + c];
            };
            float out[2] = { 0.0f, 0.0f };
            for (int c = 0; c < std::min (ch, 2); ++c)
            {
                const float y0 = at (ip - 1, c), y1 = at (ip, c), y2 = at (ip + 1, c), y3 = at (ip + 2, c);
                const float c1 = 0.5f * (y2 - y0);
                const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
                const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                out[c] = ((c3 * fr + c2) * fr + c1) * fr + y1;
            }
            if (ch == 1) out[1] = out[0];
            L[i] += out[0] * v.gl * v.env;
            if (R != nullptr) R[i] += out[1] * v.gr * v.env;

            v.pos += v.inc;
            if (looping && v.pos > (double) r.loopEnd) v.pos -= loopLen;
        }
        if (v.active && v.releaseAt >= 0) v.releaseAt = std::max (0, v.releaseAt - n);
    }
}

} // namespace band
