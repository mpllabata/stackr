#pragma once

#include "DrumLibrary.h"
#include "DrumSettings.h"
#include "../Audio/AudioEngine.h"

#include <juce_events/juce_events.h>

#include "DrumNoteMap.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <functional>
#include <memory>

namespace drums
{
/** What the controller needs from the app (implemented by MainComponent; tests fake it). Message thread. */
class DrumHost
{
public:
    virtual ~DrumHost() = default;
    virtual bool tempoLocked() = 0;                    ///< loops exist: tempo and signature are frozen (M8)
    virtual int gridBeatsPerBar() = 0;
    virtual bool gridCompound() = 0;                   ///< the grid's beats are dotted quarters (6/8, 9/8, 12/8)
    virtual int64_t gridBarSamples() = 0;              ///< the published grid's bar, 0 = none
    virtual double sampleRate() = 0;
    /** The drum clock takes the grid: Set-tempo mode at `bpm` (<= 0: keep the current BPM) with `beatsPerBar` felt beats (compound: dotted-quarter beats).
        Only called while !tempoLocked(). */
    virtual void setDrumTempo (double bpm, int beatsPerBar, bool compound) = 0;
    virtual void notice (const juce::String& text) = 0;
};

//==============================================================================
/**
    DrumController -- message-thread brain of the drum machine: current DrumSettings (the active song's, or the
    app default), the groove/kit hand-off to DrumEngine, start/stop/fill/preview commands, favourites, and
    the sample-rate-aware kit (re)load on a worker thread.

    The tempo grid belongs to the drums while a groove is selected: choosing a groove puts the app in
    Set-tempo mode at the groove's BPM and signature (host.setDrumTempo) unless loops already exist (then the
    groove adopts the loops' tempo and must match their signature). The audio thread reads the same published
    GridShape the loops use, so the drums and the loops can never disagree about where a bar is.
*/
class DrumController
{
public:
    DrumController (AudioEngine& engine, DrumHost& host, juce::PropertiesFile* settings);
    ~DrumController();

    std::function<void()> onChanged;                        ///< anything the UI shows changed
    std::function<void (const DrumSettings&)> onEdited;     ///< the user changed the settings (owner persists them)

    DrumLibrary& library() noexcept { return lib; }
    const DrumSettings& settings() const noexcept { return current; }
    bool hasGroove() const noexcept { return current.hasGroove(); }

    //==========================================================================
    // Settings. fromUser edits fire onEdited; loading a song / session does not.
    /** adoptGrooveBpm: a loaded groove sets the tempo to its own BPM (false when the song supplies a tempo). */
    void applySettings (const DrumSettings& s, bool fromUser, bool adoptGrooveBpm = true);
    /** APP-M7: at launch with no active song, bring back the groove saved in the app-default `drumSettings` (the constructor
        deliberately starts groove-less because a song normally owns it). Keeps the saved BPM. No-op if none/unknown. */
    void restoreDefaultGroove();
    bool setGroove (const juce::String& id, bool adoptGrooveBpm = true);   ///< false (with a notice) when it can't be used
    bool useGroove (const juce::String& id) { if (! setGroove (id)) return false; edited(); return true; }   ///< UI path
    void clearGroove();
    void setStartMode (StartMode m, bool countInOnly = false);
    void setFillEvery (int bars);
    void setLevel (float level);
    void setKit (const juce::String& kitId);
    /** Drum bus macros (0..1; negative = the kit's preset) and the humanise amount. */
    void setMix (float room, float punch, float tone);
    void setHumanise (float amount);
    /** Skip the drum bus (EQ / compression / room) - for drum plugins with their own mixer. Level and the safety clip still apply. */
    void setBusBypass (bool bypass);
    /** The macros in effect: the user's, else the kit's preset. */
    BusPreset effectiveMix() const;

    //==========================================================================
    // Transport
    void toggleStartStop();
    void start();
    void stop();
    void playFill();
    /** A count-in / first-loop recording was cancelled or cleared: forget a drum start still waiting for it. */
    void cancelArm() { engine.getDrums().control().requestCancelArm(); }
    bool isRunning() const { return engine.getDrums().control().running.load (std::memory_order_relaxed); }
    bool isArmed() const { return engine.getDrums().control().armed.load (std::memory_order_relaxed); }
    bool isFillPlaying() const { return engine.getDrums().control().fillPlaying.load (std::memory_order_relaxed); }

    /** Arms the drums for a first-loop recording according to the start mode. Called by the owner right BEFORE
        it arms/starts the recording. Returns the number of count-in bars the recording should use:
        0 = none (start on the press), -1 = leave the owner's configured count-in alone. */
    using RecordPlan = drums::RecordPlan;
    RecordPlan planFirstLoop (int configuredCountInBars);

    //==========================================================================
    // Preview (browser). Plays through the sampler at the groove's tempo, or the loops' tempo when they exist.
    void startPreview (const juce::String& grooveId);
    void stopPreview();
    bool isPreviewing() const { return engine.getDrums().control().previewRunning.load (std::memory_order_relaxed); }
    const juce::String& previewId() const noexcept { return previewGrooveId; }
    /** Position of the preview in samples and the bar length, for the browser's step animation (-1 = not playing). */
    int64_t previewPosition() const { return engine.getDrums().control().previewPos.load (std::memory_order_relaxed); }
    int64_t previewBarSamples() const { return engine.getDrums().control().previewBar.load (std::memory_order_relaxed); }

