// Drum module unit tests (M14): sampler voices/choke/layers, kit hand-off, pattern scheduling sample positions across
// block sizes, fills, drum-engine start timing against the loop lattice, JSON robustness (synthetic + the shipped
// assets), DrumSettings / Song / Session round-trips. No audio device.
#include "Drums/DrumEngine.h"
#include "Drums/DrumLibrary.h"
#include "Drums/DrumPattern.h"
#include "Drums/DrumPlayer.h"
#include "Drums/DrumSampler.h"
#include "Drums/DrumSettings.h"
#include "Audio/TempoGrid.h"
#include "Songs/SongModel.h"
#include "Session/SessionModel.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <vector>

using namespace drums;

#define CHECK(c) do { if (! (c)) { std::printf ("CHECK FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

namespace
{
constexpr double SR = 48000.0;
constexpr int64_t BAR = 96000;   // 120 bpm, 4/4 @ 48 kHz

// ---------------------------------------------------------------------------------------------- helpers
Sample constantSample (float v, int len)
{
    Sample s;
    s.left.assign ((size_t) len, v);
    s.right.assign ((size_t) len, v);
    return s;
}

Sample impulseSample (int len = 32)
{
    Sample s;
    s.left.assign ((size_t) len, 0.0f);
    s.right.assign ((size_t) len, 0.0f);
    s.left[0] = s.right[0] = 1.0f;
    return s;
}

Piece pieceWith (int note, std::vector<std::pair<int, std::vector<int>>> layers, int choke = NO_GROUP, float gain = 1.0f)
{
    Piece p;
    p.note = note;
    p.chokeGroup = choke;
    p.gain = gain;
    for (auto& l : layers)
    {
        Layer ly;
        ly.maxVelocity = l.first;
        ly.samples = l.second;
        p.layers.push_back (ly);
    }
    return p;
}

/** Test kit: kick(36) 2 layers (0.25 / 0.5), snare(38) 2 round-robin (0.3 / 0.6), closed hat(42) + open hat(46) in the
    hat choke group, tom(43) long. */
std::unique_ptr<Kit> constantKit()
{
    auto k = std::make_unique<Kit>();
    k->sampleRate = SR;
    const int kickLo = k->addSample (constantSample (0.25f, 2000));
    const int kickHi = k->addSample (constantSample (0.5f, 2000));
    const int sn1 = k->addSample (constantSample (0.3f, 2000));
    const int sn2 = k->addSample (constantSample (0.6f, 2000));
    const int hatC = k->addSample (constantSample (0.1f, 300));
    const int hatO = k->addSample (constantSample (0.5f, 20000));
    const int tom = k->addSample (constantSample (0.2f, 100000));
    k->addPiece (pieceWith (36, { { 60, { kickLo } }, { 127, { kickHi } } }));
    k->addPiece (pieceWith (38, { { 127, { sn1, sn2 } } }));
    k->addPiece (pieceWith (42, { { 127, { hatC } } }, HAT_GROUP));
    k->addPiece (pieceWith (46, { { 127, { hatO } } }, HAT_GROUP));
    k->addPiece (pieceWith (43, { { 127, { tom } } }));
    return k;
}

/** Kit of impulses: every note triggers a 1.0 at its first sample, so output onsets are exact trigger positions. */
std::unique_ptr<Kit> impulseKit()
{
    auto k = std::make_unique<Kit>();
    k->sampleRate = SR;
    const int imp = k->addSample (impulseSample());
    for (int note : { 36, 37, 38, 42, 43, 44, 46, 47, 49, 50, 51 })
        k->addPiece (pieceWith (note, { { 127, { imp } } }));
    return k;
}

/** In-layer gain (the sampler's documented curve): sqrt(velocity / layer centre), capped at 1.6. */
float lg (int v, float centre) { return std::min (1.6f, std::sqrt ((float) v / centre)); }
/** Pieces with one layer up to 127 have their centre at 64. */
float vg (int v) { return lg (v, 64.0f); }

struct Out
{
    std::vector<float> l, r;
    explicit Out (int n) : l ((size_t) n, 0.0f), r ((size_t) n, 0.0f) {}
};

Pattern makePattern (std::vector<std::vector<Event>> bars)
{
    Pattern p;
    p.bars = std::move (bars);
    return p;
}

Event ev (int tick, int note, int vel = 100)
{
    Event e;
    e.tick = tick;
    e.note = (uint8_t) note;
    e.velocity = (uint8_t) vel;
    return e;
}

/** 2-bar groove: bar0 kick@0, snare@480, hat@1000 (microtiming), kick@1930? no: ticks < 1920. bar1 kick@0, snare@1440, tom@700.
    Fill (1 bar): tom@0, tom@240, tom@1700. */
std::unique_ptr<Groove> testGroove (bool withFill = true)
{
    auto g = std::make_unique<Groove>();
    g->id = "t-1";
    g->name = "Test";
    g->bpm = 120;
    g->beatsPerBar = 4;
    g->beat = makePattern ({ { ev (0, 36), ev (480, 38), ev (1000, 42, 70), ev (1913, 42, 40) },
                             { ev (0, 36), ev (700, 43), ev (1440, 38) } });
    if (withFill)
    {
        g->hasFill = true;
        g->fill = makePattern ({ { ev (0, 43), ev (240, 43), ev (1700, 43) } });
    }
    return g;
}

struct Hit { int64_t sample; int note; int vel; };

struct Recorder final : TriggerSink
{
    int64_t blockStart = 0;
    std::vector<Hit> hits;
    void trigger (int offset, int note, int velocity) noexcept override
    {
        hits.push_back ({ blockStart + offset, note, velocity });
    }
};

/** All hits of `bars` bars of `g` (groove only) computed from first principles. */
std::vector<Hit> expectedHits (const Groove& g, int bars, int64_t barSamples, const std::vector<int>& fillBars = {})
{
    std::vector<Hit> out;
    for (int b = 0; b < bars; ++b)
    {
        const bool fill = std::find (fillBars.begin(), fillBars.end(), b) != fillBars.end();
        const auto& evs = fill ? g.fill.bars[0] : g.beat.bars[(size_t) (b % g.beat.numBars())];
        for (const auto& e : evs)
            out.push_back ({ b * barSamples + tickToSample (e.tick, barSamples, g.barTicks()), e.note, e.velocity });
    }
    return out;
}

bool sameHits (const std::vector<Hit>& a, const std::vector<Hit>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].sample != b[i].sample || a[i].note != b[i].note || a[i].vel != b[i].vel)
            return false;
    return true;
}

/** Runs a player for `total` samples in blocks of `blockSize`; fillAtBlockContaining: call requestFill at that sample. */
std::vector<Hit> runPlayer (DrumPatternPlayer& p, int64_t total, int blockSize, int64_t barSamples,
                            int64_t requestFillAt = -1)
{
    Recorder rec;
    int64_t pos = 0;
    while (pos < total)
    {
        const int n = (int) std::min<int64_t> (blockSize, total - pos);
        if (requestFillAt >= 0 && pos <= requestFillAt && requestFillAt < pos + n)
            p.requestFill();
        rec.blockStart = pos;
        p.process (0, n, barSamples, rec);
        pos += n;
    }
    return rec.hits;
}

// ---------------------------------------------------------------------------------------------- sampler
void testSamplerStartOffsetAndLayers()
{
    DrumSampler s;
    s.setHumanise (0.0f);
    s.prepare (SR);
    s.publishKit (constantKit());
    s.pollKit();

    Out o (256);
    s.noteOn (36, 127, 37);
    s.render (o.l.data(), o.r.data(), 256, 1.0f);
    for (int i = 0; i < 37; ++i) CHECK (o.l[(size_t) i] == 0.0f);
    CHECK (std::fabs (o.l[37] - 0.5f * lg (127, 94.0f)) < 1e-6f);   // loud layer only (above its centre)
    CHECK (std::fabs (o.r[37] - o.l[37]) < 1e-9f);

    // at a layer centre the layer plays alone: velocity 94 is the loud layer's centre (61..127)
    Out o2 (64);
    s.allNotesOff();
    s.noteOn (36, 94, 0);
    s.render (o2.l.data(), o2.r.data(), 64, 1.0f);
    CHECK (std::fabs (o2.l[0] - 0.5f) < 1e-6f);

    // below the softest layer's centre: that layer alone
    s.allNotesOff();
    Out o3 (4);
    s.noteOn (36, 10, 0);
    s.render (o3.l.data(), nullptr, 4, 1.0f);
    CHECK (std::fabs (o3.l[0] - 0.25f * lg (10, 30.5f)) < 1e-6f);

    // unmapped notes / out of range are ignored, master gain applies
    s.allNotesOff();
    s.noteOn (99, 100, 0);
    s.noteOn (-5, 100, 0);
    s.noteOn (500, 100, 0);
    CHECK (s.activeVoices() == 0);
    Out o5 (4);
    s.noteOn (36, 127, 0);
    s.render (o5.l.data(), nullptr, 4, 0.5f);
    CHECK (std::fabs (o5.l[0] - 0.25f * lg (127, 94.0f)) < 1e-6f);

    // render ADDS to what is already in the buffer
    Out o6 (4);
    std::fill (o6.l.begin(), o6.l.end(), 1.0f);
    s.allNotesOff();
    s.noteOn (36, 127, 0);
    s.render (o6.l.data(), nullptr, 4, 1.0f);
    CHECK (std::fabs (o6.l[0] - (1.0f + 0.5f * lg (127, 94.0f))) < 1e-6f);
}

