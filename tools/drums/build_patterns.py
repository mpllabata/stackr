#!/usr/bin/env python3
"""Build the Stackr groove library from the Groove MIDI Dataset (GMD).

Source : https://magenta.tensorflow.org/datasets/groove  (Google LLC, CC BY 4.0)
Citation: Gillick, Roberts, Engel, Eck, Bamman. "Learning to Groove with Inverse Sequence
          Transformations", ICML 2019.

What this script does (all changes are "modifications" in the CC BY 4.0 sense and are
recorded in Assets/Drums/CREDITS.md):
  * downloads groove-v1.0.0-midionly.zip (or uses --src DIR for an unpacked copy),
  * checks the dataset's own LICENSE file says CC BY 4.0 and copies it + the CC legal code,
  * selects a curated subset (see PLAN), keeping the ORIGINAL microtiming and velocities,
  * trims each beat to whole bars (2 bars, the most "typical" window of the take),
  * extracts a one-bar fill from a fill take of the same genre (same drummer first),
  * reduces the Roland TD-11 note map to a fixed 11-piece GM subset,
  * writes one compact JSON file per groove plus index.json to Assets/Drums/Patterns/.

Usage:  python3 tools/drums/build_patterns.py [--src /path/to/unzipped/groove] [--out Assets/Drums]
Needs only the Python 3 standard library.
"""
import argparse, csv, hashlib, io, json, os, re, shutil, statistics, struct, sys, urllib.request, zipfile

GMD_URL = "https://storage.googleapis.com/magentadata/datasets/groove/groove-v1.0.0-midionly.zip"
CC_LEGAL_URL = "https://creativecommons.org/licenses/by/4.0/legalcode.txt"
PPQ = 480

# Fixed GM drum map used by the app (and the sampler kits).
#   36 kick  37 side stick  38 snare  42 closed hat  43 low tom  44 pedal hat
#   46 open hat  47 mid tom  49 crash  50 high tom  51 ride
GM_PIECES = [36, 37, 38, 42, 43, 44, 46, 47, 49, 50, 51]
NOTE_MAP = {
    36: 36,
    37: 37,
    38: 38, 40: 38,
    42: 42, 22: 42,
    44: 44,
    46: 46, 26: 46,
    43: 43, 58: 43,
    45: 47, 47: 47,
    48: 50, 50: 50,
    49: 49, 55: 49, 57: 49, 52: 49,
    51: 51, 59: 51, 53: 51,
}

# (id prefix, display genre, GMD style prefix, time signature, count)
PLAN = [
    ("rock",   "Rock",    "rock",    "4-4", 4),
    ("rock",   "Rock",    "rock",    "3-4", 1),
    ("funk",   "Funk",    "funk",    "4-4", 3),
    ("hiphop", "Hip-hop", "hiphop",  "4-4", 3),
    ("jazz",   "Jazz",    "jazz",    "4-4", 2),
    ("jazz",   "Jazz",    "jazz",    "3-4", 1),
    ("latin",  "Latin",   "latin",   "4-4", 2),
    ("latin",  "Latin",   "latin",   "3-4", 1),
    ("reggae", "Reggae",  "reggae",  "4-4", 2),
    ("soul",   "Soul",    "soul",    "4-4", 3),
    ("pop",    "Pop",     "pop",     "4-4", 2),
]
BPM_RANGE = {"reggae": (60, 130), "hiphop": (70, 130), "jazz": (80, 200)}
DEFAULT_BPM_RANGE = (75, 170)
MIN_BARS_IN_TAKE = 4
TOLERANCE_BEATS = 0.12   # hits this close BEFORE a downbeat belong to the next bar (pickup)


# ----------------------------------------------------------------------------- MIDI
def read_vlq(b, i):
    v = 0
    while True:
        c = b[i]; i += 1
        v = (v << 7) | (c & 0x7F)
        if not c & 0x80:
            return v, i


def parse_midi(data):
    """Return (ppq, [(tick, note, velocity)]) of every note-on with velocity > 0."""
    if data[:4] != b"MThd":
        raise ValueError("not a MIDI file")
    _fmt, ntrk, div = struct.unpack(">HHH", data[8:14])
    if div & 0x8000:
        raise ValueError("SMPTE division unsupported")
    i = 14
    notes = []
    for _ in range(ntrk):
        if data[i:i + 4] != b"MTrk":
            raise ValueError("bad track")
        ln = struct.unpack(">I", data[i + 4:i + 8])[0]
        j, end, tick, running = i + 8, i + 8 + ln, 0, 0
        while j < end:
            dt, j = read_vlq(data, j)
            tick += dt
            st = data[j]
            if st == 0xFF:
                j += 2
                l, j = read_vlq(data, j)
                j += l
                continue
            if st in (0xF0, 0xF7):
                l, j = read_vlq(data, j)
                j += l
                continue
            if st & 0x80:
                running = st
                j += 1
            else:
                st = running
            kind = st & 0xF0
            if kind in (0xC0, 0xD0):
                j += 1
            else:
                d1, d2 = data[j], data[j + 1]
                j += 2
                if kind == 0x90 and d2 > 0:
                    notes.append((tick, d1, d2))
        i = end
    notes.sort()
    return div, notes


