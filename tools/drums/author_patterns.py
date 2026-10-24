#!/usr/bin/env python3
"""Self-authored Stackr grooves (rock, indie, blues, jazz). Licensed with the project (AGPL-3.0-or-later).

Patterns are written as step grids (one string per instrument and bar) and rendered with seeded humanisation:
velocity variation, per-instrument push/pull (snare lays back, hats lean forward, ...), small timing jitter and
ghost notes. Grid meaning (`steps` per bar):

    16  16th-note grid of a simple meter (4/4: 480-tick beat -> 120-tick step)
    12  triplet grid: shuffle / swing in 4/4 (3 steps per beat), or the EIGHTH grid of 12/8 (4 felt beats x 3),
        or the 16th grid of 6/8 (2 felt beats x 6)
     9  triplet grid of 3/4 (jazz waltz)

Characters: X accent, x normal, o soft, G light ghost, g ghost, . rest.  Instrument keys:
k kick(36)  s snare(38)  x side stick(37)  h closed hat(42)  p pedal hat(44)  o open hat(46)
r ride(51)  t1 high tom(50)  t2 mid tom(47)  t3 low tom(43)  c crash(49)

Feel tags: straight / shuffle / swing / half-time. Compound meters (6/8, 9/8, 12/8) count FELT beats (dotted
quarters): 12/8 = beatsPerBar 4 + compound, BPM = dotted quarters per minute.
"""
import random

PPQ = 480
NOTE = {"k": 36, "x": 37, "s": 38, "h": 42, "t3": 43, "p": 44, "o": 46, "t2": 47, "c": 49, "t1": 50, "r": 51}
VEL = {"X": 112, "x": 90, "o": 66, "G": 46, "g": 30}

PROFILES = {
    #        mean lay (ticks, + = late) per instrument, timing sd, velocity sd
    "tight": ({"s": 2, "h": -2, "k": 0, "r": 0, "p": 0}, 2.0, 5.0),
    "rock": ({"s": 4, "h": -2, "o": -2, "k": -1, "r": -1, "t1": 1, "t2": 1, "t3": 1}, 3.0, 6.0),
    "laid": ({"s": 9, "h": 2, "k": 3, "r": 3, "p": 3, "x": 6, "o": 2}, 4.0, 7.0),
    "push": ({"s": -3, "h": -3, "k": -2, "o": -3}, 2.0, 5.0),
    "swing": ({"r": 0, "p": 2, "k": 2, "s": 3, "x": 3, "h": 1}, 3.0, 6.0),
}

# ---------------------------------------------------------------------------------------------- fill banks
FILLS = {
    16: {
        "snare_build": {"s": "o.o.o.x.x.x.XxXX"},
        "tom_run": {"s": "X.x.............", "t1": "....x.x.........", "t2": "........x.x.....", "t3": "............x.XX"},
        "snare_16ths": {"s": "oooxxxxxxxxXXXXX", "k": "X..............."},
        "tom_descend": {"t1": "x.x.x.x.........", "t2": "........x.x.....", "t3": "............x.xX", "k": "X.......X......."},
        "backbeat_stop": {"s": "........X.x.xXXX", "k": "X.....o........."},
        "kick_snare": {"k": "X..X..X.....X.X.", "s": "....X..X....X.xX"},
        "rim_build": {"x": "x.x.x.x.x.x.xxxX", "k": "X.......X......."},
    },
    12: {
        "T_snare_roll": {"s": "x.xx.xx.xXXX"},
        "T_tom_run": {"s": "X..x........", "t1": "......x.x...", "t2": ".........x.x"},
        "T_snare_triplets": {"s": "oooxxxxxxXXX", "k": "X..........."},
        "T_tom_cascade": {"t1": "xxx.........", "t2": "...xxx......", "t3": "......xxxXXX"},
        "T_shuffle_stop": {"s": "X..x..X..x.X", "k": "X.....X....."},
        "J_snare_comp": {"s": "o..x.xo..x.X", "k": "g..........g"},
        "J_tom_pickup": {"s": "g.xg.x..x.XX", "t2": ".........x..", "t3": "...........X"},
    },
    9: {
        "W_roll": {"s": "x.xx.xxXX"},
        "W_toms": {"t1": "x.x......", "t2": "...x.x...", "t3": "......xXX"},
    },
}


