#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

//==============================================================================
/**
    TempoGrid - pure tempo/bar/beat math for the metronome, count-in and tempo display (M8).

    Everything here is allocation-free and JUCE-free except TempoState's JSON. The grid is a
    periodic beat lattice described by GridShape: `beatsPerPeriod` beats evenly spread over
    `periodSamples` samples. Beat k sits at floor(k * period / beats), so the pattern repeats
    exactly every `period` samples even when the beat length is not a whole number of samples.

    - Set-tempo mode: period = ONE bar (round(60 / bpm * beatsPerBar * sr)), beats = beatsPerBar.
      Loops are whole numbers of bars, so every loop boundary lies on the lattice.
    - Free mode (after the first loop): period = the master loop length, beats = bars * beatsPerBar.
      The BPM is derived from that length for display and for the click.

    A future drum clock can drive the grid by publishing its own GridShape (same atomics).
*/
namespace tempo
{
constexpr double MIN_BPM = 40.0;
constexpr double MAX_BPM = 240.0;
constexpr double DEFAULT_BPM = 120.0;
constexpr int    MIN_BEATS_PER_BAR = 2;
constexpr int    MAX_BEATS_PER_BAR = 7;
constexpr int    MAX_BARS = 64;       ///< largest bars-per-loop the grid will assume / a first loop may snap to
constexpr int    MAX_COUNT_IN_BARS = 2;
constexpr double INFER_LOW_BPM  = 80.0;   ///< bars-per-loop inference prefers a BPM in [80, 160]
constexpr double INFER_HIGH_BPM = 160.0;

enum class Mode : int { Free = 0, SetTempo = 1 };

/** Exact float equality without -Wfloat-equal noise (values here are stored/clamped, not computed). */
inline bool same (double a, double b) noexcept { return ! (a < b) && ! (b < a); }

inline double clampBpm (double bpm) noexcept
{
    return std::round (std::clamp (bpm, MIN_BPM, MAX_BPM) * 10.0) / 10.0;   // 0.1 BPM resolution
}

//==============================================================================
/** User-facing tempo settings: persisted in the app settings and (later) in sessions. */
struct TempoState
{
    Mode  mode = Mode::Free;
    double bpm = DEFAULT_BPM;       ///< Set-tempo BPM (Free mode derives its BPM from the loop)
    int   beatsPerBar = 4;          ///< FELT beats per bar: simple meters = quarter notes, compound meters = dotted quarters
    bool  compound = false;         ///< compound meter (6/8, 9/8, 12/8): the beat is a dotted quarter and the BPM counts those
    int   countInBars = 1;          ///< 0, 1 or 2 bars before the FIRST loop (Set-tempo only)
    bool  metronomeOn = false;
    float clickLevel = 0.6f;        ///< 0..1

    /** Clamp every field into its legal range. */
    void sanitise() noexcept;

    std::string toJson() const;
    /** Parses and sanitises; returns false (leaving `out` untouched) on malformed JSON. */
    static bool fromJson (const std::string& text, TempoState& out);

    bool operator== (const TempoState& o) const noexcept
    {
        return mode == o.mode && same (bpm, o.bpm) && beatsPerBar == o.beatsPerBar && compound == o.compound
            && countInBars == o.countInBars && metronomeOn == o.metronomeOn && same (clickLevel, o.clickLevel);
    }
};

//==============================================================================
// Time signature helpers. The grid only ever counts FELT beats (GridShape::beatsPerBar): a simple meter has
// `beatsPerBar` quarter-note beats (4/4 = 4), a compound meter has `beatsPerBar` dotted-quarter beats of three
// eighths each (12/8 = 4 beats, 6/8 = 2, 9/8 = 3), and the BPM is the felt-beat BPM (a slow 12/8 blues at
// "52 BPM" is 52 dotted quarters per minute). Bars, loop snapping, count-in and the click therefore need no
// special cases: they all work on felt beats.

/** Ticks (PPQ 480 per quarter) in one felt beat. */
constexpr int beatTicks (bool compound) noexcept { return compound ? 720 : 480; }
/** Eighth-note count over the bar for the numerator shown to the user (12 for 12/8, 4 for 4/4 as a quarter count). */
inline int displayNumerator (int beatsPerBar, bool compound) noexcept { return compound ? beatsPerBar * 3 : beatsPerBar; }
inline int displayDenominator (bool compound) noexcept { return compound ? 8 : 4; }
/** "4/4", "6/8", "12/8". */
inline std::string signatureText (int beatsPerBar, bool compound)
{
    return std::to_string (displayNumerator (beatsPerBar, compound)) + "/" + std::to_string (displayDenominator (compound));
}
/** Quarter-note BPM equivalent of the felt-beat BPM (x1.5 for compound meters). */
inline double quarterBpm (double feltBpm, bool compound) noexcept { return compound ? feltBpm * 1.5 : feltBpm; }
/** BPM that keeps the same real speed when the meter flips between simple and compound: the felt beat of a compound
    meter is a dotted quarter (1.5 quarters), so 12/8 at 52 felt BPM is 78 quarters/min = 78 BPM in 4/4. */
inline double retargetBpmForMeter (double bpm, bool fromCompound, bool toCompound) noexcept
{
    if (fromCompound == toCompound) return bpm;
    return toCompound ? bpm / 1.5 : bpm * 1.5;
}

/** Next signature in the UI cycle: 2/4 .. 7/4, then 6/8, 9/8, 12/8, then back to 2/4. */
inline void cycleSignature (int& beatsPerBar, bool& compound) noexcept
{
    if (! compound)
    {
        if (beatsPerBar < MAX_BEATS_PER_BAR) { ++beatsPerBar; return; }
        compound = true;
        beatsPerBar = 2;
        return;
    }
    if (beatsPerBar < 4) { ++beatsPerBar; return; }   // 6/8 -> 9/8 -> 12/8
    compound = false;
    beatsPerBar = MIN_BEATS_PER_BAR;
}

struct GridShape
{
    int64_t periodSamples = 0;   ///< 0 = no grid (Free mode before the first loop)
    int     beatsPerPeriod = 0;
    int     beatsPerBar = 4;

