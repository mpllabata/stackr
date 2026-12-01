// B3 "works on anyone's setup": plain asserts.
//  - APP-H2: channel selection (setup <-> chosen channel, defaults for old settings) and that the real AudioEngine records
//            the chosen input channel (signal only on device input 2)
//  - APP-M6: microphone permission decision (blocked states / message)
//  - APP-L12: a first-time user's pedal layout is unbound; a saved layout is preserved
//  - APP-L13: drum asset resolution never falls back to a baked-in source path in release builds
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/ChannelSelect.h"
#include "../Source/Audio/MicPermission.h"
#include "../Source/Drums/DrumLibrary.h"
#include "../Source/Midi/PedalLayout.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

#ifndef STACKR_RELEASE_BUILD
 #error "NewcomerTests must be compiled with STACKR_RELEASE_BUILD to test the release asset path"
#endif

namespace
{
constexpr double SR = 48000.0;
using channelselect::Setup;

// APP-H2: pure mapping between the saved/edited setup and the chosen channels
void testChannelMapping()
{
    // Settings saved before the picker existed: default channels = first input, outputs 1/2
    Setup old;
    old.useDefaultInputChannels = true;
    old.useDefaultOutputChannels = true;
    assert (channelselect::chosenInput (old) == 0);
    assert (channelselect::chosenOutputPair (old, 4) == 0);

    // A saved explicit mask (what the XML restores): lowest active bit is what the engine records
    Setup saved;
    saved.useDefaultInputChannels = false;
    saved.inputChannels.setBit (2);
    saved.inputChannels.setBit (3);
    assert (channelselect::chosenInput (saved) == 2);

    // Picking input 2 activates exactly that channel and survives a re-read
    Setup s = old;
    channelselect::applyInput (s, 1);
    assert (! s.useDefaultInputChannels && s.inputChannels.countNumberOfSetBits() == 1 && s.inputChannels[1]);
    assert (channelselect::chosenInput (s) == 1);

    // Outputs: pairs, a trailing odd channel is a single, an unaligned saved mask maps to "custom" (-1)
    assert (channelselect::numOutputPairs (2) == 1 && channelselect::numOutputPairs (4) == 2 && channelselect::numOutputPairs (5) == 3);
    channelselect::applyOutputPair (s, 1, 4);
    assert (! s.useDefaultOutputChannels && s.outputChannels[2] && s.outputChannels[3] && s.outputChannels.countNumberOfSetBits() == 2);
    assert (channelselect::chosenOutputPair (s, 4) == 1);
    channelselect::applyOutputPair (s, 2, 5);
    assert (s.outputChannels.countNumberOfSetBits() == 1 && s.outputChannels[4]);
    Setup odd = old;
    odd.useDefaultOutputChannels = false;
    odd.outputChannels.setBit (1);
    odd.outputChannels.setBit (2);
    assert (channelselect::chosenOutputPair (odd, 4) == -1);
}

// APP-H2: the engine records the CHOSEN channel. Signal only on device input 2; JUCE delivers only the active channels
// (compacted), which is what the picker's setup produces. Default setup (old behaviour) would have recorded silence.
void testEngineRecordsChosenChannel()
{
    constexpr int bs = 256, blocks = 40;
    std::vector<float> in1 ((size_t) bs, 0.0f), in2 ((size_t) bs, 0.5f), outL ((size_t) bs), outR ((size_t) bs);
    const std::vector<const float*> deviceInputs { in1.data(), in2.data() };   // 2-channel interface, guitar on input 2

    const auto record = [&] (const Setup& setup)
    {
        AudioEngine eng;
        eng.getAudioState().monitorGain.store (0.0f);
        eng.prepareForTesting (SR, bs);
        auto& le = eng.getLoopEngine (0);
        le.startRecording();
        const auto delivered = channelselect::deliveredInputs (deviceInputs, setup);
        for (int i = 0; i < blocks; ++i)
        {
            float* outs[2] = { outL.data(), outR.data() };
            eng.audioDeviceIOCallbackWithContext (delivered.data(), (int) delivered.size(), outs, 2, bs, {});
        }
        le.stopRecordingAndPlay();
        LoopEngine::SaveSnapshot snap;
        assert (le.captureForSave (snap));
        float peak = 0.0f;
        for (float v : snap.loop) peak = std::max (peak, std::fabs (v));
        return peak;
    };

    Setup first;                         // legacy / default: first input (silent here)
    assert (record (first) < 1.0e-4f);

    Setup picked;
    channelselect::applyInput (picked, 1);   // user picks "Input 2"
    assert (record (picked) > 0.3f);          // the loop contains the guitar signal
}

// APP-M6
void testMicPermission()
{
    using micpermission::Status;
    assert (micpermission::isBlocked (Status::Denied) && micpermission::isBlocked (Status::Restricted));
    assert (! micpermission::isBlocked (Status::Granted) && ! micpermission::isBlocked (Status::NotDetermined));
    assert (micpermission::blockedMessage (Status::Denied).contains ("System Settings"));
    assert (micpermission::blockedMessage (Status::Restricted) != micpermission::blockedMessage (Status::Denied));
}

// APP-L12
void testPedalDefaults()
{
    // Fresh settings file (nothing saved): unbound, so no CC 32-35 can trigger anything
    const auto fresh = PedalLayout::initialFromSaved ("");
    assert (fresh.numButtons() == PedalLayout::DEFAULT_TRACKS && ! fresh.anyBound());
    for (int cc = 32; cc <= 35; ++cc)
    {
        PedalRawMessage m; m.type = PedalMsgType::ControlChange; m.number = cc; m.channel = 1; m.value = 127;
        assert (! fresh.match (m).has_value());
    }
    assert (fresh.button (0).tap.id == PedalActionId::TrackCycle);   // actions pre-assigned: learning is the only step
    assert (! PedalLayout::initialFromSaved ("not json").anyBound());   // unreadable = unbound, not the old default

    // Existing user: the saved layout is returned unchanged (the old default and a custom one)
    const auto legacy = PedalLayout::makeDefault();
    assert (legacy.anyBound());
    assert (PedalLayout::initialFromSaved (legacy.toJson()) == legacy);
    auto custom = PedalLayout::makeUnbound();
    custom.setLearned (0, { PedalMsgType::Note, 60, 3 }, PedalBehaviour::SinglePerPress);
    custom.setNumButtons (2);
    assert (PedalLayout::initialFromSaved (custom.toJson()) == custom);
    assert (PedalLayout::initialFromSaved (custom.toJson()).anyBound());
}

// APP-L13
void testDrumAssetsPath()
{
    // This binary is built with STACKR_RELEASE_BUILD (and STACKR_DRUMS_DIR still defined): no source path may be used.
    const auto root = drums::DrumLibrary::findAssetsRoot();
    assert (root == juce::File());
    assert (! root.getFullPathName().contains (STACKR_DRUMS_DIR));

    // Pure resolution: bundle wins; without a bundle only an explicit dev dir is used (empty = none)
    const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("stackr-b3-" + juce::String (juce::Random::getSystemRandom().nextInt()));
    const auto app = tmp.getChildFile ("Stackr.app");
    assert (drums::DrumLibrary::resolveAssetsRoot (app, {}) == juce::File());
    assert (drums::DrumLibrary::resolveAssetsRoot (app, "/dev/assets") == juce::File ("/dev/assets"));
    const auto bundled = app.getChildFile ("Contents/Resources/Drums");
    assert (bundled.getChildFile ("Patterns").createDirectory().wasOk());
    assert (bundled.getChildFile ("Patterns/index.json").replaceWithText ("{}"));
    assert (drums::DrumLibrary::resolveAssetsRoot (app, "/dev/assets") == bundled);
    tmp.deleteRecursively();
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    testChannelMapping();
    testEngineRecordsChosenChannel();
    testMicPermission();
    testPedalDefaults();
    testDrumAssetsPath();
    std::printf ("NewcomerTests: all checks passed\n");
    return 0;
}
