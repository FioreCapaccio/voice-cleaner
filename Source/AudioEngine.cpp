#include "AudioEngine.h"

#include "SystemAudio.h"
#include "VirtualCable.h"

using namespace juce;

String AudioEngine::getSystemDefaultOutputName()
{
    return String::fromUTF8 (systemDefaultOutputDeviceName().c_str());
}

//==============================================================================
AudioEngine::AudioEngine()
{
    formatManager.addDefaultFormats();

    monitorManager.addAudioCallback (&monitor);

    deviceManager.initialise (1, 2, nullptr, true);
    deviceManager.addAudioCallback (this);

    // Preferisci BlackHole come uscita e non usarlo mai come ingresso (loop).
    auto outputs = getOutputDevices();
    auto inputs = getInputDevices();
    String out = getOutputName(), in = getInputName();

    for (auto& n : outputs)
        if (isVirtualCable (n))
            out = n;

    if (isVirtualCable (in))
        for (auto& n : inputs)
            if (! isVirtualCable (n))
            {
                in = n;
                break;
            }

    applyMainSetup (in, out, 48000.0, 256);
}

AudioEngine::~AudioEngine()
{
    recorder.stop();
    monitorManager.removeAudioCallback (&monitor);
    monitorManager.closeAudioDevice();
    deviceManager.removeAudioCallback (this);
    deviceManager.closeAudioDevice();

    const SpinLock::ScopedLockType sl (chainLock);
    slots.clear();
}

//== Dispositivi ===============================================================
StringArray AudioEngine::getInputDevices() const
{
    if (auto* type = deviceManager.getCurrentDeviceTypeObject())
    {
        type->scanForDevices();
        return type->getDeviceNames (true);
    }
    return {};
}

StringArray AudioEngine::getOutputDevices() const
{
    if (auto* type = deviceManager.getCurrentDeviceTypeObject())
    {
        type->scanForDevices();
        return type->getDeviceNames (false);
    }
    return {};
}

String AudioEngine::getInputName() const    { return deviceManager.getAudioDeviceSetup().inputDeviceName; }
String AudioEngine::getOutputName() const   { return deviceManager.getAudioDeviceSetup().outputDeviceName; }

int AudioEngine::getNumInputChannels() const
{
    if (auto* d = deviceManager.getCurrentAudioDevice())
        return d->getActiveInputChannels().countNumberOfSetBits();
    return 0;
}

String AudioEngine::applyMainSetup (const String& inputName, const String& outputName,
                                    double newSampleRate, int newBufferSize)
{
    auto setup = deviceManager.getAudioDeviceSetup();
    setup.inputDeviceName = inputName;
    setup.outputDeviceName = outputName;
    if (newSampleRate > 0.0) setup.sampleRate = newSampleRate;
    if (newBufferSize > 0)   setup.bufferSize = newBufferSize;
    setup.useDefaultInputChannels = true;
    setup.useDefaultOutputChannels = true;

    auto error = deviceManager.setAudioDeviceSetup (setup, true);

    if (error.isEmpty())
        if (auto* dev = deviceManager.getCurrentAudioDevice())
        {
            const int available = dev->getInputChannelNames().size();
            if (available > dev->getActiveInputChannels().countNumberOfSetBits())
            {
                setup = deviceManager.getAudioDeviceSetup();
                setup.useDefaultInputChannels = false;
                setup.inputChannels.clear();
                setup.inputChannels.setRange (0, jmin (available, 8), true);
                deviceManager.setAudioDeviceSetup (setup, true);
            }
        }

    if (monitorName.isNotEmpty())
    {
        const auto monitorError = setMonitorDevice (monitorName);
        if (error.isEmpty())
            return monitorError;
    }

    return error;
}

