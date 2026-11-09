#include "DrumBus.h"

#include <algorithm>
#include <cmath>

namespace drums
{
namespace
{
    constexpr double kPi = 3.14159265358979323846;

    // RBJ cookbook biquads.
    void setHighPass (double sr, double f, double q, double& b0, double& b1, double& b2, double& a1, double& a2)
    {
        const double w = 2 * kPi * f / sr, c = std::cos (w), s = std::sin (w), al = s / (2 * q), a0 = 1 + al;
        b0 = (1 + c) / 2 / a0; b1 = -(1 + c) / a0; b2 = (1 + c) / 2 / a0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
    }
    void setLowShelf (double sr, double f, double gainDb, double& b0, double& b1, double& b2, double& a1, double& a2)
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = 2 * kPi * f / sr, c = std::cos (w), s = std::sin (w);
        const double beta = 2 * std::sqrt (A) * s / std::sqrt (2.0);   // slope S = 1
        const double a0 = (A + 1) + (A - 1) * c + beta;
        b0 = A * ((A + 1) - (A - 1) * c + beta) / a0;
        b1 = 2 * A * ((A - 1) - (A + 1) * c) / a0;
        b2 = A * ((A + 1) - (A - 1) * c - beta) / a0;
        a1 = -2 * ((A - 1) + (A + 1) * c) / a0;
        a2 = ((A + 1) + (A - 1) * c - beta) / a0;
    }
    void setHighShelf (double sr, double f, double gainDb, double& b0, double& b1, double& b2, double& a1, double& a2)
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = 2 * kPi * f / sr, c = std::cos (w), s = std::sin (w);
        const double beta = 2 * std::sqrt (A) * s / std::sqrt (2.0);
        const double a0 = (A + 1) - (A - 1) * c + beta;
        b0 = A * ((A + 1) + (A - 1) * c + beta) / a0;
        b1 = -2 * A * ((A - 1) + (A + 1) * c) / a0;
        b2 = A * ((A + 1) + (A - 1) * c - beta) / a0;
        a1 = 2 * ((A - 1) - (A + 1) * c) / a0;
        a2 = ((A + 1) - (A - 1) * c - beta) / a0;
    }
    void setPeak (double sr, double f, double q, double gainDb, double& b0, double& b1, double& b2, double& a1, double& a2)
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = 2 * kPi * f / sr, c = std::cos (w), s = std::sin (w), al = s / (2 * q);
        const double a0 = 1 + al / A;
        b0 = (1 + al * A) / a0; b1 = -2 * c / a0; b2 = (1 - al * A) / a0; a1 = -2 * c / a0; a2 = (1 - al / A) / a0;
    }

    inline float finite (float x) noexcept { return std::isfinite (x) ? x : 0.0f; }
}

void DrumBus::Compressor::configure (double sr) noexcept
{
    attackCoef = std::exp (-1.0f / (float) (attackMs * 0.001 * sr));
    releaseCoef = std::exp (-1.0f / (float) (releaseMs * 0.001 * sr));
}

float DrumBus::Compressor::gainFor (float peak) noexcept
{
    // Attack / release smoothing of the peak level, then a soft-knee gain computer in the log domain.
    env = peak > env ? attackCoef * env + (1.0f - attackCoef) * peak : releaseCoef * env + (1.0f - releaseCoef) * peak;
    if (env < 1.0e-9f)
        return makeup;
    const float levelDb = 20.0f * std::log10 (env);
    const float thDb = 20.0f * std::log10 (threshold);
    const float over = levelDb - thDb;
    float reductionDb = 0.0f;
    if (2.0f * over > kneeDb)
        reductionDb = over * (1.0f - 1.0f / ratio);
    else if (2.0f * over > -kneeDb)
    {
        const float x = over + kneeDb * 0.5f;
        reductionDb = (1.0f - 1.0f / ratio) * x * x / (2.0f * kneeDb);
    }
    reductionDb = std::min (reductionDb, 30.0f);
    return std::pow (10.0f, -reductionDb / 20.0f) * makeup;
}