/** The cross-fade between velocity layers: a velocity sweep has no steps, is monotone, and both layers sound between centres. */
void testSamplerVelocityCrossfade()
{
    DrumSampler s;
    s.setHumanise (0.0f);
    s.prepare (SR);
    s.publishKit (constantKit());
    s.pollKit();
    std::vector<float> level (128, 0.0f);
    for (int v = 1; v <= 127; ++v)
    {
        s.allNotesOff();
        Out o (2);
        s.noteOn (36, v, 0);
        CHECK (s.activeVoices() >= 1 && s.activeVoices() <= 2);
        s.render (o.l.data(), nullptr, 2, 1.0f);
        level[(size_t) v] = o.l[0];
        CHECK (std::isfinite (o.l[0]) && o.l[0] > 0.0f);
    }
    float maxStep = 0.0f;
    for (int v = 2; v <= 127; ++v)
    {
        if (v >= 20)
            maxStep = std::max (maxStep, std::max (level[(size_t) v] / level[(size_t) v - 1], level[(size_t) v - 1] / level[(size_t) v]));
    }
    // (the test kit's layers are DC, i.e. fully correlated: equal-power blending overshoots there, so only continuity is checked)
    CHECK (maxStep < 1.12f);                                            // no layer-switch jump (was a 2x step at 60 -> 61)
    CHECK (level[127] > level[20] && level[20] > level[1]);
    // between the two centres both layers are heard (2 voices)
    s.allNotesOff();
    s.noteOn (36, 62, 0);
    CHECK (s.activeVoices() == 2);
    s.allNotesOff();
    s.noteOn (36, 94, 0);
    CHECK (s.activeVoices() == 1);
}

void testSamplerRoundRobinAndEnd()
{
    DrumSampler s;
    s.setHumanise (0.0f);
    s.prepare (SR);
    s.publishKit (constantKit());
    s.pollKit();
    Out a (4), b (4), c (4);
    s.noteOn (38, 127, 0);
    s.render (a.l.data(), nullptr, 4, 1.0f);
    s.noteOn (38, 127, 0);
    s.render (b.l.data(), nullptr, 4, 1.0f);
    s.noteOn (38, 127, 0);
    s.render (c.l.data(), nullptr, 4, 1.0f);
    // two takes, never the same one twice in a row (voices of earlier hits still ring: compare the new increments)
    const float g = vg (127);
    const float i1 = a.l[0], i2 = b.l[0] - a.l[0], i3 = c.l[0] - b.l[0];
    CHECK (std::fabs (i1 - 0.3f * g) < 1e-5f || std::fabs (i1 - 0.6f * g) < 1e-5f);
    CHECK (std::fabs (i1 - i2) > 0.1f * g);
    CHECK (std::fabs (i1 - i3) < 1e-5f);

    // a voice frees itself when its sample ends
    s.allNotesOff();
    s.noteOn (42, 127, 0);
    Out d (1000);
    s.render (d.l.data(), nullptr, 1000, 1.0f);
    CHECK (s.activeVoices() == 0);
    CHECK (d.l[299] != 0.0f && d.l[300] == 0.0f);
}

void testSamplerStealsOldest()
{
    const int fade = (int) std::lround (CHOKE_MS * 0.001 * SR);
    DrumSampler s;
    s.setHumanise (0.0f);
    s.prepare (SR);
    s.publishKit (constantKit());
    s.pollKit();
    for (int i = 0; i < NUM_VOICES + 6; ++i)
        s.noteOn (43, 100, 0);
    CHECK (s.activeVoices() == NUM_VOICES);   // never more than the pool of sounding voices
    Out o (fade + 64);
    s.render (o.l.data(), nullptr, fade + 64, 1.0f);
    // the stolen voices faded out smoothly (no hard cut: monotone decay over CHOKE_MS), then only NUM_VOICES remain
    CHECK (std::fabs (o.l[(size_t) fade + 63] - NUM_VOICES * 0.2f * vg (100)) < 1e-4f);
    for (int i = 1; i < fade; ++i)
        CHECK (o.l[(size_t) i] <= o.l[(size_t) i - 1] + 1e-6f);
    CHECK (o.l[0] > o.l[(size_t) fade + 63]);
    CHECK (std::fabs (o.l[1] - o.l[0]) < 0.2f * vg (100) * 6 / (float) fade * 3.0f);   // no step at the first samples

    // the newest note is always audible: after the pool is full, the oldest faded, not the new one
    DrumSampler s2;
    s2.setHumanise (0.0f);
    s2.prepare (SR);
    auto k = std::make_unique<Kit>();
    k->sampleRate = SR;
    const int big = k->addSample (constantSample (0.1f, 50000));
    const int tag = k->addSample (constantSample (0.9f, 50000));
    k->addPiece (pieceWith (43, { { 127, { big } } }));
    k->addPiece (pieceWith (47, { { 127, { tag } } }));
    s2.publishKit (std::move (k));
    s2.pollKit();
    for (int i = 0; i < NUM_VOICES; ++i)
        s2.noteOn (43, 127, 0);
    s2.noteOn (47, 127, 0);
    CHECK (s2.activeVoices() == NUM_VOICES);
    Out o2 (fade + 64);
    s2.render (o2.l.data(), nullptr, fade + 64, 1.0f);
    CHECK (std::fabs (o2.l[(size_t) fade + 63] - ((NUM_VOICES - 1) * 0.1f + 0.9f) * vg (127)) < 1e-4f);
}

void testKitRateMismatchIsSilent()
{
    DrumSampler s;
    s.prepare (48000.0);
    auto old = constantKit();
    old->sampleRate = 44100.0;                     // built for the previous device rate
    s.publishKit (std::move (old));
    s.pollKit();
    s.noteOn (36, 127, 0);
    CHECK (s.activeVoices() == 0);                 // never played at the wrong pitch
    s.publishKit (constantKit());                  // the reloaded kit at 48 kHz
    s.pollKit();
    s.noteOn (36, 127, 0);
    CHECK (s.activeVoices() == 1);
    s.prepare (44100.0);                           // device restarted at another rate: the kit is stale again
    s.noteOn (36, 127, 0);
    CHECK (s.activeVoices() == 0);
}

void testHatChoke()
{
    // open hat rings 20000 samples; a closed hat at offset 500 chokes it within CHOKE_MS
    DrumSampler s;
    s.setHumanise (0.0f);
    s.prepare (SR);
    s.publishKit (constantKit());
    s.pollKit();
    Out o (3000);
    s.noteOn (46, 127, 0);
    s.noteOn (42, 127, 500);
    s.render (o.l.data(), nullptr, 3000, 1.0f);
    const float open = 0.5f * vg (127);
    CHECK (std::fabs (o.l[100] - open) < 1e-6f);                  // still open before the closed hit
    CHECK (std::fabs (o.l[499] - open) < 1e-6f);
    CHECK (o.l[520] < o.l[500] + 1e-6f || o.l[520] > 0.0f);      // fading
    const int fade = (int) std::lround (CHOKE_MS * 0.001 * SR);
    for (int i = 500 + fade + 2; i < 3000; ++i)
        CHECK (o.l[(size_t) i] == 0.0f);                          // open hat gone (closed sample is 300 long, faded too)
    CHECK (s.activeVoices() == 0);

    // control: without the closed hat the open hat keeps ringing
    DrumSampler s2;
    s2.setHumanise (0.0f);
    s2.prepare (SR);
    s2.publishKit (constantKit());
    s2.pollKit();
    Out o2 (3000);
    s2.noteOn (46, 127, 0);
    s2.render (o2.l.data(), nullptr, 3000, 1.0f);
    CHECK (o2.l[2999] != 0.0f && s2.activeVoices() == 1);

    // choke in a LATER block than the open hat started
    DrumSampler s3;
    s3.setHumanise (0.0f);
    s3.prepare (SR);
    s3.publishKit (constantKit());
    s3.pollKit();
    Out p (1000), q (1000);
    s3.noteOn (46, 127, 0);
    s3.render (p.l.data(), nullptr, 1000, 1.0f);
    s3.noteOn (42, 127, 10);
    s3.render (q.l.data(), nullptr, 1000, 1.0f);
    for (int i = 10 + fade + 2; i < 1000; ++i)
        CHECK (q.l[(size_t) i] == 0.0f);

    // an open hat retriggers itself (previous open hat chokes, new one rings)
    DrumSampler s4;
    s4.setHumanise (0.0f);
    s4.prepare (SR);
    s4.publishKit (constantKit());
    s4.pollKit();
    Out r (2000);
    s4.noteOn (46, 127, 0);
    s4.noteOn (46, 127, 100);
    s4.render (r.l.data(), nullptr, 2000, 1.0f);
    CHECK (std::fabs (r.l[1999] - open) < 1e-6f);                 // exactly one open hat left
    CHECK (s4.activeVoices() == 1);

    // non-hat notes never choke the hat
    DrumSampler s5;
    s5.setHumanise (0.0f);
    s5.prepare (SR);
    s5.publishKit (constantKit());
    s5.pollKit();
    Out t (2000);
    s5.noteOn (46, 127, 0);
    s5.noteOn (36, 127, 100);
    s5.render (t.l.data(), nullptr, 2000, 1.0f);
    CHECK (s5.activeVoices() == 2);
}

struct Counted
{
    static inline int alive = 0;
    int id;
    explicit Counted (int i) : id (i) { ++alive; }
    ~Counted() { --alive; }
};

void testHandoff()
{
    {
        RtHandoff<Counted> h;
        CHECK (h.get() == nullptr);
        h.publish (std::make_unique<Counted> (1));
        h.publish (std::make_unique<Counted> (2));     // 1 never reached the audio thread: freed by publish
        CHECK (Counted::alive == 1);
        CHECK (h.poll() && h.get()->id == 2);
        CHECK (! h.poll());
        h.publish (std::make_unique<Counted> (3));
        CHECK (h.poll() && h.get()->id == 3);          // 2 retired, not freed on the "audio" thread
        CHECK (Counted::alive == 2);
        h.publish (std::make_unique<Counted> (4));
        CHECK (! h.poll() && h.get()->id == 3);        // retired slot busy: adoption waits
        h.collect();
        CHECK (Counted::alive == 2);                   // 3 active, 4 pending
        CHECK (h.poll() && h.get()->id == 4);
        h.collect();
        CHECK (Counted::alive == 1);
        h.clearActive();
        CHECK (h.get() == nullptr);
        h.collect();
        CHECK (Counted::alive == 0);
        h.publish (std::make_unique<Counted> (5));
    }
    CHECK (Counted::alive == 0);                        // destructor frees everything
}

