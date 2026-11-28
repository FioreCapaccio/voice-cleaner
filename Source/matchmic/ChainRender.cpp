#include "ChainRender.h"
#include "MatchMicEngine.h"

namespace
{
    constexpr int blockSize = 512;
    constexpr double maxTailSeconds = 5.0;

    using Items = std::vector<std::unique_ptr<juce::XmlElement>>;
}

//==============================================================================
void ChainRender::create (AudioEngine& engine, std::function<void (std::unique_ptr<ChainRender>, const juce::String&)> done)
{
    auto result = std::unique_ptr<ChainRender> (new ChainRender());
    const auto state = engine.createStateXml();

    result->bypassed = engine.bypass.load();
    result->eqOn = engine.isEqEnabled() && (engine.getEqGainDb (0) != 0.0f || engine.getEqGainDb (1) != 0.0f || engine.getEqGainDb (2) != 0.0f);
    for (int b = 0; b < 3; ++b)
        result->eqGainDb[b] = engine.getEqGainDb (b);
    result->audioCleanOn = engine.getAudioClean().enabled.load();
    result->audioCleanParams = engine.getAudioClean().getParams();
    result->compOn = engine.isCompEnabled();
    result->compThreshold = engine.getCompThresholdDb();
    result->compRatio = engine.getCompRatio();
    result->compMakeup = engine.getCompMakeupDb();
    result->outputGain = engine.outputGain.load();
    result->standard = engine.standardIndex.load();
    result->autoLevel = engine.autoLevel.load();

    auto items = std::make_shared<Items>();
    if (! result->bypassed)
        for (auto* e : state->getChildWithTagNameIterator ("Slot"))
            if (e->getBoolAttribute ("enabled", true))
                items->push_back (std::make_unique<juce::XmlElement> (*e));

    struct Loader : std::enable_shared_from_this<Loader>
    {
        Loader (AudioEngine& e, std::unique_ptr<ChainRender> r, std::shared_ptr<Items> i,
                std::function<void (std::unique_ptr<ChainRender>, const juce::String&)> d)
            : engine (e), render (std::move (r)), items (std::move (i)), done (std::move (d)) {}

        AudioEngine& engine;
        std::unique_ptr<ChainRender> render;
        std::shared_ptr<Items> items;
        std::function<void (std::unique_ptr<ChainRender>, const juce::String&)> done;

        void next (size_t index)
        {
            if (index >= items->size())
                return finish ({});

            auto& item = *(*items)[index];
            juce::PluginDescription desc;
            auto* pluginXml = item.getChildByName ("PLUGIN");
            if (pluginXml == nullptr || ! desc.loadFromXml (*pluginXml))
                return next (index + 1);

            const auto stateBase64 = item.getStringAttribute ("state");
            auto self = shared_from_this();
            engine.formatManager.createPluginInstanceAsync (desc, MatchMic::sampleRate, blockSize,
                [self, index, desc, stateBase64] (std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& error)
                {
                    if (instance == nullptr)
                        return self->finish (juce::String::fromUTF8 ("impossibile caricare il plug-in ") + desc.name
                                             + (error.isNotEmpty() ? " (" + error + ")" : juce::String()));

                    if (instance->getBusCount (true) > 0 && instance->getBusCount (false) > 0)
                    {
                        auto layout = instance->getBusesLayout();
                        layout.getChannelSet (true, 0) = juce::AudioChannelSet::stereo();
                        layout.getChannelSet (false, 0) = juce::AudioChannelSet::stereo();
                        instance->setBusesLayout (layout);
                    }
                    instance->setRateAndBufferSizeDetails (MatchMic::sampleRate, blockSize);
                    instance->prepareToPlay (MatchMic::sampleRate, blockSize);

                    juce::MemoryBlock block;
                    if (stateBase64.isNotEmpty() && block.fromBase64Encoding (stateBase64))
                        instance->setStateInformation (block.getData(), (int) block.getSize());

                    self->render->stages.push_back ({ std::move (instance), desc.name });
                    self->next (index + 1);
                });
        }

        void finish (const juce::String& error)
        {
            if (error.isEmpty())
            {
                juce::StringArray parts;
                if (render->audioCleanOn && ! render->bypassed)
                    parts.add ("AudioClean Pro");
                for (auto& s : render->stages)
                    parts.add (s.name);
                if (render->eqOn && ! render->bypassed)
                    parts.add ("equalizzatore");
                if (render->compOn && ! render->bypassed)
                    parts.add ("compressore");
                if (render->standard > 0)
                    parts.add (juce::String ("loudness ") + Loudness::standards()[(size_t) render->standard].name);
                if (render->outputGain != 1.0f)
                    parts.add ("volume d'uscita");
                render->summary = parts.isEmpty() ? juce::String::fromUTF8 ("nessun effetto attivo") : parts.joinIntoString (", ");
                done (std::move (render), {});
            }
            else
            {
                done (nullptr, error);
                render.reset(); // sul thread dell'interfaccia
            }
        }
    };

    auto loader = std::make_shared<Loader> (engine, std::move (result), items, std::move (done));
    loader->next (0);
}

//==============================================================================
bool ChainRender::changesSound() const
{
    return ! stages.empty() || ((eqOn || compOn || audioCleanOn) && ! bypassed) || outputGain != 1.0f || standard > 0;
}

ChainRender::~ChainRender() = default;

