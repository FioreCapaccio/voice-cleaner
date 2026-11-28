#pragma once

#include <JuceHeader.h>
#include "Loudness.h"
#include "WaveformPeaks.h"
#include "Equalizer.h"
#include "Compressor.h"
#include <array>

//==============================================================================
/** Scrive il segnale pulito su un file WAV a 24 bit, fuori dal thread audio. */
class Recorder
{
public:
    Recorder() : writerThread ("Voice Cleaner writer") { writerThread.startThread(); }
    ~Recorder() { stop(); }

    bool start (const juce::File& file, double sampleRate)
    {
        stop();
        if (sampleRate <= 0.0)
            return false;

        file.getParentDirectory().createDirectory();
        file.deleteFile();

        auto stream = file.createOutputStream();
        if (stream == nullptr)
            return false;

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (stream.get(), sampleRate, 2, 24, {}, 0));
        if (writer == nullptr)
            return false;

        stream.release(); // il writer ne è ora proprietario

        threaded.reset (new juce::AudioFormatWriter::ThreadedWriter (writer.release(), writerThread, 65536));
        {
            const juce::ScopedLock sl (lock);
            active = threaded.get();
        }
        return true;
    }

    void stop()
    {
        {
            const juce::ScopedLock sl (lock);
            active = nullptr;
        }
        threaded.reset();
    }

    bool isRecording() const { return threaded != nullptr; }

    void write (const float* const* channels, int numSamples)
    {
        const juce::ScopedLock sl (lock);
        if (active != nullptr)
            active->write (channels, numSamples);
    }

private:
    juce::TimeSliceThread writerThread;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> threaded;
    juce::CriticalSection lock;
    juce::AudioFormatWriter::ThreadedWriter* active = nullptr;
};

//==============================================================================
/** Uscita secondaria (cuffie): riceve l'audio pulito tramite una FIFO lock-free. */
class MonitorOutput : public juce::AudioIODeviceCallback
{
public:
    std::atomic<float> gain { 1.0f };

    void push (const float* l, const float* r, int numSamples)
    {
        int s1, n1, s2, n2;
        fifo.prepareToWrite (numSamples, s1, n1, s2, n2);
        if (n1 + n2 < numSamples)
        {
            fifo.finishedWrite (0);
            return; // troppo pieno: scarta
        }
        ring.copyFrom (0, s1, l, n1);
        ring.copyFrom (1, s1, r, n1);
        if (n2 > 0)
        {
            ring.copyFrom (0, s2, l + n1, n2);
            ring.copyFrom (1, s2, r + n1, n2);
        }
        fifo.finishedWrite (n1 + n2);
    }

    void audioDeviceAboutToStart (juce::AudioIODevice*) override { primed = false; fifo.reset(); }
    void audioDeviceStopped() override {}

    void audioDeviceIOCallbackWithContext (const float* const*, int,
                                           float* const* out, int numOut, int n,
                                           const juce::AudioIODeviceCallbackContext&) override
    {
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr)
                juce::FloatVectorOperations::clear (out[c], n);

        int ready = fifo.getNumReady();
        if (! primed)
        {
            if (ready < n * 3)
                return;
            primed = true;
        }
        if (ready < n)
        {
            primed = false;
            return;
        }
        if (ready > n * 8) // deriva di clock: riallinea
        {
            fifo.finishedRead (ready - n * 3);
            ready = n * 3;
        }

        int s1, n1, s2, n2;
        fifo.prepareToRead (n, s1, n1, s2, n2);
        const float g = gain.load();

        for (int c = 0; c < numOut && c < 2; ++c)
        {
            if (out[c] == nullptr)
                continue;
            juce::FloatVectorOperations::copyWithMultiply (out[c], ring.getReadPointer (c, s1), g, n1);
            if (n2 > 0)
                juce::FloatVectorOperations::copyWithMultiply (out[c] + n1, ring.getReadPointer (c, s2), g, n2);
        }
        fifo.finishedRead (n1 + n2);
    }