String AudioEngine::setMonitorDevice (const String& name)
{
    monitorActive = false;

    // Il monitor sullo stesso dispositivo dell'uscita manda la voce due volte (con ritardi diversi)
    // alle altre app: la somma delle due copie suona metallica (comb filter).
    if (name.isNotEmpty() && name == getOutputName())
    {
        monitorName = {};
        monitorManager.closeAudioDevice();
        return String::fromUTF8 ("Monitor disattivato: usava lo stesso dispositivo dell'uscita, la voce arriverebbe due volte "
                                 "alla DAW e suonerebbe metallica. Scegli le cuffie.");
    }

    monitorName = name;

    if (name.isEmpty())
    {
        monitorManager.closeAudioDevice();
        return {};
    }

    AudioDeviceManager::AudioDeviceSetup setup;
    setup.outputDeviceName = name;
    setup.inputDeviceName = {};
    setup.sampleRate = sampleRate;
    setup.bufferSize = 256;
    setup.useDefaultInputChannels = false;
    setup.useDefaultOutputChannels = true;

    if (monitorManager.getCurrentDeviceTypeObject() == nullptr)
        monitorManager.initialise (0, 2, nullptr, true);

    auto error = monitorManager.setAudioDeviceSetup (setup, true);
    monitorActive = error.isEmpty();
    return error;
}

//== Catena ====================================================================
void AudioEngine::addPlugin (const PluginDescription& desc, std::function<void (const String&)> done)
{
    formatManager.createPluginInstanceAsync (desc, sampleRate.load(), blockSize.load(),
        [this, desc, done] (std::unique_ptr<AudioPluginInstance> instance, const String& error)
        {
            if (instance == nullptr)
            {
                if (done) done (error.isNotEmpty() ? error : String ("Impossibile caricare il plug-in"));
                return;
            }
            insertInstance (std::move (instance), desc, true, {});
            if (done) done ({});
        });
}

void AudioEngine::insertInstance (std::unique_ptr<AudioPluginInstance> instance, const PluginDescription& desc,
                                  bool enabled, const String& stateBase64)
{
    // Preferisci un layout stereo sul bus principale.
    if (instance->getBusCount (true) > 0 && instance->getBusCount (false) > 0)
    {
        auto layout = instance->getBusesLayout();
        layout.getChannelSet (true, 0) = AudioChannelSet::stereo();
        layout.getChannelSet (false, 0) = AudioChannelSet::stereo();
        instance->setBusesLayout (layout);
    }

    instance->setRateAndBufferSizeDetails (sampleRate.load(), blockSize.load());
    instance->prepareToPlay (sampleRate.load(), blockSize.load());

    if (stateBase64.isNotEmpty())
    {
        MemoryBlock mb;
        if (mb.fromBase64Encoding (stateBase64))
            instance->setStateInformation (mb.getData(), (int) mb.getSize());
    }

    auto slot = std::make_unique<Slot>();
    slot->plugin = std::move (instance);
    slot->description = desc;
    slot->enabled = enabled;

    {
        const SpinLock::ScopedLockType sl (chainLock);
        slots.push_back (std::move (slot));
    }

    if (onChainChanged)
        onChainChanged();
}

void AudioEngine::removeSlot (int index)
{
    std::unique_ptr<Slot> removed;
    {
        const SpinLock::ScopedLockType sl (chainLock);
        if (! isPositiveAndBelow (index, (int) slots.size()))
            return;
        removed = std::move (slots[(size_t) index]);
        slots.erase (slots.begin() + index);
    }
    removed.reset(); // distrugge il plug-in fuori dal lock
    if (onChainChanged)
        onChainChanged();
}

void AudioEngine::moveSlot (int index, int delta)
{
    const int target = index + delta;
    {
        const SpinLock::ScopedLockType sl (chainLock);
        if (! isPositiveAndBelow (index, (int) slots.size()) || ! isPositiveAndBelow (target, (int) slots.size()))
            return;
        std::swap (slots[(size_t) index], slots[(size_t) target]);
    }
    if (onChainChanged)
        onChainChanged();
}

