#include "SystemAudio.h"

#include <JuceHeader.h>

// Windows e Linux: l'uscita predefinita la dice il primo tipo di dispositivo di JUCE (su Windows è WASAPI).
// Su Mac si usa SystemAudio.cpp (CoreAudio diretto).
std::string systemDefaultOutputDeviceName()
{
    juce::AudioDeviceManager manager;
    juce::OwnedArray<juce::AudioIODeviceType> types;
    manager.createAudioDeviceTypes (types);
    if (types.isEmpty())
        return {};

    auto* type = types.getFirst();
    type->scanForDevices();
    const auto names = type->getDeviceNames (false);
    const int index = type->getDefaultDeviceIndex (false);
    return juce::isPositiveAndBelow (index, names.size()) ? names[index].toStdString() : std::string();
}
