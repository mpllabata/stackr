cmake_minimum_required(VERSION 3.25)
project(MiggyLoops VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0")

add_subdirectory(external/JUCE)

juce_add_gui_app(MiggyLoops
    PRODUCT_NAME                "Miggy Loops"
    BUNDLE_ID                   "com.miggyloops.app"
    COMPANY_NAME                "Miggy"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT  "Miggy Loops needs audio input access to record from your guitar interface."
    HARDENED_RUNTIME_ENABLED    TRUE
    HARDENED_RUNTIME_OPTIONS    "com.apple.security.device.audio-input;com.apple.security.cs.disable-library-validation;com.apple.security.cs.allow-unsigned-executable-memory"
    NEEDS_MIDI_INPUT            FALSE
    NEEDS_MIDI_OUTPUT           FALSE
)

target_compile_definitions(MiggyLoops PRIVATE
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
)

target_link_libraries(MiggyLoops PRIVATE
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
)

# Signing target: embeds Hardened Runtime and the three required entitlements.
#
# Usage: cmake --build build --target sign
#   (Run AFTER the main build to ensure all resources including the .nib are present.)
#
# With a Developer ID Application certificate, replace "-" with the certificate name
# for notarization-ready distribution signing.
#
# NOTE: The Xcode generator handles entitlement embedding automatically via its build
# phases. With Unix Makefiles (used when full Xcode.app is absent), we provide this
# explicit sign target instead. When Xcode becomes available, switch to -G Xcode.
add_custom_target(sign
    DEPENDS MiggyLoops
    COMMAND xattr -cr "$<TARGET_BUNDLE_DIR:MiggyLoops>"
    COMMAND codesign --force --deep --sign "-"
            --options runtime
            --entitlements "${CMAKE_BINARY_DIR}/MiggyLoops_artefacts/JuceLibraryCode/MiggyLoops.entitlements"
            "$<TARGET_BUNDLE_DIR:MiggyLoops>"
    COMMENT "Signing app bundle with Hardened Runtime and entitlements"
    VERBATIM
)
