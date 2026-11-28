#include "MatchMicEngine.h"
#include "../Loudness.h"

extern "C"
{
#include "rnnoise.h"
}

namespace MatchMic
{
    namespace
    {
        constexpr int rnnoiseDelay = 480; // RNNoise restituisce ogni fotogramma in ritardo di un fotogramma (10 ms)
        constexpr float limiterCeiling = 0.891f; // -1 dBFS

        // Media mobile di larghezza dispari w, con i bordi replicati.
        std::vector<double> movingAverage (const std::vector<double>& v, int w)
        {
            const int n = (int) v.size(), half = w / 2;
            std::vector<double> prefix ((size_t) n + 1, 0.0), out ((size_t) n);
            for (int i = 0; i < n; ++i)
                prefix[(size_t) i + 1] = prefix[(size_t) i] + v[(size_t) i];
            for (int i = 0; i < n; ++i)
            {
                const int lo = i - half, hi = i + half;
                double sum = prefix[(size_t) juce::jlimit (0, n, hi + 1)] - prefix[(size_t) juce::jlimit (0, n, lo)];
                if (lo < 0)
                    sum += -lo * v.front();
                if (hi > n - 1)
                    sum += (hi - (n - 1)) * v.back();
                out[(size_t) i] = sum / w;
            }
            return out;
        }

