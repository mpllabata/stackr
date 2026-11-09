#include "DrumInstrument.h"

#include <algorithm>

namespace drums
{
InstrumentSource::InstrumentSource()
{
    midi.ensureSize (4096);
}

//==============================================================================
juce::String InstrumentSource::configure (Slot& s, double rate, int block)
{
    auto& p = *s.plugin;
    // Instrument: no inputs, ONE stereo main output; aux outputs off (their sound then comes through the main bus).
    for (int i = 0; i < p.getBusCount (true); ++i)
        if (auto* b = p.getBus (true, i))
            b->enable (false);
    for (int i = 1; i < p.getBusCount (false); ++i)
        if (auto* b = p.getBus (false, i))
            b->enable (false);
    if (auto* out = p.getBus (false, 0))
    {
        out->enable (true);
        if (out->getNumberOfChannels() != 2)
            out->setCurrentLayout (juce::AudioChannelSet::stereo());
    }
    if (p.getTotalNumOutputChannels() < 1)
        return "The plugin has no audio output";

    s.outChannels = std::min (2, p.getTotalNumOutputChannels());
    const int chans = std::max ({ 2, p.getTotalNumInputChannels(), p.getTotalNumOutputChannels() });
    p.setRateAndBufferSizeDetails (rate, block);
    p.setNonRealtime (false);
    p.prepareToPlay (rate, block);
    s.buffer.setSize (chans, std::max (1, block), false, true, false);
    s.buffer.clear();
    s.tailSamples = (int64_t) (std::clamp (p.getTailLengthSeconds(), kMinTailSeconds, kMaxTailSeconds) * rate);
    return {};
}

void InstrumentSource::prepare (double sampleRate, int maxBlock)
{
    rate = sampleRate > 0.0 ? sampleRate : 48000.0;
    block = std::max (16, maxBlock);
    eventCount = offCount = 0;
    clock = 0;
    awake = false;
    sinceHit = silentRun = 0;
    flushPending = false;
    if (current != nullptr && current->plugin != nullptr)
    {
        current->plugin->releaseResources();
        configure (*current, rate, block);
        latency.store (current->plugin->getLatencySamples(), std::memory_order_relaxed);
    }
}

std::unique_ptr<InstrumentSource::Slot> InstrumentSource::buildSlot (std::unique_ptr<juce::AudioPluginInstance> plugin,
                                                                     const juce::MemoryBlock& state, double rate, int block,
                                                                     juce::String& error)
{
    if (plugin == nullptr)
    {
        error = "No plugin";
        return {};
    }
    if (! plugin->acceptsMidi())
    {
        error = "This plugin does not take MIDI (not an instrument)";
        return {};
    }
    auto s = std::make_unique<Slot>();
    s->plugin = std::move (plugin);
    if (state.getSize() > 0)
        s->plugin->setStateInformation (state.getData(), (int) state.getSize());
    error = configure (*s, rate, block);
    if (error.isNotEmpty())
        return {};
    return s;
}

void InstrumentSource::publishSlot (std::unique_ptr<Slot> s)
{
    latency.store (s->plugin->getLatencySamples(), std::memory_order_relaxed);
    current = s.get();
    slots.publish (std::move (s));
}

juce::String InstrumentSource::install (std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::MemoryBlock& state)
{
    juce::String err;
    auto s = buildSlot (std::move (plugin), state, rate, block, err);
    if (s == nullptr)
        return err.isEmpty() ? juce::String ("Plugin could not be prepared") : err;
    publishSlot (std::move (s));
    return {};
}

void InstrumentSource::uninstall()
{
    auto s = std::make_unique<Slot>();
    current = s.get();
    latency.store (0, std::memory_order_relaxed);
    slots.publish (std::move (s));
}

juce::MemoryBlock InstrumentSource::getState() const
{
    juce::MemoryBlock mb;
    if (current != nullptr && current->plugin != nullptr)
        current->plugin->getStateInformation (mb);
    return mb;
}

void InstrumentSource::refreshLatency()
{
    if (current != nullptr && current->plugin != nullptr)
        latency.store (current->plugin->getLatencySamples(), std::memory_order_relaxed);
}

//==============================================================================
void InstrumentSource::poll() noexcept
{
    if (slots.poll())
    {
        // New plugin (or none): nothing of the old one's notes applies any more.
        eventCount = offCount = 0;
        flushPending = false;
        awake = false;
    }
}

void InstrumentSource::queue (int offset, uint8_t status, uint8_t d1, uint8_t d2) noexcept
{
    if (eventCount < kMaxEvents)
        events[(size_t) eventCount++] = { std::max (0, offset), status, d1, d2 };
}

void InstrumentSource::noteOn (int note, int velocity, int offset) noexcept
{
    auto* s = slots.get();
    if (s == nullptr || s->plugin == nullptr)
        return;
    const int n = map.translate (note);
    if (n < 0)
        return;
    const uint8_t v = (uint8_t) std::clamp (velocity, 1, 127);
    offset = std::max (0, offset);
    const int64_t at = clock + offset;

    // A retrigger of the same note replaces its pending note-off (the old off would cut the new hit).
    for (int i = 0; i < offCount; ++i)
        if (offs[(size_t) i].note == (uint8_t) n)
        {
            offs[(size_t) i] = offs[(size_t) --offCount];
            break;
        }
    queue (offset, 0x90, (uint8_t) n, v);
    if (offCount < kMaxOffs)
        offs[(size_t) offCount++] = { at + (int64_t) (kNoteLengthMs * 0.001 * rate), (uint8_t) n };
    awake = true;
    sinceHit = 0;
    silentRun = 0;
}

void InstrumentSource::allNotesOff() noexcept
{
    offCount = 0;
    flushPending = true;
    auto* s = slots.get();
    if (s != nullptr && s->plugin != nullptr)
    {
        awake = true;                       // run on until the release is silent
        sinceHit = 0;
        silentRun = 0;
    }
}

void InstrumentSource::render (float* outL, float* outR, int n, float gain) noexcept
{
    auto* s = slots.get();
    if (s == nullptr || s->plugin == nullptr || n <= 0)
    {
        eventCount = offCount = 0;
        clock += std::max (0, n);
        return;
    }

    // Due note-offs of this block.
    for (int i = 0; i < offCount;)
    {
        const int64_t rel = offs[(size_t) i].at - clock;
        if (rel < n)
        {
            queue ((int) std::max<int64_t> (0, rel), 0x80, offs[(size_t) i].note, 0);
            offs[(size_t) i] = offs[(size_t) --offCount];
        }
        else
            ++i;
    }

    if (eventCount == 0 && ! awake && ! flushPending)
    {
        clock += n;
        return;   // idle: the plugin is not run at all
    }

    const int chunkMax = std::max (1, s->buffer.getNumSamples());
    auto& buf = s->buffer;
    const int chans = buf.getNumChannels();
    int done = 0;
    while (done < n)
    {
        const int len = std::min (chunkMax, n - done);
        buf.clear();   // instruments have no input; clears any sidechain/aux channels too
        midi.clear();
        if (flushPending && done == 0)
        {
            midi.addEvent (juce::MidiMessage::allNotesOff (1), 0);
            midi.addEvent (juce::MidiMessage::allSoundOff (1), 0);
            flushPending = false;
        }
        for (int i = 0; i < eventCount; ++i)
        {
            const auto& e = events[(size_t) i];
            if (e.offset >= done && e.offset < done + len)
            {
                const uint8_t bytes[3] = { e.status, e.d1, e.d2 };
                midi.addEvent (bytes, 3, e.offset - done);
            }
        }

        juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), chans, len);
        s->plugin->processBlock (view, midi);

        const float* l = buf.getReadPointer (0);
        const float* r = s->outChannels > 1 ? buf.getReadPointer (1) : l;
        float peak = 0.0f;
        for (int i = 0; i < len; ++i)
            peak = std::max ({ peak, std::fabs (l[i]), std::fabs (r[i]) });
        if (peak < kSilenceLevel)
            silentRun += len;
        else
            silentRun = 0;
        if (outL != nullptr)
            for (int i = 0; i < len; ++i)
                outL[done + i] += l[i] * gain;
        if (outR != nullptr)
            for (int i = 0; i < len; ++i)
                outR[done + i] += r[i] * gain;
        done += len;
    }

    eventCount = 0;
    sinceHit += n;
    clock += n;
    if (awake && offCount == 0)
    {
        // Done ringing: output silent for a while after the warm-up, or the (plugin-reported, 3..10 s) tail is over.
        const bool silentDone = sinceHit > (int64_t) (kWarmupSeconds * rate) && silentRun >= (int64_t) (kSilenceSeconds * rate);
        if (silentDone || sinceHit > s->tailSamples)
        {
            // Silence the voices before going idle, so nothing stale bursts out on the next hit.
            awake = false;
            flushPending = true;
        }
    }
}
} // namespace drums
