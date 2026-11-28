#pragma once

#include <JuceHeader.h>
#include "Loudness.h"

//==============================================================================
/** Preset di base per tipo di registrazione: equalizzatore, compressore e standard di loudness.
    Non toccano la catena dei plug-in né i dispositivi audio.

    Sono punti di partenza ragionevoli, non valori "giusti" per ogni voce e microfono: dopo averne applicato uno
    si ritoccano le manopole a orecchio. */
struct FactoryPreset
{
    const char* name;
    const char* use;      // a cosa serve, mostrato sotto il menu
    float eq[3];          // bassi 150 Hz, presenza 2 kHz, aria 7 kHz, in dB (bande 1, 3 e 5 dell'equalizzatore)
    bool compressor;
    float threshold;      // dB
    float ratio;          // x:1
    float makeup;         // dB
    const char* standard; // nome in Loudness::standards(); "" = nessuno
    bool autoLevel;
};

inline const std::vector<FactoryPreset>& factoryPresets()
{
    static const std::vector<FactoryPreset> list =
    {
        { "Neutro (tutto a zero)",
          "Equalizzatore piatto, compressore spento, nessuno standard: si parte da zero.",
          { 0.0f, 0.0f, 0.0f }, false, -20.0f, 2.0f, 0.0f, "", true },

        { "Audiolibri (ACX / Audible)",
          "Narrazione lunga: voce calda e uniforme, bassi un po' ripuliti. Consegna ACX: picco max -3 dB, circa -20 LUFS.",
          { -2.0f, 1.0f, 1.0f }, true, -20.0f, 2.5f, 2.0f, "Audiolibri - ACX / Audible", true },

        { "Voiceover (spot e video online)",
          "Voce presente e brillante, ben compressa per stare sopra musica e immagini. Livello da piattaforma video (-14 LUFS).",
          { 1.0f, 2.0f, 2.0f }, true, -22.0f, 3.0f, 3.0f, "Spotify - YouTube - Social", true },

        { "Doppiaggio (dialoghi)",
          "Suono naturale e dinamica ampia, compressione leggera: la voce resta recitata. Dialoghi Netflix (-27 LKFS).",
          { 0.0f, 1.0f, 0.5f }, true, -18.0f, 2.0f, 1.5f, "Netflix - Dialoghi", true },

        { "Podcast e parlato",
          "Voce piena e intelligibile, compressione decisa per un livello costante. Raccomandazione podcast (-16 LUFS).",
          { 1.5f, 1.5f, 1.0f }, true, -22.0f, 3.5f, 3.0f, "Podcast - Apple / Amazon", true },

        { "All'aperto (vento, traffico)",
          "Taglia il rimbombo del vento e porta avanti i medi per l'intelligibilità. Abbinalo a un plug-in di riduzione del rumore.",
          { -6.0f, 2.5f, 1.0f }, true, -24.0f, 4.0f, 4.0f, "Podcast - Apple / Amazon", true },

        { "Stanza non trattata (eco)",
          "Meno rimbombo e meno durezza sugli alti, compressione moderata. Abbinalo a un plug-in di riduzione del riverbero.",
          { -3.0f, 1.0f, -1.5f }, true, -22.0f, 3.0f, 3.0f, "Podcast - Apple / Amazon", true },
    };
    return list;
}

inline int standardIndexByName (const juce::String& name)
{
    const auto& standards = Loudness::standards();
    for (size_t i = 1; i < standards.size(); ++i)
        if (name == juce::String (standards[i].name))
            return (int) i;
    return 0; // nessuno
}

//==============================================================================
/** Preset dell'equalizzatore per tipo di voce: frequenza e volume delle cinque bande (vedi Equalizer::info).
    Bassi e corpo ripuliti, presenza in avanti, sibilanti un po' giù, aria sopra; la voce femminile ha tutto più in alto. */
struct EqPreset
{
    const char* name;
    float hz[5];
    float db[5];
};

inline const std::vector<EqPreset>& eqPresets()
{
    static const std::vector<EqPreset> list =
    {
        { "Voce maschile",  { 100.0f, 250.0f, 3000.0f, 6000.0f, 10000.0f }, { -2.0f, -2.5f, 2.5f, -1.5f, 2.0f } },
        { "Voce femminile", { 160.0f, 400.0f, 3500.0f, 7500.0f, 12000.0f }, { -3.0f, -1.5f, 1.5f, -2.5f, 2.5f } },
        { "Piatto (tutto a 0 dB)", { 150.0f, 400.0f, 2000.0f, 4500.0f, 7000.0f }, { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f } },
    };
    return list;
}