        std::vector<float> hann (int n, bool periodic)
        {
            std::vector<float> w ((size_t) n);
            const double denom = periodic ? n : n - 1;
            for (int i = 0; i < n; ++i)
                w[(size_t) i] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / denom));
            return w;
        }

        std::vector<float> denoise (const std::vector<float>& in, const Cancelled& cancelled)
        {
            const int frame = rnnoise_get_frame_size();
            const size_t padded = in.size() + (size_t) rnnoiseDelay;
            const size_t frames = (padded + (size_t) frame - 1) / (size_t) frame;

            std::vector<float> out (frames * (size_t) frame);
            std::vector<float> src (frame), dst (frame);
            DenoiseState* st = rnnoise_create (nullptr);
            for (size_t f = 0; f < frames; ++f)
            {
                if ((f & 255) == 0 && cancelled())
                    break;
                for (int i = 0; i < frame; ++i)
                {
                    const size_t k = f * (size_t) frame + (size_t) i;
                    src[(size_t) i] = k < in.size() ? in[k] * 32768.0f : 0.0f; // RNNoise lavora in scala 16 bit
                }
                rnnoise_process_frame (st, dst.data(), src.data());
                for (int i = 0; i < frame; ++i)
                    out[f * (size_t) frame + (size_t) i] = dst[(size_t) i] / 32768.0f;
            }
            rnnoise_destroy (st);

            return { out.begin() + rnnoiseDelay, out.begin() + (std::ptrdiff_t) (rnnoiseDelay + in.size()) };
        }

        std::vector<float> highPass80 (std::vector<float> x)
        {
            juce::dsp::IIR::Filter<float> hp;
            hp.coefficients = juce::dsp::IIR::Coefficients<float>::makeHighPass (sampleRate, 80.0f, 0.70710678f);
            for (auto& s : x)
                s = hp.processSample (s);
            return x;
        }

        // Guadagno al livello `target` LUFS e limiter a -1 dBFS (il limiter ha un piccolo ritardo, qui compensato).
        std::vector<float> levelTo (std::vector<float> x, double targetLufs)
        {
            const double now = integratedLufs (x);
            const float gain = (float) std::pow (10.0, (targetLufs - now) / 20.0);
            Loudness::Limiter limiter;
            limiter.prepare (sampleRate);
            const size_t latency = (size_t) limiter.getLatencySamples();
            const size_t n = x.size();
            for (auto& s : x)
                s *= gain;
            x.resize (n + latency, 0.0f);
            limiter.process (x.data(), x.data(), (int) x.size(), limiterCeiling); // stesso buffer su L e R: il limiter è lo stesso per entrambi
            return { x.begin() + (std::ptrdiff_t) latency, x.end() };
        }

        juce::File uniqueOutput (const juce::File& folder, const juce::File& input)
        {
            auto name = input.getFileNameWithoutExtension() + "_matched";
            auto f = folder.getChildFile (name + ".wav");
            for (int n = 2; f.exists(); ++n)
                f = folder.getChildFile (name + "_" + juce::String (n) + ".wav");
            return f;
        }

        juce::String writeWav (const juce::File& file, const juce::AudioBuffer<float>& audio)
        {
            auto stream = std::make_unique<juce::FileOutputStream> (file);
            if (! stream->openedOk())
                return "impossibile scrivere " + file.getFullPathName();
            std::unique_ptr<juce::OutputStream> base (std::move (stream));
            juce::WavAudioFormat wav;
            auto writer = wav.createWriterFor (base, juce::AudioFormatWriterOptions().withSampleRate (sampleRate)
                                                                                       .withNumChannels (audio.getNumChannels())
                                                                                       .withBitsPerSample (24));
            if (writer == nullptr)
                return "impossibile creare il file WAV";
            return writer->writeFromFloatArrays (audio.getArrayOfReadPointers(), audio.getNumChannels(), audio.getNumSamples())
                       ? juce::String() : "scrittura del file non riuscita";
        }
    }

    //==========================================================================
    std::vector<float> readMono (const juce::File& file, juce::String& error)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr)
        {
            error = file.existsAsFile() ? "formato audio non riconosciuto" : "file non trovato";
            return {};
        }

        // shortcut: il file si legge tutto in memoria; per registrazioni di molte ore serve una lettura a blocchi.
        const int length = (int) juce::jmin<juce::int64> (reader->lengthInSamples, std::numeric_limits<int>::max() / 2);
        juce::AudioBuffer<float> buffer ((int) reader->numChannels, length);
        reader->read (&buffer, 0, length, 0, true, true);

        std::vector<float> mono ((size_t) length, 0.0f);
        for (int c = 0; c < buffer.getNumChannels(); ++c)
            for (int i = 0; i < length; ++i)
                mono[(size_t) i] += buffer.getSample (c, i) / (float) buffer.getNumChannels();

        if (std::abs (reader->sampleRate - sampleRate) > 0.5)
        {
            // shortcut: interpolatore senza filtro anti-aliasing dedicato; per sorgenti oltre 48 kHz il parlato non ne risente.
            const double ratio = reader->sampleRate / sampleRate;
            std::vector<float> resampled ((size_t) std::ceil ((double) length / ratio));
            juce::WindowedSincInterpolator interpolator;
            interpolator.process (ratio, mono.data(), resampled.data(), (int) resampled.size());
            mono = std::move (resampled);
        }

        if (mono.size() < (size_t) sampleRate)
        {
            error = "registrazione troppo corta (meno di 1 secondo)";
            return {};
        }
        return mono;
    }

    std::vector<double> averageSpectrum (const std::vector<float>& x)
    {
        const auto window = hann (fftSize, true);
        const int hop = fftSize / 2;
        std::vector<size_t> starts;
        for (size_t s = 0; s + (size_t) fftSize <= x.size(); s += (size_t) hop)
            starts.push_back (s);

        // si tengono i fotogrammi più energetici della mediana: il parlato, non le pause
        std::vector<double> energy (starts.size());
        for (size_t f = 0; f < starts.size(); ++f)
        {
            double e = 0.0;
            for (int i = 0; i < fftSize; ++i)
            {
                const double v = x[starts[f] + (size_t) i] * window[(size_t) i];
                e += v * v;
            }
            energy[f] = e;
        }
        auto sorted = energy;
        std::nth_element (sorted.begin(), sorted.begin() + (std::ptrdiff_t) sorted.size() / 2, sorted.end());
        const double median = sorted.empty() ? 0.0 : sorted[sorted.size() / 2];

        juce::dsp::FFT fft (12);
        std::vector<float> data ((size_t) fftSize * 2);
        std::vector<double> mean ((size_t) numBins, 0.0);
        size_t used = 0;
        for (size_t f = 0; f < starts.size(); ++f)
        {
            if (energy[f] <= median)
                continue;
            std::fill (data.begin(), data.end(), 0.0f);
            for (int i = 0; i < fftSize; ++i)
                data[(size_t) i] = x[starts[f] + (size_t) i] * window[(size_t) i];
            fft.performRealOnlyForwardTransform (data.data(), true);
            for (int k = 0; k < numBins; ++k)
                mean[(size_t) k] += (double) data[(size_t) k * 2] * data[(size_t) k * 2] + (double) data[(size_t) k * 2 + 1] * data[(size_t) k * 2 + 1];
            ++used;
        }
        for (auto& m : mean)
            m = (used > 0 ? m / (double) used : 0.0) + 1e-12;
        return mean;
    }

    std::vector<float> matchCurve (const std::vector<double>& own, const std::vector<double>& target, float maxDb)
    {
        std::vector<double> db ((size_t) numBins);
        for (int k = 0; k < numBins; ++k)
            db[(size_t) k] = 10.0 * std::log10 (target[(size_t) k] / own[(size_t) k]);

        // Livella il timbro del microfono ma lascia il carattere della voce (formanti, armoniche), che è più fine:
        // media su circa mezza ottava, con tre fasce di larghezza crescente.
        const auto s0 = movingAverage (db, 5), s1 = movingAverage (db, 31), s2 = movingAverage (db, 81);
        std::vector<float> gain ((size_t) numBins);
        for (int k = 0; k < numBins; ++k)
        {
            const double hz = k * sampleRate / fftSize;
            double g = k < 32 ? s0[(size_t) k] : (k < 256 ? s1[(size_t) k] : s2[(size_t) k]);
            g = juce::jlimit ((double) -maxDb, (double) maxDb, g);
            if (hz < 80.0 || hz > 16000.0) // sotto 80 Hz ci pensa l'high-pass, sopra 16 kHz non c'è parlato utile
                g = 0.0;
            gain[(size_t) k] = (float) std::pow (10.0, g / 20.0);
        }
        return gain;
    }

    std::vector<float> applyCurve (const std::vector<float>& x, const std::vector<float>& gain)
    {
        constexpr int N = fftSize, M = N * 2; // blocco di FFT per la convoluzione
        // Risposta all'impulso a fase lineare (inversa reale della curva, centrata e finestrata): nessuna colorazione di fase.
        std::vector<float> fir ((size_t) N);
        for (int n = 0; n < N; ++n)
        {
            double acc = gain[0] + ((n & 1) ? -1.0 : 1.0) * gain[(size_t) N / 2];
            for (int k = 1; k < N / 2; ++k)
                acc += 2.0 * gain[(size_t) k] * std::cos (juce::MathConstants<double>::twoPi * k * n / N);
            const int shifted = (n + N / 2) % N;
            fir[(size_t) shifted] = (float) (acc / N);
        }
        const auto window = hann (N, false);
        for (int n = 0; n < N; ++n)
            fir[(size_t) n] *= window[(size_t) n];

        juce::dsp::FFT fft (13);
        using Cx = std::complex<float>;
        std::vector<Cx> spec ((size_t) M), buf ((size_t) M), firTime ((size_t) M, Cx (0.0f, 0.0f));
        for (int n = 0; n < N; ++n)
            firTime[(size_t) n] = fir[(size_t) n];
        fft.perform (firTime.data(), spec.data(), false);

        const size_t block = (size_t) (M - N + 1);
        std::vector<float> full (x.size() + (size_t) N - 1, 0.0f);
        for (size_t start = 0; start < x.size(); start += block)
        {
            std::fill (firTime.begin(), firTime.end(), Cx (0.0f, 0.0f));
            const size_t len = std::min (block, x.size() - start);
            for (size_t i = 0; i < len; ++i)
                firTime[i] = x[start + i];
            fft.perform (firTime.data(), buf.data(), false);
            for (size_t i = 0; i < (size_t) M; ++i)
                buf[i] *= spec[i];
            fft.perform (buf.data(), firTime.data(), true);
            for (size_t i = 0; i < len + (size_t) N - 1; ++i)
                full[start + i] += firTime[i].real();
        }
        // porzione centrale: stessa lunghezza dell'ingresso, ritardo del filtro (N/2) compensato
        return { full.begin() + N / 2, full.begin() + N / 2 + (std::ptrdiff_t) x.size() };
    }

    double integratedLufs (const std::vector<float>& x)
    {
        Loudness::Meter meter;
        meter.prepare (sampleRate);
        meter.process (x.data(), x.data(), (int) x.size()); // mono: lo stesso segnale su L e R, quindi +3 LU rispetto a un misuratore mono;
                                                            // sorgente e file si misurano allo stesso modo, conta la differenza
        return meter.integrated.load();
    }

    //==========================================================================
    Report run (const juce::File& reference, const std::vector<juce::File>& targets, const juce::File& outputFolder,
                float maxDb, const Progress& progress, const Cancelled& cancelled, const PostProcess& post)
    {
        Report report;
        if (! outputFolder.createDirectory().wasOk())
        {
            report.fatal = "impossibile creare la cartella " + outputFolder.getFullPathName();
            return report;
        }

        progress ("Analisi della sorgente");
        juce::String error;
        const auto ref = readMono (reference, error);
        if (ref.empty())
        {
            report.fatal = "sorgente non valida: " + error;
            return report;
        }
        const auto refSpectrum = averageSpectrum (ref);
        const double refLufs = integratedLufs (ref);
        if (refLufs < -69.0)
        {
            report.fatal = "la sorgente è silenziosa";
            return report;
        }

        for (size_t i = 0; i < targets.size(); ++i)
        {
            if (cancelled())
            {
                report.cancelled = true;
                break;
            }
            Item item { targets[i], {}, {} };
            const auto label = juce::String ((int) i + 1) + "/" + juce::String ((int) targets.size()) + "  " + item.input.getFileName() + ": ";
            try
            {
                progress (label + "lettura");
                auto x = readMono (item.input, item.error);
                if (item.error.isEmpty())
                {
                    progress (label + "pulizia dal rumore");
                    x = denoise (x, cancelled);
                    if (cancelled())
                    {
                        report.cancelled = true;
                        break;
                    }
                    progress (label + "timbro e livello");
                    x = applyCurve (x, matchCurve (averageSpectrum (x), refSpectrum, maxDb));
                    x = highPass80 (std::move (x));
                    if (integratedLufs (x) < -69.0)
                        item.error = "registrazione silenziosa";
                    else
                    {
                        x = levelTo (std::move (x), refLufs);
                        juce::AudioBuffer<float> audio;
                        if (post)
                        {
                            progress (label + "catena di Voice Cleaner");
                            audio = post (x);
                            if (audio.getNumSamples() == 0)
                            {
                                report.cancelled = true;
                                break;
                            }
                        }
                        else
                        {
                            audio.setSize (1, (int) x.size());
                            std::copy (x.begin(), x.end(), audio.getWritePointer (0));
                        }
                        item.output = uniqueOutput (outputFolder, item.input);
                        item.error = writeWav (item.output, audio);
                    }
                }
            }
            catch (const std::exception& e)
            {
                item.error = e.what();
            }
            report.items.push_back (std::move (item));
        }
        return report;
    }
}