void AudioEngine::clearChain()
{
    std::vector<std::unique_ptr<Slot>> old;
    {
        const SpinLock::ScopedLockType sl (chainLock);
        old.swap (slots);
    }
    old.clear();
}

//== Callback audio ============================================================
void AudioEngine::audioDeviceAboutToStart (AudioIODevice* device)
{
    sampleRate = device->getCurrentSampleRate();
    blockSize = device->getCurrentBufferSizeSamples();
    midi.ensureSize (2048);

    outMeter.prepare (sampleRate.load());
    preMeter.prepare (sampleRate.load());
    limiter.prepare (sampleRate.load());
    eq.prepare (sampleRate.load());
    comp.prepare (sampleRate.load());
    audioClean.prepare (sampleRate.load());
    autoLeveler.reset();
    lastAgcGain = 1.0f;
    limiterWasActive = false;

    const SpinLock::ScopedLockType sl (chainLock);
    for (auto& s : slots)
    {
        s->plugin->releaseResources();
        s->plugin->setRateAndBufferSizeDetails (sampleRate.load(), blockSize.load());
        s->plugin->prepareToPlay (sampleRate.load(), blockSize.load());
    }
}

void AudioEngine::audioDeviceStopped()
{
    const SpinLock::ScopedLockType sl (chainLock);
    for (auto& s : slots)
        s->plugin->releaseResources();
}

void AudioEngine::audioDeviceIOCallbackWithContext (const float* const* in, int numIn,
                                                    float* const* out, int numOut, int n,
                                                    const AudioIODeviceCallbackContext&)
{
    ScopedNoDenormals noDenormals;

    auto clearOutputs = [&]
    {
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr)
                FloatVectorOperations::clear (out[c], n);
    };

    if (n <= 0 || n > work.getNumSamples())
    {
        clearOutputs();
        return;
    }

    float* L = work.getWritePointer (0);
    float* R = work.getWritePointer (1);

    // Ingresso mono (un canale scelto, oppure la somma) -> L, poi copiato su R.
    const int ch = inputChannel.load();
    FloatVectorOperations::clear (L, n);
    if (ch < 0)
    {
        int count = 0;
        for (int c = 0; c < numIn; ++c)
            if (in[c] != nullptr) { FloatVectorOperations::add (L, in[c], n); ++count; }
        if (count > 1)
            FloatVectorOperations::multiply (L, 1.0f / (float) count, n);
    }
    else if (ch < numIn && in[ch] != nullptr)
    {
        FloatVectorOperations::copy (L, in[ch], n);
    }

    FloatVectorOperations::multiply (L, inputGain.load(), n);

    const float inLevel = work.getMagnitude (0, 0, n);
    if (inLevel > inPeak.load())
        inPeak.store (inLevel);

    // AudioClean Pro (rumore e riverbero) per primo, sul segnale mono del microfono, prima di plug-in ed effetti
    if (! bypass.load())
        audioClean.process (L, n);

    FloatVectorOperations::copy (R, L, n);

    if (! bypass.load())
    {
        const SpinLock::ScopedTryLockType sl (chainLock);
        if (sl.isLocked())
            processChain (n);
    }

    if (! bypass.load())
    {
        eq.process (L, R, n); // ultimo ritocco di timbro, dopo i plug-in e prima del livello d'uscita
        comp.process (L, R, n);
    }

    const float og = outputGain.load();
    FloatVectorOperations::multiply (L, og, n);
    FloatVectorOperations::multiply (R, og, n);

    // Standard di loudness: auto-level lento + limiter, poi misura finale.
    const auto& standardsList = Loudness::standards();
    const int stdIdx = standardIndex.load();
    if (stdIdx > 0 && stdIdx < (int) standardsList.size())
    {
        const auto& st = standardsList[(size_t) stdIdx];
        const double dt = (double) n / jmax (1.0, sampleRate.load());

        preMeter.process (L, R, n);
        const double gDb = autoLeveler.update ((double) preMeter.momentary.load(), st.target, autoLevel.load(), dt);
        const float endGain = Decibels::decibelsToGain ((float) gDb);
        const float step = (endGain - lastAgcGain) / (float) n;
        float g = lastAgcGain;
        for (int i = 0; i < n; ++i)
        {
            g += step;
            L[i] *= g;
            R[i] *= g;
        }
        lastAgcGain = endGain;

        if (! limiterWasActive)
            limiter.reset();
        limiterWasActive = true;
        limiter.process (L, R, n, Decibels::decibelsToGain ((float) st.ceiling - 0.5f));
    }
    else if (limiterWasActive)
    {
        limiterWasActive = false;
        autoLeveler.reset();
        preMeter.resetAll();
        lastAgcGain = 1.0f;
    }

    outMeter.process (L, R, n);

    const float outLevel = jmax (work.getMagnitude (0, 0, n), work.getMagnitude (1, 0, n));
    if (outLevel > outPeak.load())
        outPeak.store (outLevel);

    const float* stereo[2] = { L, R };
    recorder.write (stereo, n);
    peaks.push (L, R, n);

    if (monitorActive.load())
        monitor.push (L, R, n);

    for (int c = 0; c < numOut; ++c)
    {
        if (out[c] == nullptr)
            continue;
        if (c < 2)
            FloatVectorOperations::copy (out[c], stereo[c], n);
        else
            FloatVectorOperations::clear (out[c], n);
    }
}

