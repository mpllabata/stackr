#include "DrumSampler.h"

#include <algorithm>
#include <cmath>

namespace drums
{
DrumSampler::DrumSampler()
{
    for (int v = 0; v < 128; ++v)
        velocityGain[(size_t) v] = std::pow ((float) v / 127.0f, 0.75f);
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
        roundRobin.fill (0);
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

void DrumSampler::noteOn (int note, int velocity, int offset) noexcept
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
    if (piece.layers.empty())
        return;

    velocity = std::max (1, std::min (127, velocity));
    const Layer* layer = &piece.layers.back();
    for (const auto& l : piece.layers)
        if (velocity <= l.maxVelocity) { layer = &l; break; }
    if (layer->samples.empty())
        return;
    const uint8_t rr = roundRobin[(size_t) note]++;
    const int sampleIndex = layer->samples[(size_t) rr % layer->samples.size()];
    if (sampleIndex < 0 || sampleIndex >= (int) kit->samples.size())
        return;

    offset = std::max (0, offset);

    // Choke: voices of the same group (closed/pedal hat cuts the open hat; the open hat retriggers itself).
    if (piece.chokeGroup != NO_GROUP)
        for (auto& v : voices)
            if (v.active && v.group == piece.chokeGroup && v.chokeDelay < 0 && v.fadeLeft == 0)
                v.chokeDelay = offset;

    // Voice: when NUM_VOICES are already sounding the oldest fades out (choke fade) instead of being cut;
    // the new note takes any free slot (the pool has NUM_FADING_VOICES spare), else the oldest voice is cut.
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
        oldest->chokeDelay = offset;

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
    slot->sample = &kit->samples[(size_t) sampleIndex];
    slot->pos = 0;
    slot->startDelay = offset;
    slot->gain = velocityGain[(size_t) velocity] * piece.gain;
    slot->group = piece.chokeGroup;
    slot->note = note;
    slot->age = ++ageCounter;
    slot->chokeDelay = -1;
    slot->fadeLeft = 0;
    slot->active = true;
}

void DrumSampler::render (float* outL, float* outR, int n, float gain) noexcept
{
    if (outL == nullptr || n <= 0)
        return;
    for (auto& v : voices)
    {
        if (! v.active)
            continue;
        const Sample& s = *v.sample;
        const int len = s.length();
        int i = std::min (v.startDelay, n);
        v.startDelay = 0;
        const float* l = s.left.data();
        const float* r = s.right.data();
        const float g = gain * v.gain;
        const float fadeStep = 1.0f / (float) chokeSamples;
        for (; i < n && v.pos < len; ++i, ++v.pos)
        {
            float env = 1.0f;
            if (v.fadeLeft == 0 && v.chokeDelay >= 0 && i >= v.chokeDelay)
            {
                v.fadeLeft = chokeSamples;
                v.chokeDelay = -1;
            }
            if (v.fadeLeft > 0)
            {
                env = (float) v.fadeLeft * fadeStep;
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
} // namespace drums
