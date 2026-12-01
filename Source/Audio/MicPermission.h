#pragma once

#include <juce_core/juce_core.h>

/**
    MicPermission (APP-M6) - macOS microphone (audio input) privacy state. If the user denies it, CoreAudio delivers
    silence with no error: the meter stays flat and nothing explains why. JUCE's RuntimePermissions are a no-op on macOS,
    so the real status comes from AVCaptureDevice (MicPermission.mm). Message thread only.
*/
namespace micpermission
{
    enum class Status { NotDetermined, Granted, Denied, Restricted };

    /** Current authorisation of this app to record audio. Non-macOS builds report Granted. */
    Status current();

    /** Open System Settings > Privacy & Security > Microphone. */
    void openSystemSettings();

    /** True when the app can never get audio input until the user changes a setting. */
    inline bool isBlocked (Status s) noexcept { return s == Status::Denied || s == Status::Restricted; }

    inline juce::String blockedMessage (Status s)
    {
        if (s == Status::Restricted)
            return "Microphone access is restricted on this Mac (parental controls or a device profile), so Stackr hears silence.";
        return "Microphone access is off for Stackr, so it hears silence. Allow it in System Settings > Privacy & Security > Microphone, "
               "then restart Stackr.";
    }
}