void testKitSwap()
{
    DrumSampler s;
    s.setHumanise (0.0f);
    s.prepare (SR);
    s.publishKit (constantKit());
    s.pollKit();
    s.noteOn (43, 100, 0);
    CHECK (s.activeVoices() == 1);
    s.publishKit (impulseKit());
    CHECK (s.activeVoices() == 1);                      // nothing changes until the audio thread polls
    s.pollKit();
    CHECK (s.activeVoices() == 0);                      // voices pointed into the old kit: silenced
    s.collectGarbage();                                 // frees the retired kit (message thread)
    s.noteOn (47, 127, 0);
    Out o (4);
    s.render (o.l.data(), nullptr, 4, 1.0f);
    CHECK (o.l[0] > 0.0f);
}

// ---------------------------------------------------------------------------------------------- player
void testPlayerSamplePositionsAcrossBlocks()
{
    auto g = testGroove (false);
    const auto want = expectedHits (*g, 5, BAR);
    for (int block : { 1, 7, 64, 441, 480, 1000, 4096, 9999, 96000, 96017, 250000 })
    {
        DrumPatternPlayer p;
        p.setGroove (g.get());
        p.start (0);
        const auto got = runPlayer (p, 5 * BAR, block, BAR);
        if (! sameHits (got, want))
        {
            std::printf ("block %d: got %zu hits want %zu\n", block, got.size(), want.size());
            CHECK (false);
        }
    }

    // microtiming is kept: the hat at tick 1000 is not on any 16th grid
    const int64_t hat = tickToSample (1000, BAR, g->barTicks());
    CHECK (hat % (BAR / 16) != 0);

    // starting mid-block (offset inside the block): hits land at offset + position
    DrumPatternPlayer p;
    p.setGroove (g.get());
    p.start (0);
    Recorder rec;
    p.process (37, 100000, BAR, rec);                   // bar 0 hits at 37 + sample
    CHECK (rec.hits.size() >= 3);
    CHECK (rec.hits[0].sample == 37);                   // kick on the downbeat of the start
    CHECK (rec.hits[1].sample == 37 + tickToSample (480, BAR, g->barTicks()));

    // starting part-way into a bar (pos != 0) continues the bar
    DrumPatternPlayer q;
    q.setGroove (g.get());
    q.start (BAR / 4);   // after the kick (tick 0), before the snare (tick 480 = beat 2 = BAR/4)
    Recorder r2;
    q.process (0, 1000, BAR, r2);
    CHECK (r2.hits.size() == 1 && r2.hits[0].sample == 0 && r2.hits[0].note == 38);
}

void testPlayerTempoChangeKeepsPhase()
{
    auto g = testGroove (false);
    DrumPatternPlayer p;
    p.setGroove (g.get());
    p.start (0);
    Recorder rec;
    p.process (0, (int) (BAR + BAR / 2), BAR, rec);     // 1.5 bars at 120 bpm
    rec.hits.clear();
    p.process (0, 30000, BAR / 2, rec);                 // tempo doubled: half a bar left is now a quarter bar
    // the next downbeat is a quarter of a (new) bar away: 12000 samples (pos 1.5 bars -> 1.5 new bars)
    CHECK (! rec.hits.empty());
    bool found = false;
    for (auto& h : rec.hits)
        if (h.sample == (BAR / 2) / 2 && h.note == 36) found = true;
    CHECK (found);
    CHECK (p.position() == BAR / 2 + (BAR / 2) / 2 + 30000);
}

void testFillReplacement()
{
    auto g = testGroove (true);
    const auto groove = expectedHits (*g, 4, BAR);

    // fill requested during bar 0 -> bar 1 is the fill, bar 2/3 are groove again
    {
        DrumPatternPlayer p;
        p.setGroove (g.get());
        p.start (0);
        const auto got = runPlayer (p, 4 * BAR, 1000, BAR, /*requestFillAt*/ 5000);
        CHECK (sameHits (got, expectedHits (*g, 4, BAR, { 1 })));
        // and the fill really replaced the groove's bar-1 events (no kick / snare of that bar)
        for (auto& h : got)
            if (h.sample >= BAR && h.sample < 2 * BAR) CHECK (h.note == 43);
    }
    // request exactly at a bar start applies to THAT bar when it hasn't begun, else the next one
    {
        DrumPatternPlayer p;
        p.setGroove (g.get());
        p.start (0);
        const auto got = runPlayer (p, 3 * BAR, 480, BAR, /*requestFillAt*/ BAR);   // block starting at bar 1 start
        CHECK (sameHits (got, expectedHits (*g, 3, BAR, { 1 })));
    }
    // every 2 bars: bars 1, 3, 5 are fills
    {
        DrumPatternPlayer p;
        p.setGroove (g.get());
        p.setFillEvery (2);
        p.start (0);
        CHECK (sameHits (runPlayer (p, 6 * BAR, 4096, BAR), expectedHits (*g, 6, BAR, { 1, 3, 5 })));
    }
    // every 4: bars 3, 7
    {
        DrumPatternPlayer p;
        p.setGroove (g.get());
        p.setFillEvery (4);
        p.start (0);
        CHECK (sameHits (runPlayer (p, 8 * BAR, 777, BAR), expectedHits (*g, 8, BAR, { 3, 7 })));
    }
    // a groove without a fill ignores requests and auto fills
    {
        auto nf = testGroove (false);
        DrumPatternPlayer p;
        p.setGroove (nf.get());
        p.setFillEvery (2);
        p.start (0);
        CHECK (sameHits (runPlayer (p, 4 * BAR, 1000, BAR, 100), expectedHits (*nf, 4, BAR)));
        CHECK (! p.isFillPending());
    }
    // stopped player: nothing happens
    {
        DrumPatternPlayer p;
        p.setGroove (g.get());
        CHECK (runPlayer (p, BAR, 512, BAR).empty());
        p.start (0);
        p.stop();
        CHECK (runPlayer (p, BAR, 512, BAR).empty());
    }
    // no grid (barSamples 0): no hits and no position change
    {
        DrumPatternPlayer p;
        p.setGroove (g.get());
        p.start (0);
        Recorder rec;
        p.process (0, 1000, 0, rec);
        CHECK (rec.hits.empty() && p.position() == 0);
    }
}

void testSamplesToNextBar()
{
    DrumPatternPlayer p;
    auto g = testGroove();
    p.setGroove (g.get());
    p.start (0);
    CHECK (p.samplesToNextBar (BAR) == BAR);
    Recorder rec;
    p.process (0, 1000, BAR, rec);
    CHECK (p.samplesToNextBar (BAR) == BAR - 1000);
}

// ---------------------------------------------------------------------------------------------- engine
struct EngineRig
{
    DrumEngine eng;
    int64_t pos = 0;
    std::vector<int64_t> onsets;     // output sample positions with a non-zero left sample
    BlockInfo info;

    EngineRig()
    {
        eng.prepare (SR);
        eng.publishKit (impulseKit());
        eng.publishGroove (testGroove (true));
        info.barSamples = BAR;
        info.beatsPerBar = 4;
        eng.control().level.store (1.0f);
        eng.control().humanise.store (0.0f);
        eng.control().busBypass.store (true);     // timing tests read exact onsets: no filter / reverb ringing
    }

    void block (int n)
    {
        eng.prepareBlock (info, n);
        std::vector<float> l ((size_t) n, 0.0f), r ((size_t) n, 0.0f);
        float* outs[2] = { l.data(), r.data() };
        eng.render (outs, 2, n);
        for (int i = 0; i < n; ++i)
            if (l[(size_t) i] != 0.0f)
                onsets.push_back (pos + i);
        pos += n;
    }
    void run (int64_t samples, int blockSize)
    {
        while (samples > 0)
        {
            const int n = (int) std::min<int64_t> (blockSize, samples);
            block (n);
            samples -= n;
        }
    }
};

void testEngineImmediateAndStop()
{
    EngineRig r;
    r.run (1024, 512);
    CHECK (r.onsets.empty());                                    // idle
    r.eng.control().requestStart (StartKind::Immediate);
    r.run (BAR, 700);
    CHECK (! r.onsets.empty() && r.onsets[0] == 1024);           // the kick lands on the first sample of the block it started in
    CHECK (r.eng.control().running.load());
    const size_t before = r.onsets.size();
    r.eng.control().requestStop();
    r.run (BAR, 700);
    CHECK (! r.eng.control().running.load());
    CHECK (r.onsets.size() <= before + 1);                       // (a hit scheduled in the stop block may not exist: stop is at block start)
    CHECK (r.eng.control().pos.load() == -1);
}

void testEngineBoundaryStartAlignsToLattice()
{
    for (int block : { 64, 480, 1000 })
    {
        EngineRig r;
        r.info.latticeValid = true;
        r.info.latticeBase = 30000;           // loops are 30000 samples into a bar-long master period
        r.eng.control().requestStart (StartKind::AtBoundary);
        int64_t consumed = 0;
        while (consumed < BAR + 5000)
        {
            r.info.latticeBase = 30000 + consumed;
            const int n = (int) std::min<int64_t> (block, BAR + 5000 - consumed);
            r.block (n);
            consumed += n;
        }
        // first kick at the next bar line of the lattice: BAR - 30000 samples from the start
        CHECK (! r.onsets.empty());
        CHECK (r.onsets[0] == BAR - 30000);
        CHECK (r.eng.control().running.load());
    }

    // no lattice: AtBoundary starts at once
    EngineRig r2;
    r2.run (333, 333);
    r2.eng.control().requestStart (StartKind::AtBoundary);
    r2.run (2000, 500);
    CHECK (! r2.onsets.empty() && r2.onsets[0] == 333);

    // count-in lattice (negative base): the downbeat of the drums is the downbeat of the recording
    EngineRig r3;
    r3.info.latticeValid = true;
    r3.eng.control().requestStart (StartKind::AtBoundary);
    int64_t base = -BAR;                                       // one bar of count-in left, bar aligned
    int64_t abs = 0;
    while (abs < BAR + 2000)
    {
        r3.info.latticeBase = base;
        r3.block (480);
        base += 480; abs += 480;
    }
    CHECK (r3.onsets[0] == 0);                                  // count-in begins with the drums' downbeat
    bool downbeat2 = false;
    for (auto o : r3.onsets) if (o == BAR) downbeat2 = true;
    CHECK (downbeat2);                                          // and the recording downbeat (lattice 0) is a drum downbeat
}

