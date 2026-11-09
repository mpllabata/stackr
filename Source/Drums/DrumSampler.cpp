#include "DrumSampler.h"

#include <algorithm>
#include <cmath>

namespace drums
{
namespace
{
    constexpr float kHalfPi = 1.5707963267948966f;
    constexpr float kVelocityCurve = 0.5f;      // gain slope inside a layer (the layers carry most of the dynamics)
    constexpr float kHumaniseVelocity = 10.0f;  // +/- velocity at humanise = 1
    constexpr double kHumaniseTimingMs = 3.0;   // +/-3 ms at humanise = 1, around a fixed delay of the same size (a hit can't be sent before its slot)
    constexpr float kCrossfadeSkip = 0.04f;     // a neighbour layer below this weight is not started

    inline float layerGain (int velocity, float centre) noexcept
    {
        return std::min (1.6f, std::pow ((float) velocity / std::max (1.0f, centre), kVelocityCurve));
    }
}

DrumSampler::DrumSampler()
{
    for (auto& a : lastPick)
        a.fill (-1);
}

void DrumSampler::prepare (double sampleRate)
{
    preparedRate = sampleRate;
    chokeSamples = std::max (8, (int) std::lround (CHOKE_MS * 0.001 * sampleRate));
    allNotesOff();
}

void DrumSampler::pollKit() noexcept
{
    if (kits.poll())
    {
        allNotesOff();             // voices point into the retired kit
        for (auto& a : lastPick)
            a.fill (-1);
    }
}

void DrumSampler::allNotesOff() noexcept
{
    for (auto& v : voices)
        v = Voice {};
}

int DrumSampler::activeVoices() const noexcept
{
    int n = 0;
    for (const auto& v : voices)
        n += (v.active && v.fadeLeft == 0 && v.chokeDelay < 0) ? 1 : 0;
    return n;
}

float DrumSampler::nextRandom01() noexcept
{
    rng ^= rng << 13;           // xorshift32: no state beyond one word, no locks, deterministic when seeded
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return (float) (rng >> 8) * (1.0f / 16777216.0f);
}

void DrumSampler::chokeGroup (int group, int offset) noexcept
{
    if (group == NO_GROUP)
        return;
    offset = std::max (0, offset);
    for (auto& v : voices)
        if (v.active && v.group == group && v.chokeDelay < 0 && v.fadeLeft == 0)
            v.chokeDelay = offset;
}

void DrumSampler::startVoice (const Sample* s, float gain, int group, int note, int offset, int releaseSamples) noexcept
{
    // When NUM_VOICES are already sounding the oldest fades out (short fade) instead of being cut; the new note
    // takes any free slot (the pool has NUM_FADING_VOICES spare), else the oldest voice is cut.
    int sounding = 0;
    Voice* oldest = nullptr;
    for (auto& v : voices)
        if (v.active && v.fadeLeft == 0 && v.chokeDelay < 0)
        {
            ++sounding;
            if (oldest == nullptr || v.age < oldest->age)
                oldest = &v;
        }
    if (sounding >= NUM_VOICES && oldest != nullptr)
    {
        oldest->chokeDelay = offset;
        oldest->fastFade = true;
    }

    Voice* slot = nullptr;
    for (auto& v : voices)
        if (! v.active) { slot = &v; break; }
    if (slot == nullptr)
    {
        slot = &voices[0];
        for (auto& v : voices)
            if (v.age < slot->age)
                slot = &v;
    }
    slot->sample = s;
    slot->pos = 0;
    slot->startDelay = offset;
    slot->gain = gain;
    slot->group = group;
    slot->note = note;
    slot->age = ++ageCounter;
    slot->chokeDelay = -1;
    slot->fadeLeft = 0;
    slot->fadeTotal = 1;
    slot->releaseSamples = std::max (8, releaseSamples);
    slot->fastFade = false;
    slot->active = true;
}

void DrumSampler::noteOn (int note, int velocity, int offset, bool humanised) noexcept
{
    const Kit* kit = kits.get();
    if (kit == nullptr || note < 0 || note > 127)
        return;
    if (preparedRate > 0.0 && std::abs (kit->sampleRate - preparedRate) > 0.5)
        return;                 // old-rate kit after a device rate change: silent, never wrong-pitched
    const int pi = kit->pieceForNote[(size_t) note];
    if (pi < 0)
        return;
    const Piece& piece = kit->pieces[(size_t) pi];
    const int nLayers = (int) piece.layers.size();
    if (nLayers == 0)
        return;

    // Humanise: a little random velocity and timing per hit (not for the first bar, previews or test hits: `humanised` = false).
    const float h = humanise.load (std::memory_order_relaxed);
    offset = std::max (0, offset);
    if (h > 0.0f && humanised)
    {
        velocity += (int) std::lround ((nextRandom01() * 2.0f - 1.0f) * h * kHumaniseVelocity);
        const double j = (double) h * kHumaniseTimingMs * 0.001 * preparedRate;
        offset += (int) std::lround (j + ((double) nextRandom01() * 2.0 - 1.0) * j);   // [0, 2j]: mean = the fixed delay j, no drift
    }
    velocity = std::max (1, std::min (127, velocity));

    // Layer: the one whose range holds the velocity; between two layer centres the neighbours are cross-faded
    // (equal power), so a velocity sweep has no steps.
    int li = nLayers - 1;
    for (int i = 0; i < nLayers; ++i)
        if (velocity <= piece.layers[(size_t) i].maxVelocity) { li = i; break; }
    auto centreOf = [&] (int i)
    {
        const int lo = i == 0 ? 1 : piece.layers[(size_t) i - 1].maxVelocity + 1;
        const int hi = std::max (lo, piece.layers[(size_t) i].maxVelocity);
        return 0.5f * (float) (lo + hi);
    };
    const float cA = centreOf (li);
    int lj = -1;
    float wA = 1.0f, wB = 0.0f;
    if (velocity >= (int) std::ceil (cA) && li + 1 < nLayers)
        lj = li + 1;
    else if (velocity < (int) std::floor (cA) && li > 0)
        lj = li - 1;
    if (lj >= 0)
    {
        const float cB = centreOf (lj);
        const float t = std::min (1.0f, std::max (0.0f, ((float) velocity - cA) / (cB - cA)));
        wA = std::cos (t * kHalfPi);
        wB = std::sin (t * kHalfPi);
        if (wB < kCrossfadeSkip) { lj = -1; wA = 1.0f; wB = 0.0f; }
    }

    auto pick = [&] (int layerIndex) -> int
    {
        const Layer& l = piece.layers[(size_t) layerIndex];
        const int n = (int) l.samples.size();
        if (n == 0)
            return -1;
        auto& last = lastPick[(size_t) note][(size_t) std::min (layerIndex, 7)];
        int k = 0;
        if (n > 1)
        {
            if (last < 0 || last >= n)
                k = (int) (nextRandom01() * (float) n) % n;
            else
            {
                k = (int) (nextRandom01() * (float) (n - 1)) % (n - 1);   // round-robin without an immediate repeat
                if (k >= last) ++k;
            }
            k = std::min (k, n - 1);
        }
        last = (int16_t) k;
        const int idx = l.samples[(size_t) k];
        return (idx >= 0 && idx < (int) kit->samples.size()) ? idx : -1;
    };

    const int ia = pick (li);
    const int ib = lj >= 0 ? pick (lj) : -1;
    if (ia < 0 && ib < 0)
        return;

    // Choke: voices of the same group (a new hat cuts the sounding hat, a new crash grabs the old one).
    chokeGroup (piece.chokeGroup, offset);

    const int release = (int) std::lround (piece.releaseMs * 0.001 * preparedRate);
    const float base = kit->normGain * piece.gain;
    if (ia >= 0)
        startVoice (&kit->samples[(size_t) ia], base * wA * layerGain (velocity, cA), piece.chokeGroup, note, offset, release);
    if (ib >= 0)
        startVoice (&kit->samples[(size_t) ib], base * wB * layerGain (velocity, centreOf (lj)), piece.chokeGroup, note, offset, release);
}

void DrumSampler::render (float* outL, float* outR, int n, float gain) noexcept
{
    if (outL == nullptr || n <= 0)
        return;
    for (auto& v : voices)
    {
        if (! v.active)
            continue;
        if (v.startDelay >= n)            // humanised late start beyond this block
        {
            v.startDelay -= n;
            if (v.chokeDelay >= 0)
                v.chokeDelay = std::max (0, v.chokeDelay - n);
            continue;
        }
        const Sample& s = *v.sample;
        const int len = s.length();
        int i = v.startDelay;
        v.startDelay = 0;
        const float* l = s.left.data();
        const float* r = s.right.data();
        const float g = gain * v.gain;
        for (; i < n && v.pos < len; ++i, ++v.pos)
        {
            float env = 1.0f;
            if (v.fadeLeft == 0 && v.chokeDelay >= 0 && i >= v.chokeDelay)
            {
                v.fadeTotal = v.fastFade ? chokeSamples : v.releaseSamples;
                v.fadeLeft = v.fadeTotal;
                v.chokeDelay = -1;
            }
            if (v.fadeLeft > 0)
            {
                const float f = (float) v.fadeLeft / (float) v.fadeTotal;
                env = f * f;              // quadratic: a natural, click-free decay
                if (--v.fadeLeft == 0)
                {
                    v.active = false;
                    break;
                }
            }
            outL[i] += l[v.pos] * g * env;
            if (outR != nullptr)
                outR[i] += r[v.pos] * g * env;
        }
        if (v.pos >= len)
            v.active = false;
        // A choke requested for a later block position that this block did not reach stays pending.
        if (v.chokeDelay >= 0)
            v.chokeDelay = std::max (0, v.chokeDelay - n);
    }
}

//==============================================================================
float normaliseKit (Kit& kit)
{
    double sumDb = 0.0;
    int count = 0;
    const double rate = kit.sampleRate > 0.0 ? kit.sampleRate : 44100.0;
    const int window = std::max (1, (int) (0.2 * rate));
    for (int note : { 36, 38, 42, 47 })
    {
        const int pi = kit.pieceForNote[(size_t) note];
        if (pi < 0)
            continue;
        const Piece& p = kit.pieces[(size_t) pi];
        const Layer* layer = nullptr;
        for (const auto& l : p.layers)
            if (100 <= l.maxVelocity) { layer = &l; break; }
        if (layer == nullptr && ! p.layers.empty())
            layer = &p.layers.back();
        if (layer == nullptr || layer->samples.empty())
            continue;
        // mean energy over ALL round-robin takes of that layer (one odd take must not set the kit's level)
        double e = 0.0;
        int takes = 0;
        for (int si : layer->samples)
        {
            if (si < 0 || si >= (int) kit.samples.size())
                continue;
            const Sample& s = kit.samples[(size_t) si];
            const int n = std::min (window, s.length());
            if (n <= 0)
                continue;
            double te = 0.0;
            for (int i = 0; i < n; ++i)
                te += 0.5 * ((double) s.left[(size_t) i] * s.left[(size_t) i] + (double) s.right[(size_t) i] * s.right[(size_t) i]);
            e += te / n;
            ++takes;
        }
        if (takes == 0)
            continue;
        const double rms = std::sqrt (e / takes) * p.gain;
        if (rms > 1.0e-6)
        {
            sumDb += 20.0 * std::log10 (rms);
            ++count;
        }
    }
    if (count == 0)
    {
        kit.normGain = 1.0f;
        return KIT_TARGET_RMS_DB;
    }
    const float meanDb = (float) (sumDb / count);
    float gain = std::min (8.0f, std::max (0.1f, std::pow (10.0f, (KIT_TARGET_RMS_DB - meanDb) / 20.0f)));

    // Headroom: never boost a kit past the point where its loudest sample (x piece gain) would exceed full scale.
    float peak = 0.0f;
    for (const auto& p : kit.pieces)
        for (const auto& l : p.layers)
            for (int si : l.samples)
                if (si >= 0 && si < (int) kit.samples.size())
                {
                    const Sample& s = kit.samples[(size_t) si];
                    float m = 0.0f;
                    for (float x : s.left) m = std::max (m, std::fabs (x));
                    for (float x : s.right) m = std::max (m, std::fabs (x));
                    peak = std::max (peak, m * p.gain);
                }
    if (peak > 1.0e-6f)
        gain = std::min (gain, 1.0f / peak);
    kit.normGain = gain;
    return meanDb;
}
} // namespace drums
