#!/usr/bin/env python3
"""Build the Stackr groove library: grooves mined from the Groove MIDI Dataset (GMD) + self-authored ones.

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
  * adds the self-authored grooves of author_patterns.py (project licence; provenance is marked per groove),
  * writes one compact JSON file per groove plus index.json (ordered Rock, Indie, Blues, Jazz, More) to
    Assets/Drums/Patterns/.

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


def beat_ticks(compound):
    return PPQ * 3 // 2 if compound else PPQ


def load_events(path, beats_per_bar, compound=False):
    """beats_per_bar counts FELT beats (dotted quarters when compound)."""
    ppq, notes = parse_midi(open(path, "rb").read())
    ev = []
    for t, n, v in notes:
        m = NOTE_MAP.get(n)
        if m is not None:
            ev.append((to_ticks(t, ppq), m, v))
    return ev, beats_per_bar * beat_ticks(compound)


def bar_of(tick, bar_ticks):
    # pickups slightly before a downbeat count as part of the next bar
    return int((tick + TOLERANCE_BEATS * PPQ) // bar_ticks)


def slice_bars(events, bar_ticks, first_bar, n_bars):
    """Events of bars [first_bar, first_bar+n_bars) re-based to 0. Pickups before the first downbeat keep a NEGATIVE
    tick (>= -tolerance): the app plays them at the end of the pattern when it loops and at the very start on the
    first pass."""
    out = []
    for t, n, v in events:
        b = bar_of(t, bar_ticks)
        if first_bar <= b < first_bar + n_bars:
            out.append([t - first_bar * bar_ticks, n, v])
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


def ranked_windows(events, bar_ticks, n_bars_out):
    """Windows of the take ranked by how typical they are (density near the median, no crashes/toms = no fills)."""
    nb = take_bars(events, bar_ticks)
    per = bar_stats(events, bar_ticks, nb)
    counts = [len(p) for p in per]
    med = statistics.median(counts[1:] or counts)
    ranked = []
    for s in range(0, max(1, nb - n_bars_out) + 1):
        w = per[s:s + n_bars_out]
        if len(w) < n_bars_out:
            continue
        dens = sum(len(p) for p in w) / n_bars_out
        fillish = sum(1 for p in w for n in p if n in (49, 43, 47, 50))
        sparse = 0 if all(len(p) >= 4 for p in w) else 10
        ranked.append((abs(dens - med) + 3 * fillish + sparse + (2 if s == 0 else 0), s))
    ranked.sort()
    return [s for _, s in ranked]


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


# ----------------------------------------------------------------------------- what to mine
GENRES = [("rock", "Rock"), ("indie", "Indie rock"), ("blues", "Blues"), ("jazz", "Jazz"), ("more", "More")]


def style_is(*names):
    return lambda r: r["style"] in names


def style_head(*names):
    return lambda r: r["style"].split("/")[0].split("-")[0] in names


# genre, id, title, GMD row filter, time signature, bpm window, count, feel, fills from (GMD row filter or an authored fill list)
MINED = [
    ("rock", "rock-gmd-8ths", "Rock - straight 8ths", style_is("rock"), "4-4", (88, 146), 2, ["straight"], style_is("rock")),
    ("rock", "rock-gmd-slow", "Rock - slow groove", style_is("rock/groove8"), "4-4", (50, 150), 1, ["straight"], style_is("rock")),
    ("rock", "rock-gmd-halftime", "Rock - half-time (live)", style_is("rock/halftime"), "4-4", (50, 200), 1, ["half-time"], style_is("rock/halftime")),
    ("rock", "rock-gmd-shuffle", "Rock shuffle", style_is("rock/shuffle"), "4-4", (60, 160), 1, ["shuffle"], ["T_shuffle_stop", "T_snare_triplets"]),
    ("rock", "rock-gmd-68", "Rock ballad 6/8 (live)", style_is("rock"), "6-8", (40, 200), 1, ["straight"], ["T_snare_roll", "T_tom_cascade"]),
    ("indie", "indie-gmd", "Indie rock", style_is("rock/indie"), "4-4", (50, 160), 3, ["straight"], style_is("rock/indie")),
    ("indie", "indie-gmd-garage", "Garage 8ths", style_head("punk"), "4-4", (110, 210), 1, ["straight"], style_head("punk")),
    ("blues", "blues-gmd-shuffle", "Blues shuffle (live)", style_is("blues/shuffle"), "4-4", (50, 160), 3, ["shuffle"], ["T_shuffle_stop", "T_snare_roll", "T_tom_run"]),
    ("jazz", "jazz-gmd-swing", "Swing (live)", style_is("jazz/swing"), "4-4", (90, 240), 2, ["swing"], style_is("jazz")),
    ("jazz", "jazz-gmd-medium", "Medium-fast swing (live)", style_is("jazz/mediumfast", "jazz/fast"), "4-4", (60, 260), 1, ["swing"], style_is("jazz")),
    ("jazz", "jazz-gmd-fusion", "Jazz fusion (live)", style_is("jazz/fusion"), "4-4", (60, 220), 1, ["straight"], style_is("jazz/fusion", "jazz")),
    ("jazz", "jazz-gmd-waltz", "Jazz waltz (live)", style_is("jazz"), "3-4", (60, 220), 1, ["swing"], ["W_roll", "W_toms"]),
    ("more", "funk", "Funk groove", style_head("funk"), "4-4", (75, 170), 2, ["straight"], style_head("funk")),
    ("more", "soul", "Soul groove", style_head("soul"), "4-4", (75, 170), 2, ["straight"], style_head("soul")),
    ("more", "pop", "Pop groove", style_head("pop"), "4-4", (75, 170), 2, ["straight"], style_head("pop")),
    ("more", "reggae", "Reggae groove", style_head("reggae"), "4-4", (60, 130), 2, ["straight"], style_head("reggae")),
    ("more", "hiphop", "Hip-hop groove", style_head("hiphop"), "4-4", (70, 130), 2, ["straight"], style_head("hiphop")),
    ("more", "latin", "Latin groove", style_head("latin"), "4-4", (75, 170), 2, ["straight"], style_head("latin")),
]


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


def mine(src, rows, authored_fills_render):
    """Returns the GMD-derived grooves as JSON dicts."""
    out = []
    for genre, gid, title, filt, sig, bpm_range, count, feel, fills_from in MINED:
        beats_num, _ = (int(x) for x in sig.split("-"))
        compound = sig == "6-8"
        beats = 2 if compound else beats_num               # felt beats per bar (6/8 = 2 dotted quarters)
        beat_rows = [r for r in rows if r["beat_type"] == "beat" and r["time_signature"] == sig and filt(r)]
        usable = []
        for r in beat_rows:
            try:
                ev, bt = load_events(os.path.join(src, r["midi_filename"]), beats, compound)
            except Exception as e:  # noqa
                print("skip", r["midi_filename"], e)
                continue
            if take_bars(ev, bt) >= MIN_BARS_IN_TAKE and len(ev) > 20:
                usable.append(r)
        picked = pick(usable, count, bpm_range)
        for n, r in enumerate(picked, 1):
            ev, bt = load_events(os.path.join(src, r["midi_filename"]), beats, compound)
            wins = ranked_windows(ev, bt, 2)
            start = wins[0]
            felt_bpm = float(r["bpm"]) / (1.5 if compound else 1.0)       # GMD bpm counts quarters
            bpm = int(round(felt_bpm))
            g = {
                "format": "stackr-groove", "version": 1, "id": ("%s-%02d" % (gid, n) if genre == "more" else "%s-%d" % (gid, n)) if count > 1 else gid,
                "name": ("%s %d" % (title, n) if genre == "more" else "%s %s" % (title, "ABC"[n - 1])) if count > 1 else title,
                "genre": genre, "style": r["style"], "bpm": bpm,
                "bpmMin": max(40, int(round(bpm * 0.8))), "bpmMax": min(240, int(round(bpm * 1.25))),
                "beatsPerBar": beats, "compound": compound, "feel": feel, "ppq": PPQ, "bars": 2,
                "events": slice_bars(ev, bt, start, 2),
                "source": {"dataset": "Groove MIDI Dataset", "file": r["midi_filename"], "drummer": r["drummer"],
                           "firstBar": start + 1, "licence": "CC BY 4.0"},
            }
            # variation: the next most typical, non-overlapping 2-bar window of the same take
            for w in wins[1:]:
                if abs(w - start) >= 2:
                    var = slice_bars(ev, bt, w, 2)
                    if len(var) >= 8:
                        g["variation"] = {"bars": 2, "events": var, "firstBar": w + 1}
                    break
            fills = []
            if callable(fills_from):
                cands = [f for f in rows if f["beat_type"] == "fill" and f["time_signature"] == "4-4" and fills_from(f)]
                cands.sort(key=lambda f: (f["drummer"] != r["drummer"], abs(int(f["bpm"]) - int(r["bpm"])), digest(f["midi_filename"])))
                if compound or beats != 4:
                    cands = []
                for f in cands:
                    fev, fbt = load_events(os.path.join(src, f["midi_filename"]), 4)
                    if take_bars(fev, fbt) < 1:
                        continue
                    fb = fill_bar(fev, fbt)
                    fe = slice_bars(fev, fbt, fb, 1)
                    if len(fe) >= 6 and all(x["events"] != fe for x in fills):
                        fills.append({"bars": 1, "events": fe, "source": {"file": f["midi_filename"], "bar": fb + 1}})
                    if len(fills) == 2:
                        break
            if not fills:
                # no usable GMD fill take (shuffle / blues / 6/8 / 3/4): authored fills of the matching grid
                steps = 9 if beats == 3 else (12 if (compound or "shuffle" in feel or "swing" in feel) else 16)
                if isinstance(fills_from, list):
                    names = fills_from
                else:
                    names = {9: ["W_roll", "W_toms"], 12: ["T_snare_roll", "T_tom_cascade"], 16: ["snare_build", "tom_run"]}[steps]
                fills = authored_fills_render(names, steps, bt, "%s/fills" % g["id"])
                g["fillsAuthored"] = True
            g["fills"] = fills
            out.append(g)
            print("mined", g["id"], r["midi_filename"], "bpm", bpm, "6/8" if compound else sig, "fills", len(fills), "var" if "variation" in g else "-")
    return out


def finish(g):
    """Common metadata for the index; drops helper keys."""
    g.pop("fillsAuthored", None)
    return g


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

    import random
    import author_patterns as ap_

    def authored_fills(names, steps, bar_ticks, seed):
        rng = random.Random(seed)
        return [{"bars": 1, "events": ap_.render_bars([ap_.FILLS[steps][n]], steps, bar_ticks, rng, "laid"), "name": n} for n in names]

    grooves = mine(src, rows, authored_fills) + ap_.author_all()
    order = {k: i for i, (k, _) in enumerate(GENRES)}
    names = dict(GENRES)
    # browser order: genre, then authored before mined inside Rock/Indie/Blues/Jazz (the styles the project is built around),
    # "More" keeps the dataset order
    grooves.sort(key=lambda g: (order[g["genre"]], 0 if (g["source"].get("authored") and g["genre"] != "more") else 1))

    index = []
    for g in grooves:
        finish(g)
        assert g["fills"], g["id"]
        assert g["bpmMin"] <= g["bpm"] <= g["bpmMax"], g["id"]
        with open(os.path.join(pat_dir, g["id"] + ".json"), "w") as fh:
            json.dump(g, fh, separators=(",", ":"))
        index.append({"id": g["id"], "name": g["name"], "genre": g["genre"], "genreName": names[g["genre"]], "style": g["style"],
                      "bpm": g["bpm"], "bpmMin": g["bpmMin"], "bpmMax": g["bpmMax"], "beatsPerBar": g["beatsPerBar"],
                      "compound": g["compound"], "feel": g["feel"], "bars": g["bars"], "hasFill": True,
                      "numFills": len(g["fills"]), "hasVariation": "variation" in g, "file": g["id"] + ".json",
                      "authored": bool(g["source"].get("authored")), "drummer": g["source"].get("drummer", "")})
    with open(os.path.join(pat_dir, "index.json"), "w") as fh:
        json.dump({"format": "stackr-groove-index", "version": 1, "pieces": GM_PIECES, "genres": [{"key": k, "name": n} for k, n in GENRES],
                   "grooves": index}, fh, separators=(",", ":"))
    by = {}
    for i in index:
        by.setdefault(i["genre"], [0, 0])[0 if i["authored"] else 1] += 1
    print("wrote", len(index), "grooves (authored, mined) per genre:", by)


if __name__ == "__main__":
    main()