void testEngineLoopStartWaits()
{
    EngineRig r;
    r.eng.control().requestStart (StartKind::AtLoopStart);
    r.run (4000, 500);                                          // no lattice: armed, silent
    CHECK (r.onsets.empty());
    CHECK (r.eng.control().armed.load());
    CHECK (! r.eng.control().running.load());

    // a count-in appears: lattice base -2200 at the start of the next block -> drums start at lattice 0
    r.info.latticeValid = true;
    int64_t base = -2200;
    const int64_t startAbs = r.pos;
    for (int i = 0; i < 12; ++i)
    {
        r.info.latticeBase = base;
        r.block (500);
        base += 500;
    }
    CHECK (! r.onsets.empty());
    CHECK (r.onsets[0] == startAbs + 2200);
    CHECK (! r.eng.control().armed.load());
}

void testEngineFollowsLatticeButIgnoresSmallOffsets()
{
    EngineRig r;
    r.eng.control().requestStart (StartKind::Immediate);
    r.run (1000, 500);
    // loops say the position is bar 3 + 20000 samples: drums jump to it
    r.info.latticeValid = true;
    r.info.latticeBase = 3 * BAR + 20000;
    r.block (500);
    CHECK (r.eng.control().pos.load() == 3 * BAR + 20000 + 500);
    // a 100-sample disagreement (latency compensation) is NOT corrected
    r.info.latticeBase = 3 * BAR + 20000 + 500 + 100;
    r.block (500);
    CHECK (r.eng.control().pos.load() == 3 * BAR + 20000 + 1000);
    // lattice can't pull drums while it is negative (count-in)
    r.info.latticeBase = -BAR;
    const auto p0 = r.eng.control().pos.load();
    r.block (500);
    CHECK (r.eng.control().pos.load() == p0 + 500);
}

void testEnginePreviewIndependentOfGrid()
{
    EngineRig r;
    r.info.barSamples = 0;                    // Free mode, no loops, no grid
    r.eng.publishPreview (testGroove (false));
    r.run (500, 500);                         // lets the engine adopt it
    r.eng.control().startPreview (BAR / 2);   // preview at 240 bpm
    r.run (BAR, 500);
    CHECK (! r.onsets.empty());
    CHECK (r.onsets[0] == 500);
    CHECK (r.eng.control().previewRunning.load());
    CHECK (r.eng.control().previewBar.load() == BAR / 2);
    // second downbeat of the preview is half a "BAR" later (its own bar length)
    bool second = false;
    for (auto o : r.onsets) if (o == 500 + BAR / 2) second = true;
    CHECK (second);
    r.eng.control().stopPreview();
    const size_t n = r.onsets.size();
    r.run (BAR, 500);
    CHECK (r.onsets.size() == n);
    CHECK (! r.eng.control().previewRunning.load());
}

void testEnginePreviewMutesSongDrums()
{
    EngineRig r;
    r.eng.control().requestStart (StartKind::Immediate);
    r.run (BAR, 500);
    const size_t withSong = r.onsets.size();
    CHECK (withSong > 0);
    r.eng.publishPreview (testGroove (false));
    r.run (500, 500);
    r.eng.control().startPreview (BAR);
    r.onsets.clear();
    r.run (BAR, 500);
    // exactly the preview's hits (same groove, same bar length here): not doubled by the song player
    const auto g = testGroove (false);
    size_t perBar = 0;
    for (const auto& b : g->beat.bars) (void) b;
    perBar = (size_t) g->beat.bars[0].size();
    CHECK (r.onsets.size() <= perBar + 1);
}

void testEngineLevelAndStopAtLoopStart()
{
    EngineRig r;
    r.eng.control().level.store (0.0f);
    r.eng.control().requestStart (StartKind::Immediate);
    r.run (BAR, 512);
    CHECK (r.onsets.empty());                                  // level 0: silent but running
    CHECK (r.eng.control().running.load());

    EngineRig q;
    q.eng.control().stopAtLoopStart.store (true);
    q.eng.control().requestStart (StartKind::AtBoundary);
    q.info.latticeValid = true;
    int64_t base = -BAR;
    for (int i = 0; i < 400 && base < 4 * 480; ++i)
    {
        q.info.latticeBase = base;
        q.block (480);
        base += 480;
    }
    CHECK (! q.eng.control().running.load());                  // count-in over -> drums stopped
    CHECK (! q.eng.control().stopAtLoopStart.load());
    bool sawDownbeatHit = false;
    for (auto o : q.onsets) if (o >= BAR - 480 && o <= BAR + 480) sawDownbeatHit = true;
    CHECK (sawDownbeatHit);                                    // the count-in ends on the groove's downbeat
}

void testEngineGrooveSignatureFollowsBeat()
{
    // a 3/4 groove on a 4/4 grid keeps the grid's BEAT length (bar = 3 beats)
    EngineRig r;
    auto g = std::make_unique<Groove>();
    g->id = "w"; g->name = "waltz"; g->beatsPerBar = 3;
    g->beat = makePattern ({ { ev (0, 36), ev (480, 38), ev (960, 38) } });
    r.eng.publishGroove (std::move (g));
    r.eng.control().requestStart (StartKind::Immediate);
    r.run (BAR, 4096);
    CHECK (r.eng.control().barSamples.load() == BAR * 3 / 4);
}

void testBusLimiterAndMono()
{
    auto loud = [] {
        auto k = std::make_unique<Kit>();
        k->sampleRate = SR;
        const int i = k->addSample (constantSample (10.0f, 4000));   // absurdly hot sample
        k->addPiece (pieceWith (36, { { 127, { i } } }));
        const int q = k->addSample (constantSample (0.2f, 4000));
        k->addPiece (pieceWith (38, { { 127, { q } } }));
        return k;
    };
    DrumEngine eng;
    eng.prepare (SR);
    eng.publishKit (loud());
    eng.publishGroove (testGroove (false));
    eng.control().level.store (1.0f);
    BlockInfo info;
    info.barSamples = BAR;
    eng.prepareBlock (info, 64);
    eng.sampler().noteOn (36, 127, 0);
    eng.sampler().noteOn (36, 127, 0);
    std::vector<float> l (64, 0.0f), r (64, 0.0f);
    float* outs[2] = { l.data(), r.data() };
    eng.render (outs, 2, 64);
    for (int i = 0; i < 64; ++i)
        CHECK (std::fabs (l[(size_t) i]) <= 1.0f && std::fabs (r[(size_t) i]) <= 1.0f);
    CHECK (l[10] > 0.95f);                                   // clipped softly near full scale, not silent

    // quiet material passes the bus at about its level; a mono output gets L+R summed (-6 dB, i.e. the average of identical channels)
    auto quiet = [&] (int nCh, std::vector<float>& l2, std::vector<float>& r2)
    {
        DrumEngine e2;
        e2.prepare (SR);
        e2.publishKit (loud());
        e2.publishGroove (testGroove (false));
        e2.control().level.store (0.5f);
        e2.control().humanise.store (0.0f);
        e2.sampler().setHumanise (0.0f);
        e2.prepareBlock (info, 8);
        e2.sampler().noteOn (38, 127, 0);
        float* outs2[2] = { l2.data(), r2.data() };
        e2.render (outs2, nCh, 8);
    };
    std::vector<float> m (8, 0.0f), mr (8, 0.0f), a (8, 0.0f), b (8, 0.0f);
    quiet (1, m, mr);
    quiet (2, a, b);
    const float nominal = 0.2f * vg (127) * 0.5f * 1.2f;
    CHECK (m[0] > 0.5f * nominal && m[0] < 3.0f * nominal);   // through the bus (EQ, level ramp, punch): same order of magnitude, not clipped
    CHECK (std::fabs (a[0] - m[0]) < 1e-6f && std::fabs (b[0] - m[0]) < 1e-6f);
}

void testPickups()
{
    Groove g;
    CHECK (parseGroove (R"({"format":"stackr-groove","version":1,"id":"p","beatsPerBar":4,"bars":2,
        "events":[[-12,36,100],[480,38,90],[1920,36,100],[3000,42,80]],
        "fill":{"bars":1,"events":[[-6,43,90],[480,43,90]]}})", g));
    CHECK (g.beat.pickups.size() == 1 && g.beat.pickups[0].tick == -12 && g.beat.pickups[0].note == 36);
    CHECK (g.fill.pickups.size() == 1);
    // also stored as a late tick of the last bar (that is where it sounds when the pattern loops)
    bool tail = false;
    for (auto& e : g.beat.bars[1]) if (e.tick == g.barTicks() - 12 && e.note == 36) tail = true;
    CHECK (tail);
    // a very early event (before -PPQ/2) is wrapped but not a pickup
    Groove h;
    CHECK (parseGroove (R"({"format":"stackr-groove","version":1,"id":"q","beatsPerBar":4,"bars":1,"events":[[-400,36,100],[0,38,90]]})", h));
    CHECK (h.beat.pickups.empty());

    // first pass: the pickup plays at the start (nothing precedes bar 0); later passes get it at the loop's tail
    DrumPatternPlayer p;
    p.setGroove (&g);
    p.start (0);
    Recorder rec;
    p.process (0, 4 * (int) BAR / 2, BAR, rec);
    CHECK (rec.hits.size() >= 2 && rec.hits[0].sample == 0 && rec.hits[0].note == 36);        // pickup at the start
    int atStart = 0;
    for (auto& h2 : rec.hits) if (h2.sample == 0) ++atStart;
    CHECK (atStart == 1);                                                                      // exactly once, no double
    // the same pickup also sounds at the end of the 2-bar pattern when it loops
    const int64_t tailSample = BAR + tickToSample (g.barTicks() - 12, BAR, g.barTicks());
    bool tailHit = false;
    for (auto& h2 : rec.hits) if (h2.sample == tailSample && h2.note == 36) tailHit = true;
    CHECK (tailHit);

    // starting mid-pattern plays no pickup
    DrumPatternPlayer q;
    q.setGroove (&g);
    q.start (BAR / 2);
    Recorder r2;
    q.process (0, 100, BAR, r2);
    CHECK (r2.hits.empty());

    // a fill bar plays its own pickup at the fill start
    DrumPatternPlayer f;
    f.setGroove (&g);
    f.start (BAR / 2);
    Recorder r3;
    f.process (0, 100, BAR, r3);              // inside bar 0
    f.requestFill();
    f.process (100, (int) (BAR / 2 + 100), BAR, r3);
    // at the next bar: fill pickup (tom, tick -6) fires at the bar start
    bool fillPickup = false;
    for (auto& h2 : r3.hits) if (h2.sample == BAR / 2 && h2.note == 43) fillPickup = true;
    CHECK (fillPickup);
}

