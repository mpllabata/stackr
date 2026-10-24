#pragma once

#include <array>
#include <cstdint>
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
constexpr int HAT_GROUP = 1;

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
    std::vector<Layer> layers;
};

struct Kit
{
    std::string id;
    std::string name;
    double sampleRate = 44100.0;
    std::vector<Sample> samples;
    std::vector<Piece> pieces;
    std::array<int16_t, 128> pieceForNote {};   ///< -1 = no piece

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
    void noteOn (int note, int velocity, int offset) noexcept;

    /** Mix `n` samples into out[0] (and out[1] if non-null). Adds, never overwrites. `gain` is the master level. */
    void render (float* outL, float* outR, int n, float gain) noexcept;

    void allNotesOff() noexcept;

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
        bool active = false;
    };

    RtHandoff<Kit> kits;
    std::array<Voice, NUM_VOICES + NUM_FADING_VOICES> voices {};
    std::array<float, 128> velocityGain {};
    std::array<uint8_t, 128> roundRobin {};
    uint32_t ageCounter = 0;
    int chokeSamples = 400;
    double preparedRate = 0.0;
};
} // namespace drums
