#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "RtHandoff.h"

namespace drums
{
//==============================================================================
/**
    DrumSampler -- custom one-shot sample player (no juce::Synthesiser).

    Kit      : immutable, fully preloaded float samples (built on a background thread by DrumLibrary,
               or programmatically in tests), keyed by GM drum note. Each piece has 1..N velocity
               layers and a round-robin list per layer, plus a choke group.
    Sampler  : fixed pool of NUM_VOICES voices, owned by the audio thread. noteOn() starts a voice at a
               sample offset inside the current block; render() then mixes the block. Hi-hat choke:
               closed/pedal hat notes fade out any sounding open hat (and an open hat retriggers
               itself) over CHOKE_MS. When all voices are busy the oldest fades out and the new note takes another slot.
    Everything the audio thread touches is preallocated: no allocation, locks or I/O in noteOn/render.
*/
constexpr int NUM_VOICES = 24;        ///< audible (non-fading) voices
constexpr int NUM_FADING_VOICES = 8;  ///< extra slots so a stolen voice can fade out instead of being cut
constexpr double CHOKE_MS = 8.0;
constexpr int NO_GROUP = 0;
constexpr int HAT_GROUP = 1;     ///< closed / pedal / open hat: a new hat hit chokes the sounding ones
constexpr int CRASH_GROUP = 2;   ///< a new crash chokes the previous crash (the drummer grabs it)
constexpr float DEFAULT_HUMANISE = 0.3f;
/** Kit loudness reference: the mean RMS (dBFS, first 200 ms of the velocity-100 hit of kick, snare, hat, tom). */
constexpr float KIT_TARGET_RMS_DB = -22.0f;

struct Sample
{
    std::vector<float> left;
    std::vector<float> right;      ///< same length as left (mono kits duplicate)
    int length() const noexcept { return (int) left.size(); }
};

struct Layer
{
    int maxVelocity = 127;                 ///< layer used while velocity <= maxVelocity (ascending)
    std::vector<int> samples;              ///< indices into Kit::samples, round-robin
};

struct Piece
{
    int note = 36;
    int chokeGroup = NO_GROUP;
    float gain = 1.0f;                     ///< per-piece trim
    float releaseMs = 8.0f;                ///< fade-out when a voice of this piece is choked (open hat: a natural, longer release)
    std::vector<Layer> layers;
};

/** The drum-bus macros a kit asks for by default (0..1). */
struct BusPreset
{
    float room = 0.25f;
    float punch = 0.30f;
    float tone = 0.50f;      ///< 0 = dark, 0.5 = neutral, 1 = bright
};

struct Kit
{
    std::string id;
    std::string name;
    double sampleRate = 44100.0;
    std::vector<Sample> samples;
    std::vector<Piece> pieces;
    std::array<int16_t, 128> pieceForNote {};   ///< -1 = no piece
    float normGain = 1.0f;                      ///< per-kit loudness normalisation (set by normaliseKit)
    BusPreset bus;

    Kit() { pieceForNote.fill (-1); }

    /** Registers `p` (its layers must already index valid samples). Later pieces replace earlier ones for a note. */
    void addPiece (Piece p)
    {
        pieceForNote[(size_t) (p.note & 127)] = (int16_t) pieces.size();
        pieces.push_back (std::move (p));
    }
    int addSample (Sample s)
    {
        samples.push_back (std::move (s));
        return (int) samples.size() - 1;
    }
    bool valid() const noexcept { return ! pieces.empty() && ! samples.empty(); }
};

/** Measures the kit's loudness (see KIT_TARGET_RMS_DB) and sets kit.normGain so every kit plays at the same level.
    Message / background thread. Returns the measured mean RMS in dBFS (or KIT_TARGET_RMS_DB when nothing is measurable). */
float normaliseKit (Kit& kit);

class DrumSampler
{
public:
    DrumSampler();

    /** Message thread. Hand a finished kit to the audio thread. */
    void publishKit (std::unique_ptr<Kit> k) { kits.publish (std::move (k)); }
    /** Message thread. Free kits the audio thread has retired. */
    void collectGarbage() { kits.collect(); }

    /** Call while the audio thread is not running (device start). */
    void prepare (double sampleRate);

    //==========================================================================
    // Audio thread
    /** Adopt a newly published kit (silences all voices: they point into the old kit). Call once per block. */
    void pollKit() noexcept;

    /** Start `note` at `velocity` (1..127) `offset` samples into the next render(). Unmapped notes are ignored. When
        all NUM_VOICES are sounding the oldest fades out over CHOKE_MS (no hard cut). A kit built for another rate
        than prepare()'s is ignored (silent rather than wrong-pitched) until the controller publishes a matching one. */
    void noteOn (int note, int velocity, int offset, bool humanise = true) noexcept;

    /** Mix `n` samples into out[0] (and out[1] if non-null). Adds, never overwrites. `gain` is the master level. */
    void render (float* outL, float* outR, int n, float gain) noexcept;

    void allNotesOff() noexcept;

    /** Message thread: 0..1 amount of random per-hit variation: velocity +/-10 and timing +/-3 ms at 1. Timing is centred (zero mean)
        around a fixed delay of `amount` x 3 ms, so hits can be early or late of each other without the drums drifting off the grid. */
    void setHumanise (float amount) noexcept { humanise.store (amount < 0.0f ? 0.0f : amount > 1.0f ? 1.0f : amount, std::memory_order_relaxed); }
    /** Audio thread: fade out every voice of `group` (a hat pedal / cymbal grab), `offset` samples into the block. */
    void chokeGroup (int group, int offset) noexcept;
    /** Test hook: reseed the humanise / round-robin generator. */
    void seed (uint32_t s) noexcept { rng = s != 0 ? s : 1u; }

    /** Sounding voices, not counting ones already fading out. */
    int activeVoices() const noexcept;
    const Kit* currentKit() const noexcept { return kits.get(); }
    double kitSampleRate() const noexcept { return kits.get() != nullptr ? kits.get()->sampleRate : 0.0; }

private:
    struct Voice
    {
        const Sample* sample = nullptr;
        int pos = 0;               ///< next sample to play
        int startDelay = 0;        ///< samples to wait inside the next block
        float gain = 0.0f;
        int group = NO_GROUP;
        int note = 0;
        uint32_t age = 0;
        int chokeDelay = -1;       ///< >= 0: start fading after this many samples of the next block
        int fadeLeft = 0;          ///< > 0 while fading out
        int fadeTotal = 1;         ///< length of that fade (the piece's release)
        int releaseSamples = 1;    ///< fade length used when this voice is choked
        bool fastFade = false;     ///< stolen voice: fade over CHOKE_MS, not the piece's release
        bool active = false;
    };

    void startVoice (const Sample* s, float gain, int group, int note, int offset, int releaseSamples) noexcept;
    float nextRandom01() noexcept;

    RtHandoff<Kit> kits;
    std::array<Voice, NUM_VOICES + NUM_FADING_VOICES> voices {};
    std::array<std::array<int16_t, 8>, 128> lastPick {};   ///< last sample used per note and layer (round-robin never repeats it)
    std::atomic<float> humanise { DEFAULT_HUMANISE };
    uint32_t rng = 0x9E3779B9u;
    uint32_t ageCounter = 0;
    int chokeSamples = 400;
    double preparedRate = 0.0;
};
} // namespace drums