juce::AudioBuffer<float> ChainRender::render (const std::vector<float>& input, const std::function<bool()>& cancelled)
{
    juce::ScopedNoDenormals noDenormals;

    // AudioClean Pro per primo, come dal vivo (già allineato: il suo ritardo è tolto)
    const auto mono = audioCleanOn && ! bypassed ? AudioCleanFx::renderOffline (audioCleanParams, input, MatchMic::sampleRate, cancelled)
                                                 : input;
    if (mono.empty())
        return {};

    // Latenza dei plug-in da recuperare in coda, e coda dei riverberi da non tagliare.
    int latency = 0;
    double tail = 0.0;
    for (auto& s : stages)
    {
        latency += s.plugin->getLatencySamples();
        tail = std::max (tail, s.plugin->getTailLengthSeconds());
    }
    const int tailSamples = (int) (std::min (tail, maxTailSeconds) * MatchMic::sampleRate);
    const int total = (int) mono.size() + latency + tailSamples;

    juce::AudioBuffer<float> audio (2, total);
    audio.clear();
    std::copy (mono.begin(), mono.end(), audio.getWritePointer (0));
    std::copy (mono.begin(), mono.end(), audio.getWritePointer (1));

    juce::MidiBuffer midi;
    for (int start = 0; start < total; start += blockSize)
    {
        if (cancelled())
            return {};
        const int n = std::min (blockSize, total - start);
        for (auto& s : stages)
        {
            auto* p = s.plugin.get();
            const int channels = std::max ({ p->getTotalNumInputChannels(), p->getTotalNumOutputChannels(), 1 });
            juce::AudioBuffer<float> block (std::max (channels, 2), n); // oltre i due canali stereo: silenzio, come dal vivo
            block.clear();
            block.copyFrom (0, 0, audio, 0, start, n);
            block.copyFrom (1, 0, audio, 1, start, n);
            juce::AudioBuffer<float> view (block.getArrayOfWritePointers(), channels, n);
            midi.clear();
            p->processBlock (view, midi);
            audio.copyFrom (0, start, block, 0, 0, n);
            audio.copyFrom (1, start, block, p->getTotalNumOutputChannels() == 1 ? 0 : 1, 0, n);
        }
    }

    // la latenza dei plug-in sposta il suono in avanti: si toglie l'inizio, così il file resta allineato all'originale
    if (latency > 0)
    {
        juce::AudioBuffer<float> aligned (2, total - latency);
        for (int c = 0; c < 2; ++c)
            aligned.copyFrom (c, 0, audio, c, latency, total - latency);
        audio = std::move (aligned);
    }

    const int n = audio.getNumSamples();
    float* L = audio.getWritePointer (0);
    float* R = audio.getWritePointer (1);

    // L'uscita è mono (è uno strumento per microfono): si sommano i due canali dei plug-in. Il resto della catena
    // (equalizzatore, limiter) lavora su due canali uguali e alla fine si tiene il primo.
    for (int i = 0; i < n; ++i)
        L[i] = 0.5f * (L[i] + R[i]);
    juce::FloatVectorOperations::copy (R, L, n);

    if (eqOn && ! bypassed)
    {
        ThreeBandEq eq;
        eq.prepare (MatchMic::sampleRate);
        for (int b = 0; b < 3; ++b)
            eq.setGainDb (b, eqGainDb[b]);
        for (int start = 0; start < n; start += blockSize)
            eq.process (L + start, R + start, std::min (blockSize, n - start));
    }

    if (compOn && ! bypassed)
    {
        Compressor compressor;
        compressor.prepare (MatchMic::sampleRate);
        compressor.thresholdDb = compThreshold;
        compressor.ratio = compRatio;
        compressor.makeupDb = compMakeup;
        compressor.enabled = true;
        compressor.process (L, R, n);
    }

    juce::FloatVectorOperations::multiply (L, outputGain, n);
    juce::FloatVectorOperations::multiply (R, outputGain, n);

    const auto& standards = Loudness::standards();
    if (standard > 0 && standard < (int) standards.size())
    {
        const auto& st = standards[(size_t) standard];
        if (autoLevel)
        {
            Loudness::Meter meter;
            meter.prepare (MatchMic::sampleRate);
            // loudness di un file mono: si misura il solo canale L (con R muto), come farebbe un controllo esterno;
            // due canali uguali misurerebbero 3 LU in più
            const std::vector<float> silence ((size_t) n, 0.0f);
            meter.process (L, silence.data(), n);
            const float integrated = meter.integrated.load();
            if (integrated > -69.0f)
            {
                const float gain = juce::Decibels::decibelsToGain ((float) st.target - integrated);
                juce::FloatVectorOperations::multiply (L, gain, n);
                juce::FloatVectorOperations::multiply (R, gain, n);
            }
        }

        Loudness::Limiter limiter;
        limiter.prepare (MatchMic::sampleRate);
        const int lat = limiter.getLatencySamples();
        juce::AudioBuffer<float> padded (2, n + lat);
        padded.clear();
        for (int c = 0; c < 2; ++c)
            padded.copyFrom (c, 0, audio, c, 0, n);
        limiter.process (padded.getWritePointer (0), padded.getWritePointer (1), n + lat,
                         juce::Decibels::decibelsToGain ((float) st.ceiling - 0.5f));
        for (int c = 0; c < 2; ++c)
            audio.copyFrom (c, 0, padded, c, lat, n);
    }

    juce::AudioBuffer<float> output (1, n);
    output.copyFrom (0, 0, audio, 0, 0, n);
    return output;
}
