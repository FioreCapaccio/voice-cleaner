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
    result->eqOn = false;
    for (int b = 0; b < Equalizer::numBands; ++b)
    {
        result->eqGainDb[b] = engine.getEqGainDb (b);
        result->eqFreqHz[b] = engine.getEqFreqHz (b);
        result->eqOn = result->eqOn || (engine.isEqEnabled() && result->eqGainDb[b] != 0.0f);
    }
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

                    const bool cleaner = AudioEngine::isCleaner (desc);
                    self->render->stages.push_back ({ std::move (instance), cleaner ? juce::String ("Audio Cleaner") : desc.name, cleaner });
                    self->next (index + 1);
                });
        }

        void finish (const juce::String& error)
        {
            if (error.isEmpty())
            {
                juce::StringArray parts;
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
    return ! stages.empty() || ((eqOn || compOn) && ! bypassed) || outputGain != 1.0f || standard > 0;
}

ChainRender::~ChainRender() = default;

juce::AudioBuffer<float> ChainRender::render (const std::vector<float>& input, const std::function<bool()>& cancelled)
{
    juce::ScopedNoDenormals noDenormals;

    const auto& mono = input;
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
    float* L = audio.getWritePointer (0);
    float* R = audio.getWritePointer (1);

    // Un plug-in su tutto il file, poi si toglie il suo ritardo: così ogni passo resta allineato all'originale.
    juce::MidiBuffer midi;
    auto runStage = [&] (Stage& s)
    {
        auto* p = s.plugin.get();
        const int channels = std::max ({ p->getTotalNumInputChannels(), p->getTotalNumOutputChannels(), 1 });
        for (int start = 0; start < total; start += blockSize)
        {
            if (cancelled())
                return false;
            const int n = std::min (blockSize, total - start);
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
        if (const int lat = p->getLatencySamples(); lat > 0 && lat < total)
            for (auto* ch : { L, R })
            {
                std::copy (ch + lat, ch + total, ch);
                std::fill (ch + total - lat, ch + total, 0.0f);
            }
        return true;
    };
    // L'uscita è mono (è uno strumento per microfono): si sommano i due canali dei plug-in.
    auto toMono = [&]
    {
        for (int i = 0; i < total; ++i)
            L[i] = 0.5f * (L[i] + R[i]);
        juce::FloatVectorOperations::copy (R, L, total);
    };

    // Stesso ordine dell'app dal vivo: Audio Cleaner, equalizzatore, compressore, altri plug-in
    for (auto& s : stages)
        if (s.cleaner && ! runStage (s))
            return {};
    toMono();

    if (eqOn && ! bypassed)
    {
        Equalizer eq;
        for (int b = 0; b < Equalizer::numBands; ++b)
        {
            eq.setGainDb (b, eqGainDb[b]);
            eq.setFreqHz (b, eqFreqHz[b]);
        }
        eq.prepare (MatchMic::sampleRate);
        for (int start = 0; start < total; start += blockSize)
            eq.process (L + start, R + start, std::min (blockSize, total - start));
    }

    if (compOn && ! bypassed)
    {
        Compressor compressor;
        compressor.prepare (MatchMic::sampleRate);
        compressor.thresholdDb = compThreshold;
        compressor.ratio = compRatio;
        compressor.makeupDb = compMakeup;
        compressor.enabled = true;
        compressor.process (L, R, total);
    }

    for (auto& s : stages)
        if (! s.cleaner && ! runStage (s))
            return {};
    toMono();

    // via la parte in coda lasciata per i ritardi dei plug-in (già recuperati), resta il file più la coda dei riverberi
    audio.setSize (2, total - latency, true);
    L = audio.getWritePointer (0);
    R = audio.getWritePointer (1);
    const int n = audio.getNumSamples();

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
