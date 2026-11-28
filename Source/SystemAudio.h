#pragma once

#include <string>

/** Nome dell'uscita audio predefinita del Mac (stringa vuota se non disponibile).
    Tenuto in un file separato perche' gli header CoreAudio vanno in conflitto con i nomi di JUCE. */
std::string systemDefaultOutputDeviceName();
