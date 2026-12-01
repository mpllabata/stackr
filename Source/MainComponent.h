#pragma once
#include "Audio/ClearUndo.h"

// CMake builds include JUCE module headers directly (no JuceHeader.h needed)
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>

#include "Audio/AudioEngine.h"
#include "UI/DeviceSelector.h"
#include "UI/BufferSizeSelector.h"
#include "UI/GainKnob.h"
#include "UI/InputMeterComponent.h"
#include "UI/LatencyDisplay.h"
#include "UI/GlitchIndicator.h"
#include "UI/deck/PlayView.h"
#include "UI/deck/TrackLane.h"
#include "UI/MainButton.h"
#include "UI/ToneStrip.h"
#include "UI/GroupsPage.h"
#include "UI/TempoStrip.h"
#include "Audio/TempoGrid.h"
#include "UI/PedalSetupPanel.h"
#include "UI/Sidebar.h"
#include "UI/SongsPage.h"
#include "UI/TonesPage.h"
#include "UI/PedalSetupPage.h"
#include "UI/AudioPage.h"
#include "UI/DrumsPage.h"
#include "UI/ToneGuidesPage.h"
#include "UI/DrumIndicator.h"
#include "Drums/DrumController.h"
#include "Songs/SongController.h"
#include "UI/MiggyLookAndFeel.h"
#include "UI/Theme.h"
#include "Session/SessionController.h"
#include "Midi/MidiPedalController.h"
#include "Midi/PedalLayout.h"
#include "Midi/PedalDoubleTapPlan.h"

#include <array>
#include <optional>
#include <memory>