private:
    static constexpr int capacity = 16384;
    juce::AbstractFifo fifo { capacity };
    juce::AudioBuffer<float> ring { 2, capacity };
    bool primed = false;
};

//==============================================================================
class AudioEngine : public juce::AudioIODeviceCallback
{
public:
    struct Slot
    {
        std::unique_ptr<juce::AudioPluginInstance> plugin;
        juce::PluginDescription description;
        std::atomic<bool> enabled { true };
        bool cleaner = false; // Audio Cleaner: lavora subito dopo l'ingresso, prima di equalizzatore e compressore
    };

    /** Il motore di Audio Cleaner (dxRevive Pro di Accentize, installato a parte). */
    static bool isCleaner (const juce::PluginDescription& d)
    {
        return d.name.containsIgnoreCase ("dxRevive Pro") || d.fileOrIdentifier.containsIgnoreCase ("dxRevivePro");
    }

    AudioEngine();
    ~AudioEngine() override;

    //== Dispositivi ===========================================================
    juce::StringArray getInputDevices() const;
    juce::StringArray getOutputDevices() const;
    juce::String getInputName() const;
    juce::String getOutputName() const;
    double getSampleRate() const { return sampleRate; }
    int getBlockSize() const { return blockSize; }
    int getNumInputChannels() const;

    /** Applica ingresso/uscita/frequenza/buffer. Stringa vuota = ok, altrimenti errore. */
    juce::String applyMainSetup (const juce::String& inputName, const juce::String& outputName,
                                 double newSampleRate, int newBufferSize);

    /** Nome vuoto = monitor spento. Stringa vuota = ok, altrimenti errore. */
    juce::String setMonitorDevice (const juce::String& name);
    juce::String getMonitorName() const { return monitorName; }

    /** Interruzioni (xrun) segnalate dal dispositivo di uscita; -1 se il driver non le riporta. */
    int getXRunCount() const { return deviceManager.getXRunCount(); }

    /** Nome dell'uscita audio predefinita del sistema (vuoto se non disponibile). */
    static juce::String getSystemDefaultOutputName();

    //== Catena plug-in ========================================================
    int getNumSlots() const { return (int) slots.size(); }
    Slot* getSlot (int i) const { return juce::isPositiveAndBelow (i, getNumSlots()) ? slots[(size_t) i].get() : nullptr; }

    void addPlugin (const juce::PluginDescription& desc, std::function<void (const juce::String&)> done);
    void removeSlot (int index);
    void moveSlot (int index, int delta);
    void clearChain();

    juce::AudioPluginFormatManager formatManager;
    std::function<void()> onChainChanged;

    //== Controlli =============================================================
    std::atomic<float> inputGain { 1.0f }, outputGain { 1.0f };
    std::atomic<bool> bypass { false };
    std::atomic<int> inputChannel { 0 }; // -1 = somma di tutti i canali
    void setMonitorGain (float g) { monitor.gain = g; }
    float getMonitorGain() const { return monitor.gain.load(); }
    double getMonitorSampleRate() const
    {
        auto* d = monitorManager.getCurrentAudioDevice();
        return d != nullptr ? d->getCurrentSampleRate() : 0.0;
    }

    std::atomic<float> inPeak { 0.0f }, outPeak { 0.0f };

    //== Equalizzatore a cinque bande (dopo Audio Cleaner) =====================
    /** Bande 0..4: vedi Equalizer::info (bassi, corpo, presenza, sibilanti, aria). */
    void setEqEnabled (bool on) { eq.enabled = on; }
    bool isEqEnabled() const { return eq.enabled.load(); }
    void setEqGainDb (int band, float db) { eq.setGainDb (band, db); }
    float getEqGainDb (int band) const { return eq.getGainDb (band); }
    void setEqFreqHz (int band, float hz) { eq.setFreqHz (band, hz); }
    float getEqFreqHz (int band) const { return eq.getFreqHz (band); }
    /** Rimette le frequenze di partenza (preset). */
    void resetEqFreqs() { for (int b = 0; b < Equalizer::numBands; ++b) eq.setFreqHz (b, (float) Equalizer::info (b).defaultHz); }
    const Equalizer& getEq() const { return eq; }

