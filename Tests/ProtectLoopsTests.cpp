// B2 "never lose the user's work": plain asserts.
//  - AUD-M5 / APP-H1: a device restart at the same sample rate keeps the loops (real AudioEngine); a rate change clears them
//  - APP-M1 / APP-M5: song / session without groups or drums -> the user's layout, no groove (songapply helpers)
//  - APP-M3: the 4 Hz dirty check never asks the host to flush plug-in state (only a real save does)
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Session/SessionController.h"
#include "../Source/Songs/SongApply.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace
{
constexpr double SR = 48000.0;

struct Pump
{
    AudioEngine& eng;
    int bs;
    std::vector<float> in, outL, outR;
    Pump (AudioEngine& e, int blockSize) : eng (e), bs (blockSize), in ((size_t) blockSize), outL ((size_t) blockSize), outR ((size_t) blockSize) {}
    void block (float v)
    {
        for (auto& x : in) x = v;
        const float* ins[1] = { in.data() };
        float* outs[2] = { outL.data(), outR.data() };
        eng.audioDeviceIOCallbackWithContext (ins, 1, outs, 2, bs, {});
    }
};

void testKeepLoopsAcrossRestart()
{
    AudioEngine eng;
    eng.getAudioState().monitorGain.store (0.0f);
    eng.prepareForTesting (SR, 256);
    Pump p (eng, 256);

    auto& le = eng.getLoopEngine (0);
    le.startRecording();
    for (int i = 0; i < 40; ++i) p.block (0.1f + 0.01f * (float) (i % 7));
    le.stopRecordingAndPlay();
    eng.setMasterLength (le.getLoopLengthSamples(), 0);
    for (int i = 0; i < 4; ++i) p.block (0.0f);            // seam fades applied
    const auto length = le.getLoopLengthSamples();
    assert (length == 40 * 256);

    LoopEngine::SaveSnapshot before;
    assert (le.captureForSave (before));
    assert ((int64_t) before.loop.size() == length);

    // AUD-M5 / APP-H1: buffer-size change at the same rate (what CoreAudio does on a restart)
    eng.prepareForTesting (SR, 64, true);
    assert (eng.getAudioState().loopsKeptOnPrepare.load());
    assert (eng.getMasterLengthPublished() == length);                  // the master length survives a keep restart
    assert (le.getState() == LoopState::Stopped && le.getLoopLengthSamples() == length);
    LoopEngine::SaveSnapshot after;
    assert (le.captureForSave (after));
    assert (after.loop.size() == before.loop.size()
            && std::memcmp (after.loop.data(), before.loop.data(), before.loop.size() * sizeof (float)) == 0);   // bit-identical

    // ... and it plays again on the new block size
    Pump p64 (eng, 64);
    le.resume();
    float peak = 0.0f;
    for (int i = 0; i < 20; ++i) { p64.block (0.0f); for (float v : p64.outL) peak = std::max (peak, std::fabs (v)); }
    assert (le.getState() == LoopState::Playing && peak > 0.05f);

    // A restart that is NOT asked to keep (default) clears like before
    eng.prepareForTesting (SR, 64);
    assert (! eng.getAudioState().loopsKeptOnPrepare.load() && le.getState() == LoopState::Empty);

    // Sample-rate change clears even when keeping is allowed
    eng.prepareForTesting (SR, 256);
    le.startRecording();
    for (int i = 0; i < 10; ++i) p.block (0.2f);
    le.stopRecordingAndPlay();
    eng.prepareForTesting (44100.0, 256, true);
    assert (eng.getMasterLengthPublished() == 0);
    assert (! eng.getAudioState().loopsKeptOnPrepare.load());
    assert (le.getState() == LoopState::Empty && le.getLoopLengthSamples() == 0);

    // Nothing to keep (all tracks empty) -> not reported as kept
    eng.prepareForTesting (44100.0, 128, true);
    assert (! eng.getAudioState().loopsKeptOnPrepare.load());
}

groups::GroupsConfig customLayout()
{
    auto c = groups::GroupsConfig::makeDefault();
    c.groupOf = { 0, 0, 1, 1 };
    c.g[0].mode = groups::Mode::Exclusive;
    c.g[1].mode = groups::Mode::Exclusive;
    c.normalise();
    return c;
}

void testSongApply()
{
    const auto custom = customLayout();
    const auto def = groups::GroupsConfig::makeDefault();
    assert (custom.toJson() != def.toJson());

    // The user's layout comes from settings (also the legacy key); nothing saved -> factory default
    assert (songapply::userGroupsLayout (juce::String (custom.toJson()), {}).toJson() == custom.toJson());
    assert (songapply::userGroupsLayout ({}, juce::String (custom.toJson())).toJson() == custom.toJson());
    assert (songapply::userGroupsLayout ({}, {}).toJson() == def.toJson());

    // APP-M1: a song without captured groups keeps the USER'S layout (old code reset to the factory default)
    bool invalid = true;
    assert (songapply::resolveGroups (juce::var(), custom, invalid).toJson() == custom.toJson() && ! invalid);
    // a song that captured groups wins
    const auto songJson = juce::JSON::parse (juce::String (def.toJson()));
    assert (songapply::resolveGroups (songJson, custom, invalid).toJson() == def.toJson() && ! invalid);

    // APP-M5: session / song without drums -> no groove, kit & level preferences kept
    drums::DrumSettings current;
    current.grooveId = "rock-1"; current.kitId = "vintage"; current.level = 0.4f;
    bool own = true;
    auto ds = songapply::resolveDrums (juce::var(), current, own);
    assert (! own && ! ds.hasGroove() && ds.kitId == "vintage" && std::abs (ds.level - 0.4f) < 1e-6f);
    drums::DrumSettings other; other.grooveId = "blues-3"; other.kitId = "jazz";
    ds = songapply::resolveDrums (other.toVar(), current, own);
    assert (own && ds.grooveId == "blues-3" && ds.kitId == "jazz");
}

// APP-M3: tick() (4 Hz) may read the UI state but must never trigger a flush / save side effect.
void testDirtyCheckSideEffectFree()
{
    AudioEngine eng;
    eng.prepareForTesting (SR, 256);
    int captures = 0, saves = 0, stateChanged = 0;
    SessionController::Host host;
    host.captureUi = [&] { ++captures; return SessionController::UiState {}; };
    host.prepareForSave = [&] { ++saves; };
    host.stateChanged = [&] { ++stateChanged; };
    SessionController ctl (eng, std::move (host));
    for (int i = 0; i < 50; ++i)
        ctl.tick();
    assert (captures >= 50);
    assert (saves == 0);
    assert (stateChanged == 0 && ! ctl.isDirty());
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    testKeepLoopsAcrossRestart();
    testSongApply();
    testDirtyCheckSideEffectFree();
    std::printf ("ProtectLoopsTests: all checks passed\n");
    return 0;
}
