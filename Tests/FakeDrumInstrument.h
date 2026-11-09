#pragma once
// A stand-in drum plugin for tests: an AudioPluginInstance that logs the MIDI it receives (absolute sample times)
// and answers every note-on with a one-sample impulse `latency` samples later (like a plugin with look-ahead).
#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <vector>

class FakeDrumInstrument : public juce::AudioPluginInstance
{
public:
    explicit FakeDrumInstrument (int latencySamples = 0)
        : AudioPluginInstance (BusesProperties().withOutput ("out", juce::AudioChannelSet::stereo(), true)),
          latency (latencySamples)
    {
        setLatencySamples (latencySamples);
        ring.fill (0.0f);
        noteOns.reserve (4096);
        noteOffs.reserve (4096);
    }

    struct Hit { int64_t at; int note; int vel; };

    const juce::String getName() const override { return "FakeDrums"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name = "FakeDrums"; d.pluginFormatName = "Fake"; d.fileOrIdentifier = "fake:drums"; d.uniqueId = 4242;
        d.isInstrument = true; d.numInputChannels = 0; d.numOutputChannels = 2; d.manufacturerName = "Test";
    }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer& midi) override
    {
        ++blocks;
        for (const auto m : midi)
        {
            const auto msg = m.getMessage();
            if (msg.isNoteOn())
            {
                if (noteOns.size() < noteOns.capacity())
                    noteOns.push_back ({ clock + m.samplePosition, msg.getNoteNumber(), msg.getVelocity() });
                ring[(size_t) ((clock + m.samplePosition + latency) & kMask)] += (float) msg.getVelocity() / 127.0f;
            }
            else if (msg.isNoteOff())
            {
                if (noteOffs.size() < noteOffs.capacity())
                    noteOffs.push_back ({ clock + m.samplePosition, msg.getNoteNumber(), 0 });
            }
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
                ++allOffs;
        }
        b.clear();
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            auto& r = ring[(size_t) ((clock + i) & kMask)];
            for (int c = 0; c < std::min (2, b.getNumChannels()); ++c)
                b.setSample (c, i, r);
            r = 0.0f;
        }
        clock += b.getNumSamples();
    }
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& d) override { d = state; }
    void setStateInformation (const void* p, int n) override { state.replaceAll (p, (size_t) n); }

    static constexpr int64_t kMask = (1 << 16) - 1;
    int latency;
    int64_t clock = 0;
    std::atomic<int> blocks { 0 };
    int allOffs = 0;
    std::vector<Hit> noteOns, noteOffs;
    juce::MemoryBlock state;

private:
    std::array<float, (size_t) kMask + 1> ring;
};