    //==========================================================================
    // Favourites (persisted in the app settings)
    bool isFavourite (const juce::String& id) const { return favourites.contains (id); }
    void toggleFavourite (const juce::String& id);
    const juce::StringArray& getFavourites() const noexcept { return favourites; }

    //==========================================================================
    /** ~60 Hz from the owner's timer: frees retired objects, reloads the kit after a rate change, notices preview end. */
    void tick();

    //==========================================================================
    // Drum source: built-in kit or a hosted drum plugin (M17). Message thread. The plugin is chosen from the
    // instruments the out-of-process scanner found; it loads asynchronously (the built-in kit keeps playing until
    // the plugin is ready) and is only ever loaded after the scan passed (blacklisted plugins are never offered).
    InstrumentSource& instrument() noexcept { return engine.getDrums().instrument(); }
    bool instrumentSelected() const noexcept { return current.instrument.use; }
    bool instrumentActive() const noexcept { return engine.getDrums().control().useInstrument.load (std::memory_order_relaxed); }
    std::vector<juce::PluginDescription> availableInstruments() const;       ///< scanned, instrument-type, not blacklisted
    void scanInstruments();                                                   ///< async, out-of-process; rescans new plugins
    bool isScanningPlugins() const { return engine.getInputPluginChain().getScanner().isScanning(); }
    const juce::String& scanProgress() const noexcept { return scanText; }
    void useBuiltInKit();
    void usePluginAgain();                                                    ///< re-select the chosen plugin (after the built-in kit)
    void chooseInstrument (const juce::PluginDescription& d);
    /** createIdentifierString() of the chosen plugin ("" when none): the stable way to find it in a list (APP-L15). */
    juce::String instrumentId() const;
    juce::String instrumentName() const;                                      ///< "" when none chosen
    const juce::String& instrumentStatus() const noexcept { return instrumentMessage; }   ///< "" ok / loading / error text
    bool instrumentLoading() const noexcept { return instrumentLoadingNow; }
    double instrumentLatencyMs() const;
    juce::AudioProcessor* instrumentProcessor() { return instrument().plugin(); }   ///< for the editor window (null = none loaded)
    /** Called (message thread) right before the loaded plugin is replaced/destroyed: close its editor window. */
    std::function<void()> onBeforeInstrumentUnload;
    /** The page tells whether the plugin's editor window is open: its state is then captured every 5 s (a crash or a song
        switch loses at most that much of what the user changed in the plugin). */
    void setEditorOpen (bool open) { editorOpen = open; lastStateFlushMs = juce::Time::getMillisecondCounter(); }
    /** Flushes the plugin state and the settings for app quit (message thread). */
    void shutdown();

    using InstanceCallback = std::function<void (std::unique_ptr<juce::AudioPluginInstance>, const juce::String&)>;
    /** Creates the plugin instance (default: AudioPluginFormatManager::createPluginInstanceAsync). Tests inject fakes. */
    std::function<void (const juce::PluginDescription&, double, int, InstanceCallback)> instanceFactory;
    void setNoteMapPreset (const juce::String& id);                           ///< "gm", ..., "custom"
    void setCustomNote (Role r, int note);                                    ///< switches to "custom"; note -1 = silent
    const NoteMapSetting& noteMapSetting() const noexcept { return current.instrument.map; }
    /** Captures the plugin's current state (its kit / preset) into the settings; persists via onEdited when it changed. */
    void flushInstrumentState();
    void testHit (Role r);                                                    ///< one hit through the active source
    void testHits();                                                          ///< a short run through every piece

    /** Kit status for the UI: "" ok, else a short message. */
    const juce::String& kitStatus() const noexcept { return kitMessage; }
    juce::String effectiveKitId() const { return lib.resolveKitId (current.kitId); }
    double sampleRate() { return host.sampleRate(); }

private:
    void publishGrooveToEngine (const Groove& g);
    void loadKitIfNeeded();
    void pushMix();
    void syncInstrument();
    void loadInstrumentAsync();
    void unloadInstrument();
    void saveKnownPlugins();
    void startupSafetyCheck();
    void changed() { if (onChanged) onChanged(); }
    void edited() { if (onEdited) onEdited (current); changed(); }
    int64_t previewBarFor (const Groove& g);

    AudioEngine& engine;
    DrumHost& host;
    juce::PropertiesFile* props;
    DrumLibrary lib;
    DrumSettings current;
    juce::String previewGrooveId;
    juce::StringArray favourites;
    juce::String kitMessage;

    // kit loading (one worker; a newer request supersedes while one is running)
    juce::ThreadPool pool { 1 };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    std::atomic<bool> loadInFlight { false };
    juce::String loadedKitId;
    double loadedKitRate = 0.0;
    bool lastPreviewing = false;

    juce::AudioPluginFormatManager formats;
    juce::ThreadPool loadPool { 1 };                  ///< setState + prepareToPlay of big plugins (AudioUnit only, see loadInstrumentAsync)
    bool editorOpen = false;
    juce::uint32 lastStateFlushMs = 0, lastLatencyPollMs = 0;
    juce::String instrumentMessage, scanText;
    juce::String loadedPluginXml, loadedStateB64;     ///< what is installed in the instrument source
    bool instrumentLoadingNow = false;
    unsigned loadGeneration = 0;
    bool startupChecked = false;
    int testStep = -1;                                ///< testHits() sequence position (-1 = idle)
    juce::uint32 testNextMs = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumController)
};
} // namespace drums