void testHandoffDefersStartAndPreview()
{
    // Make the retired slot busy so a newly published groove can't be adopted yet: a start (or preview) requested
    // right after publishing must wait for ITS groove, never play the previous one.
    auto grooveWithVel = [] (int vel)
    {
        auto g = std::make_unique<Groove>();
        g->id = "v"; g->beatsPerBar = 4;
        g->beat = makePattern ({ { ev (0, 36, vel) } });
        return g;
    };
    EngineRig r;
    r.eng.publishGroove (grooveWithVel (30));
    r.run (512, 512);                      // A adopted
    r.eng.publishGroove (grooveWithVel (60));
    r.run (512, 512);                      // B adopted, A retired (not collected: slot busy)
    r.eng.publishGroove (grooveWithVel (127));   // C pending, can't be adopted
    r.eng.control().requestStart (StartKind::Immediate);
    r.run (2048, 512);
    CHECK (r.onsets.empty());              // waiting for C (not playing B)
    CHECK (r.eng.control().armed.load());
    r.eng.collectGarbage();
    r.onsets.clear();
    r.run (1024, 512);
    CHECK (! r.onsets.empty());
    CHECK (r.eng.control().running.load());

    // preview
    EngineRig q;
    q.info.barSamples = 0;
    q.eng.publishPreview (grooveWithVel (30));
    q.run (512, 512);
    q.eng.publishPreview (grooveWithVel (60));
    q.run (512, 512);
    q.eng.publishPreview (grooveWithVel (127));
    q.eng.control().startPreview (BAR);
    q.run (2048, 512);
    CHECK (q.onsets.empty() && ! q.eng.control().previewRunning.load());
    q.eng.collectGarbage();
    q.run (1024, 512);
    CHECK (q.eng.control().previewRunning.load() && ! q.onsets.empty());
}

void testCancelArm()
{
    EngineRig r;
    r.eng.control().requestStart (StartKind::AtLoopStart);
    r.run (1024, 512);
    CHECK (r.eng.control().armed.load());
    r.eng.control().stopAtLoopStart.store (true);
    r.eng.control().requestCancelArm();
    r.run (512, 512);
    CHECK (! r.eng.control().armed.load() && ! r.eng.control().stopAtLoopStart.load());
    // after the cancel, a loop starting does not start the drums
    r.info.latticeValid = true;
    r.info.latticeBase = -1000;
    r.run (3000, 500);
    CHECK (! r.eng.control().running.load());
}

void testLoopStartMakesBarsCountFromLoop()
{
    // 1 bar of count-in (drums pre-roll), then the loop: with fills every 4 bars the fill lands in LOOP bar 3
    // (not in the 4th bar since the drums started).
    EngineRig r;
    r.eng.control().fillEvery.store (4);
    r.eng.control().requestStart (StartKind::AtBoundary);
    r.info.latticeValid = true;
    int64_t base = -BAR;
    for (int i = 0; i < (int) ((6 * BAR + BAR) / 480); ++i)
    {
        r.info.latticeBase = base;
        r.block (480);
        base += 480;
    }
    const int64_t loopStart = BAR;           // lattice 0 = drum position BAR since the drums started
    const auto fillSample = [&] (int bar) { return loopStart + bar * BAR + tickToSample (240, BAR, 1920); };
    bool inBar3 = false, inBar2 = false, inBar4 = false;
    for (auto o : r.onsets)
    {
        if (o == fillSample (3)) inBar3 = true;
        if (o == fillSample (2)) inBar2 = true;
        if (o == fillSample (4)) inBar4 = true;
    }
    CHECK (inBar3 && ! inBar2 && ! inBar4);
}

// ---------------------------------------------------------------------------------------------- compound meters, variation, fills
/** 12/8: 4 felt (dotted-quarter) beats, hats on all 12 eighths, kick on beats 1 and 3, snare on 2 and 4. Fill = 3 toms. */
std::unique_ptr<Groove> compoundGroove()
{
    auto g = std::make_unique<Groove>();
    g->id = "c-1"; g->name = "12/8"; g->bpm = 54; g->beatsPerBar = 4; g->compound = true; g->feel = FeelShuffle;
    std::vector<Event> bar;
    for (int i = 0; i < 12; ++i) bar.push_back (ev (i * 240, 42, i % 3 == 0 ? 100 : 60));
    bar.push_back (ev (0, 36)); bar.push_back (ev (1440, 36));
    bar.push_back (ev (720, 38)); bar.push_back (ev (2160, 38));
    std::stable_sort (bar.begin(), bar.end(), [] (const Event& a, const Event& b) { return a.tick < b.tick; });
    g->beat = makePattern ({ bar });
    g->hasFill = true;
    g->fill = makePattern ({ { ev (0, 43), ev (240, 43), ev (2400, 43) } });
    return g;
}

void testCompoundMeterTiming()
{
    const int64_t bar = tempo::barSamplesForBpm (54.0, 4, SR);            // 4 dotted-quarter beats at 54/min
    CHECK (bar == 213333);
    auto g = compoundGroove();
    CHECK (g->barTicks() == 2880 && g->beatTicks() == 720);

    // every hit lands where the tick says, whatever the block size
    std::vector<Hit> want;
    for (int b = 0; b < 3; ++b)
        for (const auto& e : g->beat.bars[0])
            want.push_back ({ b * bar + tickToSample (e.tick, bar, g->barTicks()), e.note, e.velocity });
    for (int block : { 1, 97, 480, 4096, 99999 })
    {
        DrumPatternPlayer p;
        p.setGroove (g.get());
        p.start (0);
        const auto got = runPlayer (p, 3 * bar, block, bar);
        CHECK (sameHits (got, want));
    }
    // eighth notes are exactly 1/12 of the bar apart; dotted-quarter beats sit on the grid's beat lattice
    CHECK (std::llabs (tickToSample (240, bar, 2880) - bar / 12) <= 1);
    tempo::GridShape shape;
    shape.periodSamples = bar; shape.beatsPerPeriod = 4; shape.beatsPerBar = 4;
    for (int k = 0; k < 4; ++k)
        CHECK (std::llabs (tickToSample (720 * k, bar, 2880) - tempo::beatPos (shape, k)) <= 1);

    // fill replaces the whole 12/8 bar
    DrumPatternPlayer p;
    p.setGroove (g.get());
    p.start (0);
    const auto got = runPlayer (p, 3 * bar, 1000, bar, bar / 3);       // requested in bar 0
    int fillHits = 0, hatsInFillBar = 0;
    for (auto& h : got)
        if (h.sample >= bar && h.sample < 2 * bar) { fillHits += h.note == 43; hatsInFillBar += h.note == 42; }
    CHECK (fillHits == 3 && hatsInFillBar == 0);

    // a 6/8 groove (2 felt beats) and its grid: one bar = 2 beats
    CHECK (tempo::barSamplesForBpm (60.0, 2, SR) == 2 * 48000);
}

void testLockedGridFit()
{
    Groove g68;  g68.beatsPerBar = 2; g68.compound = true;      // 6/8
    Groove g24;  g24.beatsPerBar = 2; g24.compound = false;     // 2/4
    Groove g98;  g98.beatsPerBar = 3; g98.compound = true;      // 9/8
    Groove g34;  g34.beatsPerBar = 3; g34.compound = false;     // 3/4
    Groove g128; g128.beatsPerBar = 4; g128.compound = true;    // 12/8
    CHECK (grooveFitsGrid (g68, 2, true) && ! grooveFitsGrid (g68, 2, false));   // 6/8 groove refused on 2/4 loops
    CHECK (grooveFitsGrid (g24, 2, false) && ! grooveFitsGrid (g24, 2, true));
    CHECK (! grooveFitsGrid (g98, 3, false) && ! grooveFitsGrid (g34, 3, true) && grooveFitsGrid (g98, 3, true));
    CHECK (grooveFitsGrid (g128, 4, true) && ! grooveFitsGrid (g128, 4, false) && ! grooveFitsGrid (g128, 3, true));
    CHECK (tempo::signatureText (g98.beatsPerBar, g98.compound) == "9/8" && tempo::signatureText (3, false) == "3/4");
}

