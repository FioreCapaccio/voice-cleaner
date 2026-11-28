// Prova da riga di comando del motore Match Mic.
//   matchmic_test selfcheck
//   matchmic_test run CARTELLA_OUTPUT MAX_DB SORGENTE FILE [FILE ...]
#include <JuceHeader.h>
#include "../Source/matchmic/MatchMicEngine.h"
#include "../Source/Compressor.h"
#include "../Source/Equalizer.h"
#include <cstdio>

static int fail (const char* what)
{
    std::printf ("FALLITO: %s\n", what);
    return 1;
}

static double meanDistanceDb (const std::vector<double>& a, const std::vector<double>& b)
{
    double sum = 0.0;
    int n = 0;
    for (int k = 40; k < 1500; ++k, ++n)
        sum += std::abs (10.0 * std::log10 (a[(size_t) k]) - 10.0 * std::log10 (b[(size_t) k]));
    return sum / n;
}

static int selfCheck()
{
    using namespace MatchMic;
    const int n = (int) sampleRate * 4;

    // voce sintetica: armoniche di 120 Hz, accesa e spenta tre volte al secondo
    std::vector<float> voice ((size_t) n, 0.0f);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sampleRate;
        double s = 0.0;
        for (int k = 1; 120 * k < 4000; ++k)
            s += std::sin (juce::MathConstants<double>::twoPi * 120 * k * t) / k;
        voice[(size_t) i] = std::sin (juce::MathConstants<double>::twoPi * 3 * t) > -0.3 ? (float) s * 0.1f : 0.0f;
    }

    // 1) un filtro piatto non deve cambiare il segnale (verifica anche la scala della FFT inversa)
    {
        const auto same = applyCurve (voice, std::vector<float> ((size_t) numBins, 1.0f));
        double worst = 0.0;
        for (size_t i = 0; i < voice.size(); ++i)
            worst = std::max (worst, (double) std::abs (same[i] - voice[i]));
        std::printf ("filtro piatto: errore massimo %.5f\n", worst);
        if (worst > 2e-3)
            return fail ("il filtro piatto altera il segnale");
    }

    // 2) due "microfoni" molto diversi devono avvicinarsi dopo il matching
    std::vector<float> tilt ((size_t) numBins);
    for (int k = 0; k < numBins; ++k)
        tilt[(size_t) k] = 1.0f - 0.9f * k / (float) (numBins - 1); // microfono che taglia gli alti
    const auto micA = voice, micB = applyCurve (voice, tilt);
    const auto sa = averageSpectrum (micA), sb = averageSpectrum (micB);
    const double before = meanDistanceDb (sa, sb);
    const auto afterB = applyCurve (micB, matchCurve (sb, sa, 12.0f));
    const double after = meanDistanceDb (sa, averageSpectrum (afterB));
    std::printf ("distanza spettrale: %.1f dB -> %.1f dB\n", before, after);
    if (! (after < before / 2))
        return fail ("il matching non avvicina i timbri");

    // 3) il loudness misurato deve crescere di quanto il guadagno applicato
    auto louder = voice;
    for (auto& s : louder)
        s *= 2.0f;
    const double delta = integratedLufs (louder) - integratedLufs (voice);
    std::printf ("loudness +6 dB di guadagno: %.2f LU\n", delta);
    if (std::abs (delta - 6.02) > 0.2)
        return fail ("misura del loudness incoerente");

    // 4) compressore: seno a -10 dBFS, soglia -20 dB, rapporto 4:1 -> circa 7,5 dB di riduzione a regime; con makeup 3 dB, 4,5
    {
        auto steadyGainDb = [] (float makeup)
        {
            Compressor c;
            c.prepare (MatchMic::sampleRate);
            c.enabled = true;
            c.thresholdDb = -20.0f;
            c.ratio = 4.0f;
            c.makeupDb = makeup;
            std::vector<float> l ((size_t) MatchMic::sampleRate), r;
            for (size_t i = 0; i < l.size(); ++i)
                l[i] = 0.316f * std::sin (juce::MathConstants<float>::twoPi * 1000.0f * (float) i / (float) MatchMic::sampleRate);
            r = l;
            const auto before = l;
            c.process (l.data(), r.data(), (int) l.size());
            // si misura sull'ultimo mezzo secondo (a regime): rapporto dei picchi
            float pb = 0.0f, pa = 0.0f;
            for (size_t i = l.size() / 2; i < l.size(); ++i)
            {
                pb = std::max (pb, std::abs (before[i]));
                pa = std::max (pa, std::abs (l[i]));
            }
            return 20.0 * std::log10 (pa / pb);
        };
        const double flat = steadyGainDb (0.0f), boosted = steadyGainDb (3.0f);
        std::printf ("compressore 4:1 sopra soglia di 10 dB: %.2f dB (atteso -7.5); con makeup +3: %.2f dB\n", flat, boosted);
        if (std::abs (flat + 7.5) > 0.6 || std::abs (boosted - (flat + 3.0)) > 0.1)
            return fail ("il compressore non riduce come previsto");

        Compressor off;
        off.prepare (MatchMic::sampleRate);
        std::vector<float> a (4800, 0.5f), b = a;
        off.process (a.data(), b.data(), (int) a.size());
        if (a[4799] != 0.5f)
            return fail ("il compressore spento altera il segnale");
    }

    {
        // equalizzatore: banda 3 (presenza) a +6 dB su un seno alla sua frequenza, poi spostata lontano
        auto gainAt = [] (float bandHz, float toneHz)
        {
            Equalizer eq;
            eq.setGainDb (2, 6.0f);
            eq.setFreqHz (2, bandHz);
            eq.prepare (MatchMic::sampleRate);
            std::vector<float> l (48000), r;
            for (size_t i = 0; i < l.size(); ++i)
                l[i] = 0.1f * std::sin (juce::MathConstants<float>::twoPi * toneHz * (float) i / (float) MatchMic::sampleRate);
            r = l;
            const auto before = l;
            eq.process (l.data(), r.data(), (int) l.size());
            float pb = 0.0f, pa = 0.0f;
            for (size_t i = l.size() / 2; i < l.size(); ++i)
            {
                pb = std::max (pb, std::abs (before[i]));
                pa = std::max (pa, std::abs (l[i]));
            }
            return 20.0 * std::log10 (pa / pb);
        };
        const double onBand = gainAt (2000.0f, 2000.0f), moved = gainAt (500.0f, 4000.0f);
        Equalizer shape;
        shape.setGainDb (2, 6.0f);
        shape.prepare (MatchMic::sampleRate);
        std::printf ("equalizzatore +6 dB a 2 kHz: %.2f dB sul tono, %.2f dB col punto a 500 Hz e tono a 4 kHz; grafico %.2f dB\n",
                     onBand, moved, shape.responseDb (2000.0));
        if (std::abs (onBand - 6.0) > 0.2 || std::abs (moved) > 1.0 || std::abs (shape.responseDb (2000.0) - 6.0) > 0.05)
            return fail ("l'equalizzatore non agisce dove e quanto previsto");
    }

    std::printf ("OK\n");
    return 0;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    const juce::String mode = argc > 1 ? argv[1] : "";
    if (mode == "selfcheck")
        return selfCheck();

    if (mode == "run" && argc >= 6)
    {
        std::vector<juce::File> targets;
        for (int i = 5; i < argc; ++i)
            targets.emplace_back (argv[i]);
        const auto report = MatchMic::run (juce::File (argv[4]), targets, juce::File (argv[2]), (float) std::atof (argv[3]),
                                           [] (const juce::String& s) { std::printf ("PROGRESS %s\n", s.toRawUTF8()); std::fflush (stdout); },
                                           [] { return false; });
        if (report.fatal.isNotEmpty())
            return fail (report.fatal.toRawUTF8());
        for (auto& item : report.items)
            std::printf ("%s %s %s\n", item.error.isEmpty() ? "OK  " : "SKIP", item.input.getFileName().toRawUTF8(),
                         item.error.isEmpty() ? item.output.getFullPathName().toRawUTF8() : item.error.toRawUTF8());
        return 0;
    }

    if (mode == "params" && argc >= 3) // parametri di un plug-in VST3: id, nome, valore, scelte
    {
        juce::VST3PluginFormat vst3;
        juce::OwnedArray<juce::PluginDescription> found;
        vst3.findAllTypesForFile (found, argv[2]);
        if (found.isEmpty())
            return fail ("plug-in non trovato");
        juce::String error;
        auto p = vst3.createInstanceFromDescription (*found[0], 48000.0, 512, error);
        if (p == nullptr)
            return fail (error.toRawUTF8());
        for (auto* param : p->getParameters())
        {
            auto* h = dynamic_cast<juce::HostedAudioProcessorParameter*> (param);
            std::printf ("%d\t%s\t%s\t%s\tsteps=%d", param->getParameterIndex(), h != nullptr ? h->getParameterID().toRawUTF8() : "",
                         param->getName (64).toRawUTF8(), param->getCurrentValueAsText().toRawUTF8(), param->getNumSteps());
            if (param->isDiscrete() && param->getNumSteps() <= 32)
                for (int s = 0; s < param->getNumSteps(); ++s)
                    std::printf (" | %s", param->getText ((float) s / (float) juce::jmax (1, param->getNumSteps() - 1), 64).toRawUTF8());
            std::printf ("\n");
        }
        return 0;
    }

    std::printf ("uso: matchmic_test selfcheck | run CARTELLA MAX_DB SORGENTE FILE... | params PLUGIN.vst3\n");
    return 2;
}