    bool valid() const noexcept
    {
        return periodSamples > 0 && beatsPerPeriod > 0 && beatsPerBar > 0 && beatsPerPeriod % beatsPerBar == 0;
    }
    int64_t barSamples() const noexcept
    {
        return valid() ? periodSamples * beatsPerBar / beatsPerPeriod : 0;
    }
    double bpm (double sampleRate) const noexcept
    {
        return valid() ? 60.0 * sampleRate * beatsPerPeriod / (double) periodSamples : 0.0;
    }
    bool operator== (const GridShape& o) const noexcept
    {
        return periodSamples == o.periodSamples && beatsPerPeriod == o.beatsPerPeriod && beatsPerBar == o.beatsPerBar;
    }
};

/** One 64-bit word so the audio thread never sees a torn shape: period (40 bits), beatsPerPeriod (16), beatsPerBar (8). */
inline uint64_t packShape (const GridShape& s) noexcept
{
    if (! s.valid() || s.periodSamples >= (int64_t (1) << 40) || s.beatsPerPeriod > 0xFFFF)
        return 0;
    return (uint64_t) s.periodSamples | ((uint64_t) s.beatsPerPeriod << 40) | ((uint64_t) s.beatsPerBar << 56);
}

inline GridShape unpackShape (uint64_t w) noexcept
{
    GridShape s;
    s.periodSamples = (int64_t) (w & ((uint64_t (1) << 40) - 1));
    s.beatsPerPeriod = (int) ((w >> 40) & 0xFFFF);
    s.beatsPerBar = (int) ((w >> 56) & 0xFF);
    return s.valid() ? s : GridShape {};
}

//==============================================================================
// bpm <-> length

/** Samples in one bar at `bpm` (rounded to a whole sample). */
inline int64_t barSamplesForBpm (double bpm, int beatsPerBar, double sampleRate) noexcept
{
    return (int64_t) std::llround (60.0 / clampBpm (bpm) * beatsPerBar * sampleRate);
}

/** BPM of a loop of `lengthSamples` that holds `bars` bars. 0 if inputs are degenerate. */
inline double bpmFromLoop (int64_t lengthSamples, int bars, int beatsPerBar, double sampleRate) noexcept
{
    if (lengthSamples <= 0 || bars <= 0 || beatsPerBar <= 0 || sampleRate <= 0.0)
        return 0.0;
    return 60.0 * sampleRate * bars * beatsPerBar / (double) lengthSamples;
}

/** Bars-per-loop guess for a recorded loop. Considers 1,2,4,..,64 bars and picks the one whose BPM
    is nearest the [80,160] window (log distance); inside the window the one nearest 120 wins. */
inline int inferBars (int64_t lengthSamples, int beatsPerBar, double sampleRate) noexcept
{
    int best = 1;
    double bestScore = 1e30;
    for (int bars = 1; bars <= MAX_BARS; bars *= 2)
    {
        const double bpm = bpmFromLoop (lengthSamples, bars, beatsPerBar, sampleRate);
        if (bpm <= 0.0)
            return 1;
        double score;
        if (bpm < INFER_LOW_BPM)        score = std::log (INFER_LOW_BPM / bpm);
        else if (bpm > INFER_HIGH_BPM)  score = std::log (bpm / INFER_HIGH_BPM);
        else                            score = 0.0;
        score = score * 1000.0 + std::fabs (std::log (bpm / 120.0));   // tie-break towards 120
        if (score < bestScore)
        {
            bestScore = score;
            best = bars;
        }
    }
    return best;
}

/** The grid in force: Set mode uses the set BPM; Free mode needs a master loop and its bars. */
inline GridShape makeShape (const TempoState& st, int64_t masterLengthSamples, int masterBars, double sampleRate) noexcept
{
    GridShape s;
    s.beatsPerBar = st.beatsPerBar;
    if (st.mode == Mode::SetTempo)
    {
        s.periodSamples = barSamplesForBpm (st.bpm, st.beatsPerBar, sampleRate);
        s.beatsPerPeriod = st.beatsPerBar;
    }
    else if (masterLengthSamples > 0 && masterBars > 0)
    {
        s.periodSamples = masterLengthSamples;
        s.beatsPerPeriod = masterBars * st.beatsPerBar;
    }
    return s.valid() ? s : GridShape {};
}

//==============================================================================
// beat lattice

inline int64_t floorDiv (int64_t a, int64_t b) noexcept
{
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0)))
        --q;
    return q;
}