def _check(spec, steps):
    for key, row in spec.items():
        assert key in NOTE, key
        assert len(row) == steps, "row %r length %d != %d" % (key, len(row), steps)
        assert set(row) <= set(VEL) | {"."}, row


def render_bars(bars, steps, bar_ticks, rng, prof_name, first_bar_index=0):
    """bars: list of {instrument: string}. Returns [[tick, note, vel], ...] with absolute ticks inside the pattern."""
    lay, tsd, vsd = PROFILES[prof_name]
    step_ticks = bar_ticks / steps
    out = []
    for b, bar in enumerate(bars):
        _check(bar, steps)
        bar_gain = rng.gauss(1.0, 0.03)
        for key, row in bar.items():
            for i, ch in enumerate(row):
                if ch == ".":
                    continue
                vel = int(round(rng.gauss(VEL[ch] * bar_gain, vsd * (0.5 if ch in "gG" else 1.0))))
                vel = max(1, min(127, vel))
                jitter = rng.gauss(0.0, tsd) + lay.get(key, 0)
                tick = int(round(b * bar_ticks + i * step_ticks + jitter))
                tick = max(tick, -PPQ // 4)               # a first-beat hit may lead the downbeat a little (a pickup)
                out.append([tick, NOTE[key], vel])
    out.sort()
    return out


def groove(gid, name, genre, style, bpm, lo, hi, beats, compound, feel, prof, steps, beat, fills, variation=None, seed=1):
    bar_ticks = beats * (PPQ * 3 // 2 if compound else PPQ)
    rng = random.Random("%s/%d" % (gid, seed))
    g = {
        "format": "stackr-groove", "version": 1, "id": gid, "name": name, "genre": genre, "style": style,
        "bpm": bpm, "bpmMin": lo, "bpmMax": hi, "beatsPerBar": beats, "compound": compound, "feel": feel,
        "ppq": PPQ, "bars": len(beat), "events": render_bars(beat, steps, bar_ticks, rng, prof),
        "source": {"authored": True, "licence": "AGPL-3.0-or-later (project licence)",
                   "script": "tools/drums/author_patterns.py", "seed": seed},
    }
    if variation:
        assert len(variation) == len(beat)
        g["variation"] = {"bars": len(variation), "events": render_bars(variation, steps, bar_ticks, rng, prof)}
    g["fills"] = []
    for f in fills:
        spec = FILLS[steps][f]
        g["fills"].append({"bars": 1, "events": render_bars([spec], steps, bar_ticks, rng, prof), "name": f})
    return g


def author_all():
    G = []
    add = G.append

    # ================================================================== ROCK
    add(groove("rock-drive16", "Rock - driving 16ths", "rock", "driving 16th hats", 118, 96, 150, 4, False, ["straight"], "rock", 16,
        [{"k": "X.....o...X.....", "s": "....X.......X...", "h": "XxoxxxoxXxoxxxox"},
         {"k": "X.....o...X..X..", "s": "....X.......X..g", "h": "XxoxxxoxXxoxxxox"}],
        ["snare_build", "tom_run", "tom_descend"],
        variation=[{"k": "X..o..o...X.....", "s": "....X..g....X...", "h": "XxxxXxxxXxxxXxxx"},
                   {"k": "X.....o.o.X.....", "s": "....X.......X.xX", "h": "XxxxXxxxXxxxXxxx"}]))
    add(groove("rock-halftime", "Rock - half-time", "rock", "half-time", 88, 66, 112, 4, False, ["half-time"], "laid", 16,
        [{"k": "X.......o.X.....", "s": "........X.......", "h": "X.x.x.x.X.x.x.x."},
         {"k": "X.....o.o.X.....", "s": "........X.....g.", "h": "X.x.x.x.X.x.x.x."}],
        ["tom_run", "snare_16ths"],
        variation=[{"k": "X.......o.X.....", "s": "........X.......", "r": "x...x...x...x..."},
                   {"k": "X.....o.o.X.o...", "s": "........X.....gX", "r": "x...x...x...x.xx"}]))
    add(groove("rock-4floor", "Rock - four on the floor", "rock", "four-on-the-floor", 126, 108, 152, 4, False, ["straight"], "tight", 16,
        [{"k": "X...X...X...X...", "s": "....X.......X...", "h": "x...x...x...x...", "o": "..X...X...X...X."},
         {"k": "X...X...X...X...", "s": "....X.......X..g", "h": "x...x...x...x...", "o": "..X...X...X...X."}],
        ["snare_build", "snare_16ths", "backbeat_stop"]))
    add(groove("rock-tomgroove", "Rock - tom groove", "rock", "tom groove", 104, 84, 136, 4, False, ["straight"], "rock", 16,
        [{"k": "X.....X.X.....X.", "s": "....X.......X...", "t2": "..x.......x.....", "t3": ".....x.........x", "h": "x.x.x.x.x.x.x.x."},
         {"k": "X..X..X.X.......", "s": "....X.......X...", "t1": "......x.........", "t2": "..x.......x.....", "t3": ".............x.X", "h": "x.x.x.x.x.x.x.x."}],
        ["tom_descend", "tom_run"]))
    add(groove("rock-ballad-6-8", "Rock ballad 6/8", "rock", "ballad 6/8", 48, 40, 66, 2, True, ["straight"], "laid", 12,
        [{"k": "X.....o.....", "s": "......X.....", "h": "X.x.x.X.x.x."},
         {"k": "X.....o.o...", "s": "......X....g", "h": "X.x.x.X.x.x."}],
        ["T_snare_roll", "T_tom_cascade"],
        variation=[{"k": "X.....o.....", "s": "......X.....", "r": "X.x.x.X.x.x."},
                   {"k": "X.....o.o...", "s": "......X....g", "r": "X.x.x.X.x.x."}]))

    # ================================================================== INDIE ROCK
    add(groove("indie-motorik", "Motorik", "indie", "motorik / krautrock", 128, 112, 154, 4, False, ["straight"], "tight", 16,
        [{"k": "X.....o.X.....X.", "s": "....X.......X...", "h": "x.x.x.x.x.x.x...", "o": "..............X."},
         {"k": "X.....o.X.X.....", "s": "....X.......X...", "h": "x.x.x.x.x.x.x...", "o": "..............X."}],
        ["snare_build", "snare_16ths"],
        variation=[{"k": "X.....o.X.....X.", "s": "....X.......X...", "h": "xoxoxoxoxoxoxoxo"},
                   {"k": "X.....o.X.X.....", "s": "....X.......X..g", "h": "xoxoxoxoxoxoxoxo"}]))
    add(groove("indie-floortom", "Floor-tom drive", "indie", "floor-tom driven", 118, 96, 142, 4, False, ["straight"], "push", 16,
        [{"k": "X.......X.......", "s": "....o.......o...", "t3": "X.x.x.x.X.x.x.x."},
         {"k": "X.......X.....o.", "s": "....o.......o..g", "t3": "X.x.x.x.X.x.xxxx"}],
        ["tom_descend", "tom_run"],
        variation=[{"k": "X.......X.......", "s": "....o.......o...", "t3": "X.x.xxx.X.x.x.xx"},
                   {"k": "X.....o.X.......", "s": "....o.......o...", "t3": "X.x.x.x.X.xxx..."}]))
    add(groove("indie-dancepunk", "Dance-punk four on the floor", "indie", "dance-punk", 134, 118, 154, 4, False, ["straight"], "tight", 16,
        [{"k": "X...X...X...X...", "s": "....X..g....X..g", "h": "x...x...x...x...", "o": "..X...X...X...X."},
         {"k": "X...X...X...X...", "s": "....X..g....X.gX", "h": "x...x...x...x...", "o": "..X...X...X...X."}],
        ["snare_build", "snare_16ths"],
        variation=[{"k": "X..oX...X..oX...", "s": "....X..g....X..g", "h": "x...x...x...x...", "o": "..X...X...X...X."},
                   {"k": "X...X...X..oX..o", "s": "....X..g....X.gX", "h": "x...x...x...x...", "o": "..X...X...X...X."}]))
    add(groove("indie-shuffle", "Indie shuffle", "indie", "shuffle", 104, 84, 130, 4, False, ["shuffle"], "laid", 12,
        [{"k": "X.....X.....", "s": "...X.....X..", "h": "X.xX.xX.xX.x"},
         {"k": "X.....X..o..", "s": "...X..g..X..", "h": "X.xX.xX.xX.x"}],
        ["T_shuffle_stop", "T_snare_triplets"]))
    add(groove("indie-halftime", "Half-time indie", "indie", "half-time", 84, 66, 106, 4, False, ["half-time"], "laid", 16,
        [{"k": "X.....o...X.....", "s": "........X.......", "h": "x.x.x.x.x.x.x.x."},
         {"k": "X.....o...X..o..", "s": "........X.....g.", "h": "x.x.x.x.x.x.x.x."}],
        ["tom_run", "snare_16ths"],
        variation=[{"k": "X.....o...X.....", "s": "........X.......", "r": "x...x...x...x..."},
                   {"k": "X.....o...X.....", "s": "........X.....g.", "r": "x...x...x...x.xx"}]))
    add(groove("indie-sparse-ride", "Sparse ride groove", "indie", "sparse ride", 96, 72, 118, 4, False, ["straight"], "laid", 16,
        [{"k": "X.......o.X.....", "x": "....x.......x...", "r": "X.o.x.o.x.o.x.o."},
         {"k": "X.....o.....X...", "x": "....x.......x..o", "r": "X.o.x.o.x.o.x.o."}],
        ["snare_build", "tom_descend"]))

    # ================================================================== BLUES
    add(groove("blues-slow-12-8", "Slow blues 12/8", "blues", "slow blues", 54, 44, 70, 4, True, ["shuffle"], "laid", 12,
        [{"k": "X.....X.....", "s": "...X.....X..", "h": "XxxXxxXxxXxx"},
         {"k": "X.....X..o..", "s": "...X.....X.g", "h": "XxxXxxXxxXxx"}],
        ["T_snare_roll", "T_tom_cascade", "T_shuffle_stop"],
        variation=[{"k": "X.....X.....", "s": "...X.....X..", "r": "XxxXxxXxxXxx"},
                   {"k": "X.....X..o..", "s": "...X.....X.g", "r": "XxxXxxXxxXxx"}]))
    add(groove("blues-slow-ghost", "Slow blues 12/8 - ghost notes", "blues", "slow blues", 48, 40, 64, 4, True, ["shuffle"], "laid", 12,
        [{"k": "X..o..X..o..", "s": "...X..g..X.g", "h": "XxoXxoXxoXxo"},
         {"k": "X.....X..o.o", "s": "...X.g...X.g", "h": "XxoXxoXxoXxo"}],
        ["T_snare_roll", "T_tom_run"]))
    add(groove("blues-texas", "Texas shuffle", "blues", "medium shuffle", 112, 92, 134, 4, False, ["shuffle"], "rock", 12,
        [{"k": "X..o..X..o..", "s": "...X.....X..", "h": "X.xX.xX.xX.x"},
         {"k": "X.....X..o.o", "s": "...X.....X.g", "h": "X.xX.xX.xX.x"}],
        ["T_shuffle_stop", "T_snare_triplets", "T_tom_run"],
        variation=[{"k": "X..o..X..o..", "s": "...X.....X..", "r": "X.xX.xX.xX.x"},
                   {"k": "X.....X..o.o", "s": "...X.....X.g", "r": "X.xX.xX.xX.x"}]))
    add(groove("blues-chicago", "Chicago shuffle", "blues", "fast shuffle", 128, 108, 152, 4, False, ["shuffle"], "tight", 12,
        [{"k": "X..X..X..X..", "s": "...X.....X..", "h": "X.xX.xX.xX.x"},
         {"k": "X..X..X..X.o", "s": "...X.....X.x", "h": "X.xX.xX.xX.x"}],
        ["T_shuffle_stop", "T_snare_roll"]))
    add(groove("blues-boogie", "Boogie shuffle", "blues", "boogie", 120, 100, 146, 4, False, ["shuffle"], "rock", 12,
        [{"k": "X..X.xX..X.x", "s": "...X.....X..", "h": "X..X..X..X.."},
         {"k": "X..X..X..X.x", "s": "...X.....X.g", "h": "X.xX.xX.xX.x"}],
        ["T_snare_triplets", "T_shuffle_stop"]))
    add(groove("blues-ballad", "Blues ballad 12/8", "blues", "blues ballad", 44, 40, 58, 4, True, ["shuffle"], "laid", 12,
        [{"k": "X.....o.....", "x": "...x.....x..", "h": "oxooxooxooxo"},
         {"k": "X.....o..o..", "x": "...x.....x.o", "h": "oxooxooxooxo"}],
        ["T_snare_roll", "T_tom_cascade"]))
    add(groove("blues-slow-drag", "Minor blues slow drag", "blues", "slow drag", 62, 50, 82, 4, False, ["shuffle"], "laid", 12,
        [{"k": "X.....o..X..", "s": "...X.....X..", "h": "X.xX.xX.xX.x"},
         {"k": "X.....o.....", "s": "...X.g...X..", "h": "X.xX.xX.xX.x"}],
        ["T_snare_roll", "T_shuffle_stop"]))

    # ================================================================== JAZZ
    ride = "X..x.xX..x.x"
    add(groove("jazz-medium-swing", "Medium swing", "jazz", "swing ride", 140, 112, 184, 4, False, ["swing"], "swing", 12,
        [{"r": ride, "p": "...X.....X..", "k": "o..g..g..g..", "s": ".....g.....g"},
         {"r": ride, "p": "...X.....X..", "k": "g..g..g..g..", "s": "..g......g.g"}],
        ["J_snare_comp", "J_tom_pickup"],
        variation=[{"r": ride, "p": "...X.....X..", "k": "g..g..g..g.o", "s": "........g..g"},
                   {"r": ride, "p": "...X.....X..", "k": "o..g..g..g..", "s": ".g.......g.g"}]))
    add(groove("jazz-upswing", "Up-tempo swing", "jazz", "swing ride", 200, 168, 262, 4, False, ["swing"], "swing", 12,
        [{"r": ride, "p": "...X.....X..", "k": "g..g..g..g..", "s": "..........g."},
         {"r": ride, "p": "...X.....X..", "k": "g..g..g..g..", "s": ".....g......"}],
        ["J_snare_comp", "J_tom_pickup"]))
    add(groove("jazz-brush-ballad", "Brushes-style ballad", "jazz", "ballad", 64, 50, 86, 4, False, ["swing"], "laid", 12,
        [{"s": "G.gG.gG.gG.g", "p": "...x.....x..", "k": "g..........."},
         {"s": "G.gG.gG.gG.g", "p": "...x.....x..", "k": "g.....g....."}],
        ["J_snare_comp"]))
    add(groove("jazz-waltz", "Jazz waltz", "jazz", "waltz", 150, 116, 192, 3, False, ["swing"], "swing", 9,
        [{"r": "X..x.xx..", "p": "...X..X..", "k": "g........", "s": "......g.."},
         {"r": "X..x.xx..", "p": "...X..X..", "k": "g........", "s": "..g......"}],
        ["W_roll", "W_toms"]))
    add(groove("jazz-bossa", "Bossa nova", "jazz", "bossa nova", 128, 100, 164, 4, False, ["straight"], "laid", 16,
        [{"h": "x.x.x.x.x.x.x.x.", "x": "X..x..x...x.x...", "k": "X.....X.X.....X."},
         {"h": "x.x.x.x.x.x.x.x.", "x": "X..x..x...x.x...", "k": "X.....X.X.....X."}],
        ["rim_build", "snare_build"]))
    add(groove("jazz-latin", "Latin jazz", "jazz", "latin jazz", 150, 120, 196, 4, False, ["straight"], "swing", 16,
        [{"r": "x.x.x.x.x.x.x.x.", "x": "X..x...x..x.x...", "p": "x...x...x...x...", "k": "X.....X.X.....X."},
         {"r": "x.x.x.x.x.x.x.x.", "x": "X..x...x..x.x...", "p": "x...x...x...x...", "k": "X.....X.X..o..X."}],
        ["rim_build", "tom_run"]))
    return G
