#pragma once

#include <JuceHeader.h>

//==============================================================================
/** Ascolto di una registrazione con Play, Pausa, Stop, salto e ripetizione.

    Usa un dispositivo di uscita tutto suo (aperto solo mentre si ascolta), indipendente dall'uscita
    verso BlackHole: l'ascolto non deve mai finire nella chiamata o nella registrazione. Il chiamante
    sceglie il dispositivo (le cuffie del Monitor, oppure l'uscita di sistema se non e' BlackHole). */
class RecordingPlayer
{
public:
    RecordingPlayer() : readAhead ("Voice Cleaner lettura")
    {
        formats.registerBasicFormats();
        readAhead.startThread();
        player.setSource (&transport);
        manager.addAudioCallback (&player);
    }

    ~RecordingPlayer()
    {
        closeDevice();
        manager.removeAudioCallback (&player);
        player.setSource (nullptr);
        transport.setSource (nullptr);
        readAhead.stopThread (2000);
    }

    /** Apre il file (senza avviarlo). Stringa vuota = ok. */
    juce::String load (const juce::File& file)
    {
        unload();

        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
            return "Formato non supportato o file vuoto.";

        const double rate = reader->sampleRate;
        readerSource = std::make_unique<juce::AudioFormatReaderSource> (reader.release(), true);
        readerSource->setLooping (looping);
        transport.setSource (readerSource.get(), 32768, &readAhead, rate, 2);
        transport.setPosition (0.0);
        return {};
    }

    void unload()
    {
        stop();
        transport.setSource (nullptr);
        readerSource.reset();
    }

    bool hasFile() const { return readerSource != nullptr; }
    double getLength() const { return hasFile() ? transport.getLengthInSeconds() : 0.0; }
    double getPosition() const { return hasFile() ? transport.getCurrentPosition() : 0.0; }
    bool isPlaying() const { return transport.isPlaying(); }

    /** True quando l'ascolto e' arrivato in fondo e si e' fermato da solo. */
    bool hasFinished() const { return hasFile() && ! looping && ! transport.isPlaying() && transport.hasStreamFinished(); }

    /** Avvia o riprende dall'ultima posizione sul dispositivo indicato. Stringa vuota = ok. */
    juce::String play (const juce::String& outputDevice)
    {
        if (! hasFile())
            return "Nessuna registrazione da ascoltare.";

        if (outputDevice.isEmpty())
            return "Nessun dispositivo di uscita per l'ascolto.";

        if (manager.getCurrentAudioDevice() == nullptr || openedDevice != outputDevice)
        {
            const auto error = openDevice (outputDevice);
            if (error.isNotEmpty())
                return error;
        }

        if (transport.getCurrentPosition() >= transport.getLengthInSeconds() - 0.02)
            transport.setPosition (0.0);

        transport.start();
        return {};
    }

    /** Ferma l'ascolto tenendo la posizione. */
    void pause() { transport.stop(); }

    /** Ferma l'ascolto e torna all'inizio. */
    void stop()
    {
        transport.stop();
        if (hasFile())
            transport.setPosition (0.0);
        closeDevice();
    }

    void seek (double seconds)
    {
        if (hasFile())
            transport.setPosition (juce::jlimit (0.0, juce::jmax (0.0, getLength() - 0.01), seconds));
    }

    void setGain (float gain) { transport.setGain (gain); }

    void setLooping (bool shouldLoop)
    {
        looping = shouldLoop;
        if (readerSource != nullptr)
            readerSource->setLooping (shouldLoop);
    }

    /** Per i test senza scheda audio: la sorgente che alimenta il dispositivo. */
    juce::AudioSource& getSource() { return transport; }

private:
    juce::String openDevice (const juce::String& name)
    {
        closeDevice();

        juce::AudioDeviceManager::AudioDeviceSetup setup;
        setup.outputDeviceName = name;
        setup.inputDeviceName = {};
        setup.sampleRate = 0.0;
        setup.bufferSize = 0;
        setup.useDefaultInputChannels = false;
        setup.useDefaultOutputChannels = true;

        if (manager.getCurrentDeviceTypeObject() == nullptr)
            manager.initialise (0, 2, nullptr, true);

        const auto error = manager.setAudioDeviceSetup (setup, true);
        if (error.isNotEmpty())
            return error;

        openedDevice = name;
        return {};
    }

    void closeDevice()
    {
        manager.closeAudioDevice();
        openedDevice = {};
    }

    juce::AudioFormatManager formats;
    juce::TimeSliceThread readAhead;
    juce::AudioDeviceManager manager;
    juce::AudioSourcePlayer player;
    juce::AudioTransportSource transport;
    std::unique_ptr<juce::AudioFormatReaderSource> readerSource;
    juce::String openedDevice;
    bool looping = false;
};