DrumBus::DrumBus()
{
    glue.threshold = 0.2f; glue.ratio = 2.0f; glue.kneeDb = 8.0f; glue.attackMs = 25.0f; glue.releaseMs = 180.0f;
    punchComp.threshold = 0.04f; punchComp.ratio = 12.0f; punchComp.kneeDb = 6.0f; punchComp.attackMs = 2.0f;
    punchComp.releaseMs = 80.0f; punchComp.makeup = 3.0f;
}

float DrumBus::softClip (float x) noexcept
{
    const float a = std::fabs (x);
    if (a <= 0.8f)
        return x;
    const float y = 0.8f + 0.2f * std::tanh ((a - 0.8f) / 0.2f);
    return x < 0.0f ? -y : y;
}

void DrumBus::prepare (double sampleRate)
{
    sr = sampleRate > 8000.0 ? sampleRate : 44100.0;
    glue.configure (sr);
    punchComp.configure (sr);
    reverb.setSampleRate (sr);
    juce::Reverb::Parameters p;
    p.roomSize = 0.55f; p.damping = 0.55f; p.wetLevel = 1.0f; p.dryLevel = 0.0f; p.width = 1.0f; p.freezeMode = 0.0f;
    reverb.setParameters (p);
    tailSamples = (int64_t) (5.0 * sr);
    smoothCoefPerSample = 1.0f - std::exp (-1.0f / (float) (0.05 * sr));    // ~50 ms
    double b0, b1, b2, a1, a2;
    setHighPass (sr, 38.0, 0.707, b0, b1, b2, a1, a2);
    lowCut.b0 = b0; lowCut.b1 = b1; lowCut.b2 = b2; lowCut.a1 = a1; lowCut.a2 = a2;
    reset();
    cur = target;
    toneDirty = true;
    updateTone();
}

void DrumBus::reset() noexcept
{
    lowCut.clear(); lowShelf.clear(); highShelf.clear(); presence.clear();
    glue.env = punchComp.env = 0.0f;
    reverb.reset();
    quietSamples = tailSamples;
    idle = true;
}

void DrumBus::setMacros (const Macros& m) noexcept
{
    target.room = std::clamp (finite (m.room), 0.0f, 1.0f);
    target.punch = std::clamp (finite (m.punch), 0.0f, 1.0f);
    target.tone = std::clamp (finite (m.tone), 0.0f, 1.0f);
    target.level = std::clamp (finite (m.level), 0.0f, 2.0f);
}

void DrumBus::snapToTargets() noexcept
{
    cur = target;
    toneDirty = true;
    updateTone();
}

void DrumBus::updateTone() noexcept
{
    if (! toneDirty && std::abs (cur.tone - appliedTone) < 1.0e-4f)
        return;
    appliedTone = cur.tone;
    toneDirty = false;
    const double t = (double) cur.tone * 2.0 - 1.0;        // -1 dark .. +1 bright
    double b0, b1, b2, a1, a2;
    setLowShelf (sr, 110.0, -2.0 * t, b0, b1, b2, a1, a2);
    lowShelf.b0 = b0; lowShelf.b1 = b1; lowShelf.b2 = b2; lowShelf.a1 = a1; lowShelf.a2 = a2;
    setHighShelf (sr, std::min (7000.0, sr * 0.3), 6.0 * t, b0, b1, b2, a1, a2);
    highShelf.b0 = b0; highShelf.b1 = b1; highShelf.b2 = b2; highShelf.a1 = a1; highShelf.a2 = a2;
    setPeak (sr, 3400.0, 0.8, 1.0 + 1.5 * t, b0, b1, b2, a1, a2);     // presence: a little always, more when bright
    presence.b0 = b0; presence.b1 = b1; presence.b2 = b2; presence.a1 = a1; presence.a2 = a2;
}

