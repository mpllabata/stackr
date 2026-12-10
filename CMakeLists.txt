cmake_minimum_required(VERSION 3.25)
project(MiggyLoops VERSION 0.1.1)
enable_language(OBJCXX)   # MicPermission.mm (APP-M6)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0")

add_subdirectory(external/JUCE)

juce_add_gui_app(MiggyLoops
    PRODUCT_NAME                "Stackr"
    ICON_BIG                    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/icon.png"
    BUNDLE_ID                   "com.miggyloops.app"
    COMPANY_NAME                "Miggy"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT  "Stackr needs audio input access to record from your guitar interface."
    HARDENED_RUNTIME_ENABLED    TRUE
    HARDENED_RUNTIME_OPTIONS    "com.apple.security.device.audio-input;com.apple.security.cs.disable-library-validation;com.apple.security.cs.allow-unsigned-executable-memory"
    NEEDS_MIDI_INPUT            TRUE
    NEEDS_MIDI_OUTPUT           FALSE
)

# Bundled typefaces (Barlow, Barlow Condensed, JetBrains Mono -- SIL OFL, licences in Assets/Fonts)
juce_add_binary_data(StackrFonts
    HEADER_NAME StackrFontData.h
    NAMESPACE   StackrFontData
    SOURCES
        Assets/Fonts/Barlow-Regular.ttf
        Assets/Fonts/Barlow-Medium.ttf
        Assets/Fonts/Barlow-SemiBold.ttf
        Assets/Fonts/Barlow-Bold.ttf
        Assets/Fonts/BarlowCondensed-Medium.ttf
        Assets/Fonts/BarlowCondensed-SemiBold.ttf
        Assets/Fonts/BarlowCondensed-Bold.ttf
        Assets/Fonts/JetBrainsMono-Medium.ttf
        Assets/Fonts/JetBrainsMono-Bold.ttf
)

# Tone guides content (M19): Assets/ToneGuides/guides.json compiled into the binary (StackrToneGuideData.h)
juce_add_binary_data(StackrToneGuides
    HEADER_NAME StackrToneGuideData.h
    NAMESPACE   StackrToneGuideData
    SOURCES
        Assets/ToneGuides/guides.json
)

target_compile_definitions(MiggyLoops PRIVATE
    STACKR_HAS_TONEGUIDE_DATA=1
    # APP-L13: the source-tree drum fallback is Debug-only; Release/RelWithDebInfo bundles carry no absolute source path.
    $<$<CONFIG:Debug>:STACKR_DRUMS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Assets/Drums">
    $<$<NOT:$<CONFIG:Debug>>:STACKR_RELEASE_BUILD=1>
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:MiggyLoops,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:MiggyLoops,JUCE_VERSION>"
)

target_sources(MiggyLoops PRIVATE
    Source/Main.cpp
    Source/MainComponent.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/Groups.cpp
    Source/Audio/TempoGrid.cpp
    Source/Audio/Metronome.cpp
    Source/Audio/LoopEngine.cpp
    Source/Drums/DrumPattern.cpp
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Drums/DrumSettings.cpp
    Source/Drums/DrumLibrary.cpp
    Source/Drums/DrumController.cpp
    Source/Session/SessionModel.cpp
    Source/Session/SessionIO.cpp
    Source/Session/SessionController.cpp
    Source/Midi/PedalGestureRecognizer.cpp
    Source/Midi/PedalMidiParser.cpp
    Source/Midi/PedalLayout.cpp
    Source/Midi/PedalLearner.cpp
    Source/Midi/MidiPedalController.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
    Source/Tone/ToneLibrary.cpp
    Source/Tone/ToneList.cpp
    Source/Tone/ToneSwitcher.cpp
    Source/Songs/SongModel.cpp
    Source/Songs/SongLibrary.cpp
    Source/Songs/SongController.cpp
    Source/UI/DeviceSelector.cpp
    Source/UI/ChannelSelector.cpp
    Source/Audio/MicPermission.mm
    Source/UI/GroupsPage.cpp
    Source/UI/BufferSizeSelector.cpp
    Source/UI/GainKnob.cpp
    Source/UI/InputMeterComponent.cpp
    Source/UI/MiggyLookAndFeel.cpp
    Source/UI/ToneStrip.cpp
    Source/UI/PedalSetupPanel.cpp
    Source/UI/Sidebar.cpp
    Source/UI/ListEditor.cpp
    Source/UI/SongsPage.cpp
    Source/UI/TonesPage.cpp
    Source/UI/PedalSetupPage.cpp
    Source/UI/AudioPage.cpp
    Source/UI/deck/Fonts.cpp
    Source/UI/deck/Icons.cpp
    Source/UI/deck/TrackLane.cpp
    Source/UI/deck/GroupBlock.cpp
    Source/UI/deck/DeckChrome.cpp
    Source/UI/deck/PlayView.cpp
    Source/MainComponentDeck.cpp
    Source/UI/DrumsPage.cpp
    Source/UI/ToneGuidesPage.cpp
    Source/ToneGuides/ToneGuides.cpp
)