# ----------------------------------------------------------------------------- selection
def to_ticks(t, ppq):
    return int(round(t * PPQ / ppq))


def load_events(path, beats_per_bar):
    ppq, notes = parse_midi(open(path, "rb").read())
    ev = []
    for t, n, v in notes:
        m = NOTE_MAP.get(n)
        if m is not None:
            ev.append((to_ticks(t, ppq), m, v))
    bar_ticks = PPQ * beats_per_bar
    return ev, bar_ticks


def bar_of(tick, bar_ticks):
    # pickups slightly before a downbeat count as part of the next bar
    return int((tick + TOLERANCE_BEATS * PPQ) // bar_ticks)


def slice_bars(events, bar_ticks, first_bar, n_bars):
    """Events of bars [first_bar, first_bar+n_bars) re-based to 0; pickups before the first downbeat
    wrap to the end of the pattern (they are early hits of the downbeat when the pattern loops)."""
    total = n_bars * bar_ticks
    out = []
    for t, n, v in events:
        b = bar_of(t, bar_ticks)
        if first_bar <= b < first_bar + n_bars:
            r = t - first_bar * bar_ticks
            if r < 0:
                r += total
            out.append([r, n, v])
    out.sort()
    return out


def take_bars(events, bar_ticks):
    return (max(bar_of(t, bar_ticks) for t, _, _ in events) + 1) if events else 0


def bar_stats(events, bar_ticks, nbars):
    per = [[] for _ in range(nbars)]
    for t, n, v in events:
        b = bar_of(t, bar_ticks)
        if 0 <= b < nbars:
            per[b].append(n)
    return per


def typical_window(events, bar_ticks, n_bars_out):
    """Pick the n_bars_out window whose density is closest to the take's median and without crashes/toms
    (those mark fills / transitions)."""
    nb = take_bars(events, bar_ticks)
    per = bar_stats(events, bar_ticks, nb)
    counts = [len(p) for p in per]
    med = statistics.median(counts[1:] or counts)
    best, best_s = 0, 1e9
    for s in range(0, max(1, nb - n_bars_out) + 1):
        w = per[s:s + n_bars_out]
        if len(w) < n_bars_out:
            continue
        dens = sum(len(p) for p in w) / n_bars_out
        fillish = sum(1 for p in w for n in p if n in (49, 43, 47, 50))
        has_kick_snare = all(len(p) >= 4 for p in w)   # skip near-empty bars
        score = abs(dens - med) + 3 * fillish + (0 if has_kick_snare else 10) + (2 if s == 0 else 0)
        if score < best_s:
            best, best_s = s, score
    return best


def fill_bar(events, bar_ticks):
    """The bar of a fill take with the most snare/tom activity (the actual fill, not the groove around it)."""
    nb = take_bars(events, bar_ticks)
    per = bar_stats(events, bar_ticks, nb)
    best, best_s = 0, -1
    for b, p in enumerate(per):
        s = sum(2 for n in p if n in (38, 43, 47, 50)) + sum(1 for n in p if n in (36, 49))
        if s > best_s:
            best, best_s = b, s
    return best


def digest(s):
    return int(hashlib.sha1(s.encode()).hexdigest()[:8], 16)


def pick(rows, count, bpm_range):
    """Greedy diverse pick: prefer new drummers and spread-out tempos; deterministic."""
    cands = [r for r in rows if bpm_range[0] <= int(r["bpm"]) <= bpm_range[1] and float(r["duration"]) > 0]
    cands.sort(key=lambda r: digest(r["midi_filename"]))
    chosen = []
    while cands and len(chosen) < count:
        def score(r):
            drummers = {c["drummer"] for c in chosen}
            bpms = [int(c["bpm"]) for c in chosen]
            s = 0 if r["drummer"] in drummers else 100
            s += min([abs(int(r["bpm"]) - b) for b in bpms] or [40])
            return -s
        cands.sort(key=lambda r: (score(r), digest(r["midi_filename"])))
        chosen.append(cands.pop(0))
    return chosen


# ----------------------------------------------------------------------------- main
def fetch_src(args):
    if args.src:
        return args.src
    cache = os.path.join(args.cache, "groove-v1.0.0-midionly.zip")
    os.makedirs(args.cache, exist_ok=True)
    if not os.path.exists(cache):
        print("downloading", GMD_URL)
        urllib.request.urlretrieve(GMD_URL, cache)
    dest = os.path.join(args.cache, "unzipped")
    if not os.path.isdir(os.path.join(dest, "groove")):
        zipfile.ZipFile(cache).extractall(dest)
    return os.path.join(dest, "groove")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", help="unzipped 'groove' directory (skips the download)")
    ap.add_argument("--cache", default="/tmp/stackr-gmd")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "..", "Assets", "Drums"))
    ap.add_argument("--legal", help="local copy of the CC BY 4.0 legal code (skips fetching it)")
    args = ap.parse_args()
    src = fetch_src(args)
    out = os.path.abspath(args.out)

    lic = open(os.path.join(src, "LICENSE"), encoding="utf-8").read()
    if "Creative Commons Attribution 4.0" not in lic:
        sys.exit("GMD LICENSE is not CC BY 4.0 - refusing to bundle: " + lic[:200])

    rows = list(csv.DictReader(open(os.path.join(src, "info.csv"), encoding="utf-8")))
    pat_dir = os.path.join(out, "Patterns")
    lic_dir = os.path.join(out, "LICENSES")
    shutil.rmtree(pat_dir, ignore_errors=True)
    os.makedirs(pat_dir)
    os.makedirs(lic_dir, exist_ok=True)
    open(os.path.join(lic_dir, "GMD-LICENSE.txt"), "w", encoding="utf-8").write(lic)
    legal = open(args.legal, encoding="utf-8").read() if args.legal else urllib.request.urlopen(CC_LEGAL_URL).read().decode()
    open(os.path.join(lic_dir, "CC-BY-4.0.txt"), "w", encoding="utf-8").write(legal)

    index, counters = [], {}
    for prefix, genre, gmd_style, sig, count in PLAN:
        beats = int(sig.split("-")[0])
        rng = BPM_RANGE.get(prefix, DEFAULT_BPM_RANGE)
        beat_rows = [r for r in rows if r["beat_type"] == "beat" and r["time_signature"] == sig
                     and r["style"].split("/")[0].split("-")[0] == gmd_style]
        usable = []
        for r in beat_rows:
            try:
                ev, bt = load_events(os.path.join(src, r["midi_filename"]), beats)
            except Exception as e:  # noqa
                print("skip", r["midi_filename"], e)
                continue
            if take_bars(ev, bt) >= MIN_BARS_IN_TAKE and len(ev) > 20:
                usable.append(r)
        fill_rows = [r for r in rows if r["beat_type"] == "fill" and r["time_signature"] == "4-4"
                     and r["style"].split("/")[0].split("-")[0] == gmd_style]
        for r in pick(usable, count, rng):
            counters[prefix] = counters.get(prefix, 0) + 1
            gid = "%s-%02d" % (prefix, counters[prefix])
            ev, bt = load_events(os.path.join(src, r["midi_filename"]), beats)
            n_bars = 2
            start = typical_window(ev, bt, n_bars)
            pattern = slice_bars(ev, bt, start, n_bars)
            g = {
                "format": "stackr-groove", "version": 1, "id": gid,
                "name": "%s groove %d" % (genre, counters[prefix]),
                "genre": prefix, "bpm": int(r["bpm"]), "beatsPerBar": beats, "ppq": PPQ,
                "bars": n_bars, "events": pattern,
                "source": {"dataset": "Groove MIDI Dataset", "file": r["midi_filename"], "drummer": r["drummer"],
                           "firstBar": start + 1, "licence": "CC BY 4.0"},
            }
            if beats == 4 and fill_rows:
                same = [f for f in fill_rows if f["drummer"] == r["drummer"]] or fill_rows
                same.sort(key=lambda f: (abs(int(f["bpm"]) - int(r["bpm"])), digest(f["midi_filename"])))
                for f in same[:6]:
                    fev, fbt = load_events(os.path.join(src, f["midi_filename"]), 4)
                    if take_bars(fev, fbt) < 1:
                        continue
                    fb = fill_bar(fev, fbt)
                    fe = slice_bars(fev, fbt, fb, 1)
                    if len(fe) >= 6:
                        g["fill"] = {"bars": 1, "events": fe,
                                     "source": {"file": f["midi_filename"], "bar": fb + 1, "bpm": int(f["bpm"])}}
                        break
            fn = gid + ".json"
            with open(os.path.join(pat_dir, fn), "w") as fh:
                json.dump(g, fh, separators=(",", ":"))
            index.append({"id": gid, "name": g["name"], "genre": prefix, "genreName": genre, "bpm": g["bpm"],
                          "beatsPerBar": beats, "bars": n_bars, "hasFill": "fill" in g, "file": fn,
                          "drummer": r["drummer"]})
            print(gid, r["midi_filename"], "bar", start + 1, "events", len(pattern), "fill" if "fill" in g else "-")

    with open(os.path.join(pat_dir, "index.json"), "w") as fh:
        json.dump({"format": "stackr-groove-index", "version": 1, "pieces": GM_PIECES, "grooves": index},
                  fh, separators=(",", ":"))
    print("wrote", len(index), "grooves to", pat_dir)


if __name__ == "__main__":
    main()