void AudioEngine::processChain (int n)
{
    for (auto& s : slots)
    {
        if (! s->enabled.load())
            continue;

        auto* p = s->plugin.get();
        const int channels = jmin (jmax (p->getTotalNumInputChannels(), p->getTotalNumOutputChannels(), 1),
                                   work.getNumChannels());
        for (int c = 2; c < channels; ++c)
            work.clear (c, 0, n);

        AudioBuffer<float> view (work.getArrayOfWritePointers(), channels, n);
        midi.clear();
        p->processBlock (view, midi);

        if (p->getTotalNumOutputChannels() == 1)
            FloatVectorOperations::copy (work.getWritePointer (1), work.getReadPointer (0), n);
    }
}

double AudioEngine::getLatencyMs() const
{
    const double sr = sampleRate.load();
    if (sr <= 0.0)
        return 0.0;

    double samples = 0.0;
    if (auto* d = deviceManager.getCurrentAudioDevice())
        samples += d->getInputLatencyInSamples() + d->getOutputLatencyInSamples() + d->getCurrentBufferSizeSamples();

    if (! bypass.load())
    {
        samples += audioClean.latencySamples();
        for (auto& s : slots)
            if (s->enabled.load())
                samples += s->plugin->getLatencySamples();
    }

    if (standardIndex.load() > 0)
        samples += limiter.getLatencySamples();

    return samples / sr * 1000.0;
}

