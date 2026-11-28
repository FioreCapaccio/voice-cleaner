#pragma once

#include <JuceHeader.h>
#include "../AudioEngine.h"

/** Fa passare un file (non il microfono) dalla catena di Voice Cleaner: plug-in attivi (Audio Cleaner compreso), equalizzatore a tre bande, compressore,
    volume d'uscita, standard di loudness. Lavora su copie nuove dei plug-in, con lo stato della catena di quel
    momento, così non disturba l'audio dal vivo.

    Come nell'app dal vivo: il BYPASS salta plug-in ed equalizzatore, mentre volume d'uscita e loudness restano.
    Differenza: dal vivo il loudness è un auto-level lento che si assesta nel tempo; su un file si porta il livello
    esattamente al bersaglio dello standard (con "Auto-level" spento resta solo il limiter).
    L'uscita è mono, e il loudness è quello di un file mono (3 LU meno della misura dal vivo, che conta due canali). */
class ChainRender
{
public:
    /** Thread dell'interfaccia. Carica le copie dei plug-in e chiama `done` (con errore non vuoto se uno non parte). */
    static void create (AudioEngine& engine, std::function<void (std::unique_ptr<ChainRender>, const juce::String& error)> done);

    /** La catena cambia davvero il suono? (Se no, conviene saltarla e restare in mono.) */
    bool changesSound() const;

    /** Riassunto per l'utente, es. "Audio Cleaner, equalizzatore, loudness ACX". */
    juce::String describe() const { return summary; }

    /** Qualsiasi thread. Restituisce mono a 48 kHz, più lungo dell'ingresso se i plug-in hanno una coda (riverbero).
        Si ferma presto (e restituisce un buffer vuoto) se `cancelled` diventa vero. */
    juce::AudioBuffer<float> render (const std::vector<float>& mono, const std::function<bool()>& cancelled);

    ~ChainRender(); // da chiamare sul thread dell'interfaccia: distrugge i plug-in

private:
    ChainRender() = default;

    struct Stage
    {
        std::unique_ptr<juce::AudioPluginInstance> plugin;
        juce::String name;
        bool cleaner = false;
    };

    std::vector<Stage> stages;     // solo i plug-in attivi
    bool bypassed = false;
    bool eqOn = false;
    float eqGainDb[Equalizer::numBands] {}, eqFreqHz[Equalizer::numBands] {};
    bool compOn = false;
    float compThreshold = -20.0f, compRatio = 2.0f, compMakeup = 0.0f;
    float outputGain = 1.0f;
    int standard = 0;
    bool autoLevel = true;
    juce::String summary;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChainRender)
};
