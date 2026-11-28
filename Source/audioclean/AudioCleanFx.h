#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

//==============================================================================
// Funzioni C del motore di AudioClean Pro (Rust, audioclean/src/lib.rs, compilato come libreria statica).
extern "C"
{
    struct AcSetup;
    struct AcChan;

    // Stesso ordine e stessi tipi di `AcParams` in lib.rs.
    struct AcParams
    {
        int32_t algorithm;
        float inputGainDb, outputGainDb, broadbandMix;
        float bandMix[4];
        float cutoff[3];
        int32_t bandBypass[4];
        int32_t bandState[4]; // 0 normale, 1 solo, 2 muto
        int32_t activeBands;
        int32_t splitLinear;
        float expertEq, expertNoise, expertReverb, hfTransparency;
    };

    void ac_default_params (AcParams*);
    AcSetup* ac_setup_new (const AcParams*, float sampleRate);
    void ac_setup_free (AcSetup*);
    float ac_setup_sample_rate (const AcSetup*);
    AcChan* ac_chan_new (float sampleRate);
    void ac_chan_free (AcChan*);
    void ac_chan_process (AcChan*, const AcSetup*, float* data, size_t n);
    size_t ac_bins();
    void ac_chan_spectrum (const AcChan*, float* power, float* mask);
    size_t ac_latency (float sampleRate);
    void ac_band_weights (const AcParams*, float hz, float weights[4]);
    size_t ac_algorithm_count();
    void ac_algorithm_name (size_t index, char* buffer, size_t length);
    void ac_algorithm_info (size_t index, char* buffer, size_t length);
}
static_assert (sizeof (AcParams) == 100, "AcParams deve coincidere con la struttura di lib.rs");

//==============================================================================
/** AudioClean Pro dentro Voice Cleaner: riduzione di rumore e riverbero sul canale mono della voce.

    Le impostazioni si cambiano dal thread dell'interfaccia (setParams): si prepara lì un nuovo "setup" e il thread
    audio lo prende all'inizio del blocco successivo, senza allocare. Il vecchio setup torna all'interfaccia, che lo
    libera (collect). Il ritardo del motore è fisso (ac_latency): ~83 ms a 48 kHz. */
class AudioCleanFx
{
public:
    std::atomic<bool> enabled { false };

    AudioCleanFx() { ac_default_params (&params); }
    ~AudioCleanFx() { release(); }

    static AcParams defaults()
    {
        AcParams p;
        ac_default_params (&p);
        return p;
    }

    static int numAlgorithms() { return (int) ac_algorithm_count(); }
    static juce::String algorithmName (int i)
    {
        char buf[128] = {};
        ac_algorithm_name ((size_t) i, buf, sizeof (buf));
        return juce::String::fromUTF8 (buf);
    }
    static juce::String algorithmInfo (int i)
    {
        char buf[256] = {};
        ac_algorithm_info ((size_t) i, buf, sizeof (buf));
        return juce::String::fromUTF8 (buf);
    }

    /** Prima che il dispositivo parta (audio fermo): stato nuovo per la frequenza di lavoro. */
    void prepare (double newSampleRate)
    {
        release();
        sampleRate = newSampleRate;
        const juce::SpinLock::ScopedLockType sl (lock);
        chan = ac_chan_new ((float) newSampleRate);
        current = ac_setup_new (&params, (float) newSampleRate);
        power.assign (ac_bins(), 0.0f);
        mask.assign (ac_bins(), 1.0f);
    }

    /** Thread dell'interfaccia. */
    void setParams (const AcParams& p)
    {
        params = p;
        AcSetup* fresh = ac_setup_new (&params, (float) sampleRate.load());
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            std::swap (pending, fresh); // `fresh` ora è il setup in attesa precedente, mai usato
        }
        ac_setup_free (fresh);
        collect();
    }

    const AcParams& getParams() const { return params; }

    /** Thread dell'interfaccia: libera il setup che il thread audio ha smesso di usare. */
    void collect()
    {
        AcSetup* old = nullptr;
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            std::swap (old, retired);
        }
        ac_setup_free (old);
    }

    /** Thread audio: elabora sul posto. */
    void process (float* data, int n)
    {
        if (! enabled.load() || n <= 0)
            return;

        const juce::SpinLock::ScopedTryLockType sl (lock);
        if (! sl.isLocked() || chan == nullptr || current == nullptr)
            return; // succede solo mentre l'interfaccia scambia il setup: un blocco senza pulizia

        if (pending != nullptr && retired == nullptr
            && std::abs (ac_setup_sample_rate (pending) - (float) sampleRate.load()) < 0.5f)
        {
            retired = current;
            current = pending;
            pending = nullptr;
        }
        ac_chan_process (chan, current, data, (size_t) n);

        if (++blocks % 4 == 0) // lo spettro per il disegno, non a ogni blocco
        {
            const juce::SpinLock::ScopedTryLockType ss (spectrumLock);
            if (ss.isLocked())
                ac_chan_spectrum (chan, power.data(), mask.data());
        }
    }

    /** Thread dell'interfaccia: copia dello spettro (potenza d'ingresso e guadagno applicato per banda di frequenza). */
    void readSpectrum (std::vector<float>& powerOut, std::vector<float>& maskOut)
    {
        const juce::SpinLock::ScopedLockType ss (spectrumLock);
        powerOut = power;
        maskOut = mask;
    }

    double getSampleRate() const { return sampleRate.load(); }
    int latencySamples() const { return enabled.load() ? (int) ac_latency ((float) sampleRate.load()) : 0; }

    /** Elaborazione di un file intero (Match Mic), con il ritardo già tolto: l'uscita è allineata all'ingresso. */
    static std::vector<float> renderOffline (const AcParams& p, const std::vector<float>& mono, double sr,
                                             const std::function<bool()>& cancelled)
    {
        const size_t latency = ac_latency ((float) sr);
        std::vector<float> buf (mono);
        buf.resize (mono.size() + latency, 0.0f);

        AcSetup* setup = ac_setup_new (&p, (float) sr);
        AcChan* ch = ac_chan_new ((float) sr);
        bool stopped = false;
        for (size_t start = 0; start < buf.size(); start += 4096)
        {
            if (cancelled && cancelled())
            {
                stopped = true;
                break;
            }
            ac_chan_process (ch, setup, buf.data() + start, std::min<size_t> (4096, buf.size() - start));
        }
        ac_chan_free (ch);
        ac_setup_free (setup);
        if (stopped)
            return {};
        return { buf.begin() + (std::ptrdiff_t) latency, buf.end() };
    }

private:
    void release()
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        ac_chan_free (chan);
        ac_setup_free (current);
        ac_setup_free (pending);
        ac_setup_free (retired);
        chan = nullptr;
        current = pending = retired = nullptr;
    }

    AcParams params;
    std::atomic<double> sampleRate { 48000.0 };
    juce::SpinLock lock, spectrumLock;
    AcChan* chan = nullptr;
    AcSetup* current = nullptr;
    AcSetup* pending = nullptr;
    AcSetup* retired = nullptr;
    std::vector<float> power, mask;
    unsigned blocks = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioCleanFx)
};