//==============================================================================
/*
    Top-level component for Miggy Loops.

    Phase 3 Plan 02: Multi-track UI -- 4 TrackRowComponents (LoopTrackComponent +
    per-track controls), active track selection via number keys 1-4, MainButton
    positioned inline with active track row, master transport (spacebar), per-track
    clear, clear-all (Cmd+Shift+Backspace), and 4-track timerCallback polling.

    Inherits juce::Timer to poll audio state at 60 fps for UI updates.
*/
class MainComponent final : public juce::Component,
                            public juce::Timer,
                            public juce::KeyListener,
                            public MidiPedalController::Listener,
                            private SongHost,
                            private drums::DrumHost,
                            public juce::MenuBarModel
{
public:
    //==========================================================================
    MainComponent();
    ~MainComponent() override;

    //==========================================================================
    void paint (juce::Graphics& g) override;
    void resized() override;

    // juce::Timer callback -- polls AudioState and triggers repaint
    void timerCallback() override;

    // Expose Component's overloads to avoid [-Woverloaded-virtual] warnings
    using juce::Component::keyPressed;
    using juce::Component::keyStateChanged;

    /** Quit gate used by the application (asks about unsaved session changes, async). */
    void requestQuit();

    // juce::MenuBarModel -- File menu (New / Open / Save / Save As), also used by the FILE button
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex (int menuIndex, const juce::String& menuName) override;
    void menuItemSelected (int menuItemID, int topLevelMenuIndex) override;

    // juce::KeyListener -- handles number keys 1-4, spacebar, Delete/Backspace,
    // Cmd+Z, Cmd+Shift+Z, and Cmd+Shift+Backspace (clear all)
    bool keyPressed (const juce::KeyPress& key, juce::Component* originatingComponent) override;
    bool keyStateChanged (bool isKeyDown, juce::Component* originatingComponent) override;

private:
    //==========================================================================
    // Multi-track constants
    static constexpr int NUM_TRACKS = AudioEngine::NUM_TRACKS;

    //==========================================================================
    // Loop control helpers (called from MainButton callbacks)
    void handleMainButtonTap();
    void handleMainButtonTap (int trackIndex);
    void closeRecording (int trackIndex, bool nearest);          ///< Recording -> Playing (first loop defines the master)
    void handOffRecordingTracks (int targetGroup);              ///< F3: close recordings / overdubs in other set groups

    // Multi-track management
    void setActiveTrack (int index);
    void clearActiveTrack();
    void clearTrack (int trackIndex);
    void clearAllTracks();
    void undoActiveTrack();
    void redoActiveTrack();
    void updateTrackVisibility();
    void rebuildLayerThumbnails (int trackIndex);

    // Track groups (M12, docs/superpowers/specs/2026-10-24-groups-design.md; replaces the M4 sections)
    void applyGroupsConfig (const groups::GroupsConfig& cfg, bool persist);
    void refreshGroupUi();
    bool trackMayPlayNow (int trackIndex);
    bool otherSetGroupRecording (int targetGroup);
    void updateExclusiveHint();
    bool groupHasContentNow (int group);
    void switchToGroup (int group, bool immediate);
    void stepGroups (int direction);
    int  defaultCurrentGroup() const;
    void moveTrackToGroup (int trackIndex, int group);          ///< group == MAX_GROUPS: a new group
    void renameGroup (int group);
    void openGroupsPage (int group);
    void onGroupChangedLive();
    void showNotice (const juce::String& text, double durationMs = 2500.0);
    void updateMicPermission();

    // Tempo grid / metronome / count-in (M8, docs/superpowers/specs/2026-10-24-tempo-design.md)
    bool tempoLocked() override;
    void applyTempoState (bool persist);
    void publishTempoShape (bool forceRestartClick = false);
    void onMasterChanged();
    void setBpm (double bpm);
    void tapTempoPressed();
    void changeMode();
    void changeBars (int factorUp, int factorDown);
    void updateTempoStrip();
    int  defaultCurrentSection() const;

    //==========================================================================
    // Drums (M14; docs/superpowers/specs/2026-10-24-drums-design.md)
    void setupDrums();
    void onDrumsEdited (const drums::DrumSettings& s);
    void updateDrumIndicator();
    bool drumsOwnTempo() const { return drumController != nullptr && drumController->hasGroove(); }

    // drums::DrumHost
    int gridBeatsPerBar() override { return tempoState.beatsPerBar; }
    bool gridCompound() override { return tempoState.compound; }
    int64_t gridBarSamples() override { return publishedShape.barSamples(); }
    double sampleRate() override { return audioEngine.getAudioState().currentSampleRate.load (std::memory_order_relaxed); }
    void setDrumTempo (double bpm, int beatsPerBar, bool compound) override;

    //==========================================================================
    // Sessions (M6; docs/superpowers/specs/2026-10-24-sessions-design.md)
    void setupSessions();
    void applyLoadedSession (const session::SessionModel& model, const std::array<bool, AudioEngine::NUM_TRACKS>& installed);
    void resetMixer();
    void updateWindowTitle();
    void showFileMenu();

    //==========================================================================
    // MidiPedalController::Listener
    void onPedalAction (const PedalActionRef& action, PedalGesture gesture, int buttonIndex) override;

    // Pedal action implementations (message thread)
    void pedalTrackCycle (int trackIndex, int buttonIndex);
    void pedalTrackStop (int trackIndex, PedalGesture gesture, int buttonIndex);
    void pedalStopAll();
    void pedalResumeAll();
    void applyPedalLayout (const PedalLayout& layout);

    //==========================================================================
    // Songs, set lists, sidebar (M7; docs/superpowers/specs/2026-10-24-songs-design.md)
    void setupSongs();
    void showPage (Page page);
    void updateStatusLine();
    void onPedalPageEdited (const PedalLayout& layout);
    void syncPedalLayout();
    PedalLayout desiredPedalLayout() const;
    /** The song's pedal override if present AND parsable; a broken override counts as none (left untouched in the file). */
    static std::optional<PedalLayout> validPedalOverride (const songs::Song* song);
    static juce::var parseJsonVar (const std::string& json);

    // SongHost
    bool hasLoops() const override;
    void clearLoops() override { clearAllTracks(); }
    unsigned loopEpoch() const override { return loopEpochCounter; }
    void applyToneList (const std::vector<juce::String>& ids, bool applyFirst) override;
    void applyGroups (const juce::var& groups) override;
    void applyPedal (const juce::var& pedal) override;
    void applyTempo (const juce::var& tempo) override;   ///< no-op until the tempo module is wired
    void applyDrums (const juce::var& drums) override;   ///< M14: void = no drums
    void confirmClearLoops (const juce::String& songName, std::function<void (bool)> answer) override;
    void notice (const juce::String& text) override { showNotice (text, 4000.0); }

    //==========================================================================
    // Design A "deck" UI wiring (Source/MainComponentDeck.cpp; spec docs/superpowers/specs/2026-10-24-ui-deck-design.md)
    void setupDeck();
    void refreshDeckBlocks();
    void updateDeckChrome();
    void sampleDeckTransport();
    void layoutPlayOverlays();
    void showTrackMenu (int trackIndex, juce::Point<int> screenPos);
    void showGroupMenu (int group, juce::Point<int> screenPos);
    void renameTrack (int trackIndex);
    void loadTrackNames();
    void saveTrackNames();
    juce::String pedalHintText() const;
    bool initialFocusDone = false;       ///< keyboard focus is taken once the window is up (shortcuts work without a first click)
    bool micBlocked = false;             ///< APP-M6: macOS microphone permission denied/restricted
    bool micStatusShown = false;
    int  micPollCounter = 0;
    bool deckDemo = false;               ///< STACKR_DEMO=1|2: synthetic loops for screenshots (audio only; default off)
    std::array<juce::String, NUM_TRACKS> trackNames;
    std::uint64_t deckSignature = 0;
    juce::TooltipWindow tooltipWindow { this, 450 };

    //==========================================================================
    // Custom look-and-feel ("Tape Deck" design system)
    MiggyLookAndFeel lookAndFeel;

    //==========================================================================
    // Audio engine (owns AudioDeviceManager and AudioState)
    AudioEngine audioEngine;

    //==========================================================================
    // UI components -- Phase 1 minimal shell

    /** Input and output device dropdowns (separate, always visible). */
    DeviceSelector deviceSelector;

    /** APP-H2: guitar input channel + output pair pickers (Audio page). */
    ChannelSelector channelSelector;

    /** Buffer size dropdown filtered by device capabilities. */
    BufferSizeSelector bufferSizeSelector;

    /** Rotary knob for input gain/trim (writes to audioState.inputGain).
        Heap-allocated because GainKnob constructor requires atomic target
        which is owned by audioEngine (must be constructed first). */
    std::unique_ptr<GainKnob> inputGainKnob;

    /** Rotary knob for monitor volume (writes to audioState.monitorGain). */
    std::unique_ptr<GainKnob> monitorVolumeKnob;

    /** VU-style vertical level meter. */
    InputMeterComponent inputMeter;

    /** Round-trip latency label. */
    LatencyDisplay latencyDisplay;

    /** Developer loopback latency measurement trigger. */
    juce::TextButton measureLatencyButton { "MEASURE" };

    /** Tone chain strip (Guitar Rig 7 host). Heap-allocated: needs audioEngine constructed first. */
    std::unique_ptr<ToneStrip> toneStrip;

    /** Glitch flash indicator (LED-style, upper area). */
    GlitchIndicator glitchIndicator;

    /** Label shown when no audio interface is connected. */
    juce::Label noDeviceLabel;

    /** Brief status notice for safety resets. */
    juce::Label sampleRateNoticeLabel;
    juce::Label exclusiveHintLabel;           ///< F3: "X's group is Free, so it keeps playing - make it Exclusive too?"
    juce::TextButton exclusiveHintButton { "Make Exclusive" };
    int exclusiveHintGroup = -1;              ///< the Free group the hint is about (-1 = none); message thread
    double exclusiveHintEndMs = 0.0;

    /** Title label: "Stackr". */
    juce::Label titleLabel;

    //==========================================================================
    // Phase 3 Plan 02: Multi-track UI

    /** Four track rows (one per track). Heap-allocated because TrackRowComponent
        constructor takes trackIndex. */
    std::unique_ptr<miggy::deck::TrackLane> trackRows[NUM_TRACKS];

    /** Group config (message-thread copy; the audio thread gets it via AudioEngine::getGroups()). */
    groups::GroupsConfig groupsConfig;
    std::unique_ptr<GroupsPage> groupsPage;
    int lastGroupSerial = 0;
    bool lastPressWasQueueOnly = false;              ///< the last track press only queued a group change (double-tap target)
    std::array<bool, NUM_TRACKS> lastTapQueuedGroup {};

    /** Tempo strip + message-thread tempo state (settings key "tempoState"). */
    TempoStrip tempoStrip;
    tempo::TempoState tempoState;
    tempo::TapTempo tapTempo;
    int masterBars = 0;                 ///< bars the master loop is taken to hold (0 = no master)
    tempo::GridShape publishedShape;    ///< last shape given to the audio thread

    /** Main control button (R key / click). Heap-allocated so it can be
        dynamically repositioned inline with the active track row. */
    std::unique_ptr<MainButton> mainButton;

    /** Control buttons -- act on the currently active track. */
    juce::TextButton clearButton { "CLEAR" };
    juce::TextButton undoButton  { "UNDO" };
    juce::TextButton redoButton  { "REDO" };
    juce::TextButton stopButton  { "STOP" };

    /** Currently active track index (0-3, message-thread-only). */
    int activeTrack = 0;

    /** Master loop length in samples (0 = not yet defined; set after first
        track finishes recording). All subsequent tracks align to this length
        (multiplied by their trackMultiplier). */
    unsigned lastPrepareEpoch = 0;   ///< AudioState::prepareEpoch last seen by timerCallback
    unsigned loopEpochCounter = 0;   ///< bumped whenever loops are cleared (SongHost::loopEpoch)
    int64_t masterLoopLength = 0;

    /** Track that defined the master loop (for the engine clock and session save). */
    int masterTrackIndex = 0;

    /** Per-track length multiplier: 1/2/4 before recording (pre-record reference); the recorded loop's real N afterwards. */
    int trackMultiplier[NUM_TRACKS] = { 1, 1, 1, 1 };
    bool multiplierFromLoop[NUM_TRACKS] = {};   ///< trackMultiplier mirrors the recorded loop (any N), reset when the track clears

    /** Per-track thumbnail feed position (tracks last sample position fed to
        the waveform thumbnail during recording). */
    int64_t lastThumbnailFeedPos[NUM_TRACKS] = {};
    ClearUndo clearUndo;                         ///< APP-M8: the last cleared loop (one level), dropped on the next record
    bool undoClearTrack();
    static double nowMsForUndo();
    int64_t clearUndoContext();
    bool anyTrackBusy();
    double sampleRateNoticeEndMs = 0.0;

    //==========================================================================
    // Local copies read from AudioState on the message thread
    double  displayLatencyMs     { 0.0 };
    bool    displayConnected     { false };

    /** Set by resized() from the fluid-layout width threshold; read by both
        resized() and timerCallback() so measureLatencyButton's visibility has
        a single, consistent source of truth (see CODEMAP.md). */
    bool    isNarrowWidth        { false };

    //==========================================================================
    // MIDI pedal control (see docs/superpowers/specs/2026-09-10-midi-pedal-control-design.md)
    std::unique_ptr<MidiPedalController> midiPedalController;
    PedalLayout defaultPedalLayout = PedalLayout::makeUnbound();   ///< the "pedalLayout" setting; songs may override
    bool pedalEditInProgress = false;

    // Navigation + pages (M7). The Play view lives in playContainer so a page switch is one setVisible.
    Sidebar sidebar;
    miggy::deck::PlayView playContainer;
    Page currentPage = Page::Play;
    juce::Label statusLabel;
    juce::String lastStatusText;
    SongLibrary songLibrary { SongLibrary::defaultSongsFolder(), SongLibrary::defaultSetListsFolder() };
    std::unique_ptr<SongController> songController;
    std::unique_ptr<SongsPage> songsPage;
    std::unique_ptr<TonesPage> tonesPage;
    std::unique_ptr<PedalSetupPage> pedalSetupPage;
    std::unique_ptr<AudioPage> audioPage;
    std::unique_ptr<drums::DrumController> drumController;
    std::unique_ptr<DrumsPage> drumsPage;
    std::unique_ptr<ToneGuidesPage> toneGuidesPage;   // M19
    DrumIndicator drumIndicator;
    bool applyingSong = false;        ///< inside SongHost::applyDrums: tempo changes stay per-song (APP-M2)
    groups::GroupsConfig loadUserGroupsLayout();
    bool songSuppliedTempo = false;   ///< the last applied song carried a tempo (its BPM wins over the groove's)

    // Session save/load (M6)
    std::unique_ptr<SessionController> sessionController;
    juce::TextButton fileButton { "FILE" };
    int sessionTickCounter = 0;
    juce::String lastWindowTitle;
    // State of each track BEFORE its last pedal Tap (act-on-press): lets a
    // following DoubleTap revert that tap. See PedalDoubleTapPlan.
    std::array<LoopState, NUM_TRACKS> stateBeforeLastPedalTap {};
    // The track's most recent pedal TrackCycle tap: a DoubleTap-mapped TrackStop reverts it.
    // Only valid for the same button, within the double-tap window (so a stale flag from a
    // long-ago tap, or one followed by mouse/keyboard use, can never trigger a revert).
    struct LastCycle { int button = -1; double timeMs = 0.0; };
    std::array<LastCycle, NUM_TRACKS> lastPedalCycle {};

    //==========================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