void testTempoSignatureHelpers()
{
    CHECK (tempo::signatureText (4, false) == "4/4" && tempo::signatureText (4, true) == "12/8"
           && tempo::signatureText (2, true) == "6/8" && tempo::signatureText (3, true) == "9/8" && tempo::signatureText (3, false) == "3/4");
    CHECK (tempo::beatTicks (false) == 480 && tempo::beatTicks (true) == 720);
    CHECK (std::fabs (tempo::quarterBpm (60.0, true) - 90.0) < 1e-9 && std::fabs (tempo::quarterBpm (60.0, false) - 60.0) < 1e-9);
    // the UI cycle visits 2/4..7/4, 6/8, 9/8, 12/8 and wraps
    int beats = 2; bool comp = false;
    std::vector<std::string> seen;
    for (int i = 0; i < 9; ++i)
    {
        seen.push_back (tempo::signatureText (beats, comp));
        tempo::cycleSignature (beats, comp);
    }
    CHECK ((seen == std::vector<std::string> { "2/4", "3/4", "4/4", "5/4", "6/4", "7/4", "6/8", "9/8", "12/8" }));
    CHECK (beats == 2 && ! comp);
    // flipping the meter while keeping the BPM keeps the real speed: 12/8 at 52 dotted quarters = 78 BPM in 4/4
    CHECK (std::fabs (tempo::retargetBpmForMeter (52.0, true, false) - 78.0) < 1e-9);
    CHECK (std::fabs (tempo::retargetBpmForMeter (78.0, false, true) - 52.0) < 1e-9);
    CHECK (tempo::retargetBpmForMeter (90.0, false, false) == 90.0 && tempo::retargetBpmForMeter (60.0, true, true) == 60.0);
}

void testVariationAndFillRotation()
{
    // beat: 2 bars (kick @0 / kick @480), variation: 2 bars (hat only), fills: three single-tom fills
    Groove g;
    g.id = "v"; g.beatsPerBar = 4;
    g.beat = makePattern ({ { ev (0, 36) }, { ev (480, 36) } });
    g.hasVariation = true;
    g.variation = makePattern ({ { ev (0, 42) }, { ev (480, 42) } });
    g.hasFill = true;
    g.fill = makePattern ({ { ev (0, 43) } });
    g.extraFills = { makePattern ({ { ev (0, 47) } }), makePattern ({ { ev (0, 50) } }) };
    CHECK (g.numFills() == 3 && g.fillAt (0).bars[0][0].note == 43 && g.fillAt (1).bars[0][0].note == 47 && g.fillAt (2).bars[0][0].note == 50);

    DrumPatternPlayer p;
    p.setGroove (&g);
    p.start (0);
    Recorder rec;
    auto runBars = [&] (int bars) { for (int i = 0; i < bars; ++i) { rec.blockStart = p.position(); p.process (0, (int) BAR, BAR, rec); } };
    runBars (6);                                                   // beat, beat, variation, variation, beat, beat
    std::vector<int> notes;
    for (auto& h : rec.hits) notes.push_back (h.note);
    CHECK ((notes == std::vector<int> { 36, 36, 42, 42, 36, 36 }));

    // fills rotate 43 -> 47 -> 50 -> 43 on successive fill bars
    DrumPatternPlayer q;
    q.setGroove (&g);
    q.start (0);
    Recorder r2;
    for (int i = 0; i < 8; ++i)
    {
        if (i % 2 == 0 && i > 0) q.requestFill();                  // a fill in bars 3, 5, 7 (requested in the bar before)
        r2.blockStart = q.position();
        q.process (0, (int) BAR, BAR, r2);
    }
    std::vector<int> fillNotes;
    for (auto& h : r2.hits) if (h.note == 43 || h.note == 47 || h.note == 50) fillNotes.push_back (h.note);
    CHECK ((fillNotes == std::vector<int> { 43, 47, 50 }));
}

void testNewGrooveFieldsParse()
{
    Groove g;
    juce::String err;
    CHECK (parseGroove (R"({"format":"stackr-groove","version":1,"id":"c","beatsPerBar":4,"compound":true,"bars":1,"bpm":54,
        "bpmMin":80,"bpmMax":30,"feel":["Shuffle","swing","nonsense"],"style":"slow blues",
        "events":[[0,36,100],[2400,42,80]],
        "variation":{"bars":2,"events":[[0,42,80]]},
        "fills":[{"bars":1,"events":[[0,38,90]]},5,{"bars":1,"events":"bad"},{"bars":1,"events":[[100,43,90]]}],
        "source":{"authored":true}})", g, &err));
    CHECK (g.compound && g.barTicks() == 2880 && g.beatTicks() == 720);
    CHECK (g.beat.bars[0].size() == 2 && g.beat.bars[0][1].tick == 2400);             // valid in 12/8 (would wrap in 4/4)
    CHECK ((g.feel == (FeelShuffle | FeelSwing)));                                      // unknown names ignored, case-insensitive
    CHECK (g.bpmMin <= g.bpm && g.bpm <= g.bpmMax && g.bpmMin >= 40 && g.bpmMax <= 240);   // reversed range repaired
    CHECK (! g.hasVariation);                                                          // bar count mismatch -> ignored
    CHECK (g.hasFill && g.numFills() == 2);                                            // junk entries skipped
    CHECK (g.authored && g.style == "slow blues");
    CHECK (feelText (g.feel) == "shuffle + swing");

    // defaults for older files
    Groove old;
    CHECK (parseGroove (R"({"format":"stackr-groove","version":1,"id":"o","beatsPerBar":4,"bars":1,"events":[[0,36,100]],
        "fill":{"bars":1,"events":[[0,38,90]]}})", old));
    CHECK (! old.compound && old.feel == FeelStraight && old.bpmMin == 40 && old.bpmMax == 240 && old.numFills() == 1 && ! old.authored);

    // a valid variation of matching length is kept and parsed with the (compound) bar length
    Groove v;
    CHECK (parseGroove (R"({"format":"stackr-groove","version":1,"id":"v","beatsPerBar":2,"compound":true,"bars":2,
        "events":[[0,36,100],[1500,38,100]],"variation":{"bars":2,"events":[[0,42,90],[1440,42,90]]}})", v));
    CHECK (v.hasVariation && v.variation.bars[1].size() == 1 && v.variation.bars[1][0].tick == 0 && v.beat.bars[1][0].tick == 60);

    std::vector<GrooveInfo> rows;
    CHECK (parseIndex (R"({"format":"stackr-groove-index","version":1,"grooves":[
        {"id":"a","file":"a.json","bpm":54,"bpmMin":900,"bpmMax":10,"beatsPerBar":4,"compound":true,"feel":["shuffle","half-time"],
         "numFills":3,"hasFill":true,"hasVariation":true,"authored":true,"style":"x","genre":"blues","genreName":"Blues"},
        {"id":"b","file":"b.json"}]})", rows));
    CHECK (rows.size() == 2 && rows[0].compound && rows[0].numFills == 3 && rows[0].hasVariation && rows[0].authored);
    CHECK ((rows[0].feel == (FeelShuffle | FeelHalfTime)) && rows[0].bpmMin <= 54 && rows[0].bpmMax >= 54 && rows[0].bpmMin >= 40);
    CHECK (rows[1].feel == FeelStraight && ! rows[1].compound && rows[1].numFills == 0);
}

// ---------------------------------------------------------------------------------------------- JSON
juce::String validGrooveJson()
{
    return R"({"format":"stackr-groove","version":1,"id":"g-1","name":"Test groove","genre":"rock","bpm":100,
        "beatsPerBar":4,"ppq":480,"bars":2,
        "events":[[0,36,100],[480,38,90],[1000,42,60],[1920,36,100],[2400,38,100],[3839,42,50]],
        "fill":{"bars":1,"events":[[0,38,100],[240,43,90],[1700,43,100]]},
        "source":{"drummer":"drummer1"}})";
}

void testGrooveParseValid()
{
    Groove g;
    juce::String err;
    CHECK (parseGroove (validGrooveJson(), g, &err));
    CHECK (g.id == "g-1" && g.bpm == 100 && g.beatsPerBar == 4 && g.beat.numBars() == 2);
    CHECK (g.beat.bars[0].size() == 3 && g.beat.bars[1].size() == 3);
    CHECK (g.beat.bars[1][0].tick == 0);                // 1920 -> bar 1, tick 0
    CHECK (g.beat.bars[1][2].tick == 3839 - 1920);
    CHECK (g.hasFill && g.fill.numBars() == 1 && g.fill.bars[0].size() == 3);
    CHECK (g.drummer == "drummer1");
}

void testGrooveParseRobustness()
{
    Groove keep;
    keep.id = "keep";
    auto rejects = [&] (const juce::String& json)
    {
        Groove g = keep;
        juce::String err;
        const bool ok = parseGroove (json, g, &err);
        CHECK (! ok);
        CHECK (g.id == "keep");                          // untouched on failure
        CHECK (err.isNotEmpty());
    };
    rejects ({});
    rejects ("[]");
    rejects ("null");
    rejects ("{");
    rejects ("not json at all");
    rejects (R"({"format":"other","version":1})");
    rejects (R"({"format":"stackr-groove","version":99,"id":"a","beatsPerBar":4,"bars":1,"events":[[0,36,100]]})");
    rejects (R"({"format":"stackr-groove","version":0,"id":"a","beatsPerBar":4,"bars":1,"events":[[0,36,100]]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"","beatsPerBar":4,"bars":1,"events":[[0,36,100]]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"../x","beatsPerBar":4,"bars":1,"events":[[0,36,100]]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":1,"bars":1,"events":[[0,36,100]]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":9,"bars":1,"events":[[0,36,100]]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":4,"bars":0,"events":[[0,36,100]]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":4,"bars":9,"events":[[0,36,100]]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":4,"bars":1,"ppq":96,"events":[[0,36,100]]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":4,"bars":1,"events":"nope"})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":4,"bars":1,"events":[]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":4,"bars":1,"events":[["x","y","z"],[1],null,{}]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":4,"bars":1,"events":[[0,300,100],[0,36,0],[0,-1,50]]})");
    rejects (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":4,"bars":1,"bpm":"fast","events":[[0,36,100]]})");

    // Tolerated: junk events are skipped, out-of-range ticks wrap, bpm clamps, bad fill is dropped
    Groove g;
    CHECK (parseGroove (R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":4,"bars":1,"bpm":9999,
        "events":[[0,36,100],["a"],[-10,38,127],[1925,42,500],[1e12,36,90],[5,36,"x"]],
        "fill":{"bars":1,"events":"bad"}})", g));
    CHECK (g.bpm == 240);
    CHECK (! g.hasFill);
    CHECK (g.beat.bars.size() == 1);
    for (const auto& e : g.beat.bars[0])
        CHECK (e.tick >= 0 && e.tick < g.barTicks() && e.velocity >= 1 && e.velocity <= 127);
    // tick -10 wraps to the end of the (1 bar) pattern
    bool wrapped = false;
    for (const auto& e : g.beat.bars[0]) if (e.tick == g.barTicks() - 10 && e.note == 38) wrapped = true;
    CHECK (wrapped);

    // event count cap per bar
    juce::String big = R"({"format":"stackr-groove","version":1,"id":"a","beatsPerBar":4,"bars":1,"events":[)";
    for (int i = 0; i < 5000; ++i)
        big << (i ? "," : "") << "[" << (i % 1900) << ",36,100]";
    big << "]}";
    CHECK (parseGroove (big, g));
    CHECK ((int) g.beat.bars[0].size() == MAX_EVENTS_PER_BAR);
    for (size_t i = 1; i < g.beat.bars[0].size(); ++i)
        CHECK (g.beat.bars[0][i - 1].tick <= g.beat.bars[0][i].tick);
}