//== Sessione ==================================================================
std::unique_ptr<XmlElement> AudioEngine::createStateXml() const
{
    auto xml = std::make_unique<XmlElement> ("VoiceCleaner");
    xml->setAttribute ("input", getInputName());
    xml->setAttribute ("output", getOutputName());
    xml->setAttribute ("monitor", monitorName);
    xml->setAttribute ("sampleRate", sampleRate.load());
    xml->setAttribute ("bufferSize", blockSize.load());
    xml->setAttribute ("inGain", (double) inputGain.load());
    xml->setAttribute ("outGain", (double) outputGain.load());
    xml->setAttribute ("monGain", (double) monitor.gain.load());
    xml->setAttribute ("bypass", bypass.load());
    xml->setAttribute ("inputChannel", inputChannel.load());
    xml->setAttribute ("eq", eq.enabled.load());
    xml->setAttribute ("eqLow", (double) eq.getGainDb (0));
    xml->setAttribute ("eqMid", (double) eq.getGainDb (1));
    xml->setAttribute ("eqHigh", (double) eq.getGainDb (2));
    xml->setAttribute ("comp", comp.enabled.load());
    xml->setAttribute ("compThreshold", (double) comp.thresholdDb.load());
    xml->setAttribute ("compRatio", (double) comp.ratio.load());
    xml->setAttribute ("compMakeup", (double) comp.makeupDb.load());

    {
        const auto& p = audioClean.getParams();
        auto* ac = xml->createNewChildElement ("AudioClean");
        ac->setAttribute ("enabled", audioClean.enabled.load());
        ac->setAttribute ("algorithm", (int) p.algorithm);
        ac->setAttribute ("inputGain", (double) p.inputGainDb);
        ac->setAttribute ("outputGain", (double) p.outputGainDb);
        ac->setAttribute ("mix", (double) p.broadbandMix);
        ac->setAttribute ("eq", (double) p.expertEq);
        ac->setAttribute ("noise", (double) p.expertNoise);
        ac->setAttribute ("reverb", (double) p.expertReverb);
        ac->setAttribute ("hf", (double) p.hfTransparency);
        ac->setAttribute ("bands", (int) p.activeBands);
        ac->setAttribute ("linear", p.splitLinear != 0);
        for (int b = 0; b < 4; ++b)
        {
            ac->setAttribute ("bandMix" + String (b + 1), (double) p.bandMix[b]);
            ac->setAttribute ("bandBypass" + String (b + 1), p.bandBypass[b] != 0);
            ac->setAttribute ("bandState" + String (b + 1), (int) p.bandState[b]);
        }
        for (int c = 0; c < 3; ++c)
            ac->setAttribute ("cutoff" + String (c + 1), (double) p.cutoff[c]);
    }

    const auto& stds = Loudness::standards();
    const int si = standardIndex.load();
    xml->setAttribute ("standard", si > 0 && si < (int) stds.size() ? String (stds[(size_t) si].name) : String());
    xml->setAttribute ("autoLevel", autoLevel.load());

    for (auto& s : slots)
    {
        auto* e = xml->createNewChildElement ("Slot");
        e->setAttribute ("enabled", s->enabled.load());

        MemoryBlock mb;
        s->plugin->getStateInformation (mb);
        e->setAttribute ("state", mb.toBase64Encoding());

        if (auto desc = s->description.createXml())
            e->addChildElement (desc.release());
    }
    return xml;
}