void DrumBus::process (float* l, float* r, int n) noexcept
{
    if (l == nullptr || r == nullptr || n <= 0)
        return;
    juce::ScopedNoDenormals noDenormals;

    for (int start = 0; start < n; start += kChunk)
    {
        const int m = std::min (kChunk, n - start);
        float* L = l + start;
        float* R = r + start;

        // Tail gate: once the input has been silent for longer than any tail, skip the work (output exactly 0).
        float inPeak = 0.0f;
        for (int i = 0; i < m; ++i)
            inPeak = std::max (inPeak, std::max (std::fabs (L[i]), std::fabs (R[i])));
        if (! (inPeak < 1.0e-7f))          // also true for NaN: handled below
            quietSamples = 0;
        else
            quietSamples += m;
        if (quietSamples >= tailSamples)
        {
            if (! idle)
            {
                reset();
                idle = true;
            }
            std::fill (L, L + m, 0.0f);
            std::fill (R, R + m, 0.0f);
            // keep the smoothed macros following their targets while idle
            cur = target;
            continue;
        }
        idle = false;

        // Macro smoothing (once per chunk) and the derived settings.
        const float a = 1.0f - std::pow (1.0f - smoothCoefPerSample, (float) m);
        cur.room += (target.room - cur.room) * a;
        cur.punch += (target.punch - cur.punch) * a;
        cur.tone += (target.tone - cur.tone) * a;
        updateTone();
        glue.ratio = 2.0f + 1.5f * cur.punch;
        glue.makeup = 1.0f + 0.25f * cur.punch;
        const float parallelMix = 0.55f * cur.punch * cur.punch + 0.25f * cur.punch;
        const float roomWet = 0.42f * cur.room * (0.4f + 0.6f * cur.room);
        const float levelStart = cur.level;   // level follows its target per sample below
        (void) levelStart;

        // EQ.
        for (int i = 0; i < m; ++i)
        {
            float x = finite (L[i]), y = finite (R[i]);
            x = presence.run (0, highShelf.run (0, lowShelf.run (0, lowCut.run (0, x))));
            y = presence.run (1, highShelf.run (1, lowShelf.run (1, lowCut.run (1, y))));
            L[i] = x;
            R[i] = y;
        }
        lowCut.flush(); lowShelf.flush(); highShelf.flush(); presence.flush();

        // Room send (wet only) and parallel punch branch, both from the equalised signal.
        for (int i = 0; i < m; ++i)
        {
            wetL[(size_t) i] = L[i] * 0.5f;
            wetR[(size_t) i] = R[i] * 0.5f;
            const float peak = std::max (std::fabs (L[i]), std::fabs (R[i]));
            const float g = punchComp.gainFor (peak);
            parL[(size_t) i] = L[i] * g;
            parR[(size_t) i] = R[i] * g;
        }
        reverb.processStereo (wetL.data(), wetR.data(), m);

        // Glue compressor in series, then sum the branches, master level, soft clip.
        const float levelTarget = target.level;
        for (int i = 0; i < m; ++i)
        {
            const float peak = std::max (std::fabs (L[i]), std::fabs (R[i]));
            const float g = glue.gainFor (peak);
            float x = L[i] * g + parL[(size_t) i] * parallelMix + wetL[(size_t) i] * roomWet;
            float y = R[i] * g + parR[(size_t) i] * parallelMix + wetR[(size_t) i] * roomWet;
            cur.level += (levelTarget - cur.level) * smoothCoefPerSample;
            x = softClip (finite (x) * cur.level);
            y = softClip (finite (y) * cur.level);
            L[i] = x;
            R[i] = y;
        }
        // Denormal / runaway guards on the slow state.
        if (! (glue.env < 1.0e6f)) glue.env = 0.0f;
        if (! (punchComp.env < 1.0e6f)) punchComp.env = 0.0f;
        if (glue.env < 1.0e-20f) glue.env = 0.0f;
        if (punchComp.env < 1.0e-20f) punchComp.env = 0.0f;
    }
}
} // namespace drums
