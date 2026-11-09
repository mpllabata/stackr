#!/usr/bin/env python3
"""Build Stackr's drum kits into Assets/Drums/Kits/ (reproducible).

  muldjord  "Studio"   MuldjordKit (Lars Muldjord / DrumGizmo.org, FreePats stereo build 2020-10-18), CC BY 4.0
  crocell   "Rock"     CrocellKit 1.1 (DrumGizmo.org; Lars Muldjord, JBOSound, Crocell), CC BY 4.0, 15 mics -> stereo mix
  drs       "Vintage"  DRSKit 2.1 (DrumGizmo.org; DRSDrums / Jes Eiler, Lars Muldjord), CC BY 4.0, 13 mics -> stereo mix
  jazz      "Jazz"     the same DRSKit recordings, the author's "whiskers" hits (his jazz variant), levelled per piece
  electro   "Electro"  synthesised here with numpy (no third-party audio), CC0

Licences were read from each kit's own README / the DrumGizmo kit pages (all: Creative Commons Attribution 4.0
International, identical to the legal code in Assets/Drums/LICENSES/CC-BY-4.0.txt). Attribution the authors ask for:
"Drum samples provided by DrumGizmo.org."

What is done to the audio (marked per CC BY 4.0 section 3(a)(1)(B)): per hit, the multi-channel recording is mixed to
stereo with a fixed channel strip (close mics, overheads, room, panned like a drummer's view; snare-bottom / kick-front
polarity auto-matched), a 25 Hz high-pass, tails trimmed with a fade, the kit scaled so its loudest hit peaks at -1 dBFS,
4-6 velocity layers x 2-3 round-robin takes chosen by the recordings' own loudness ranking, written as 24-bit FLAC.
Side stick / pedal hat of the Studio kit are derived from its snare / closed hat.

Usage:
  python3 tools/drums/build_kits.py [--only studio,crocell,...] [--cache DIR]
          [--muldjord DIR|.h2drumkit] [--drs ZIP|URL] [--crocell ZIP|URL] [--out Assets/Drums]
(sources default to their download URLs; DrumGizmo zips are read with HTTP range requests, only the needed
 prefix of each hit is fetched.) Needs: python3, numpy, scipy, ffmpeg, bsdtar.
"""
import argparse, concurrent.futures, hashlib, threading, json, math, os, re, shutil, struct, subprocess, sys, tarfile, tempfile, urllib.request, wave, zipfile
import xml.etree.ElementTree as ET

import numpy as np
from scipy import signal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from remotezip import RemoteFile

MULD_URL = "https://github.com/freepats/muldjordkit/releases/download/2020-10-18/MuldjordKit-20201018.h2drumkit"
DRS_URL = "https://drumgizmo.org/kits/DRSKit/DRSKit2_1.zip"
CROCELL_URL = "https://drumgizmo.org/kits/CrocellKit/CrocellKit1_1.zip"
PEAK = 0.89          # loudest hit of a kit peaks here (-1 dBFS)
BOUNDS = {1: [127], 2: [64, 127], 3: [40, 90, 127], 4: [32, 64, 96, 127], 5: [24, 52, 80, 104, 127], 6: [20, 45, 70, 92, 112, 127]}
HAT, CRASH = 1, 2


# ------------------------------------------------------------------ helpers
def pg(g, pan):
    """constant-power pan: centre = g/sqrt2 per side... scaled so centre = 0.7071 g, hard pan = g."""
    a = (pan + 1.0) * math.pi / 4.0
    return g * math.cos(a), g * math.sin(a)


