// Drum sound tests (M18): sampler round-robin / velocity layers / humanise bounds / hat + crash release, kit loudness
// normalisation (synthetic and the shipped kits), drum-bus DSP stability (no NaN, bounded, no denormals), the kit
// hand-off under a running "audio thread", and a zero-allocation check of the whole audio path. No audio device.
#include "Drums/DrumBus.h"
#include "Drums/DrumEngine.h"
#include "Drums/DrumLibrary.h"
#include "Drums/DrumSampler.h"
#include "Drums/DrumSettings.h"
#include "Drums/DrumPattern.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <set>
#include <thread>
#include <vector>

using namespace drums;

#define CHECK(c) do { if (! (c)) { std::printf ("CHECK FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

// ---- allocation counter: counts operator new on a thread while tracking is on (the RT-safety check) -------------
namespace { thread_local bool trackAllocs = false; thread_local long allocCount = 0; }
void* operator new (std::size_t n)
{
    if (trackAllocs) ++allocCount;
    if (void* p = std::malloc (n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }

namespace
{
constexpr double SR = 48000.0;

Sample constantSample (float v, int len)
{
    Sample s;
    s.left.assign ((size_t) len, v);
    s.right.assign ((size_t) len, v);
    return s;
}
Sample impulseSample (int len = 64)
{
    Sample s = constantSample (0.0f, len);
    s.left[0] = s.right[0] = 1.0f;
    return s;
}
Piece pieceOf (int note, std::vector<std::pair<int, std::vector<int>>> layers, int choke = NO_GROUP, float releaseMs = 8.0f)
{
    Piece p;
    p.note = note;
    p.chokeGroup = choke;
    p.releaseMs = releaseMs;
    for (auto& l : layers)
    {
        Layer ly;
        ly.maxVelocity = l.first;
        ly.samples = l.second;
        p.layers.push_back (ly);
    }
    return p;
}
float rmsDb (const std::vector<float>& x, int from, int n)
{
    double e = 0.0;
    for (int i = from; i < from + n && i < (int) x.size(); ++i) e += (double) x[(size_t) i] * x[(size_t) i];
    return (float) (10.0 * std::log10 (std::max (1e-20, e / n)));
}

// ---------------------------------------------------------------------------------------------- round robin / layers
void testRoundRobinNeverRepeatsAndUsesAll()
{
    for (int takes : { 2, 3, 4 })
    {
        auto k = std::make_unique<Kit>();
        k->sampleRate = SR;
        std::vector<int> ids;
        for (int t = 0; t < takes; ++t) ids.push_back (k->addSample (constantSample (0.1f * (float) (t + 1), 8)));
        k->addPiece (pieceOf (38, { { 127, ids } }));
        DrumSampler s;
        s.setHumanise (0.0f);
        s.prepare (SR);
        s.publishKit (std::move (k));
        s.pollKit();
        int last = -1;
        std::set<int> seen;
        for (int i = 0; i < 600; ++i)
        {
            s.allNotesOff();
            s.noteOn (38, 64, 0);                      // 64 = the layer centre: gain exactly 1
            std::vector<float> o (1, 0.0f);
            s.render (o.data(), nullptr, 1, 1.0f);
            const int take = (int) std::lround (o[0] / 0.1f) - 1;
            CHECK (take >= 0 && take < takes);
            CHECK (take != last);                      // never the same take twice in a row
            seen.insert (take);
            last = take;
        }
        CHECK ((int) seen.size() == takes);           // and every take gets used
    }
}

void testHumaniseBounds()
{
    auto make = [] {
        auto k = std::make_unique<Kit>();
        k->sampleRate = SR;
        const int imp = k->addSample (impulseSample());
        k->addPiece (pieceOf (43, { { 127, { imp } } }));
        return k;
    };
    for (float amount : { 0.0f, 0.3f, 1.0f })
    {
        DrumSampler s;
        s.setHumanise (amount);
        s.prepare (SR);
        s.publishKit (make());
        s.pollKit();
        s.seed (12345);
        const double j = amount * 0.003 * SR;                  // +/-3 ms around a fixed delay of 3 ms (x amount)
        const int fixedDelay = (int) std::lround (j);
        const int maxAt = (int) std::lround (2.0 * j);
        int minAt = 1 << 30, maxSeen = -1;
        double sumAt = 0.0;
        float minV = 1e9f, maxV = 0.0f;
        const int N = 3000;
        for (int i = 0; i < N; ++i)
        {
            s.allNotesOff();
            s.noteOn (43, 100, 0);
            std::vector<float> o (512, 0.0f);
            s.render (o.data(), nullptr, 512, 1.0f);
            int at = -1;
            for (int k = 0; k < 512; ++k) if (o[(size_t) k] != 0.0f) { at = k; break; }
            CHECK (at >= 0 && at <= maxAt);                    // within the bound
            minAt = std::min (minAt, at); maxSeen = std::max (maxSeen, at);
            sumAt += at;
            const float v = o[(size_t) at] * o[(size_t) at] * 64.0f;   // gain = sqrt(v / 64)
            minV = std::min (minV, v); maxV = std::max (maxV, v);
        }
        const float velBound = amount * 10.0f;
        CHECK (minV >= 100.0f - velBound - 1.0f && maxV <= 100.0f + velBound + 1.0f);
        if (amount == 0.0f)
            CHECK (minAt == 0 && maxSeen == 0 && std::fabs (minV - 100.0f) < 0.01f && std::fabs (maxV - 100.0f) < 0.01f);
        else
        {
            // zero mean bias: the mean arrival is the fixed delay (no drift against the grid); hits land both before and after it
            CHECK (std::fabs (sumAt / N - fixedDelay) < 0.08 * j + 0.3);
            CHECK (minAt < fixedDelay - j * 0.5 && maxSeen > fixedDelay + j * 0.5 && maxV - minV > velBound);
        }
    }
    // a late start longer than one block carries into the next block
    DrumSampler s;
    s.setHumanise (1.0f);
    s.prepare (SR);
    s.publishKit (make());
    s.pollKit();
    s.noteOn (43, 100, 0);
    std::vector<float> a (8, 0.0f), b (400, 0.0f);
    s.render (a.data(), nullptr, 8, 1.0f);
    s.render (b.data(), nullptr, 400, 1.0f);
    float sum = 0.0f;
    for (float f : a) sum += std::fabs (f);
    for (float f : b) sum += std::fabs (f);
    CHECK (sum > 0.0f);
    // an explicit "not humanised" hit is exactly on its slot
    DrumSampler s2;
    s2.setHumanise (1.0f);
    s2.prepare (SR);
    s2.publishKit (make());
    s2.pollKit();
    for (int i = 0; i < 50; ++i)
    {
        s2.allNotesOff();
        s2.noteOn (43, 100, 5, false);
        std::vector<float> o (64, 0.0f);
        s2.render (o.data(), nullptr, 64, 1.0f);
        CHECK (o[5] != 0.0f && o[4] == 0.0f);
        CHECK (std::fabs (o[5] - std::sqrt (100.0f / 64.0f)) < 1e-5f);
    }
}

/** The engine never humanises the first bar after a start (the count-in / first downbeat) nor test hits, later bars are humanised. */
void testEngineHumaniseSkipsFirstBar()
{
    auto kit = std::make_unique<Kit>();
    kit->sampleRate = SR;
    const int imp = kit->addSample (impulseSample());
    kit->addPiece (pieceOf (36, { { 127, { imp } } }));
    kit->addPiece (pieceOf (38, { { 127, { imp } } }));
    DrumEngine eng;
    eng.prepare (SR, 512);
    eng.publishKit (std::move (kit));
    auto g = std::make_unique<Groove>();
    CHECK (parseGroove (R"({"format":"stackr-groove","version":1,"id":"h","beatsPerBar":4,"bars":1,"events":[[0,36,100]]})", *g));
    eng.publishGroove (std::move (g));
    eng.control().level.store (1.0f);
    eng.control().humanise.store (1.0f);
    eng.control().busBypass.store (true);
    eng.control().requestStart (StartKind::Immediate);
    BlockInfo info;
    info.barSamples = 96000;
    info.beatsPerBar = 4;
    std::vector<int64_t> onsets;
    std::vector<float> l (512), r (512);
    float* outs[2] = { l.data(), r.data() };
    for (int64_t pos = 0; pos < 6 * 96000; pos += 512)
    {
        std::fill (l.begin(), l.end(), 0.0f);
        std::fill (r.begin(), r.end(), 0.0f);
        eng.prepareBlock (info, 512);
        eng.render (outs, 2, 512);
        for (int i = 0; i < 512; ++i) if (l[(size_t) i] != 0.0f) onsets.push_back (pos + i);
    }
    CHECK (onsets.size() >= 6 && onsets[0] == 0);                      // the first downbeat is exactly on the grid
    const int64_t maxJ = (int64_t) std::ceil (0.006 * SR);
    int offGrid = 0;
    for (size_t i = 1; i < onsets.size(); ++i)
    {
        const int64_t into = onsets[i] % 96000;
        CHECK (into <= maxJ);                                          // never early of its bar line, never beyond 2 x 3 ms
        offGrid += into != 0;
    }
    CHECK (offGrid >= 2);                                              // later bars are humanised
    // a test hit is not humanised
    DrumEngine e2;
    e2.prepare (SR, 512);
    auto k2 = std::make_unique<Kit>();
    k2->sampleRate = SR;
    k2->addPiece (pieceOf (36, { { 127, { k2->addSample (impulseSample()) } } }));
    e2.publishKit (std::move (k2));
    e2.control().level.store (1.0f);
    e2.control().humanise.store (1.0f);
    e2.control().busBypass.store (true);
    e2.playTestHit (36);
    std::fill (l.begin(), l.end(), 0.0f);
    e2.prepareBlock (info, 512);
    e2.render (outs, 2, 512);
    CHECK (l[0] != 0.0f);
}

void testHatReleaseAndCrashChoke()
{
    auto k = std::make_unique<Kit>();
    k->sampleRate = SR;
    const int open = k->addSample (constantSample (0.5f, 48000));
    const int closed = k->addSample (constantSample (0.1f, 100));
    const int crash = k->addSample (constantSample (0.4f, 96000));
    k->addPiece (pieceOf (46, { { 127, { open } } }, HAT_GROUP, 60.0f));      // open hat: natural 60 ms release
    k->addPiece (pieceOf (42, { { 127, { closed } } }, HAT_GROUP, 18.0f));
    k->addPiece (pieceOf (49, { { 127, { crash } } }, CRASH_GROUP, 100.0f));
    DrumSampler s;
    s.setHumanise (0.0f);
    s.prepare (SR);
    s.publishKit (std::move (k));
    s.pollKit();

    s.noteOn (46, 64, 0);
    s.noteOn (42, 64, 1000);
    std::vector<float> o (6000, 0.0f);
    s.render (o.data(), nullptr, 6000, 1.0f);
    const int rel = (int) (0.060 * SR);
    CHECK (std::fabs (o[999] - 0.5f) < 1e-5f);
    CHECK (o[1000 + rel / 2] > 0.05f && o[1000 + rel / 2] < 0.5f);       // still decaying 30 ms after the choke (8 ms would be gone)
    for (int i = 1000 + 1; i < 1000 + rel; ++i) CHECK (o[(size_t) i] <= o[(size_t) i - 1] + 0.11f);   // closes down smoothly
    CHECK (o[1000 + rel + 200] == 0.0f);                                  // and then it is gone
    CHECK (s.activeVoices() == 0);

    // a new crash grabs the old one over its release; exactly one crash rings afterwards
    s.allNotesOff();
    s.noteOn (49, 64, 0);
    s.noteOn (49, 64, 500);
    std::vector<float> c (20000, 0.0f);
    s.render (c.data(), nullptr, 20000, 1.0f);
    CHECK (std::fabs (c[19999] - 0.4f) < 1e-5f);
    CHECK (s.activeVoices() == 1);
    // an explicit grab (pedal / choke note)
    s.chokeGroup (CRASH_GROUP, 0);
    std::vector<float> d (6000, 0.0f);
    s.render (d.data(), nullptr, 6000, 1.0f);
    CHECK (d[5999] == 0.0f && s.activeVoices() == 0);
}

// ---------------------------------------------------------------------------------------------- loudness
std::unique_ptr<Kit> kitOfLevel (float a, float noteSpread)
{
    auto k = std::make_unique<Kit>();
    k->sampleRate = SR;
    int n = 0;
    for (int note : { 36, 38, 42, 47, 49 })
    {
        const int s = k->addSample (constantSample (a * (1.0f + noteSpread * (float) n++), 20000));
        k->addPiece (pieceOf (note, { { 60, { s } }, { 127, { s } } }));
    }
    return k;
}

void testKitLoudnessNormalisation()
{
    std::vector<float> finalDb;
    for (float a : { 0.02f, 0.1f, 0.4f })
    {
        auto k = kitOfLevel (a, 0.2f);
        normaliseKit (*k);
        CHECK (k->normGain > 0.1f && k->normGain < 8.0f);
        double sum = 0.0; int c = 0;
        for (int note : { 36, 38, 42, 47 })
        {
            const auto& smp = k->samples[(size_t) k->pieces[(size_t) k->pieceForNote[(size_t) note]].layers.back().samples[0]];
            sum += 20.0 * std::log10 (std::fabs (smp.left[0]) * k->normGain); ++c;
        }
        finalDb.push_back ((float) (sum / c));
    }
    for (float d : finalDb) CHECK (std::fabs (d - KIT_TARGET_RMS_DB) < 0.05f);   // quiet and hot kits end at the same level
    // headroom: a quiet kit with one hot hit is not boosted past full scale
    {
        auto k = std::make_unique<Kit>();
        k->sampleRate = SR;
        Sample s = constantSample (0.01f, 20000);
        s.left[3000] = s.right[3000] = 0.95f;
        const int id = k->addSample (std::move (s));
        for (int note : { 36, 38, 42, 47 }) k->addPiece (pieceOf (note, { { 127, { id } } }));
        normaliseKit (*k);
        CHECK (k->normGain <= 1.0f / 0.95f + 1e-4f);
    }
    // round-robin takes all count: a very quiet take does not make the kit louder than its average
    {
        auto k = std::make_unique<Kit>();
        k->sampleRate = SR;
        const int quiet = k->addSample (constantSample (0.001f, 20000)), loud = k->addSample (constantSample (0.1f, 20000));
        for (int note : { 36, 38, 42, 47 }) k->addPiece (pieceOf (note, { { 127, { quiet, loud } } }));
        auto first = std::make_unique<Kit>();
        first->sampleRate = SR;
        const int q = first->addSample (constantSample (0.001f, 20000));
        for (int note : { 36, 38, 42, 47 }) first->addPiece (pieceOf (note, { { 127, { q } } }));
        normaliseKit (*k);
        normaliseKit (*first);
        CHECK (k->normGain < first->normGain * 0.2f);
    }
    // an empty / silent kit is left alone
    Kit empty;
    CHECK (normaliseKit (empty) == KIT_TARGET_RMS_DB && empty.normGain == 1.0f);

    // shipped kits: kick + snare at velocity 100 through the sampler land within 6.5 dB of each other (Jazz is softer by design: the headroom cap)
    DrumLibrary lib (DrumLibrary::findAssetsRoot());
    CHECK (lib.reload());
    std::vector<float> levels;
    for (const auto& ki : lib.kits())
    {
        juce::String err;
        auto kit = lib.loadKit (ki.id, SR, &err);
        CHECK (kit != nullptr);
        DrumSampler s;
        s.setHumanise (0.0f);
        s.prepare (SR);
        s.publishKit (std::move (kit));
        s.pollKit();
        std::vector<float> l (24000, 0.0f), r (24000, 0.0f);
        s.noteOn (36, 100, 0);
        s.noteOn (38, 100, 0);
        s.render (l.data(), r.data(), 24000, 1.0f);
        levels.push_back (rmsDb (l, 0, 9600));
        std::printf ("  kit %-10s kick+snare RMS %.1f dB\n", ki.id.toRawUTF8(), levels.back());
    }
    CHECK (levels.size() >= 2);
    const auto mm = std::minmax_element (levels.begin(), levels.end());
    CHECK (*mm.second - *mm.first < 6.5f);   // the Jazz kit is softer by design (its peak caps its gain)
}

// ---------------------------------------------------------------------------------------------- bus DSP
struct Rng { uint32_t s = 7; float next() { s = s * 1664525u + 1013904223u; return (float) (s >> 8) * (1.0f / 8388608.0f) - 1.0f; } };

bool okSample (float x) { return std::isfinite (x) && std::fabs (x) <= 1.0f && std::fpclassify (x) != FP_SUBNORMAL; }

void testBusStability()
{
    DrumBus bus;
    bus.prepare (SR);
    Rng rng;
    const int N = 480;
    std::vector<float> l ((size_t) N), r ((size_t) N);
    long blocks = 0;
    auto run = [&] (auto fill, DrumBus::Macros m)
    {
        for (int b = 0; b < 40; ++b)
        {
            m.room = (float) ((b * 7) % 11) / 10.0f;
            bus.setMacros (m);
            for (int i = 0; i < N; ++i) { l[(size_t) i] = fill (b, i); r[(size_t) i] = fill (b, i + 3); }
            bus.process (l.data(), r.data(), N);
            for (int i = 0; i < N; ++i) CHECK (okSample (l[(size_t) i]) && okSample (r[(size_t) i]));
            ++blocks;
        }
    };
    for (float room : { 0.0f, 1.0f })
        for (float punch : { 0.0f, 1.0f })
            for (float tone : { 0.0f, 0.5f, 1.0f })
            {
                DrumBus::Macros m { room, punch, tone, 1.2f };
                run ([&] (int, int) { return rng.next() * 4.0f; }, m);                      // hot white noise
                run ([&] (int b, int i) { return (i == 0 && b % 5 == 0) ? 3.0f : 0.0f; }, m);   // impulses
                run ([&] (int, int) { return 0.9f; }, m);                                   // DC
                run ([&] (int, int i) { return std::sin ((float) i * 0.3f) * 1e-30f; }, m); // vanishing signal
            }
    // garbage in: NaN / inf / huge values are contained and the bus recovers
    DrumBus::Macros m { 0.5f, 0.5f, 0.5f, 1.0f };
    run ([&] (int b, int i) { return (b == 3 && i % 7 == 0) ? std::nanf ("") : (b == 5 && i % 11 == 0) ? INFINITY : (b == 6 ? 1e30f : 0.1f); }, m);
    run ([&] (int, int i) { return std::sin ((float) i * 0.05f) * 0.5f; }, m);
    float peak = 0.0f;
    for (int i = 0; i < N; ++i) peak = std::max (peak, std::fabs (l[(size_t) i]));
    CHECK (peak > 0.05f);                                                                  // still passing audio afterwards

    // silence: the tail decays, the output ends at exactly 0, nothing subnormal on the way
    bus.setMacros ({ 1.0f, 1.0f, 0.5f, 1.0f });
    std::fill (l.begin(), l.end(), 0.5f);
    std::fill (r.begin(), r.end(), 0.5f);
    bus.process (l.data(), r.data(), N);
    long nonZero = 0, total = 0;
    for (int blk = 0; blk < 12 * 100; ++blk)
    {
        std::fill (l.begin(), l.end(), 0.0f);
        std::fill (r.begin(), r.end(), 0.0f);
        bus.process (l.data(), r.data(), N);
        for (int i = 0; i < N; ++i) { CHECK (okSample (l[(size_t) i]) && okSample (r[(size_t) i])); nonZero += l[(size_t) i] != 0.0f; ++total; }
    }
    CHECK (nonZero > 0 && nonZero < total / 2);                                            // had a tail, then true silence
    CHECK (l[N - 1] == 0.0f && r[N - 1] == 0.0f);
    std::printf ("  bus: %ld blocks stable; tail samples %ld of %ld\n", blocks, nonZero, total);
}

void testBusMacrosDoSomething()
{
    auto render = [] (DrumBus::Macros m, float freq)
    {
        DrumBus bus;
        bus.prepare (SR);
        bus.setMacros (m);
        bus.snapToTargets();
        std::vector<float> l (48000, 0.0f), r (48000, 0.0f);
        for (int i = 0; i < 2400; ++i) l[(size_t) i] = r[(size_t) i] = 0.4f * std::sin (6.2831853f * freq * (float) i / 48000.0f) * (1.0f - (float) i / 2400.0f);
        for (int b = 0; b < 100; ++b) bus.process (l.data() + b * 480, r.data() + b * 480, 480);
        return l;
    };
    DrumBus::Macros dry { 0.0f, 0.0f, 0.5f, 1.0f };
    auto m = dry; m.room = 1.0f;
    CHECK (rmsDb (render (m, 400.0f), 12000, 24000) > rmsDb (render (dry, 400.0f), 12000, 24000) + 10.0f);   // room adds a tail
    auto dark = dry; dark.tone = 0.0f;
    auto bright = dry; bright.tone = 1.0f;
    CHECK (rmsDb (render (bright, 8000.0f), 0, 2400) > rmsDb (render (dark, 8000.0f), 0, 2400) + 3.5f);     // tone moves the highs
    auto hard = dry; hard.punch = 1.0f;
    auto soft = dry; soft.punch = 0.0f;
    CHECK (std::fabs (rmsDb (render (hard, 400.0f), 0, 2400) - rmsDb (render (soft, 400.0f), 0, 2400)) > 0.5f);
    CHECK (rmsDb (render (soft, 20.0f), 0, 2400) < rmsDb (render (soft, 400.0f), 0, 2400) - 6.0f);       // low cut
}

// ---------------------------------------------------------------------------------------------- hand-off + RT
std::unique_ptr<Kit> loopKit (float v)
{
    auto k = std::make_unique<Kit>();
    k->sampleRate = SR;
    const int a = k->addSample (constantSample (v, 3000));
    const int b = k->addSample (constantSample (v, 90000));
    for (int note : { 36, 38, 42, 46 })
        k->addPiece (pieceOf (note, { { 60, { a, b } }, { 127, { b } } }, note == 42 || note == 46 ? HAT_GROUP : NO_GROUP));
    normaliseKit (*k);
    return k;
}

void testLazyKitHandoffUnderLoad()
{
    DrumEngine eng;
    eng.prepare (SR, 512);
    eng.publishKit (loopKit (0.2f));
    std::atomic<bool> stop { false };
    std::atomic<long> bad { 0 }, blocks { 0 };
    std::thread audio ([&]
    {
        BlockInfo info;
        info.barSamples = 96000;
        std::vector<float> l (256), r (256);
        float* outs[2] = { l.data(), r.data() };
        int n = 0;
        while (! stop.load())
        {
            std::fill (l.begin(), l.end(), 0.0f);
            std::fill (r.begin(), r.end(), 0.0f);
            eng.prepareBlock (info, 256);
            for (int note : { 36, 38, 42, 46 })
                if ((n + note) % 3 == 0) eng.sampler().noteOn (note, 20 + (n * 7) % 100, (n * 13) % 200);
            eng.render (outs, 2, 256);
            for (int i = 0; i < 256; ++i) if (! std::isfinite (l[(size_t) i]) || std::fabs (l[(size_t) i]) > 1.0f) ++bad;
            ++n; ++blocks;
            std::this_thread::sleep_for (std::chrono::microseconds (200));
        }
    });
    for (int i = 0; i < 400; ++i)                     // the "message thread": kit changes + 60 Hz garbage collection
    {
        eng.publishKit (loopKit (0.1f + 0.01f * (float) (i % 9)));
        eng.collectGarbage();
        std::this_thread::sleep_for (std::chrono::microseconds (500));
    }
    stop = true;
    audio.join();
    CHECK (bad.load() == 0 && blocks.load() > 100);
    eng.collectGarbage();
}

void testAudioPathAllocatesNothing()
{
    DrumEngine eng;
    eng.prepare (SR, 512);
    eng.publishKit (loopKit (0.2f));
    BlockInfo info;
    info.barSamples = 96000;
    std::vector<float> l (512), r (512);
    float* outs[2] = { l.data(), r.data() };
    eng.prepareBlock (info, 512);                     // adopts the kit (the retire / free is the message thread's)
    eng.render (outs, 2, 512);
    eng.control().room.store (0.8f);
    eng.control().punch.store (0.8f);
    long allocs = 0;
    for (int n = 0; n < 200; ++n)
    {
        std::fill (l.begin(), l.end(), 0.0f);
        std::fill (r.begin(), r.end(), 0.0f);
        trackAllocs = true; allocCount = 0;
        eng.prepareBlock (info, 512);
        for (int note : { 36, 38, 42, 46, 36 }) eng.sampler().noteOn (note, 30 + n % 90, n % 300);
        eng.control().tone.store ((float) (n % 10) / 10.0f);
        eng.render (outs, 2, 512);
        trackAllocs = false;
        allocs += allocCount;
        for (int i = 0; i < 512; ++i) { if (! okSample (l[(size_t) i])) std::printf ("bad %g at n=%d i=%d\n", l[(size_t) i], n, i); CHECK (okSample (l[(size_t) i])); }
    }
    CHECK (allocs == 0);
}

void testSettingsMixFields()
{
    DrumSettings s;
    s.room = 0.4f; s.punch = 0.7f; s.tone = 0.2f; s.humanise = 0.55f; s.kitId = "crocell";
    DrumSettings t;
    CHECK (DrumSettings::fromVar (s.toVar(), t));
    CHECK (t == s);
    DrumSettings plain;                                  // an old file without the fields: kit preset + subtle humanise
    CHECK (DrumSettings::fromVar (juce::JSON::parse (R"({"grooveId":"x","level":0.5})"), plain));
    CHECK (plain.room < 0.0f && plain.punch < 0.0f && plain.tone < 0.0f && std::fabs (plain.humanise - 0.3f) < 1e-6f);
    DrumSettings wild;
    CHECK (DrumSettings::fromVar (juce::JSON::parse (R"({"room":7,"punch":-3,"tone":"x","humanise":99})"), wild));
    s.busBypass = true;
    CHECK (DrumSettings::fromVar (s.toVar(), t) && t.busBypass && t == s);
    CHECK (! plain.busBypass);
    CHECK (wild.room == 1.0f && wild.punch == 0.0f && wild.tone < 0.0f && wild.humanise == 1.0f);
}
} // namespace

int main()
{
    testRoundRobinNeverRepeatsAndUsesAll();
    testHumaniseBounds();
    testEngineHumaniseSkipsFirstBar();
    testHatReleaseAndCrashChoke();
    testKitLoudnessNormalisation();
    testBusStability();
    testBusMacrosDoSomething();
    testLazyKitHandoffUnderLoad();
    testAudioPathAllocatesNothing();
    testSettingsMixFields();
    std::printf ("DrumSoundTests: all passed\n");
    return 0;
}
