#!/usr/bin/env python3
"""Build Stackr's two drum kits into Assets/Drums/Kits/.

  muldjord  "Studio kit"  trimmed MuldjordKit (FreePats build, CC BY 4.0, Lars Muldjord / DrumGizmo.org)
  electro   "Electro kit" synthesised here with numpy (no third-party audio; CC0)

MuldjordKit licence: verified from the kit's own LICENSE.txt / README.txt in
https://github.com/freepats/muldjordkit (release 2020-10-18) -- CC BY 4.0, identical to the legal code we ship in
Assets/Drums/LICENSES/CC-BY-4.0.txt. Attribution text required by the kit author: "Drum samples provided by DrumGizmo.org."

Modifications (marked per CC BY 4.0): only 3 velocity layers per piece, tails trimmed with a fade, 24-bit -> 16-bit,
a per-piece level trim, side-stick and pedal-hat derived from the snare / closed-hat samples.

Usage:
  python3 tools/drums/build_kits.py --muldjord /path/to/MuldjordKit-20201018.h2drumkit-or-unpacked-dir [--out Assets/Drums]
  (without --muldjord the file is downloaded from GitHub)
Needs: python3, numpy, ffmpeg (for FLAC decode/encode).
"""
import argparse, json, math, os, shutil, subprocess, sys, tarfile, tempfile, urllib.request, wave

import numpy as np

MULD_URL = "https://github.com/freepats/muldjordkit/releases/download/2020-10-18/MuldjordKit-20201018.h2drumkit"
SR = 44100
TARGET_PEAK = 0.7   # loudest layer of every piece is normalised to this peak (relative layer levels are kept)

# note -> (source file stem, [3 level numbers], max seconds, choke group, extra gain)
MULD = {
    36: ("KdrumL",      [6, 15, 24],   0.9, 0, 1.0),
    38: ("Snare",       [10, 30, 53],  1.0, 0, 1.0),
    42: ("HihatClosed", [5, 16, 28],   0.5, 1, 1.0),
    46: ("HihatOpen",   [6, 16, 28],   1.8, 1, 1.0),
    43: ("Tom4",        [4, 10, 18],   1.6, 0, 1.0),
    47: ("Tom2",        [3, 7, 12],    1.5, 0, 1.0),
    50: ("Tom1",        [3, 6, 10],    1.4, 0, 1.0),
    49: ("CrashR",      [3, 7, 11],    2.8, 0, 0.9),
    51: ("RideR",       [2, 5, 9],     2.0, 0, 0.9),
}
# derived pieces: note -> (source stem, level numbers, seconds, choke, gain, highpass_hz, tilt)
DERIVED = {
    37: ("Snare",       [5, 10, 20],   0.12, 0, 0.8, 1500),     # side stick: the attack of soft snare hits, high-passed
    44: ("HihatClosed", [1, 3, 8],     0.18, 1, 0.8, 0),        # pedal hat: very short closed-hat chip
}


def ffmpeg_decode(path):
    out = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-f", "f32le", "-ac", "2", "-ar", str(SR), "-"],
                         check=True, capture_output=True).stdout
    return np.frombuffer(out, dtype=np.float32).reshape(-1, 2).copy()


def fade_out(x, secs, fade_ms=60.0):
    n = min(len(x), int(secs * SR))
    x = x[:n].copy()
    f = min(n, int(fade_ms * 0.001 * SR))
    if f > 1:
        x[n - f:] *= np.linspace(1.0, 0.0, f)[:, None] if x.ndim == 2 else np.linspace(1.0, 0.0, f)
    return x


def highpass(x, hz):
    # one-pole high-pass per channel (enough to thin a snare into a stick click)
    a = math.exp(-2.0 * math.pi * hz / SR)
    y = np.zeros_like(x)
    prev_x = np.zeros(x.shape[1])
    prev_y = np.zeros(x.shape[1])
    for i in range(len(x)):
        prev_y = a * (prev_y + x[i] - prev_x)
        prev_x = x[i]
        y[i] = prev_y
    return y


