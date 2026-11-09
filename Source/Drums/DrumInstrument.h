#pragma once

#include "DrumNoteMap.h"
#include "RtHandoff.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <memory>

namespace drums
{
//==============================================================================
/**
    InstrumentSource -- a hosted AU/VST3 drum instrument as the alternative to the built-in sampler
    (docs/superpowers/specs/2026-11-09-drum-plugin-design.md). DrumEngine routes the groove player's hits to
    EITHER DrumSampler OR this, and both render into the same drum bus.

    Message thread : install() / uninstall() / prepare() / collectGarbage() / setNoteMap() / state + editor access.
    Audio thread   : poll() once per block, then noteOn() (any number), then render().

    RT notes: the plugin's own processBlock is third-party code (accepted exception, same as InputPluginChain). Everything
    this class does around it is allocation-free: a fixed event array, a fixed note-off array, a pre-sized MidiBuffer and
    channel buffer. The instrument only runs while there are events to deliver or a tail to ring out (idle = zero CPU).
    A hit is a noteOn + a noteOff kNoteLengthMs later (one-shots ignore it, gated sounds need it).
*/
class InstrumentSource
{
public:
    static constexpr int kMaxEvents = 256;       ///< note messages deliverable per block (extra hits are dropped)
    static constexpr int kMaxOffs = 128;
    static constexpr double kNoteLengthMs = 200.0;
    static constexpr double kMinTailSeconds = 3.0;   ///< lower bound of the longest tail waited for (cymbal decay)
    static constexpr double kMaxTailSeconds = 10.0;
    static constexpr double kWarmupSeconds = 0.5;    ///< after a hit, silence is not "done" yet (sample streaming starts late)
    static constexpr double kSilenceSeconds = 0.2;   ///< output this long below kSilenceLevel after the warm-up = ring-out finished
    static constexpr float kSilenceLevel = 1.0e-5f;

    InstrumentSource();
    ~InstrumentSource() = default;

    NoteMap& noteMap() noexcept { return map; }

    //==========================================================================
    // Message thread
    /** Device start (audio stopped). Re-prepares an installed plugin for the new rate / block size. */
    void prepare (double sampleRate, int maxBlock);

    /** A plugin made ready for the audio thread (state applied, buses = stereo main out, prepared). */
    struct Slot
    {
        std::unique_ptr<juce::AudioPluginInstance> plugin;
        juce::AudioBuffer<float> buffer;
        int outChannels = 2;
        int64_t tailSamples = 0;
    };
    /** The slow part of loading (setStateInformation + prepareToPlay: seconds for a big kit). Touches no source state,
        so it may run on a worker thread where the plugin format allows (see DrumController). Null + `error` on failure. */
    static std::unique_ptr<Slot> buildSlot (std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::MemoryBlock& state,
                                            double rate, int block, juce::String& error);
    /** Message thread: publishes a built slot to the audio thread. */
    void publishSlot (std::unique_ptr<Slot> slot);
    /** buildSlot + publishSlot on the calling (message) thread. Returns an error text, empty on success. */
    juce::String install (std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::MemoryBlock& state);
    /** Publishes "no instrument". The old plugin is destroyed by collectGarbage(), never on the audio thread. */
    void uninstall();
    void collectGarbage() { slots.collect(); }

    juce::AudioPluginInstance* plugin() const noexcept { return current != nullptr ? current->plugin.get() : nullptr; }
    juce::MemoryBlock getState() const;
    /** Re-reads the plugin's reported latency (plugins may change it); cheap. */
    void refreshLatency();
    int latencySamples() const noexcept { return latency.load (std::memory_order_relaxed); }
    double sampleRate() const noexcept { return rate; }
    int blockSize() const noexcept { return block; }

    //==========================================================================
    // Audio thread
    /** Adopts a newly published plugin (once per block). */
    void poll() noexcept;
    bool ready() const noexcept { auto* s = slots.get(); return s != nullptr && s->plugin != nullptr; }

    /** `offset` = sample inside the NEXT render(). The note is translated by the map; unmapped pieces are dropped. */
    void noteOn (int stackrNote, int velocity, int offset) noexcept;
    /** Queues an all-notes-off for the next render() and forgets pending note-offs. */
    void allNotesOff() noexcept;

    /** Delivers the queued MIDI (sample-accurate) to the plugin and ADDS its output * gain into outL/outR.
        n may exceed the prepared block size (processed in chunks). Skips the plugin entirely while idle. */
    void render (float* outL, float* outR, int n, float gain) noexcept;

    /** True while the plugin is being run (events or tail). */
    bool isProcessing() const noexcept { return awake || eventCount > 0 || offCount > 0; }

private:
    struct Event { int offset; uint8_t status, d1, d2; };
    struct Off { int64_t at; uint8_t note; };

    static juce::String configure (Slot& s, double rate, int block);   // used by buildSlot / prepare
    void queue (int offset, uint8_t status, uint8_t d1, uint8_t d2) noexcept;

    RtHandoff<Slot> slots;
    Slot* current = nullptr;           ///< message thread: the slot most recently published
    NoteMap map;
    double rate = 48000.0;
    int block = 512;
    std::atomic<int> latency { 0 };

    // audio thread
    std::array<Event, kMaxEvents> events {};
    int eventCount = 0;
    std::array<Off, kMaxOffs> offs {};
    int offCount = 0;
    int64_t clock = 0;                 ///< samples rendered (note-off times are absolute on this clock)
    bool awake = false;                ///< the plugin is being run (hit warm-up / ring-out)
    int64_t sinceHit = 0;              ///< samples since the last hit
    int64_t silentRun = 0;             ///< consecutive samples of (near) silent plugin output
    bool flushPending = false;
    juce::MidiBuffer midi;
};
} // namespace drums