/** Sample position of beat k inside the period (k may exceed beatsPerPeriod: it just continues). */
inline int64_t beatPos (const GridShape& s, int64_t k) noexcept
{
    return floorDiv (k * s.periodSamples, s.beatsPerPeriod);
}

/** Call `fn(offset, beatInBar)` for every beat that starts in [base, base + n). `base` is the
    lattice position of sample 0 of the block (may be negative: the count-in runs at negative
    positions, counted back from the recording start). `offset` is the sample inside the block. */
template <typename Fn>
inline void forEachBeat (const GridShape& s, int64_t base, int n, Fn&& fn)
{
    if (! s.valid() || n <= 0)
        return;

    const int64_t m = floorDiv (base, s.periodSamples);
    const int64_t r = base - m * s.periodSamples;                        // [0, period)
    int64_t k = (r * s.beatsPerPeriod) / s.periodSamples;                // first guess, then fix up
    while (k > 0 && beatPos (s, k - 1) >= r) --k;
    while (beatPos (s, k) < r) ++k;

    for (;; ++k)
    {
        const int64_t off = beatPos (s, k) - r;
        if (off >= n)
            break;
        const int64_t absK = m * s.beatsPerPeriod + k;
        fn ((int) off, (int) (absK - floorDiv (absK, s.beatsPerBar) * s.beatsPerBar));
    }
}

struct BarBeat
{
    int64_t bar = 0;   ///< 0-based; negative during the count-in
    int     beat = 0;  ///< 0-based beat inside the bar
};

/** Bar/beat that contains lattice position `pos` (negative = count-in). */
inline BarBeat barBeatAt (const GridShape& s, int64_t pos) noexcept
{
    if (! s.valid())
        return {};
    const int64_t m = floorDiv (pos, s.periodSamples);
    const int64_t r = pos - m * s.periodSamples;
    int64_t k = (r * s.beatsPerPeriod) / s.periodSamples;
    while (k > 0 && beatPos (s, k) > r) --k;
    while (beatPos (s, k + 1) <= r) ++k;
    const int64_t absK = m * s.beatsPerPeriod + k;
    const int64_t bar = floorDiv (absK, s.beatsPerBar);
    return { bar, (int) (absK - bar * s.beatsPerBar) };
}

//==============================================================================
/** Tap tempo: average of the intervals between the last MAX_TAPS taps; a gap > RESET_MS starts over. */
class TapTempo
{
public:
    static constexpr int    MAX_TAPS = 4;
    static constexpr double RESET_MS = 2000.0;

    /** Register a tap at `nowMs`. Returns the averaged BPM (clamped, 0.1 resolution) once at least
        two taps are in the window, otherwise 0. */
    double tap (double nowMs) noexcept
    {
        if (count > 0 && nowMs - times[(size_t) (count - 1)] > RESET_MS)
            count = 0;
        if (count == MAX_TAPS)
        {
            for (int i = 1; i < MAX_TAPS; ++i)
                times[(size_t) (i - 1)] = times[(size_t) i];
            --count;
        }
        times[(size_t) count++] = nowMs;
        if (count < 2)
            return 0.0;
        const double avgMs = (times[(size_t) (count - 1)] - times[0]) / (count - 1);
        return avgMs > 0.0 ? clampBpm (60000.0 / avgMs) : 0.0;
    }

    void reset() noexcept { count = 0; }
    int  numTaps() const noexcept { return count; }

private:
    std::array<double, MAX_TAPS> times {};
    int count = 0;
};
} // namespace tempo