def write_flac(path, x):
    """x: float array (n,) or (n,2) in [-1,1] -> 16-bit FLAC."""
    x = np.clip(x, -1.0, 1.0)
    pcm = (x * 32767.0).astype("<i2")
    ch = 1 if pcm.ndim == 1 else pcm.shape[1]
    with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as t:
        wav = t.name
    with wave.open(wav, "wb") as w:
        w.setnchannels(ch); w.setsampwidth(2); w.setframerate(SR)
        w.writeframes(pcm.tobytes())
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", wav, "-compression_level", "8", path], check=True)
    os.unlink(wav)


def layer_table(n_layers=3):
    return [40, 90, 127][:n_layers]


def build_muldjord(src_dir, out_dir):
    os.makedirs(out_dir, exist_ok=True)
    pieces = []
    plan = [(n, MULD[n]) for n in MULD] + [(n, DERIVED[n]) for n in DERIVED]
    for note, spec in plan:
        stem, levels, secs, choke, extra = spec[:5]
        hp = spec[5] if len(spec) > 5 else 0
        clips = []
        for lv in levels:
            f = os.path.join(src_dir, "%d-%s.flac" % (lv, stem))
            if not os.path.exists(f):
                sys.exit("missing source sample " + f)
            x = ffmpeg_decode(f)
            if hp:
                x = highpass(x[: int(secs * SR) + 2000], hp)
            clips.append(fade_out(x, secs, 20 if note in (37, 44) else 60))
        peak = max(float(np.abs(c).max()) for c in clips) or 1.0
        trim = TARGET_PEAK / peak
        layers = []
        for i, (c, mx) in enumerate(zip(clips, layer_table())):
            name = "%d_%s_%d.flac" % (note, stem.lower(), i + 1)
            write_flac(os.path.join(out_dir, name), c * trim)
            layers.append({"maxVelocity": mx, "files": [name]})
        pieces.append({"note": note, "chokeGroup": choke, "gain": round(extra, 2), "layers": layers})
    return pieces


# ------------------------------------------------------------------ synthesised kit
def env(n, decay_s):
    t = np.arange(n) / SR
    return np.exp(-t / decay_s)


def sweep(n, f0, f1, tau):
    t = np.arange(n) / SR
    f = f1 + (f0 - f1) * np.exp(-t / tau)
    return np.sin(2 * np.pi * np.cumsum(f) / SR)


def bp_noise(rng, n, lo, hi):
    spec = np.fft.rfft(rng.standard_normal(n))
    fr = np.fft.rfftfreq(n, 1.0 / SR)
    spec[(fr < lo) | (fr > hi)] = 0
    x = np.fft.irfft(spec, n)
    return x / (np.abs(x).max() or 1.0)


def synth_piece(note, level, rng):
    """level 0..1 (velocity layer): louder layers are brighter/longer."""
    if note == 36:   # kick
        n = int(0.55 * SR)
        body = sweep(n, 160 + 60 * level, 48, 0.035) * env(n, 0.16 + 0.12 * level)
        click = bp_noise(rng, n, 2000, 6000) * env(n, 0.006) * (0.2 + 0.4 * level)
        return np.tanh((body + click) * (1.2 + 1.2 * level))
    if note == 38:   # snare
        n = int(0.45 * SR)
        tone = sweep(n, 260, 185, 0.02) * env(n, 0.08)
        noise = bp_noise(rng, n, 1500, 9000) * env(n, 0.09 + 0.07 * level)
        return tone * 0.5 + noise * (0.5 + 0.5 * level)
    if note == 37:   # side stick
        n = int(0.09 * SR)
        return (sweep(n, 1700, 1100, 0.01) * 0.6 + bp_noise(rng, n, 1500, 5000) * 0.4) * env(n, 0.012)
    if note in (42, 44):   # closed / pedal hat
        n = int((0.07 if note == 42 else 0.045) * SR + level * 0.03 * SR)
        return bp_noise(rng, n, 6500, 16000) * env(n, 0.02 + 0.015 * level) * (0.5 if note == 44 else 1.0)
    if note == 46:   # open hat
        n = int(0.9 * SR)
        return bp_noise(rng, n, 6000, 16000) * env(n, 0.22 + 0.15 * level)
    if note in (43, 47, 50):   # toms
        base = {43: 90, 47: 130, 50: 180}[note]
        n = int(0.6 * SR)
        return np.tanh(sweep(n, base * 1.6, base, 0.05) * env(n, 0.2 + 0.1 * level) * 1.5)
    if note == 49:   # crash
        n = int(2.2 * SR)
        return bp_noise(rng, n, 3000, 15000) * env(n, 0.5 + 0.4 * level)
    if note == 51:   # ride
        n = int(1.6 * SR)
        t = np.arange(n) / SR
        metal = sum(np.sin(2 * np.pi * f * t) for f in (3150, 4210, 5340, 6870, 8930))
        return (metal / 5 * 0.6 + bp_noise(rng, n, 5000, 14000) * 0.25) * env(n, 0.35 + 0.15 * level)
    raise ValueError(note)