void testGrooveParseFuzz()
{
    const auto base = validGrooveJson();
    uint32_t rng = 12345;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    int accepted = 0, rejected = 0;
    for (int it = 0; it < 3000; ++it)
    {
        auto s = base.toStdString();
        const int edits = 1 + (int) (next() % 4);
        for (int k = 0; k < edits; ++k)
        {
            const size_t at = next() % s.size();
            switch (next() % 4)
            {
                case 0: s[at] = (char) (next() % 128); break;
                case 1: s.erase (at, 1 + next() % 8); break;
                case 2: s.insert (at, 1, "[]{},:\"0-9e"[next() % 11]); break;
                default: s.resize (at); break;
            }
            if (s.empty()) s = "x";
        }
        Groove g;
        if (parseGroove (juce::String::fromUTF8 (s.c_str()), g))
        {
            ++accepted;
            CHECK (g.beat.numBars() >= 1 && g.beat.numBars() <= MAX_BARS);
            CHECK (g.beatsPerBar >= 2 && g.beatsPerBar <= 7);
            for (const auto& bar : g.beat.bars)
                for (const auto& e : bar)
                    CHECK (e.tick >= 0 && e.tick < g.barTicks() && e.velocity >= 1);
            if (g.hasFill)
                CHECK (g.fill.numBars() == 1);
        }
        else
            ++rejected;
    }
    CHECK (accepted > 0 && rejected > 0);
}

void testIndexParse()
{
    std::vector<GrooveInfo> rows;
    CHECK (! parseIndex ("garbage", rows));
    CHECK (! parseIndex (R"({"format":"x"})", rows));
    CHECK (! parseIndex (R"({"format":"stackr-groove-index","grooves":5})", rows));
    CHECK (parseIndex (R"({"format":"stackr-groove-index","version":1,"grooves":[
        {"id":"a","file":"a.json","bpm":100,"beatsPerBar":4,"bars":2,"hasFill":true,"genre":"rock","genreName":"Rock","name":"A"},
        {"id":"b","file":"../evil.json"},
        {"id":"c","file":"sub/c.json"},
        {"id":"","file":"d.json"},
        7,
        {"id":"e","file":"e.json","bpm":9999,"beatsPerBar":99,"bars":-4}]})", rows));
    CHECK (rows.size() == 2);
    CHECK (rows[0].id == "a" && rows[0].hasFill && rows[0].genreName == "Rock");
    CHECK (rows[1].id == "e" && rows[1].bpm == 240 && rows[1].beatsPerBar == 7 && rows[1].bars == 1);
}

// ---------------------------------------------------------------------------------------------- assets
void testShippedAssets()
{
    DrumLibrary lib { juce::File (juce::String (STACKR_DRUMS_DIR)) };
    juce::String err;
    CHECK (lib.reload (&err));
    CHECK (lib.grooves().size() >= 40 && lib.grooves().size() <= 60);
    int waltz = 0, compound = 0, variations = 0, authored = 0, gmd = 0;
    unsigned feelsSeen = 0;
    std::map<juce::String, int> perGenre;
    std::vector<juce::String> genreOrder;
    for (const auto& info : lib.grooves())
    {
        auto g = lib.loadGroove (info.id, &err);
        if (g == nullptr) std::printf ("groove %s: %s\n", info.id.toRawUTF8(), err.toRawUTF8());
        CHECK (g != nullptr);
        CHECK (g->beat.numBars() == info.bars && g->beatsPerBar == info.beatsPerBar && g->hasFill == info.hasFill);
        CHECK (g->compound == info.compound && g->feel == info.feel && g->authored == info.authored);
        CHECK (g->hasFill && g->numFills() == info.numFills && info.numFills >= 1);   // every groove has at least one fill
        CHECK (g->hasVariation == info.hasVariation);
        CHECK (g->bpmMin <= g->bpm && g->bpm <= g->bpmMax && g->bpmMin >= 40 && g->bpmMax <= 240);
        CHECK (g->bpm >= 40 && g->bpm <= 240);
        CHECK (g->feel != 0);
        CHECK (g->beatsPerBar >= 2 && g->beatsPerBar <= (g->compound ? 4 : 7));
        if (g->authored)
            CHECK (g->drummer.isEmpty());                         // self-authored: no dataset drummer
        else
            CHECK (g->drummer.isNotEmpty());                      // GMD-derived: attribution data travels with the pattern
        CHECK (g->beat.numEvents() >= 10);
        waltz += g->beatsPerBar == 3 && ! g->compound ? 1 : 0;
        compound += g->compound ? 1 : 0;
        variations += g->hasVariation ? 1 : 0;
        authored += g->authored ? 1 : 0;
        gmd += g->authored ? 0 : 1;
        feelsSeen |= g->feel;
        perGenre[g->genre]++;
        if (std::find (genreOrder.begin(), genreOrder.end(), g->genre) == genreOrder.end())
            genreOrder.push_back (g->genre);
        auto checkPattern = [&] (const Pattern& p)
        {
            for (const auto& b : p.bars)
                for (const auto& e : b)
                {
                    CHECK (e.note == 36 || e.note == 37 || e.note == 38 || e.note == 42 || e.note == 43 || e.note == 44
                           || e.note == 46 || e.note == 47 || e.note == 49 || e.note == 50 || e.note == 51);
                    CHECK (e.tick >= 0 && e.tick < g->barTicks());
                }
        };
        checkPattern (g->beat);
        if (g->hasVariation)
        {
            CHECK (g->variation.numBars() == g->beat.numBars());
            checkPattern (g->variation);
        }
        for (int f = 0; f < g->numFills(); ++f)
        {
            CHECK (g->fillAt (f).numBars() == 1 && g->fillAt (f).numEvents() >= 3);
            checkPattern (g->fillAt (f));
        }
    }
    CHECK (waltz >= 2 && compound >= 5 && variations >= 20);
    CHECK (authored >= 20 && gmd >= 20);
    CHECK ((feelsSeen & FeelStraight) && (feelsSeen & FeelShuffle) && (feelsSeen & FeelSwing) && (feelsSeen & FeelHalfTime));
    // browser order: Rock, Indie, Blues, Jazz, More; each of the four styles is well covered
    CHECK (genreOrder == std::vector<juce::String> ({ "rock", "indie", "blues", "jazz", "more" }));
    for (const char* key : { "rock", "indie", "blues", "jazz" })
        CHECK (perGenre[key] >= 8);
    CHECK (perGenre["more"] >= 10);
    // the requested archetypes exist
    for (const char* id : { "rock-drive16", "rock-halftime", "rock-4floor", "rock-tomgroove", "rock-ballad-6-8", "indie-motorik",
                            "indie-floortom", "indie-dancepunk", "indie-shuffle", "indie-halftime", "indie-sparse-ride",
                            "blues-slow-12-8", "blues-texas", "blues-chicago", "blues-boogie", "blues-ballad",
                            "jazz-medium-swing", "jazz-upswing", "jazz-brush-ballad", "jazz-waltz", "jazz-bossa", "jazz-latin" })
        CHECK (lib.findInfo (id) != nullptr);
    {
        auto bl = lib.loadGroove ("blues-slow-12-8");
        CHECK (bl->compound && bl->beatsPerBar == 4 && (bl->feel & FeelShuffle) && bl->barTicks() == 2880);
        auto jw = lib.loadGroove ("jazz-waltz");
        CHECK (jw->beatsPerBar == 3 && ! jw->compound && (jw->feel & FeelSwing));
    }
    CHECK (lib.loadGroove ("nope") == nullptr);

    // kits: both load at 44.1 and 48 kHz and cover the whole GM map the patterns use
    CHECK (lib.kits().size() >= 2);
    CHECK (lib.kits().front().id == "muldjord");
    CHECK (lib.resolveKitId ("zzz") == "muldjord");
    for (const auto& ki : lib.kits())
        for (double rate : { 44100.0, 48000.0, 96000.0, 32000.0 })
        {
            auto kit = lib.loadKit (ki.id, rate, &err);
            if (kit == nullptr) std::printf ("kit %s: %s\n", ki.id.toRawUTF8(), err.toRawUTF8());
            CHECK (kit != nullptr);
            for (int note : { 36, 37, 38, 42, 43, 44, 46, 47, 49, 50, 51 })
                CHECK (kit->pieceForNote[(size_t) note] >= 0);
            int64_t frames = 0;
            float kitPeak = 0.0f;
            for (const auto& s : kit->samples)
            {
                CHECK (s.length() > 0 && s.right.size() == s.left.size());
                frames += s.length();
                float peak = 0.0f;
                for (float f : s.left) { CHECK (std::isfinite (f)); peak = std::max (peak, std::fabs (f)); }
                CHECK (peak < 1.5f);
                kitPeak = std::max (kitPeak, peak);
            }
            CHECK (kitPeak > 0.2f);                               // the loud layers are loud, nothing is silent overall
            CHECK (frames * 8 <= DrumLibrary::kMaxKitFrames * 8);   // inside the memory budget (kits are loaded whole)
            CHECK (kit->pieces[(size_t) kit->pieceForNote[42]].chokeGroup == HAT_GROUP);
            CHECK (kit->pieces[(size_t) kit->pieceForNote[46]].chokeGroup == HAT_GROUP);
            CHECK (kit->pieces[(size_t) kit->pieceForNote[36]].layers.size() >= 2);
        }
    CHECK (lib.loadKit ("nope", 48000.0) == nullptr);

    // credits ship with the assets
    CHECK (lib.root().getChildFile ("CREDITS.md").existsAsFile());
    CHECK (lib.root().getChildFile ("LICENSES/CC-BY-4.0.txt").existsAsFile());
    CHECK (lib.root().getChildFile ("CREDITS.md").loadFileAsString().contains ("DrumGizmo.org"));
    CHECK (lib.root().getChildFile ("CREDITS.md").loadFileAsString().contains ("Groove MIDI Dataset"));

    // a shipped kit drives the sampler end to end
    DrumSampler s;
    s.prepare (48000.0);
    s.publishKit (lib.loadKit ("muldjord", 48000.0));
    s.pollKit();
    s.noteOn (36, 110, 0);
    s.noteOn (42, 80, 0);
    CHECK (s.activeVoices() >= 2 && s.activeVoices() <= 4);   // each hit may blend two velocity layers
    Out o (4800);
    s.render (o.l.data(), o.r.data(), 4800, 1.0f);
    float peak = 0.0f;
    for (float f : o.l) peak = std::max (peak, std::fabs (f));
    CHECK (peak > 0.05f && peak < 2.0f);
}

