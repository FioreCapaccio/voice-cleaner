#pragma once

#include <JuceHeader.h>

// Cavo audio virtuale che porta la voce pulita alle altre app: BlackHole su Mac, VB-Cable (o simili) su Windows.
inline bool isVirtualCable (const juce::String& name)
{
    return name.containsIgnoreCase ("blackhole") || name.containsIgnoreCase ("vb-audio") || name.containsIgnoreCase ("voicemeeter")
        || name.containsIgnoreCase ("cable input") || name.containsIgnoreCase ("cable output");
}

#if JUCE_WINDOWS
 #define VC_CABLE "VB-Cable"
 #define VC_CABLE_DEVICE "CABLE Input"
#else
 #define VC_CABLE "BlackHole"
 #define VC_CABLE_DEVICE "BlackHole 2ch"
#endif
