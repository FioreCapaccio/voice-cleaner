#pragma once

#include <JuceHeader.h>
#include <functional>
#include <vector>

/** Match Mic: porta registrazioni di microfoni diversi al suono di una registrazione pulita (la sorgente).
    Per ogni file: pulizia dal rumore (RNNoise), timbro verso quello della sorgente (filtro a fase lineare ricavato
    dallo spettro medio del parlato), stesso loudness della sorgente (BS.1770, con limiter a -1 dBFS).
    Tutto in C++ con JUCE: nessun Python, funziona uguale su macOS e Windows. */
namespace MatchMic
{
    constexpr double sampleRate = 48000.0; // frequenza di lavoro (e dei file prodotti)
    constexpr int fftSize = 4096;          // finestra dell'analisi spettrale e lunghezza del filtro
    constexpr int numBins = fftSize / 2 + 1;

    struct Item
    {
        juce::File input, output;
        juce::String error; // vuoto = elaborato
    };

    struct Report
    {
        juce::String fatal; // sorgente illeggibile o cartella di uscita non creabile: nessun file elaborato
        bool cancelled = false;
        std::vector<Item> items;
    };

    using Progress = std::function<void (const juce::String&)>;
    using Cancelled = std::function<bool()>;

    /** Passo opzionale dopo il matching (es. la catena di Voice Cleaner): riceve il mono già a livello della sorgente e
        restituisce l'audio da scrivere (anche stereo). Un buffer vuoto = annullato. */
    using PostProcess = std::function<juce::AudioBuffer<float> (const std::vector<float>& mono)>;

    /** Elabora `targets` verso `reference`; scrive i WAV a 24 bit in `outputFolder`. La sorgente non viene toccata. */
    Report run (const juce::File& reference, const std::vector<juce::File>& targets, const juce::File& outputFolder,
                float maxCorrectionDb, const Progress& progress, const Cancelled& cancelled, const PostProcess& post = {});

    // Passi esposti per i test.
    std::vector<float> readMono (const juce::File&, juce::String& error);               // mono a 48 kHz
    std::vector<double> averageSpectrum (const std::vector<float>& mono);               // potenza media del parlato, numBins valori
    std::vector<float> matchCurve (const std::vector<double>& own, const std::vector<double>& target, float maxDb); // guadagno lineare per bin
    std::vector<float> applyCurve (const std::vector<float>& mono, const std::vector<float>& gain);
    double integratedLufs (const std::vector<float>& mono);
}
