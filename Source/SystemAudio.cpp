#include "SystemAudio.h"

#include <CoreAudio/CoreAudio.h>

std::string systemDefaultOutputDeviceName()
{
    AudioObjectPropertyAddress addr { kAudioHardwarePropertyDefaultOutputDevice,
                                      kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioDeviceID device = kAudioObjectUnknown;
    UInt32 size = sizeof (device);
    if (AudioObjectGetPropertyData (kAudioObjectSystemObject, &addr, 0, nullptr, &size, &device) != noErr
        || device == kAudioObjectUnknown)
        return {};

    AudioObjectPropertyAddress nameAddr { kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal,
                                          kAudioObjectPropertyElementMain };
    CFStringRef name = nullptr;
    size = sizeof (name);
    if (AudioObjectGetPropertyData (device, &nameAddr, 0, nullptr, &size, &name) != noErr || name == nullptr)
        return {};

    char buffer[256] = {};
    const bool ok = CFStringGetCString (name, buffer, sizeof (buffer), kCFStringEncodingUTF8);
    CFRelease (name);
    return ok ? std::string (buffer) : std::string();
}
