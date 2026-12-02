#!/usr/bin/env python3
"""
Costruisce il pacchetto suoni di AutoBand partendo da librerie gratuite (CC0 / CC-BY):

  - Batteria:      DrumGizmo DRSKit (CC-BY-4.0) - i 13 microfoni vengono mixati in stereo
  - Basso:         Karoryfer Growlybass (CC0) - Squier Jazz Bass
  - Contrabbasso:  D. Smolken Rubner double bass, pizzicato (CC0)
  - Rhodes:        J. Learman jRhodes3c (uso libero)

Uso:
  python3 build_soundpack.py --src <cartella con i repo clonati> --out <cartella pacchetto>

Cartelle attese in --src: drskit/, growlybass/, upright/, rhodes/ (i repo di github.com/sfzinstruments).
Scrive file FLAC e un .sfz semplice per strumento, con note alla loro altezza reale (MIDI, C4 = 60).
"""
import argparse, glob, os, re, shutil, struct, subprocess, sys
import numpy as np

SR = 44100

# ---------------------------------------------------------------- audio I/O
try:
    import soundfile as sf
except Exception:
    sf = None

def read_audio(path):
    """Restituisce (array float32 [n, ch], samplerate)."""
    if sf is not None:
        x, sr = sf.read(path, dtype="float32", always_2d=True)
        return x, sr
    info = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "stream=sample_rate,channels",
                           "-of", "csv=p=0", path], capture_output=True, text=True, check=True).stdout.split(",")
    sr, ch = int(info[0]), int(info[1])
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-f", "f32le", "-acodec", "pcm_f32le", "-"],
                         capture_output=True, check=True).stdout
    return np.frombuffer(raw, np.float32).reshape(-1, ch).copy(), sr

def write_flac(path, x, sr=SR):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    x = np.clip(x, -1.0, 1.0).astype(np.float32)
    if sf is not None:
        sf.write(path, x, sr, subtype="PCM_16", format="FLAC")
        return
    p = subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "f32le", "-ar", str(sr), "-ac", str(x.shape[1]),
                        "-i", "-", "-sample_fmt", "s16", "-compression_level", "8", path],
                       input=x.tobytes(), check=True)