# Drum assets (grooves, kits, credits) are copied into Stackr.app/Contents/Resources/Drums by the Xcode
# build (MACOSX_PACKAGE_LOCATION keeps the sub-folder layout).
file(GLOB_RECURSE STACKR_DRUM_ASSETS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Drums/*")
foreach(asset ${STACKR_DRUM_ASSETS})
    get_filename_component(asset_dir "${asset}" DIRECTORY)
    file(RELATIVE_PATH rel_dir "${CMAKE_CURRENT_SOURCE_DIR}/Assets" "${asset_dir}")
    set_source_files_properties("${asset}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/${rel_dir}")
    target_sources(MiggyLoops PRIVATE "${asset}")
endforeach()
source_group("Drum Assets" FILES ${STACKR_DRUM_ASSETS})

target_link_libraries(MiggyLoops PRIVATE
    StackrFonts
    StackrToneGuides
    juce::juce_animation
    juce::juce_audio_basics
    juce::juce_audio_devices
    juce::juce_audio_formats
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_core
    juce::juce_graphics
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
    "-framework AVFoundation"
)

# Disable Xcode's automatic code signing (Finder xattr conflicts).
# We handle signing in POST_BUILD after stripping extended attributes.
set_target_properties(MiggyLoops PROPERTIES
    XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
)

add_custom_command(TARGET MiggyLoops POST_BUILD
    COMMAND xattr -cr "$<TARGET_BUNDLE_DIR:MiggyLoops>"
    COMMAND codesign --force --deep --sign "-"
            --options runtime
            --entitlements "${CMAKE_BINARY_DIR}/MiggyLoops_artefacts/JuceLibraryCode/MiggyLoops.entitlements"
            "$<TARGET_BUNDLE_DIR:MiggyLoops>"
    COMMENT "Stripping xattrs and signing with Hardened Runtime + entitlements"
    VERBATIM
)

# --- Unit tests (plain assert()-based executables, no test framework dep) --
enable_testing()

add_executable(LoopEngineTests
    Tests/LoopEngineTests.cpp
    Source/Audio/LoopEngine.cpp
)
target_compile_options(LoopEngineTests PRIVATE -UNDEBUG)
target_include_directories(LoopEngineTests PRIVATE Source/Audio)
target_link_libraries(LoopEngineTests PRIVATE juce::juce_audio_basics juce::juce_core)
add_test(NAME LoopEngineTests COMMAND LoopEngineTests)

add_executable(GroupsTests
    Tests/GroupsTests.cpp
    Source/Audio/LoopEngine.cpp
    Source/Audio/Groups.cpp
)
target_compile_options(GroupsTests PRIVATE -UNDEBUG)
target_include_directories(GroupsTests PRIVATE Source/Audio)
target_link_libraries(GroupsTests PRIVATE juce::juce_audio_basics juce::juce_core)
add_test(NAME GroupsTests COMMAND GroupsTests)

add_executable(DeckMotionTests Tests/DeckMotionTests.cpp)
target_compile_options(DeckMotionTests PRIVATE -UNDEBUG)
target_compile_features(DeckMotionTests PRIVATE cxx_std_17)
target_include_directories(DeckMotionTests PRIVATE Source/UI/deck)
add_test(NAME DeckMotionTests COMMAND DeckMotionTests)

add_executable(RcSyncTests Tests/RcSyncTests.cpp)
target_compile_options(RcSyncTests PRIVATE -UNDEBUG)
target_compile_features(RcSyncTests PRIVATE cxx_std_17)
add_test(NAME RcSyncTests COMMAND RcSyncTests)

add_executable(MidiPedalTests
    Tests/MidiPedalTests.cpp
    Source/Midi/PedalGestureRecognizer.cpp
    Source/Midi/PedalMidiParser.cpp
    Source/Midi/PedalLayout.cpp
)
target_compile_options(MidiPedalTests PRIVATE -UNDEBUG)
target_include_directories(MidiPedalTests PRIVATE Source/Midi)
target_link_libraries(MidiPedalTests PRIVATE juce::juce_core juce::juce_audio_basics)
add_test(NAME MidiPedalTests COMMAND MidiPedalTests)

add_executable(PedalLayoutTests
    Tests/PedalLayoutTests.cpp
    Source/Midi/PedalLayout.cpp
    Source/Midi/PedalLearner.cpp
    Source/Midi/PedalMidiParser.cpp
    Source/Midi/PedalGestureRecognizer.cpp
)
target_compile_options(PedalLayoutTests PRIVATE -UNDEBUG)
target_include_directories(PedalLayoutTests PRIVATE Source/Midi)
target_link_libraries(PedalLayoutTests PRIVATE juce::juce_core juce::juce_audio_basics)
add_test(NAME PedalLayoutTests COMMAND PedalLayoutTests)

add_executable(InputPluginChainTests
    Tests/InputPluginChainTests.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
)
target_compile_definitions(InputPluginChainTests PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)
target_compile_options(InputPluginChainTests PRIVATE -UNDEBUG)
target_include_directories(InputPluginChainTests PRIVATE Source/Audio)
target_link_libraries(InputPluginChainTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_processors juce::juce_core juce::juce_events juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(InputPluginChainTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME InputPluginChainTests COMMAND InputPluginChainTests)

add_executable(PluginScanTests
    Tests/PluginScanTests.cpp
    Source/Audio/PluginScan.cpp
)
target_compile_definitions(PluginScanTests PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)
target_compile_options(PluginScanTests PRIVATE -UNDEBUG)
target_include_directories(PluginScanTests PRIVATE Source/Audio)
target_link_libraries(PluginScanTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_processors juce::juce_core juce::juce_events juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(PluginScanTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME PluginScanTests COMMAND PluginScanTests)

add_executable(SessionTests
    Tests/SessionTests.cpp
    Source/Session/SessionModel.cpp
    Source/Session/SessionIO.cpp
)
target_compile_options(SessionTests PRIVATE -UNDEBUG)
target_include_directories(SessionTests PRIVATE Source/Session)
target_link_libraries(SessionTests PRIVATE juce::juce_audio_basics juce::juce_audio_formats juce::juce_core)
add_test(NAME SessionTests COMMAND SessionTests)

add_executable(SessionEngineTests
    Tests/SessionEngineTests.cpp
    Source/Audio/LoopEngine.cpp
    Source/Session/SessionModel.cpp
    Source/Session/SessionIO.cpp
)
target_compile_options(SessionEngineTests PRIVATE -UNDEBUG)
target_include_directories(SessionEngineTests PRIVATE Source/Audio Source/Session)
target_link_libraries(SessionEngineTests PRIVATE juce::juce_audio_basics juce::juce_audio_formats juce::juce_core)
add_test(NAME SessionEngineTests COMMAND SessionEngineTests)

add_executable(ToneTests
    Tests/ToneTests.cpp
    Source/Tone/ToneLibrary.cpp
    Source/Tone/ToneList.cpp
    Source/Tone/ToneSwitcher.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
)
target_compile_definitions(ToneTests PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)
target_compile_options(ToneTests PRIVATE -UNDEBUG)
target_include_directories(ToneTests PRIVATE Source Source/Audio)
target_link_libraries(ToneTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_processors juce::juce_core juce::juce_events juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(ToneTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME ToneTests COMMAND ToneTests)

add_executable(ToneGuidesTests
    Tests/ToneGuidesTests.cpp
    Source/ToneGuides/ToneGuides.cpp
)
target_compile_options(ToneGuidesTests PRIVATE -UNDEBUG)
target_include_directories(ToneGuidesTests PRIVATE Source)
target_compile_definitions(ToneGuidesTests PRIVATE
    STACKR_TONEGUIDES_FILE="${CMAKE_CURRENT_SOURCE_DIR}/Assets/ToneGuides/guides.json")
target_link_libraries(ToneGuidesTests PRIVATE juce::juce_core juce::juce_recommended_config_flags)
add_test(NAME ToneGuidesTests COMMAND ToneGuidesTests)

add_executable(SongsTests
    Tests/SongsTests.cpp
    Source/Songs/SongModel.cpp
    Source/Songs/SongLibrary.cpp
    Source/Songs/SongController.cpp
)
target_compile_options(SongsTests PRIVATE -UNDEBUG)
target_include_directories(SongsTests PRIVATE Source)
target_link_libraries(SongsTests PRIVATE juce::juce_core juce::juce_events)
add_test(NAME SongsTests COMMAND SongsTests)

add_executable(TempoTests
    Tests/TempoTests.cpp
    Source/Audio/TempoGrid.cpp
    Source/Audio/Metronome.cpp
    Source/Audio/LoopEngine.cpp
)
target_compile_options(TempoTests PRIVATE -UNDEBUG)
target_include_directories(TempoTests PRIVATE Source/Audio)
target_link_libraries(TempoTests PRIVATE juce::juce_audio_basics juce::juce_core)
add_test(NAME TempoTests COMMAND TempoTests)

# End-to-end through the real AudioEngine callback (no device): count-in start sample, click never recorded.
add_executable(TempoEngineTests
    Tests/TempoEngineTests.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/LoopEngine.cpp
    Source/Audio/Groups.cpp
    Source/Audio/TempoGrid.cpp
    Source/Audio/Metronome.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
)
target_compile_definitions(TempoEngineTests PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)
target_compile_options(TempoEngineTests PRIVATE -UNDEBUG)
target_include_directories(TempoEngineTests PRIVATE Source Source/Audio)
target_link_libraries(TempoEngineTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_processors juce::juce_core
    juce::juce_data_structures juce::juce_events juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(TempoEngineTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME TempoEngineTests COMMAND TempoEngineTests)

# End-to-end groups through the real AudioEngine callback (no device): change lands on the loop-end sample,
# let-it-finish with unequal lengths, step sequence repeat counting + auto advance.
add_executable(GroupsEngineTests
    Tests/GroupsEngineTests.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/LoopEngine.cpp
    Source/Audio/Groups.cpp
    Source/Audio/TempoGrid.cpp
    Source/Audio/Metronome.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
)
target_compile_definitions(GroupsEngineTests PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)
target_compile_options(GroupsEngineTests PRIVATE -UNDEBUG)
target_include_directories(GroupsEngineTests PRIVATE Source Source/Audio)
target_link_libraries(GroupsEngineTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_processors juce::juce_core
    juce::juce_data_structures juce::juce_events juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(GroupsEngineTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME GroupsEngineTests COMMAND GroupsEngineTests)

# --- Virtual gig: end-to-end scenarios through the real AudioEngine, offline (docs/testing/virtual-gig.md) ---
add_executable(VirtualGigTests
    Tests/gig/VirtualGigTests.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/LoopEngine.cpp
    Source/Audio/Groups.cpp
    Source/Audio/TempoGrid.cpp
    Source/Audio/Metronome.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
    Source/Session/SessionModel.cpp
    Source/Session/SessionIO.cpp
    Source/Midi/PedalGestureRecognizer.cpp
    Source/Midi/PedalLayout.cpp
    Source/Midi/PedalMidiParser.cpp
    Source/Tone/ToneSwitcher.cpp
    Source/Tone/ToneList.cpp
    Source/Songs/SongModel.cpp
    Source/Songs/SongLibrary.cpp
    Source/Songs/SongController.cpp
    Source/Drums/DrumSettings.cpp
    Source/Drums/DrumNoteMap.cpp
)
target_compile_definitions(VirtualGigTests PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)
# Optimised even in Debug builds: the suite simulates ~1 h of audio and must stay fast; asserts stay live (-UNDEBUG).
target_compile_options(VirtualGigTests PRIVATE -UNDEBUG)
set_target_properties(VirtualGigTests PROPERTIES XCODE_ATTRIBUTE_GCC_OPTIMIZATION_LEVEL "2")
target_include_directories(VirtualGigTests PRIVATE Source Source/Audio)
target_link_libraries(VirtualGigTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats juce::juce_audio_processors
    juce::juce_core juce::juce_data_structures juce::juce_events juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(VirtualGigTests PRIVATE "-framework CoreAudioKit")
endif()
# One ctest case per scenario (each runs in its own process: isolation + parallelism). `VirtualGigTests --list` is the source of truth.
set(VIRTUAL_GIG_SCENARIOS
    basic_record_overdub_undo_redo transitions_click_free clear_5_minute_loop pedal_gestures
    rc_sync_early_late_1x_2x_3x rc_sync_with_latency_compensation
    long_loop_over_short_master_early long_loop_over_short_master_ontime long_loop_over_short_master_late
    count_in_first_loop count_in_first_loop_odd_block
    drums_count_in_first_loop drums_count_in_first_loop_odd_block drums_plugin_count_in drums_plugin_count_in_odd_block drums_locked_fills drums_tempo_lock drums_join_and_fill drums_12_8_count_in_fills drums_pedal_actions_and_session
    groups_exclusive_switching groups_rapid_toggle
    groups_exclusive_loop_end_cut groups_exclusive_loop_end_fade groups_exclusive_loop_end_finish
    groups_exclusive_next_bar_cut groups_exclusive_next_bar_finish
    groups_exclusive_immediate_cut groups_exclusive_immediate_fade groups_exclusive_immediate_finish
    groups_let_finish_unequal groups_step_sequence groups_double_tap_immediate
    groups_record_inactive groups_instant_record_alone groups_instant_record_free_track
    groups_instant_record_drums groups_instant_record_play_press_unchanged groups_instant_record_off groups_overdub_while_queued
    groups_handoff_first_loop groups_handoff_first_loop_keyboard groups_handoff_overdub groups_handoff_later_loop_trim groups_handoff_later_loop_pad groups_free_sibling_hint
    tone_switch_playback_overdub tone_switch_quantized
    session_save_while_playing_then_load song_switch_arm_confirm device_restart_mid_gig
    sweep_block_64 sweep_block_128 sweep_block_256 sweep_block_512 sweep_block_1024
    sweep_block_97_odd sweep_block_333_odd sweep_block_jitter_256
    drift_10min_odd_block stress_10min_seed1 stress_10min_seed2_odd
    checker_positive_controls)
foreach(scenario ${VIRTUAL_GIG_SCENARIOS})
    add_test(NAME VirtualGig.${scenario} COMMAND VirtualGigTests ${scenario})
endforeach()

# --- Drums (M14) -----------------------------------------------------------------------------
# Pure/sampler/player/library/settings/model tests (no audio device).
add_executable(DrumTests
    Tests/DrumTests.cpp
    Source/Drums/DrumPattern.cpp
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Drums/DrumSettings.cpp
    Source/Drums/DrumLibrary.cpp
    Source/Songs/SongModel.cpp
    Source/Session/SessionModel.cpp
)
target_compile_definitions(DrumTests PRIVATE STACKR_DRUMS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Assets/Drums")
target_compile_options(DrumTests PRIVATE -UNDEBUG)
target_include_directories(DrumTests PRIVATE Source)
target_link_libraries(DrumTests PRIVATE juce::juce_audio_basics juce::juce_audio_formats juce::juce_audio_processors juce::juce_core
    juce::juce_data_structures juce::juce_events juce::juce_gui_basics)
target_compile_definitions(DrumTests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_STANDALONE_APPLICATION=1)
if(APPLE)
    target_link_libraries(DrumTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME DrumTests COMMAND DrumTests)

# Drum sound (M18): round-robin / layers / humanise / release, kit loudness, drum bus DSP, hand-off + zero-allocation audio path.
add_executable(DrumSoundTests
    Tests/DrumSoundTests.cpp
    Source/Drums/DrumPattern.cpp
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Drums/DrumSettings.cpp
    Source/Drums/DrumLibrary.cpp
)
target_compile_definitions(DrumSoundTests PRIVATE STACKR_DRUMS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Assets/Drums")
target_compile_options(DrumSoundTests PRIVATE -UNDEBUG)
target_include_directories(DrumSoundTests PRIVATE Source)
target_link_libraries(DrumSoundTests PRIVATE juce::juce_audio_basics juce::juce_audio_formats juce::juce_audio_processors juce::juce_core juce::juce_data_structures juce::juce_events juce::juce_gui_basics)
target_compile_definitions(DrumSoundTests PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_STANDALONE_APPLICATION=1)
if(APPLE)
    target_link_libraries(DrumSoundTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME DrumSoundTests COMMAND DrumSoundTests)

# Dev tool: renders demo WAVs of every shipped kit (sampler + drum bus). Not part of the app.
add_executable(DrumDemo
    tools/drums/RenderDemo.cpp
    Source/Drums/DrumPattern.cpp
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Drums/DrumSettings.cpp
    Source/Drums/DrumLibrary.cpp
)
target_compile_definitions(DrumDemo PRIVATE STACKR_DRUMS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Assets/Drums")
target_include_directories(DrumDemo PRIVATE Source)
target_link_libraries(DrumDemo PRIVATE juce::juce_audio_basics juce::juce_audio_formats juce::juce_audio_processors juce::juce_core juce::juce_data_structures juce::juce_events juce::juce_gui_basics)
target_compile_definitions(DrumDemo PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_STANDALONE_APPLICATION=1)
if(APPLE)
    target_link_libraries(DrumDemo PRIVATE "-framework CoreAudioKit")
endif()

# End-to-end through the real AudioEngine callback: drums never recorded, count-in from the drums, bar lock.
add_executable(DrumEngineTests
    Tests/DrumEngineTests.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/LoopEngine.cpp
    Source/Audio/Groups.cpp
    Source/Audio/TempoGrid.cpp
    Source/Audio/Metronome.cpp
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Drums/DrumPattern.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
)
target_compile_definitions(DrumEngineTests PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)
target_compile_options(DrumEngineTests PRIVATE -UNDEBUG)
target_include_directories(DrumEngineTests PRIVATE Source Source/Audio)
target_link_libraries(DrumEngineTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_processors juce::juce_core
    juce::juce_data_structures juce::juce_events juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(DrumEngineTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME DrumEngineTests COMMAND DrumEngineTests)

# B2 "never lose the user's work": same-rate restart keeps loops through the real AudioEngine, song/session apply decisions
# (groups / drums / tempo defaults), the dirty check's contract with the host.
add_executable(ProtectLoopsTests
    Tests/ProtectLoopsTests.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/LoopEngine.cpp
    Source/Audio/Groups.cpp
    Source/Audio/TempoGrid.cpp
    Source/Audio/Metronome.cpp
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Drums/DrumPattern.cpp
    Source/Drums/DrumSettings.cpp
    Source/Session/SessionModel.cpp
    Source/Session/SessionIO.cpp
    Source/Session/SessionController.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
)
target_compile_definitions(ProtectLoopsTests PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)
target_compile_definitions(ProtectLoopsTests PRIVATE JUCE_APPLICATION_VERSION_STRING="0.0.0-test")
target_compile_options(ProtectLoopsTests PRIVATE -UNDEBUG)
target_include_directories(ProtectLoopsTests PRIVATE Source Source/Audio)
target_link_libraries(ProtectLoopsTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats juce::juce_audio_processors juce::juce_core
    juce::juce_data_structures juce::juce_events juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(ProtectLoopsTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME ProtectLoopsTests COMMAND ProtectLoopsTests)

# B3 "works on anyone's setup": channel picker -> real AudioEngine records the chosen input, mic-permission decision,
# unbound first-run pedal layout, release drum-asset path (compiled WITH STACKR_RELEASE_BUILD on purpose).
add_executable(NewcomerTests
    Tests/NewcomerTests.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/LoopEngine.cpp
    Source/Audio/Groups.cpp
    Source/Audio/TempoGrid.cpp
    Source/Audio/Metronome.cpp
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Drums/DrumPattern.cpp
    Source/Drums/DrumSettings.cpp
    Source/Drums/DrumLibrary.cpp
    Source/Midi/PedalLayout.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
)
target_compile_definitions(NewcomerTests PRIVATE
    STACKR_DRUMS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Assets/Drums"
    STACKR_RELEASE_BUILD=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_APPLICATION_VERSION_STRING="0.0.0-test"
)
target_compile_options(NewcomerTests PRIVATE -UNDEBUG)
target_include_directories(NewcomerTests PRIVATE Source Source/Audio Source/Midi)
target_link_libraries(NewcomerTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats juce::juce_audio_processors juce::juce_core
    juce::juce_data_structures juce::juce_events juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(NewcomerTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME NewcomerTests COMMAND NewcomerTests)

# Drums through a hosted instrument plugin (M17): note map, instrument source scheduling, latency compensation, settings.
add_executable(DrumPluginTests
    Tests/DrumPluginTests.cpp
    Source/Drums/DrumPattern.cpp
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Drums/DrumSettings.cpp
)
target_compile_definitions(DrumPluginTests PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=1 JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_STANDALONE_APPLICATION=1)
target_compile_options(DrumPluginTests PRIVATE -UNDEBUG)
target_include_directories(DrumPluginTests PRIVATE Source)
target_link_libraries(DrumPluginTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_formats juce::juce_audio_processors juce::juce_core
    juce::juce_data_structures juce::juce_events juce::juce_gui_basics juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(DrumPluginTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME DrumPluginTests COMMAND DrumPluginTests)

# DrumController with a hosted drum plugin: startup sync, async load, fallbacks, crash marker, state flush (fake plugin).
add_executable(DrumControllerTests
    Tests/DrumControllerTests.cpp
    Source/Drums/DrumController.cpp
    Source/Drums/DrumLibrary.cpp
    Source/Drums/DrumSettings.cpp
    Source/Drums/DrumPattern.cpp
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/LoopEngine.cpp
    Source/Audio/Groups.cpp
    Source/Audio/TempoGrid.cpp
    Source/Audio/Metronome.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
)
target_compile_definitions(DrumControllerTests PRIVATE
    STACKR_DRUMS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Assets/Drums"
    JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=1 JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1 JUCE_MODAL_LOOPS_PERMITTED=1)
target_compile_options(DrumControllerTests PRIVATE -UNDEBUG)
target_include_directories(DrumControllerTests PRIVATE Source Source/Audio)
target_link_libraries(DrumControllerTests PRIVATE
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats juce::juce_audio_processors
    juce::juce_core juce::juce_data_structures juce::juce_events juce::juce_gui_basics
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(DrumControllerTests PRIVATE "-framework CoreAudioKit")
endif()
add_test(NAME DrumControllerTests COMMAND DrumControllerTests)

# Dev tool: renders the Drums page off-screen to PNG (no window server / audio hardware needed).
add_executable(DrumsPageSnapshot
    tools/drums/DrumsPageSnapshot.cpp
    Source/UI/DrumsPage.cpp
    Source/UI/MiggyLookAndFeel.cpp
    Source/UI/deck/Fonts.cpp
    Source/UI/deck/Icons.cpp
    Source/Drums/DrumController.cpp
    Source/Drums/DrumLibrary.cpp
    Source/Drums/DrumSettings.cpp
    Source/Drums/DrumPattern.cpp
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Audio/AudioEngine.cpp
    Source/Audio/LoopEngine.cpp
    Source/Audio/Groups.cpp
    Source/Audio/TempoGrid.cpp
    Source/Audio/Metronome.cpp
    Source/Audio/InputPluginChain.cpp
    Source/Audio/PluginScan.cpp
)
target_compile_definitions(DrumsPageSnapshot PRIVATE
    STACKR_DRUMS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Assets/Drums"
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)
target_include_directories(DrumsPageSnapshot PRIVATE Source Source/Audio)
target_link_libraries(DrumsPageSnapshot PRIVATE
    StackrFonts
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats juce::juce_audio_processors
    juce::juce_audio_utils juce::juce_core juce::juce_data_structures juce::juce_events juce::juce_graphics
    juce::juce_gui_basics juce::juce_gui_extra juce::juce_animation
    juce::juce_recommended_config_flags)
if(APPLE)
    target_link_libraries(DrumsPageSnapshot PRIVATE "-framework CoreAudioKit")
endif()

# AudioEngine owns a DrumEngine: every target that compiles AudioEngine.cpp needs the drum engine sources.
set(STACKR_DRUM_ENGINE_SOURCES
    Source/Drums/DrumSampler.cpp
    Source/Drums/DrumBus.cpp
    Source/Drums/DrumInstrument.cpp
    Source/Drums/DrumNoteMap.cpp
    Source/Drums/DrumPlayer.cpp
    Source/Drums/DrumEngine.cpp
    Source/Drums/DrumPattern.cpp)
foreach(t TempoEngineTests GroupsEngineTests VirtualGigTests)
    target_sources(${t} PRIVATE ${STACKR_DRUM_ENGINE_SOURCES})
endforeach()

# Dev tool: renders the Tone guides page off-screen to PNG (no window server / audio hardware needed).
add_executable(ToneGuidesSnapshot
    tools/toneguides/ToneGuidesSnapshot.cpp
    Source/UI/ToneGuidesPage.cpp
    Source/ToneGuides/ToneGuides.cpp
    Source/UI/MiggyLookAndFeel.cpp
    Source/UI/deck/Fonts.cpp
    Source/UI/deck/Icons.cpp
)
target_compile_definitions(ToneGuidesSnapshot PRIVATE
    STACKR_HAS_TONEGUIDE_DATA=1
    JUCE_USE_CURL=0
    JUCE_WEB_BROWSER=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
)
target_include_directories(ToneGuidesSnapshot PRIVATE Source Source/Audio)
target_link_libraries(ToneGuidesSnapshot PRIVATE
    StackrFonts StackrToneGuides
    juce::juce_core juce::juce_data_structures juce::juce_events juce::juce_graphics juce::juce_gui_basics juce::juce_animation
    juce::juce_recommended_config_flags)

# Aggregate target: every test executable, without the app or the dev tools (used by CI and sanitizer builds):
#   cmake --build build --target StackrTests
add_custom_target(StackrTests DEPENDS
    LoopEngineTests GroupsTests DeckMotionTests RcSyncTests MidiPedalTests PedalLayoutTests InputPluginChainTests
    PluginScanTests SessionTests SessionEngineTests ToneTests ToneGuidesTests SongsTests TempoTests TempoEngineTests
    GroupsEngineTests VirtualGigTests DrumTests DrumSoundTests DrumEngineTests ProtectLoopsTests NewcomerTests
    DrumPluginTests DrumControllerTests)