def pick_samples(n, layers, rr):
    """n items ranked by loudness -> list (per layer) of item indices: the layer's rank group, up to rr evenly spaced."""
    layers = max(1, min(layers, n))
    out = []
    for g in range(layers):
        lo, hi = (g * n) // layers, ((g + 1) * n) // layers
        idx = list(range(lo, max(hi, lo + 1)))
        k = min(rr, len(idx))
        out.append([idx[int(round(i * (len(idx) - 1) / max(1, k - 1)))] if k > 1 else idx[len(idx) // 2] for i in range(k)])
        out[-1] = sorted(set(out[-1]))
    return out


def trim_fade(x, sr, secs, fade_ms):
    n = min(len(x), int(secs * sr))
    x = x[:n].copy()
    f = min(n, max(2, int(fade_ms * 0.001 * sr)))
    ramp = (0.5 + 0.5 * np.cos(np.linspace(0, math.pi, f)))[:, None]
    x[n - f:] *= ramp
    return x


def hp25(x, sr):
    sos = signal.butter(2, 25.0 / (sr / 2), "highpass", output="sos")
    return signal.sosfilt(sos, x, axis=0).astype(np.float32)


def write_flac(path, x, sr):
    """x float (n,2) in [-1,1] -> 24-bit stereo FLAC."""
    x = np.clip(x, -1.0, 1.0)
    pcm = np.round(x * 8388607.0).astype(np.int32)
    raw = bytearray()
    for v in pcm.reshape(-1):
        raw += int(v).to_bytes(4, "little", signed=True)[:3]
    with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as t:
        wav = t.name
    with wave.open(wav, "wb") as w:
        w.setnchannels(2); w.setsampwidth(3); w.setframerate(sr)
        w.writeframes(bytes(raw))
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", wav, "-compression_level", "8", "-c:a", "flac", path], check=True)
    os.unlink(wav)


def rms_db(x, sr, secs=0.2):
    n = max(1, min(len(x), int(secs * sr)))
    return 20 * math.log10(max(1e-9, float(np.sqrt(np.mean(x[:n] ** 2)))))


# ------------------------------------------------------------------ sources
LEGACY_SECS = {"Crash_left_shank": [4.5], "CrashR": [4.5], "Ride_tip": [3.5], "RideR": [3.5], "Hihat_open": [2.6], "HihatOpen": [2.6],
               "Tom1": [1.8], "Tom2": [2.0], "Tom3": [2.2], "FTom1": [2.2], "Crash_left_whisker": [4.0], "Ride_whisker": [3.5],
               "Hihat_open_whisker": [2.6], "Tom1_whisker": [2.0], "Tom2_whisker": [2.2], "Tom3_whisker": [2.4]}


class Cache:
    def __init__(self, d): self.d = d; d and os.makedirs(d, exist_ok=True)
    def has(self, key):
        return bool(self.d) and os.path.exists(os.path.join(self.d, hashlib.md5(key.encode()).hexdigest() + ".npy"))
    def get(self, key, make):
        if not self.d:
            return make()
        p = os.path.join(self.d, hashlib.md5(key.encode()).hexdigest() + ".npy")
        if os.path.exists(p):
            return np.load(p)
        v = make(); np.save(p, v); return v


class DGSource:
    """A DrumGizmo kit zip (local file or URL): multi-channel float WAV per hit, mixed to stereo."""
    def __init__(self, src, root, mix, tag, cache, pol_pairs):
        self.src, self.local = src, threading.local()
        self.z = self._zip()
        self.root, self.mix, self.tag, self.cache = root, mix, tag, cache
        self.sr = None
        self.parallel = True
        self.pol = {}
        for (inst, ref, other) in pol_pairs:
            self.pol[other] = self._polarity(inst, ref, other)
        print(tag, "polarity", self.pol)

    def _zip(self):
        """One ZipFile (and HTTP reader) per thread: the prefetch below reads several hits at once."""
        if not hasattr(self.local, "z"):
            self.local.z = zipfile.ZipFile(RemoteFile(self.src) if self.src.startswith("http") else self.src)
        return self.local.z

    def entries(self, inst):
        x = ET.fromstring(self._zip().read("%s/%s/%s.xml" % (self.root, inst, inst)))
        out = []
        for s in x.iter("sample"):
            chans = {a.get("channel"): int(a.get("filechannel")) for a in s.iter("audiofile")}
            f = next(s.iter("audiofile")).get("file")
            out.append((float(s.get("power")), f, chans))
        out.sort(key=lambda e: e[0])
        return out

    def _read(self, inst, entry, secs):
        z = self._zip()
        info = z.getinfo("%s/%s/%s" % (self.root, inst, entry[1]))
        with z.open(info) as f:
            head = f.read(4096)
            pos, fmt = 12, None
            while pos < len(head) - 8:
                cid, size = head[pos:pos + 4], struct.unpack("<I", head[pos + 4:pos + 8])[0]
                if cid == b"fmt ":
                    fmt = struct.unpack("<HHIIHH", head[pos + 8:pos + 24])
                if cid == b"data":
                    data_off = pos + 8
                    break
                pos += 8 + size + (size & 1)
            tag, ch, sr, _, align, bits = fmt
            frames = min(int(secs * sr) + 1, (info.file_size - data_off) // align)
            need = data_off + frames * align
            buf = head + f.read(max(0, need - len(head)))
        raw = buf[data_off:need]
        if tag == 3 and bits == 32:
            a = np.frombuffer(raw, dtype="<f4").reshape(-1, ch)
        elif bits == 24:
            b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3)
            v = (b[:, 0].astype(np.int32) | (b[:, 1].astype(np.int32) << 8) | (b[:, 2].astype(np.int32) << 16))
            v = np.where(v & 0x800000, v - 0x1000000, v)
            a = (v / 8388608.0).astype(np.float32).reshape(-1, ch)
        elif bits == 16:
            a = (np.frombuffer(raw, dtype="<i2").astype(np.float32) / 32768.0).reshape(-1, ch)
        else:
            raise SystemExit("unsupported wav format %s" % (fmt,))
        self.sr = sr
        return a

    def _polarity(self, inst, ref, other):
        ents = self.entries(inst)
        e = ents[len(ents) * 2 // 3]
        a = self._read(inst, e, 0.08)
        c = float(np.dot(a[:, e[2][ref] - 1], a[:, e[2][other] - 1]))
        return -1.0 if c < 0 else 1.0

    def hit(self, inst, entry, secs):
        def make():
            a = self._read(inst, entry, secs)
            L = np.zeros(len(a), np.float32); R = np.zeros(len(a), np.float32)
            for chan, (g, pan) in self.mix.items():
                fc = entry[2].get(chan)
                if fc is None:
                    continue
                gl, gr = pg(g * self.pol.get(chan, 1.0), pan)
                L += gl * a[:, fc - 1]; R += gr * a[:, fc - 1]
            return np.stack([L, R], axis=1)
        # a hit fetched earlier with a longer prefix is reused (the caller trims to `secs` anyway)
        key = "%s|%s|%s|%.2f" % (self.tag, inst, entry[1], secs)
        for older in LEGACY_SECS.get(inst, []):
            old_key = "%s|%s|%s|%.2f" % (self.tag, inst, entry[1], older)
            if self.cache.has(old_key):
                key = old_key
                break
        x = self.cache.get(key, make)
        if self.sr is None:
            self._read(inst, entry, 0.01)
        return x, self.sr


class H2Source:
    """The FreePats stereo (Hydrogen) build of MuldjordKit: N-Stem.flac, N = level."""
    def __init__(self, d, cache):
        self.d, self.cache = d, cache
        self.sr = 44100

    def entries(self, stem):
        lv = sorted(int(m.group(1)) for f in os.listdir(self.d) for m in [re.match(r"(\d+)-%s\.flac$" % re.escape(stem), f)] if m)
        return [(float(l), "%d-%s.flac" % (l, stem), None) for l in lv]

    def hit(self, stem, entry, secs):
        def make():
            out = subprocess.run(["ffmpeg", "-v", "error", "-i", os.path.join(self.d, entry[1]), "-t", "%.3f" % (secs + 0.05),
                                  "-f", "f32le", "-ac", "2", "-ar", str(self.sr), "-"], check=True, capture_output=True).stdout
            return np.frombuffer(out, dtype=np.float32).reshape(-1, 2).copy()
        return self.cache.get("muld|%s|%.2f" % (entry[1], secs), make), self.sr


# ------------------------------------------------------------------ kit definitions
# note: (instrument, layers, round-robins, seconds, choke group, release ms, tail fade ms)
def P(inst, layers, rr, secs, choke=0, release=8, fade=80): return dict(inst=inst, layers=layers, rr=rr, secs=secs, choke=choke, release=release, fade=fade)

MULD = {
    36: P("KdrumL", 6, 3, 0.9), 38: P("Snare", 6, 3, 1.0), 42: P("HihatClosed", 5, 3, 0.5, HAT, 18, 40),
    46: P("HihatOpen", 4, 2, 1.8, HAT, 70, 150), 43: P("Tom4", 4, 2, 1.6), 47: P("Tom2", 4, 2, 1.5), 50: P("Tom1", 4, 2, 1.4),
    49: P("CrashR", 3, 2, 2.8, CRASH, 280, 250), 51: P("RideR", 4, 2, 2.0, 0, 8, 200),
}
MULD_DERIVED = {   # note: (stem, lowest-N levels, layers, rr, secs, release, highpass Hz, choke)
    37: ("Snare", 6, 3, 2, 0.12, 8, 1500, 0), 44: ("HihatClosed", 6, 3, 2, 0.18, 18, 0, HAT),
}

DRS_MIX = {"AmbL": (0.55, -1.0), "AmbR": (0.55, 1.0), "OHL": (0.9, -0.85), "OHR": (0.9, 0.85),
           "Kdrum_back": (0.85, 0.0), "Kdrum_front": (0.6, 0.0), "Snare_top": (1.0, 0.05), "Snare_bottom": (0.45, 0.05),
           "Hihat": (0.45, -0.55), "Ride": (0.4, 0.5), "Tom1": (0.8, -0.35), "Tom2": (0.8, 0.2), "Tom3": (0.8, 0.5)}
DRS = {
    36: P("Kdrum_with_contact", 6, 3, 1.0), 38: P("Snare", 6, 3, 1.3), 37: P("Snare_rim", 3, 2, 0.5),
    42: P("Hihat_closed", 5, 3, 0.6, HAT, 18, 40), 44: P("Hihat_foot", 2, 2, 0.4, HAT, 18, 40),
    46: P("Hihat_open", 4, 2, 1.8, HAT, 70, 160), 50: P("Tom1", 4, 2, 1.4), 47: P("Tom2", 4, 2, 1.5), 43: P("Tom3", 4, 2, 1.6),
    49: P("Crash_left_shank", 3, 2, 3.2, CRASH, 300, 350), 51: P("Ride_tip", 4, 2, 2.6, 0, 8, 250),
}
JAZZ = {   # whisker hits, each piece levelled to a target RMS (they are recorded much quieter than stick hits)
    36: P("Kdrum_without_contact", 5, 3, 1.0), 38: P("Snare_whisker", 5, 3, 1.4), 37: P("Snare_rim", 3, 2, 0.5),
    42: P("Hihat_closed_whisker", 4, 3, 0.7, HAT, 18, 40), 44: P("Hihat_foot", 2, 2, 0.4, HAT, 18, 40),
    46: P("Hihat_open_whisker", 3, 2, 1.8, HAT, 70, 160), 50: P("Tom1_whisker", 3, 2, 1.5), 47: P("Tom2_whisker", 3, 2, 1.6),
    43: P("Tom3_whisker", 3, 2, 1.6), 49: P("Crash_left_whisker", 3, 2, 3.0, CRASH, 300, 350), 51: P("Ride_whisker", 4, 2, 2.6, 0, 8, 250),
}
MULD_TARGET_DB = {37: -27, 44: -34}     # derived pieces only: the rest keeps the recording's own balance
STICK_TARGET_DB = {36: -18, 38: -18, 37: -27, 42: -25, 44: -31, 46: -26, 50: -19, 47: -19, 43: -19, 49: -23, 51: -27}   # DrumGizmo stick kits
JAZZ_TARGET_DB = {36: -22, 38: -21, 37: -24, 42: -28, 44: -30, 46: -29, 50: -24, 47: -24, 43: -24, 49: -29, 51: -29}

CROCELL_MIX = {"AmbLeft": (0.55, -1.0), "AmbRight": (0.55, 1.0), "OHLeft": (0.9, -0.85), "OHRight": (0.9, 0.85), "OHCenter": (0.35, 0.0),
               "Hihat": (0.45, -0.55), "Ride": (0.4, 0.5), "SnareTop": (1.0, 0.05), "SnareBottom": (0.45, 0.05),
               "Tom1": (0.8, -0.35), "Tom2": (0.8, 0.0), "FTom1": (0.8, 0.45), "FTom2": (0.8, 0.65),
               "KDrumInside": (0.8, 0.0), "KDrumOutside": (0.7, 0.0)}
CROCELL = {
    36: P("KDrumL", 6, 3, 1.0), 38: P("Snare", 6, 3, 1.3), 37: P("SnareRim", 3, 2, 0.5),
    42: P("HihatClosed", 5, 3, 0.6, HAT, 18, 40), 44: P("HihatPedal", 2, 2, 0.4, HAT, 18, 40),
    46: P("HihatOpen", 4, 2, 1.8, HAT, 70, 160), 50: P("Tom1", 4, 2, 1.4), 47: P("Tom2", 4, 2, 1.5), 43: P("FTom1", 4, 2, 1.6),
    49: P("CrashR", 3, 2, 3.2, CRASH, 300, 350), 51: P("RideR", 4, 2, 2.6, 0, 8, 250),
}

BUS = {"muldjord": (0.25, 0.35, 0.55), "crocell": (0.30, 0.55, 0.55), "drs": (0.40, 0.15, 0.38), "jazz": (0.45, 0.10, 0.35),
       "electro": (0.15, 0.50, 0.60)}
NAMES = {"muldjord": ("Studio", 0), "crocell": ("Rock", 1), "drs": ("Vintage", 2), "jazz": ("Jazz", 3), "electro": ("Electro", 4)}
CREDIT_DG = "Drum samples provided by DrumGizmo.org. %s, CC BY 4.0, mixed to stereo, trimmed and levelled for Stackr."
CREDITS = {
    "muldjord": "Drum samples provided by DrumGizmo.org. MuldjordKit by Lars Muldjord (FreePats build 2020-10-18), CC BY 4.0, "
                "layered, trimmed and level-matched for Stackr.",
    "crocell": CREDIT_DG % "CrocellKit 1.1 by Lars Muldjord, JBOSound and Crocell",
    "drs": CREDIT_DG % "DRSKit 2.1 by DRSDrums (Jes Eiler), Deva and Lars Muldjord",
    "jazz": CREDIT_DG % "DRSKit 2.1 (whisker hits) by DRSDrums (Jes Eiler), Deva and Lars Muldjord",
    "electro": "Synthesised by tools/drums/build_kits.py (CC0).",
}
LICENCE = {"electro": "CC0"}


def build_pieces(kit_id, out_dir, plan, fetch, targets=None, derived=None):
    """plan: note -> spec. fetch(spec, rank_index) -> (stereo float, sr). Returns (pieces json, total bytes)."""
    os.makedirs(out_dir, exist_ok=True)
    # fetch every needed hit up front, several at a time (network bound; results land in the cache)
    jobs = []
    for note, spec in plan.items():
        ents = fetch.entries(spec["inst"])
        for grp in pick_samples(len(ents), spec["layers"], spec["rr"]):
            jobs += [(spec["inst"], ents[i], spec["secs"]) for i in grp]
    if getattr(fetch, "parallel", False):
        with concurrent.futures.ThreadPoolExecutor(8) as ex:
            list(ex.map(lambda j: fetch.hit(*j), jobs))
    hits = {}     # note -> {"layers": [[arr,..],..], "sr": sr, "spec": spec}
    for note, spec in plan.items():
        ents = fetch.entries(spec["inst"])
        picks = pick_samples(len(ents), spec["layers"], spec["rr"])
        layers = []
        for grp in picks:
            arrs = []
            for i in grp:
                x, sr = fetch.hit(spec["inst"], ents[i], spec["secs"])
                x = hp25(x, sr)
                arrs.append(trim_fade(x, sr, spec["secs"], spec["fade"]))
            layers.append(arrs)
        hits[note] = {"layers": layers, "sr": sr, "spec": spec}
        print("  ", kit_id, note, spec["inst"], "%d samples -> %d layers x %s" % (len(ents), len(layers), [len(g) for g in picks]))
    for note, (stem, lowest, layers_n, rr, secs, release, hp, choke) in (derived or {}).items():
        ents = fetch.entries(stem)[:lowest]
        picks = pick_samples(len(ents), layers_n, rr)
        layers = []
        for grp in picks:
            arrs = []
            for i in grp:
                x, sr = fetch.hit(stem, ents[i], secs + 0.1)
                if hp:
                    sos = signal.butter(2, hp / (sr / 2), "highpass", output="sos")
                    x = signal.sosfilt(sos, x, axis=0).astype(np.float32)
                arrs.append(trim_fade(hp25(x, sr), sr, secs, 20))
            layers.append(arrs)
        hits[note] = {"layers": layers, "sr": sr, "spec": P(stem, layers_n, rr, secs, choke, release, 20)}

    # optional per-piece levelling (jazz), then one scale for the whole kit
    if targets:
        for note, h in hits.items():
            if note not in targets:
                continue
            top = h["layers"][-1][0]
            g = 10 ** ((targets[note] - rms_db(top, h["sr"])) / 20.0)
            h["layers"] = [[a * g for a in grp] for grp in h["layers"]]
    peak = max(float(np.abs(a).max()) for h in hits.values() for grp in h["layers"] for a in grp)
    scale = PEAK / peak
    pieces, total, sr_kit = [], 0, None
    print("  %s kit scale %.3f (peak %.3f)" % (kit_id, scale, peak))
    for note in sorted(hits):
        h = hits[note]; spec = h["spec"]; sr_kit = h["sr"]
        bounds = BOUNDS[len(h["layers"])]
        lj = []
        for li, grp in enumerate(h["layers"]):
            files = []
            for ri, a in enumerate(grp):
                name = "%d_%d_%d.flac" % (note, li + 1, ri + 1)
                write_flac(os.path.join(out_dir, name), a * scale, h["sr"])
                total += os.path.getsize(os.path.join(out_dir, name))
                files.append(name)
            lj.append({"maxVelocity": bounds[li], "files": files})
        piece = {"note": note, "chokeGroup": spec["choke"], "gain": 1.0, "layers": lj}
        if spec["release"] != 8:
            piece["releaseMs"] = spec["release"]
        pieces.append(piece)
        # report the loudness of the layer around velocity 100 for the balance table
        mid = h["layers"][min(len(h["layers"]) - 1, len(h["layers"]) * 4 // 5)][0] * scale
        print("     note %3d %-22s RMS(200ms)@v100 %6.1f dB   peak %.2f" % (note, spec["inst"], rms_db(mid, h["sr"]), float(np.abs(mid).max())))
    return pieces, total


def write_kit_json(out, kit_id, pieces):
    name, order = NAMES[kit_id]
    room, punch, tone = BUS[kit_id]
    json.dump({"format": "stackr-kit", "version": 2, "id": kit_id, "name": name, "order": order,
               "licence": LICENCE.get(kit_id, "CC BY 4.0"), "credit": CREDITS[kit_id],
               "bus": {"room": room, "punch": punch, "tone": tone}, "pieces": pieces},
              open(os.path.join(out, "kit.json"), "w"), indent=1)


# ------------------------------------------------------------------ synthesised kit
def env(n, decay_s, sr):
    t = np.arange(n) / sr
    return np.exp(-t / decay_s)


def sweep(n, f0, f1, tau, sr):
    t = np.arange(n) / sr
    f = f1 + (f0 - f1) * np.exp(-t / tau)
    return np.sin(2 * np.pi * np.cumsum(f) / sr)


def bp_noise(rng, n, lo, hi, sr):
    spec = np.fft.rfft(rng.standard_normal(n))
    fr = np.fft.rfftfreq(n, 1.0 / sr)
    spec[(fr < lo) | (fr > hi)] = 0
    x = np.fft.irfft(spec, n)
    return x / (np.abs(x).max() or 1.0)


def synth_piece(note, level, rng, sr=44100):
    """level 0..1 (velocity layer): louder layers are brighter/longer. Every call jitters pitch / decay a little (round-robin)."""
    j = lambda w: 1.0 + w * (rng.random() * 2 - 1)
    if note == 36:
        n = int(0.55 * sr)
        body = sweep(n, (160 + 60 * level) * j(0.05), 48 * j(0.03), 0.035, sr) * env(n, (0.16 + 0.12 * level) * j(0.08), sr)
        click = bp_noise(rng, n, 2000, 6000, sr) * env(n, 0.006, sr) * (0.2 + 0.4 * level)
        return np.tanh((body + click) * (1.2 + 1.2 * level))
    if note == 38:
        n = int(0.45 * sr)
        tone = sweep(n, 260 * j(0.04), 185 * j(0.04), 0.02, sr) * env(n, 0.08 * j(0.1), sr)
        noise = bp_noise(rng, n, 1500, 9000, sr) * env(n, (0.09 + 0.07 * level) * j(0.1), sr)
        return tone * 0.5 + noise * (0.5 + 0.5 * level)
    if note == 37:
        n = int(0.09 * sr)
        return (sweep(n, 1700 * j(0.05), 1100, 0.01, sr) * 0.6 + bp_noise(rng, n, 1500, 5000, sr) * 0.4) * env(n, 0.012, sr)
    if note in (42, 44):
        n = int((0.07 if note == 42 else 0.045) * sr + level * 0.03 * sr)
        return bp_noise(rng, n, 6500, 16000, sr) * env(n, (0.02 + 0.015 * level) * j(0.1), sr) * (0.5 if note == 44 else 1.0)
    if note == 46:
        n = int(0.9 * sr)
        return bp_noise(rng, n, 6000, 16000, sr) * env(n, (0.22 + 0.15 * level) * j(0.08), sr)
    if note in (43, 47, 50):
        base = {43: 90, 47: 130, 50: 180}[note] * j(0.03)
        n = int(0.6 * sr)
        return np.tanh(sweep(n, base * 1.6, base, 0.05, sr) * env(n, (0.2 + 0.1 * level) * j(0.08), sr) * 1.5)
    if note == 49:
        n = int(2.2 * sr)
        return bp_noise(rng, n, 3000, 15000, sr) * env(n, (0.5 + 0.4 * level) * j(0.08), sr)
    if note == 51:
        n = int(1.6 * sr)
        t = np.arange(n) / sr
        metal = sum(np.sin(2 * np.pi * f * j(0.004) * t) for f in (3150, 4210, 5340, 6870, 8930))
        return (metal / 5 * 0.6 + bp_noise(rng, n, 5000, 14000, sr) * 0.25) * env(n, (0.35 + 0.15 * level) * j(0.08), sr)
    raise ValueError(note)


def build_electro(out_dir):
    os.makedirs(out_dir, exist_ok=True)
    sr = 44100
    rng = np.random.default_rng(1234)
    plan = {36: (5, 3), 38: (5, 3), 37: (3, 2), 42: (4, 3), 44: (2, 2), 46: (3, 2), 43: (3, 2), 47: (3, 2), 50: (3, 2), 49: (3, 2), 51: (3, 2)}
    raw = {}
    for note, (nl, rr) in plan.items():
        layers = []
        for li in range(nl):
            lv = li / max(1, nl - 1)
            scale = 0.45 + 0.55 * lv
            layers.append([synth_piece(note, lv, rng, sr) * scale for _ in range(rr)])
        raw[note] = layers
    peak = max(float(np.abs(a).max()) for ls in raw.values() for g in ls for a in g)
    pieces, total = [], 0
    for note in sorted(raw):
        lj = []
        bounds = BOUNDS[len(raw[note])]
        for li, grp in enumerate(raw[note]):
            files = []
            for ri, a in enumerate(grp):
                a = trim_fade(np.stack([a, a], axis=1).astype(np.float32), sr, 10.0, 15) * (PEAK / peak)
                name = "%d_%d_%d.flac" % (note, li + 1, ri + 1)
                write_flac(os.path.join(out_dir, name), a, sr)
                total += os.path.getsize(os.path.join(out_dir, name))
                files.append(name)
            lj.append({"maxVelocity": bounds[li], "files": files})
        pieces.append({"note": note, "chokeGroup": HAT if note in (42, 44, 46) else 0, "gain": 0.75 if note == 36 else 1.0,
                       **({"releaseMs": 60} if note == 46 else {}), "layers": lj})
    return pieces, total


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="muldjord,crocell,drs,jazz,electro")
    ap.add_argument("--muldjord", help=".h2drumkit file or unpacked folder (default: download)")
    ap.add_argument("--drs", default=DRS_URL)
    ap.add_argument("--crocell", default=CROCELL_URL)
    ap.add_argument("--cache", help="directory for mixed hits (speeds up re-runs)")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "..", "Assets", "Drums"))
    a = ap.parse_args()
    only = a.only.split(",")
    kits = os.path.join(os.path.abspath(a.out), "Kits")
    os.makedirs(kits, exist_ok=True)
    cache = Cache(a.cache)
    tmp = tempfile.mkdtemp()
    sizes = {}

    def finish(kid, pieces, total):
        write_kit_json(os.path.join(kits, kid), kid, pieces)
        sizes[kid] = total

    for kid in only:
        shutil.rmtree(os.path.join(kits, kid), ignore_errors=True)
    if "muldjord" in only:
        src = a.muldjord
        if not src:
            src = os.path.join(tmp, "kit.h2drumkit"); print("downloading", MULD_URL); urllib.request.urlretrieve(MULD_URL, src)
        if os.path.isfile(src):
            subprocess.run(["bsdtar", "-xf", src, "-C", tmp], check=True)
            src = os.path.join(tmp, [d for d in os.listdir(tmp) if os.path.isdir(os.path.join(tmp, d))][0])
        pieces, total = build_pieces("muldjord", os.path.join(kits, "muldjord"), MULD, H2Source(src, cache), derived=MULD_DERIVED, targets=MULD_TARGET_DB)
        finish("muldjord", pieces, total)
    if "crocell" in only:
        s = DGSource(a.crocell, "CrocellKit", CROCELL_MIX, "crocell", cache, [("Snare", "SnareTop", "SnareBottom"), ("KDrumL", "KDrumOutside", "KDrumInside")])
        pieces, total = build_pieces("crocell", os.path.join(kits, "crocell"), CROCELL, s, targets=STICK_TARGET_DB)
        finish("crocell", pieces, total)
    if "drs" in only or "jazz" in only:
        s = DGSource(a.drs, "DRSKit", DRS_MIX, "drs", cache, [("Snare", "Snare_top", "Snare_bottom"), ("Kdrum_with_contact", "Kdrum_back", "Kdrum_front")])
        if "drs" in only:
            pieces, total = build_pieces("drs", os.path.join(kits, "drs"), DRS, s, targets=STICK_TARGET_DB)
            finish("drs", pieces, total)
        if "jazz" in only:
            pieces, total = build_pieces("jazz", os.path.join(kits, "jazz"), JAZZ, s, targets=JAZZ_TARGET_DB)
            finish("jazz", pieces, total)
    if "electro" in only:
        pieces, total = build_electro(os.path.join(kits, "electro"))
        finish("electro", pieces, total)
    shutil.rmtree(tmp, ignore_errors=True)
    for k, v in sizes.items():
        print("%-9s %.1f MB" % (k, v / 1e6))


if __name__ == "__main__":
    main()