def resample_if_needed(x, sr):
    if sr == SR:
        return x
    from scipy.signal import resample_poly
    g = np.gcd(SR, sr)
    return resample_poly(x, SR // g, sr // g, axis=0).astype(np.float32)

# ---------------------------------------------------------------- helpers
NOTE = {"c": 0, "d": 2, "e": 4, "f": 5, "g": 7, "a": 9, "b": 11}

def note_to_midi(s):
    s = s.strip().lower()
    if re.fullmatch(r"-?\d+", s):
        return int(s)
    m = re.fullmatch(r"([a-g])(#|b)?(-?\d+)", s)
    if not m:
        raise ValueError(s)
    n = NOTE[m.group(1)] + (1 if m.group(2) == "#" else -1 if m.group(2) == "b" else 0)
    return n + 12 * (int(m.group(3)) + 1)

def trim(x, max_sec, floor_db=-60.0, fade_ms=40.0):
    """Taglia la coda sotto floor_db rispetto al picco (o a max_sec) e fa una dissolvenza."""
    peak = float(np.max(np.abs(x))) + 1e-12
    env = np.max(np.abs(x), axis=1)
    above = np.nonzero(env > peak * 10 ** (floor_db / 20.0))[0]
    end = int(above[-1]) + 1 if len(above) else len(x)
    end = min(end, int(max_sec * SR), len(x))
    x = x[:end].copy()
    nf = min(len(x), int(fade_ms * SR / 1000))
    if nf > 0:
        x[-nf:] *= np.linspace(1.0, 0.0, nf, dtype=np.float32)[:, None]
    return x

def pitch_midi(x):
    """Altezza approssimata (autocorrelazione) del primo secondo, per verificare le mappature."""
    y = x[int(0.1 * SR):int(0.9 * SR), 0].astype(np.float64)
    y = y - y.mean()
    n = len(y)
    c = np.fft.irfft(np.abs(np.fft.rfft(y, 2 * n)) ** 2)[:n]
    lo, hi = int(SR / 500), int(SR / 25)
    lag = lo + int(np.argmax(c[lo:hi]))
    return 69 + 12 * np.log2((SR / lag) / 440.0)

def sfz_line(**op):
    return "<region> " + " ".join(f"{k}={v}" for k, v in op.items())

# ---------------------------------------------------------------- drums (DRSKit)
MICS = {  # mic: (gain, pan -1..1) - prospettiva del pubblico
    "Kdrum_front": (0.7, 0.0), "Kdrum_back": (0.55, 0.0),
    "Snare_top": (0.75, 0.0), "Snare_bottom": (0.3, 0.0),
    "Tom1": (0.35, -0.15), "Tom2": (0.35, 0.25), "Tom3": (0.35, 0.4),
    "Hihat": (0.45, 0.45), "Ride": (0.45, -0.45),
    "OHL": (0.9, -1.0), "OHR": (0.9, 1.0),
    "AmbL": (0.5, -1.0), "AmbR": (0.5, 1.0),
}

DRUMS = [  # (cartella DRSKit, nota GM, durata massima s, gruppo, off_by)
    ("Kdrum_without_contact", 36, 1.4, 0, 0),
    ("Snare_rim",             37, 0.8, 0, 0),
    ("Snare",                 38, 1.4, 0, 0),
    ("Hihat_closed",          42, 0.6, 1, 0),
    ("Hihat_foot",            44, 0.6, 1, 0),
    ("Hihat_open",            46, 2.0, 2, 1),
    ("Crash_right_tip",       49, 4.0, 0, 0),
    ("Ride_tip",              51, 3.0, 0, 0),
    ("Ride_tip_bell",         53, 3.0, 0, 0),
    ("Tom1",                  48, 1.6, 0, 0),
    ("Tom2",                  45, 1.8, 0, 0),
    ("Tom3",                  41, 2.2, 0, 0),
    ("Crash_left_tip",        57, 4.0, 0, 0),
    ("Snare_whisker",         40, 1.0, 0, 0),   # spazzola: colpo
    ("Snare_circle_whisker",  39, 1.6, 0, 0),   # spazzola: giro sulla pelle
    ("Ride_whisker",          59, 2.5, 0, 0),   # spazzola sul ride
]

def read_drs_macros(data_dir):
    macros = {}
    for f in ("macro.txt", "keymap.txt"):
        for line in open(os.path.join(data_dir, f), encoding="utf-8", errors="ignore"):
            for m in re.finditer(r"#define\s+(\$\w+)\s+(\S+)", line):
                macros[m.group(1)] = m.group(2)
    return macros

def build_drums(src, out):
    root = os.path.join(src, "drskit", "DrumGizmo", "DRSKit")
    data = os.path.join(root, "Data")
    macros = read_drs_macros(data)
    hits = []   # (instr, note, label, lovel, hivel, mixed audio, group, off_by)
    for instr, note, maxs, grp, off in DRUMS:
        txt = open(os.path.join(data, "region", instr + ".txt"), encoding="utf-8").read()
        for line in txt.splitlines():
            if not line.startswith("<region>"):
                continue
            op = dict(re.findall(r"(\w+)=(\S+)", line))
            res = lambda v: macros.get(v, v)
            label = op["region_label"]
            lovel, hivel = int(res(op.get("lovel", "1"))), int(res(op.get("hivel", "127")))
            mix = None
            for mic, (g, pan) in MICS.items():
                path = os.path.join(root, "Samples", instr, f"{label}-{instr}-{mic}.flac")
                if not os.path.exists(path):
                    continue
                x, sr = read_audio(path)
                x = resample_if_needed(x[:, :1], sr)[:, 0]
                l, r = g * np.sqrt(0.5 * (1 - pan)), g * np.sqrt(0.5 * (1 + pan))
                st = np.stack([x * l, x * r], axis=1)
                if mix is None:
                    mix = st
                else:
                    n = max(len(mix), len(st))
                    mix = np.pad(mix, ((0, n - len(mix)), (0, 0))) + np.pad(st, ((0, n - len(st)), (0, 0)))
            if mix is None:
                print("  manca", instr, label, file=sys.stderr)
                continue
            hits.append([instr, note, label, lovel, hivel, trim(mix, maxs, -55.0, 30.0), grp, off])
        print(f"  {instr}: {sum(1 for h in hits if h[0] == instr)} colpi")

    # Bilanciamento: ogni pezzo ha un picco obiettivo per lo strato più forte; gli strati più deboli
    # restano più piano ma con una dinamica compressa (da -12 dB a 0), così anche i colpi leggeri si sentono.
    TOP_DB = {36: -4.0, 37: -10.0, 38: -5.0, 42: -13.0, 44: -16.0, 46: -11.0, 49: -9.0, 51: -12.0, 53: -11.0,
              48: -7.0, 45: -7.0, 41: -6.5, 57: -9.5, 40: -15.0, 39: -19.0, 59: -17.0}
    from collections import defaultdict
    by_note = defaultdict(lambda: defaultdict(list))
    for h in hits:
        by_note[h[1]][h[3]].append(h)
    for note, layers_ in by_note.items():
        keys = sorted(layers_)
        L = len(keys)
        for i, lv in enumerate(keys):
            hs = layers_[lv]
            mean_peak = float(np.mean([np.max(np.abs(h[5])) for h in hs])) + 1e-9
            t = i / (L - 1) if L > 1 else 1.0
            want = 10 ** (TOP_DB.get(note, -10.0) / 20.0) * (0.25 + 0.75 * t)
            for h in hs:
                h[5] = h[5] * (want / mean_peak)
    gain = 1.0
    lines = ["// AutoBand - DRSKit (DrumGizmo, CC-BY-4.0) mixato in stereo", "<control> default_path=drums/", "<global> loop_mode=one_shot amp_veltrack=30 ampeg_release=0.05"]
    # round robin: varianti nella stessa fascia di velocity -> lorand/hirand
    layers = defaultdict(list)
    for h in hits:
        layers[(h[1], h[3], h[4])].append(h)
    for (note, lovel, hivel), hs in sorted(layers.items()):
        k = len(hs)
        for i, h in enumerate(hs):
            name = f"{h[0]}_{h[2]}.flac"
            write_flac(os.path.join(out, "drums", name), h[5] * gain)
            op = dict(sample=name, key=note, lovel=lovel, hivel=hivel)
            if k > 1:
                op["lorand"] = f"{i / k:.4f}"
                op["hirand"] = f"{(i + 1) / k:.4f}"
            if h[6]:
                op["group"] = h[6]
            if h[7]:
                op["off_by"] = h[7]
            lines.append(sfz_line(**op))
    open(os.path.join(out, "drums.sfz"), "w").write("\n".join(lines) + "\n")

# ---------------------------------------------------------------- SFZ semplice (bassi, rhodes)
def parse_flat_sfz(path):
    """Legge un SFZ senza #include/#define con <group>/<region>; restituisce le regioni con eredità applicata."""
    text = open(path, encoding="utf-8", errors="ignore").read()
    text = re.sub(r"//[^\n]*", "", text)
    regions, group, cur, level = [], {}, None, None
    for tok in re.finditer(r"<(\w+)>|(\w+)=(\S+)", text):
        if tok.group(1):
            if cur is not None and level == "region":
                regions.append(cur)
            level = tok.group(1)
            if level in ("group", "global", "master"):
                group = {}
                cur = group
            else:
                cur = dict(group)
        else:
            if cur is not None:
                cur[tok.group(2)] = tok.group(3)
    if cur is not None and level == "region":
        regions.append(cur)
    return regions

def build_melodic(name, sfz_path, out, keep, max_sec, transpose_check, extra=None):
    """Copia le regioni scelte da 'keep(region)' come FLAC accorciati e scrive <name>.sfz."""
    base = os.path.dirname(sfz_path)
    regs = [r for r in parse_flat_sfz(sfz_path) if keep(r)]
    lines = [f"// AutoBand - {name}", f"<control> default_path={name}/",
             "<global> " + " ".join(f"{k}={v}" for k, v in (extra or {}).items())]
    peak_all, data = 0.0, []
    for r in regs:
        sp = os.path.join(base, r["sample"].replace("\\", "/"))
        x, sr = read_audio(sp)
        x = resample_if_needed(x, sr)
        data.append((r, x))
        peak_all = max(peak_all, float(np.max(np.abs(x))))
    gain = 0.89 / peak_all
    shift = None
    built = []
    for r, x in data:
        lo, hi = note_to_midi(r.get("lokey", r.get("key"))), note_to_midi(r.get("hikey", r.get("key")))
        kc = note_to_midi(r.get("pitch_keycenter", r.get("key", r.get("lokey"))))
        if shift is None:
            shift = transpose_check(r, x, kc)
            print(f"  {name}: spostamento di ottava rilevato = {shift} semitoni")
        sname = os.path.basename(r["sample"].replace("\\", "/")).rsplit(".", 1)[0] + ".flac"
        loop = {}
        if r.get("loop_mode", "").startswith("loop") and "loop_start" not in r:
            lp = read_flac_loop(sp_for(base, r))
            if lp:
                loop = dict(loop_mode="loop_continuous", loop_start=lp[0], loop_end=lp[1])
        y = x if loop else trim(x, max_sec, -60.0, 60.0)
        write_flac(os.path.join(out, name, sname), y * gain)
        op = dict(sample=sname, lokey=lo + shift, hikey=hi + shift, pitch_keycenter=kc + shift)
        for k in ("lovel", "hivel", "lorand", "hirand", "seq_length", "seq_position", "group", "off_by",
                  "ampeg_release", "ampeg_hold", "ampeg_decay", "ampeg_sustain", "tune", "volume"):
            if k in r:
                op[k] = r[k]
        op.update(loop)
        built.append(op)
    # round robin rifatto da zero: le varianti tenute si dividono lo spazio casuale in parti uguali
    from collections import defaultdict
    zones = defaultdict(list)
    for op in built:
        for k in ("lorand", "hirand", "seq_length", "seq_position"):
            op.pop(k, None)
        zones[(op["lokey"], op["hikey"], op.get("lovel"), op.get("hivel"))].append(op)
    for ops in zones.values():
        n = len(ops)
        for i, op in enumerate(ops):
            if n > 1:
                op["lorand"], op["hirand"] = f"{i / n:.4f}", f"{(i + 1) / n:.4f}"
            lines.append(sfz_line(**op))
    open(os.path.join(out, name + ".sfz"), "w").write("\n".join(lines) + "\n")
    print(f"  {name}: {len(regs)} regioni")

def sp_for(base, r):
    return os.path.join(base, r["sample"].replace("\\", "/"))

def read_flac_loop(path):
    """Punti di loop dal chunk RIFF 'smpl' che alcuni FLAC conservano nei blocchi APPLICATION 'riff'."""
    if not path.lower().endswith(".flac"):
        return None
    d = open(path, "rb").read(1 << 16)
    if d[:4] != b"fLaC":
        return None
    p = 4
    while p + 4 <= len(d):
        h = d[p]; t = h & 0x7F; ln = int.from_bytes(d[p + 1:p + 4], "big"); body = d[p + 4:p + 4 + ln]
        if t == 2 and body[:4] == b"riff" and body[4:8] == b"smpl":
            s = body[12:]
            if struct.unpack("<I", s[28:32])[0] >= 1:
                _, _, start, end, _, _ = struct.unpack("<6I", s[36:60])
                return start, end
        p += 4 + ln
        if h & 0x80:
            break
    return None

def octave_fix(expected_offset=None):
    def f(r, x, kc):
        if expected_offset is not None:
            return expected_offset
        m = pitch_midi(x)
        return int(round((m - kc) / 12.0)) * 12
    return f

# ---------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--only", default="drums,bass,upright,rhodes")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    only = a.only.split(",")

    if "drums" in only:
        print("Batteria (DRSKit)")
        build_drums(a.src, a.out)

    if "bass" in only:
        print("Basso elettrico (Growlybass)")
        build_melodic("bass", os.path.join(a.src, "growlybass", "growlybass_clean.sfz"), a.out,
                      keep=lambda r: "sustain" in r.get("sample", "") and re.search(r"_rr[12]\.wav$", r["sample"]),
                      max_sec=3.5, transpose_check=octave_fix(), extra={"amp_veltrack": 70, "ampeg_release": 0.08})

    if "upright" in only:
        print("Contrabbasso (Smolken, pizzicato)")
        build_melodic("upright", os.path.join(a.src, "upright", "d_smolken_rubner_bass_pizz.sfz"), a.out,
                      keep=lambda r: "noise" not in r.get("sample", "") and re.search(r"_[pmf][ab]\.wav$", r.get("sample", "")),
                      max_sec=3.0, transpose_check=octave_fix(), extra={"amp_veltrack": 70, "ampeg_release": 0.12})

    if "rhodes" in only:
        print("Rhodes (jRhodes3c)")
        build_melodic("rhodes", os.path.join(a.src, "rhodes", "jRhodes3c-looped-flac-sfz", "_jRhodes-stereo-looped.sfz"), a.out,
                      keep=lambda r: True, max_sec=8.0, transpose_check=octave_fix(0),
                      extra={"amp_veltrack": 80, "ampeg_release": 0.3})

    credits = """AutoBand - pacchetto suoni

Batteria: DRSKit di DrumGizmo (Lars Muldjord, Bent Bisballe Nyeng), www.drumgizmo.org
          porta SFZ di kinwie (sfzinstruments). Licenza CC-BY-4.0. Mixato in stereo da AutoBand.
Basso elettrico: Growlybass di Karoryfer Samples. CC0 1.0.
Contrabbasso: 1958 Otto Rubner double bass, D. Smolken. CC0 1.0 / royalty-free.
Rhodes: jRhodes3c, Jeff Learman. Uso libero come strumento musicale.
"""
    open(os.path.join(a.out, "CREDITI.txt"), "w").write(credits)

if __name__ == "__main__":
    main()