void AudioEngine::restoreState (const XmlElement& xml, std::function<void()> done)
{
    clearChain();

    inputGain  = (float) xml.getDoubleAttribute ("inGain", 1.0);
    outputGain = (float) xml.getDoubleAttribute ("outGain", 1.0);
    setMonitorGain ((float) xml.getDoubleAttribute ("monGain", 1.0));
    bypass = xml.getBoolAttribute ("bypass", false);
    inputChannel = xml.getIntAttribute ("inputChannel", 0);
    autoLevel = xml.getBoolAttribute ("autoLevel", true);
    setEqGainDb (0, (float) xml.getDoubleAttribute ("eqLow", 0.0));
    setEqGainDb (1, (float) xml.getDoubleAttribute ("eqMid", 0.0));
    setEqGainDb (2, (float) xml.getDoubleAttribute ("eqHigh", 0.0));
    setEqEnabled (xml.getBoolAttribute ("eq", true));
    setCompEnabled (xml.getBoolAttribute ("comp", false));
    setCompThresholdDb ((float) xml.getDoubleAttribute ("compThreshold", -20.0));
    setCompRatio ((float) xml.getDoubleAttribute ("compRatio", 2.0));
    setCompMakeupDb ((float) xml.getDoubleAttribute ("compMakeup", 0.0));

    {
        auto p = AudioCleanFx::defaults();
        bool on = false;
        if (auto* ac = xml.getChildByName ("AudioClean"))
        {
            on = ac->getBoolAttribute ("enabled", false);
            p.algorithm = ac->getIntAttribute ("algorithm", p.algorithm);
            p.inputGainDb = (float) ac->getDoubleAttribute ("inputGain", p.inputGainDb);
            p.outputGainDb = (float) ac->getDoubleAttribute ("outputGain", p.outputGainDb);
            p.broadbandMix = (float) ac->getDoubleAttribute ("mix", p.broadbandMix);
            p.expertEq = (float) ac->getDoubleAttribute ("eq", p.expertEq);
            p.expertNoise = (float) ac->getDoubleAttribute ("noise", p.expertNoise);
            p.expertReverb = (float) ac->getDoubleAttribute ("reverb", p.expertReverb);
            p.hfTransparency = (float) ac->getDoubleAttribute ("hf", p.hfTransparency);
            p.activeBands = ac->getIntAttribute ("bands", p.activeBands);
            p.splitLinear = ac->getBoolAttribute ("linear", p.splitLinear != 0) ? 1 : 0;
            for (int b = 0; b < 4; ++b)
            {
                p.bandMix[b] = (float) ac->getDoubleAttribute ("bandMix" + String (b + 1), p.bandMix[b]);
                p.bandBypass[b] = ac->getBoolAttribute ("bandBypass" + String (b + 1), p.bandBypass[b] != 0) ? 1 : 0;
                p.bandState[b] = ac->getIntAttribute ("bandState" + String (b + 1), p.bandState[b]);
            }
            for (int c = 0; c < 3; ++c)
                p.cutoff[c] = (float) ac->getDoubleAttribute ("cutoff" + String (c + 1), p.cutoff[c]);
        }
        audioClean.setParams (p);
        audioClean.enabled = on;
    }

    {
        int found = 0;
        const auto name = xml.getStringAttribute ("standard");
        const auto& stds = Loudness::standards();
        for (size_t i = 1; i < stds.size(); ++i)
            if (name == String (stds[i].name))
                found = (int) i;
        standardIndex = found;
        resetLoudness();
    }

    const auto inputs = getInputDevices();
    const auto outputs = getOutputDevices();
    const auto in = xml.getStringAttribute ("input");
    const auto out = xml.getStringAttribute ("output");

    if (inputs.contains (in) && outputs.contains (out))
        applyMainSetup (in, out, xml.getDoubleAttribute ("sampleRate", 48000.0), xml.getIntAttribute ("bufferSize", 256));

    const auto mon = xml.getStringAttribute ("monitor");
    setMonitorDevice (outputs.contains (mon) ? mon : String());

    auto items = std::make_shared<XmlList>();
    for (auto* e : xml.getChildWithTagNameIterator ("Slot"))
        items->push_back (std::make_unique<XmlElement> (*e));

    loadSlotsSequentially (items, 0, std::move (done));
}

void AudioEngine::loadSlotsSequentially (std::shared_ptr<XmlList> items, size_t index, std::function<void()> done)
{
    if (index >= items->size())
    {
        if (onChainChanged)
            onChainChanged();
        if (done)
            done();
        return;
    }

    auto& item = *(*items)[index];
    PluginDescription desc;
    auto* pluginXml = item.getChildByName ("PLUGIN");

    if (pluginXml == nullptr || ! desc.loadFromXml (*pluginXml))
    {
        loadSlotsSequentially (items, index + 1, std::move (done));
        return;
    }

    const bool enabled = item.getBoolAttribute ("enabled", true);
    const String state = item.getStringAttribute ("state");

    formatManager.createPluginInstanceAsync (desc, sampleRate.load(), blockSize.load(),
        [this, items, index, done, desc, enabled, state] (std::unique_ptr<AudioPluginInstance> instance, const String&)
        {
            if (instance != nullptr)
                insertInstance (std::move (instance), desc, enabled, state);
            loadSlotsSequentially (items, index + 1, done);
        });
}