    /** Gli ultimi n campioni (n <= 8192) che entrano nell'equalizzatore, dopo Audio Cleaner: per il grafico. */
    void readEqInput (float* dest, int n) const
    {
        const int end = eqTapPos.load();
        for (int i = 0; i < n; ++i)
            dest[i] = eqTap[(size_t) ((end - n + i) & (eqTapSize - 1))];
    }

    //== Compressore (dopo l'equalizzatore) ====================================
    void setCompEnabled (bool on) { comp.enabled = on; }
    bool isCompEnabled() const { return comp.enabled.load(); }
    void setCompThresholdDb (float db) { comp.thresholdDb = db; }
    float getCompThresholdDb() const { return comp.thresholdDb.load(); }
    void setCompRatio (float r) { comp.ratio = r; }
    float getCompRatio() const { return comp.ratio.load(); }
    void setCompMakeupDb (float db) { comp.makeupDb = db; }
    float getCompMakeupDb() const { return comp.makeupDb.load(); }
    float getCompReductionDb() const { return comp.getReductionDb(); }

    //== Loudness ==============================================================
    std::atomic<int> standardIndex { 0 };   // indice in Loudness::standards(), 0 = nessuno
    std::atomic<bool> autoLevel { true };
    void resetLoudness() { outMeter.requestReset(); }
    const Loudness::Meter& getLoudnessMeter() const { return outMeter; }
    float getAutoGainDb() const { return autoLeveler.gainDb.load(); }

    bool startRecording (const juce::File& f)
    {
        peaks.start (sampleRate);
        if (recorder.start (f, sampleRate))
            return true;
        peaks.stop();
        return false;
    }
    void stopRecording() { recorder.stop(); peaks.stop(); }
    /** Picchi della registrazione in corso (o dell'ultima), per la forma d'onda. */
    const PeakSource& getRecordingPeaks() const { return peaks; }
    bool isRecording() const { return recorder.isRecording(); }

    /** Latenza totale stimata (dispositivi + plug-in attivi), in millisecondi. */
    double getLatencyMs() const;

    //== Sessione ==============================================================
    std::unique_ptr<juce::XmlElement> createStateXml() const;
    void restoreState (const juce::XmlElement& xml, std::function<void()> done);

    //== AudioIODeviceCallback ================================================
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                           const juce::AudioIODeviceCallbackContext&) override;

private:
    void processChain (int numSamples, bool cleaners);
    void insertInstance (std::unique_ptr<juce::AudioPluginInstance>, const juce::PluginDescription&, bool enabled,
                         const juce::String& stateBase64);
    using XmlList = std::vector<std::unique_ptr<juce::XmlElement>>;
    void loadSlotsSequentially (std::shared_ptr<XmlList> items, size_t index, std::function<void()> done);

    juce::AudioDeviceManager deviceManager, monitorManager;
    MonitorOutput monitor;
    Recorder recorder;
    PeakCapture peaks;
    Equalizer eq;
    Compressor comp;
    static constexpr int eqTapSize = 8192;
    std::array<float, eqTapSize> eqTap {};
    std::atomic<int> eqTapPos { 0 };

    juce::SpinLock chainLock;
    std::vector<std::unique_ptr<Slot>> slots;
    juce::AudioBuffer<float> work { 8, 8192 };
    juce::MidiBuffer midi;

    Loudness::Meter outMeter, preMeter;
    Loudness::AutoLeveler autoLeveler;
    Loudness::Limiter limiter;
    float lastAgcGain = 1.0f;
    bool limiterWasActive = false;

    std::atomic<double> sampleRate { 48000.0 };
    std::atomic<int> blockSize { 256 };
    std::atomic<bool> monitorActive { false };
    juce::String monitorName;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngine)
};
