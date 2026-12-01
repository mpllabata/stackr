#include "MicPermission.h"

#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>

namespace micpermission
{
    Status current()
    {
        switch ([AVCaptureDevice authorizationStatusForMediaType: AVMediaTypeAudio])
        {
            case AVAuthorizationStatusAuthorized:    return Status::Granted;
            case AVAuthorizationStatusDenied:        return Status::Denied;
            case AVAuthorizationStatusRestricted:    return Status::Restricted;
            case AVAuthorizationStatusNotDetermined: return Status::NotDetermined;
        }
        return Status::Granted;
    }

    void openSystemSettings()
    {
        NSURL* url = [NSURL URLWithString: @"x-apple.systempreferences:com.apple.preference.security?Privacy_Microphone"];
        if (url != nil)
            [[NSWorkspace sharedWorkspace] openURL: url];
    }
}