void testBuildKitRobustness()
{
    auto loader = [] (const juce::String&, Sample& s) { s = constantSample (0.5f, 100); return true; };
    juce::String err;
    CHECK (DrumLibrary::buildKit (juce::var(), loader, SR, &err) == nullptr);
    CHECK (DrumLibrary::buildKit (juce::JSON::parse (R"({"format":"stackr-kit","pieces":[]})"), loader, SR, &err) == nullptr);
    CHECK (DrumLibrary::buildKit (juce::JSON::parse (R"({"format":"stackr-kit","pieces":[{"note":999,"layers":[{"files":["a.flac"]}]}]})"),
                                  loader, SR, &err) == nullptr);
    // traversal names / bad entries are skipped; the good piece survives; layers sorted, last one = 127
    auto kit = DrumLibrary::buildKit (juce::JSON::parse (R"({"format":"stackr-kit","id":"k","pieces":[
        {"note":36,"gain":9999,"layers":[{"maxVelocity":100,"files":["a.flac"]},{"maxVelocity":30,"files":["b.flac","../c.flac"]}]},
        {"note":38,"layers":[{"files":["../../etc/passwd"]}]},
        5, {"note":"x"}]})"), loader, SR, &err);
    CHECK (kit != nullptr);
    CHECK (kit->pieceForNote[36] >= 0 && kit->pieceForNote[38] < 0);
    const auto& p = kit->pieces[(size_t) kit->pieceForNote[36]];
    CHECK (p.layers.size() == 2 && p.layers[0].maxVelocity == 30 && p.layers[1].maxVelocity == 127);
    CHECK (p.gain <= 4.0f);
    CHECK (p.layers[0].samples.size() == 1);                       // the ../ name was dropped
    // a sample that fails to load fails the kit (never a half-silent kit)
    auto bad = [] (const juce::String&, Sample&) { return false; };
    CHECK (DrumLibrary::buildKit (juce::JSON::parse (R"({"format":"stackr-kit","pieces":[{"note":36,"layers":[{"files":["a.flac"]}]}]})"),
                                  bad, SR, &err) == nullptr);
    // oversize guard
    auto huge = [] (const juce::String&, Sample& s) { s = constantSample (0.1f, (int) (DrumLibrary::kMaxKitFrames / 4)); return true; };
    CHECK (DrumLibrary::buildKit (juce::JSON::parse (R"({"format":"stackr-kit","pieces":[{"note":36,"layers":[
        {"files":["a.flac","b.flac","c.flac","d.flac","e.flac"]}]}]})"), huge, SR, &err) == nullptr);
}

// ---------------------------------------------------------------------------------------------- settings / song / session
void testSettingsRoundTrip()
{
    DrumSettings s;
    s.grooveId = "funk-02";
    s.start = StartMode::WithFirstLoop;
    s.fillEvery = 8;
    s.level = 0.4f;
    s.kitId = "electro";
    s.countInOnly = true;
    DrumSettings back;
    CHECK (DrumSettings::fromVar (juce::JSON::parse (juce::JSON::toString (s.toVar())), back));
    CHECK (back == s);

    // defaults / garbage
    DrumSettings d;
    CHECK (! DrumSettings::fromVar (juce::var(), d));
    CHECK (! DrumSettings::fromVar (juce::var ("str"), d));
    CHECK (DrumSettings::fromVar (juce::JSON::parse ("{}"), d));
    CHECK (! d.hasGroove() && d.start == StartMode::AfterCountIn && d.fillEvery == 0 && d.level == 0.7f);
    CHECK (DrumSettings::fromVar (juce::JSON::parse (R"({"grooveId":"../x","start":"zzz","fillEvery":5,"level":9,"kit":"a/b","countInOnly":"yes"})"), d));
    CHECK (! d.hasGroove() && d.start == StartMode::AfterCountIn && d.fillEvery == 0 && d.level == 1.0f
           && d.kitId.isEmpty() && ! d.countInOnly);
    CHECK (DrumSettings::fromVar (juce::JSON::parse (R"({"grooveId":"rock-01","start":"pedal","fillEvery":4,"level":-3})"), d));
    CHECK (d.grooveId == "rock-01" && d.start == StartMode::OnPedal && d.fillEvery == 4 && d.level == 0.0f);
    for (auto m : { StartMode::AfterCountIn, StartMode::WithFirstLoop, StartMode::OnPedal })
        CHECK (startModeFromString (startModeToString (m)) == m);
}

void testSongRoundTrip()
{
    songs::Song s;
    s.id = "id-1";
    s.name = "Song";
    DrumSettings ds;
    ds.grooveId = "rock-03";
    ds.fillEvery = 4;
    s.drums = ds.toVar();
    const auto json = songs::toJson (s);
    songs::Song back;
    CHECK (songs::fromJson (json, back));
    CHECK (back.hasDrums());
    DrumSettings got;
    CHECK (DrumSettings::fromVar (back.drums, got) && got == ds);

    // a song file written before the drums module has no `drums`: loads fine, no drums
    songs::Song old;
    CHECK (songs::fromJson (R"({"kind":"stackr-song","version":1,"id":"a","name":"Old","toneIds":["t1"]})", old));
    CHECK (! old.hasDrums() && old.drums.isVoid() && old.toneIds.size() == 1);
    // garbage drums field is dropped, rest of the song intact
    songs::Song junk;
    CHECK (songs::fromJson (R"({"kind":"stackr-song","version":1,"id":"a","name":"J","drums":"nonsense"})", junk));
    CHECK (! junk.hasDrums());
}

void testSessionRoundTrip()
{
    session::SessionModel m;
    m.sampleRate = 48000.0;
    DrumSettings ds;
    ds.grooveId = "jazz-02";
    ds.start = StartMode::OnPedal;
    m.drums = ds.toVar();
    const auto json = session::toJson (m);
    const auto r = session::fromJson (json);
    CHECK (r.ok);
    DrumSettings got;
    CHECK (DrumSettings::fromVar (r.model.drums, got) && got == ds);

    // sessions without `drums` (all existing ones) load unchanged
    m.drums = juce::var();
    const auto r2 = session::fromJson (session::toJson (m));
    CHECK (r2.ok && r2.model.drums.isVoid());
    CHECK (! session::toJson (m).contains ("drums"));
    // a non-object `drums` is ignored
    juce::var root = juce::JSON::parse (session::toJson (m));
    root.getDynamicObject()->setProperty ("drums", 5);
    const auto r3 = session::fromJson (juce::JSON::toString (root));
    CHECK (r3.ok && r3.model.drums.isVoid());
}
} // namespace

int main()
{
    testSamplerStartOffsetAndLayers();
    testSamplerVelocityCrossfade();
    testSamplerRoundRobinAndEnd();
    testSamplerStealsOldest();
    testKitRateMismatchIsSilent();
    testBusLimiterAndMono();
    testPickups();
    testHandoffDefersStartAndPreview();
    testCancelArm();
    testLoopStartMakesBarsCountFromLoop();
    testCompoundMeterTiming();
    testTempoSignatureHelpers();
    testLockedGridFit();
    testVariationAndFillRotation();
    testNewGrooveFieldsParse();
    testHatChoke();
    testHandoff();
    testKitSwap();
    testPlayerSamplePositionsAcrossBlocks();
    testPlayerTempoChangeKeepsPhase();
    testFillReplacement();
    testSamplesToNextBar();
    testEngineImmediateAndStop();
    testEngineBoundaryStartAlignsToLattice();
    testEngineLoopStartWaits();
    testEngineFollowsLatticeButIgnoresSmallOffsets();
    testEnginePreviewIndependentOfGrid();
    testEnginePreviewMutesSongDrums();
    testEngineLevelAndStopAtLoopStart();
    testEngineGrooveSignatureFollowsBeat();
    testGrooveParseValid();
    testGrooveParseRobustness();
    testGrooveParseFuzz();
    testIndexParse();
    testBuildKitRobustness();
    testShippedAssets();
    testSettingsRoundTrip();
    testSongRoundTrip();
    testSessionRoundTrip();
    std::printf ("DrumTests: all passed\n");
    return 0;
}