def build_electro(out_dir):
    os.makedirs(out_dir, exist_ok=True)
    rng = np.random.default_rng(1234)
    pieces = []
    for note in (36, 37, 38, 42, 43, 44, 46, 47, 49, 50, 51):
        clips = [synth_piece(note, lv, rng) for lv in (0.0, 0.5, 1.0)]
        scales = (0.45, 0.72, 1.0)
        clips = [c * s for c, s in zip(clips, scales)]
        peak = max(float(np.abs(c).max()) for c in clips) or 1.0
        layers = []
        for i, (c, mx) in enumerate(zip(clips, layer_table())):
            name = "%d_electro_%d.flac" % (note, i + 1)
            write_flac(os.path.join(out_dir, name), fade_out(c * (TARGET_PEAK / peak), 10.0, 15))
            layers.append({"maxVelocity": mx, "files": [name]})
        pieces.append({"note": note, "chokeGroup": 1 if note in (42, 44, 46) else 0, "gain": 0.75 if note == 36 else 1.0, "layers": layers})
    return pieces


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--muldjord", help=".h2drumkit file or unpacked folder (default: download)")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "..", "Assets", "Drums"))
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    kits = os.path.join(out, "Kits")

    src = a.muldjord
    tmp = tempfile.mkdtemp()
    if not src:
        src = os.path.join(tmp, "kit.h2drumkit")
        print("downloading", MULD_URL)
        urllib.request.urlretrieve(MULD_URL, src)
    if os.path.isfile(src):
        subprocess.run(["bsdtar", "-xf", src, "-C", tmp], check=True)
        sub = [d for d in os.listdir(tmp) if os.path.isdir(os.path.join(tmp, d))]
        src = os.path.join(tmp, sub[0])

    shutil.rmtree(kits, ignore_errors=True)
    mdir = os.path.join(kits, "muldjord")
    pieces = build_muldjord(src, mdir)
    json.dump({"format": "stackr-kit", "version": 1, "id": "muldjord", "name": "Studio kit",
               "licence": "CC BY 4.0",
               "credit": "Drum samples provided by DrumGizmo.org. MuldjordKit by Lars Muldjord (FreePats build 2020-10-18), "
                         "CC BY 4.0, trimmed and level-matched for Stackr.",
               "pieces": pieces}, open(os.path.join(mdir, "kit.json"), "w"), indent=1)

    edir = os.path.join(kits, "electro")
    pieces = build_electro(edir)
    json.dump({"format": "stackr-kit", "version": 1, "id": "electro", "name": "Electro kit",
               "licence": "CC0", "credit": "Synthesised by tools/drums/build_kits.py (CC0).",
               "pieces": pieces}, open(os.path.join(edir, "kit.json"), "w"), indent=1)
    shutil.rmtree(tmp, ignore_errors=True)
    for d in (mdir, edir):
        size = sum(os.path.getsize(os.path.join(d, f)) for f in os.listdir(d))
        print(os.path.basename(d), "%.1f MB" % (size / 1e6))


if __name__ == "__main__":
    main()
