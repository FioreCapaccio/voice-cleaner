#pragma once

#include <JuceHeader.h>
#include <array>
#include <vector>

namespace Loudness
{
    //==========================================================================
    struct Standard
    {
        const char* name;
        double target;   // LUFS
        double ceiling;  // picco massimo consentito, dB
        const char* detail;
    };

    /** L'indice 0 e' "nessuno": niente normalizzazione e niente limiter. */
    inline const std::vector<Standard>& standards()
    {
        static const std::vector<Standard> list =
        {
            { "Nessuno (manuale)", 0.0, 0.0,
              "Nessuna normalizzazione: regoli tu i livelli con le manopole. La misura LUFS resta attiva." },
            { "EBU R128 - Broadcast Europa", -23.0, -1.0,
              "TV e radio in Europa, usato anche in Italia. Target -23 LUFS (tolleranza 0,5 LU), picco max -1 dBTP." },
            { "ATSC A/85 - TV USA", -24.0, -2.0,
              "TV americana (CALM Act). Target -24 LKFS (tolleranza 2 LU), picco max -2 dBTP." },
            { "ARIB TR-B32 - TV Giappone", -24.0, -1.0,
              "TV giapponese. Target -24 LKFS (tolleranza 1 LU), picco max -1 dBTP." },
            { "Netflix - Dialoghi", -27.0, -2.0,
              "Specifica Netflix: loudness dei dialoghi -27 LKFS (tolleranza 2 LU), picco max -2 dBTP." },
            { "Podcast - Apple / Amazon", -16.0, -1.0,
              "Raccomandazione per podcast: -16 LUFS (tolleranza 1 LU), picco max -1 dBTP." },
            { "Spotify - YouTube - Social", -14.0, -1.0,
              "Streaming e social video: -14 LUFS, picco max -1 dBTP." },
            { "Audiolibri - ACX / Audible", -20.0, -3.0,
              "ACX richiede RMS tra -23 e -18 dB e picco max -3 dB. Target -20 LUFS, equivalente al centro dell'intervallo." }
        };
        return list;
    }

    //==========================================================================
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

        double process (double x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void reset() noexcept { z1 = z2 = 0; }
    };

    /** Filtro K-weighting secondo ITU-R BS.1770-4, a qualunque frequenza di campionamento. */
    inline void makeKWeighting (double fs, Biquad& shelf, Biquad& highpass)
    {
        {
            const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
            const double K = std::tan (juce::MathConstants<double>::pi * f0 / fs);
            const double Vh = std::pow (10.0, G / 20.0);
            const double Vb = std::pow (Vh, 0.4996667741545416);
            const double a0 = 1.0 + K / Q + K * K;
            shelf.b0 = (Vh + Vb * K / Q + K * K) / a0;
            shelf.b1 = 2.0 * (K * K - Vh) / a0;
            shelf.b2 = (Vh - Vb * K / Q + K * K) / a0;
            shelf.a1 = 2.0 * (K * K - 1.0) / a0;
            shelf.a2 = (1.0 - K / Q + K * K) / a0;
        }
        {
            const double f0 = 38.13547087602444, Q = 0.5003270373238773;
            const double K = std::tan (juce::MathConstants<double>::pi * f0 / fs);
            const double a0 = 1.0 + K / Q + K * K;
            highpass.b0 = 1.0;
            highpass.b1 = -2.0;
            highpass.b2 = 1.0;
            highpass.a1 = 2.0 * (K * K - 1.0) / a0;
            highpass.a2 = (1.0 - K / Q + K * K) / a0;
        }
    }

    inline double energyToLufs (double e) { return e > 1.0e-12 ? -0.691 + 10.0 * std::log10 (e) : -100.0; }
    inline double lufsToEnergy (double l) { return std::pow (10.0, (l + 0.691) / 10.0); }

    //==========================================================================
    /** Misuratore di loudness BS.1770 / EBU R128: momentary (400 ms), short-term (3 s), integrato con gating. */
    class Meter
    {
    public:
        std::atomic<float> momentary { -100.0f }, shortTerm { -100.0f }, integrated { -100.0f }, peak { 0.0f };

        void prepare (double sampleRate)
        {
            subLen = juce::jmax (1, (int) std::round (sampleRate * 0.1));
            for (int c = 0; c < 2; ++c)
                makeKWeighting (sampleRate, shelf[c], highpass[c]);
            resetAll();
        }

        void requestReset() { resetFlag = true; }

        void resetAll()
        {
            for (int c = 0; c < 2; ++c) { shelf[c].reset(); highpass[c].reset(); }
            ring.fill (0.0);
            ringPos = filled = count = 0;
            acc = 0.0;
            histogram.fill (0);
            momentary = shortTerm = integrated = -100.0f;
            peak = 0.0f;
        }

        void process (const float* l, const float* r, int n)
        {
            if (resetFlag.exchange (false))
                resetAll();

            float blockPeak = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                const double yl = highpass[0].process (shelf[0].process ((double) l[i]));
                const double yr = highpass[1].process (shelf[1].process ((double) r[i]));
                acc += yl * yl + yr * yr;
                blockPeak = juce::jmax (blockPeak, std::abs (l[i]), std::abs (r[i]));

                if (++count >= subLen)
                    finishSubBlock();
            }
            if (blockPeak > peak.load())
                peak.store (blockPeak);
        }

    private:
        static constexpr int histBins = 800; // da -70 a +10 LUFS, passo 0,1 LU

        void finishSubBlock()
        {
            ring[(size_t) ringPos] = acc / (double) count;
            ringPos = (ringPos + 1) % 30;
            filled = juce::jmin (filled + 1, 30);
            acc = 0.0;
            count = 0;

            if (filled < 4)
                return;

            auto meanOfLast = [this] (int num)
            {
                double s = 0.0;
                for (int k = 1; k <= num; ++k)
                    s += ring[(size_t) ((ringPos - k + 30) % 30)];
                return s / (double) num;
            };

            const double lm = energyToLufs (meanOfLast (4));
            momentary = (float) lm;
            shortTerm = (float) energyToLufs (meanOfLast (filled));

            if (lm > -70.0)
            {
                const int bin = juce::jlimit (0, histBins - 1, (int) std::floor ((lm + 70.0) * 10.0));
                ++histogram[(size_t) bin];
                integrated = (float) computeIntegrated();
            }
        }

        double computeIntegrated() const
        {
            double sum = 0.0;
            double n = 0.0;
            for (int i = 0; i < histBins; ++i)
            {
                const double c = (double) histogram[(size_t) i];
                if (c > 0.0)
                {
                    sum += c * lufsToEnergy (-70.0 + ((double) i + 0.5) * 0.1);
                    n += c;
                }
            }
            if (n <= 0.0)
                return -100.0;

            const double relThreshold = energyToLufs (sum / n) - 10.0;
            double sum2 = 0.0, n2 = 0.0;
            for (int i = 0; i < histBins; ++i)
            {
                const double centre = -70.0 + ((double) i + 0.5) * 0.1;
                const double c = (double) histogram[(size_t) i];
                if (c > 0.0 && centre >= relThreshold)
                {
                    sum2 += c * lufsToEnergy (centre);
                    n2 += c;
                }
            }
            return n2 > 0.0 ? energyToLufs (sum2 / n2) : -100.0;
        }

        Biquad shelf[2], highpass[2];
        std::array<double, 30> ring {};
        std::array<uint32_t, histBins> histogram {};
        int ringPos = 0, filled = 0, count = 0, subLen = 4800;
        double acc = 0.0;
        std::atomic<bool> resetFlag { false };
    };

    //==========================================================================
    /** Porta lentamente il volume della voce verso il target, ignorando le pause. */
    class AutoLeveler
    {
    public:
        std::atomic<float> gainDb { 0.0f };

        void reset() { avgEnergy = 0.0; initialised = false; gainDb = 0.0f; }

        /** Restituisce il guadagno (dB) da applicare a fine blocco. */
        double update (double momentaryLufs, double targetLufs, bool enabled, double dt)
        {
            const double gateLufs = -45.0;     // sotto questa soglia e' pausa o rumore: non aggiornare
            const double tau = 6.0;            // costante di tempo della media, secondi

            if (enabled && momentaryLufs > gateLufs)
            {
                const double e = lufsToEnergy (momentaryLufs);
                if (! initialised) { avgEnergy = e; initialised = true; }
                else               avgEnergy += (1.0 - std::exp (-dt / tau)) * (e - avgEnergy);
            }

            double desired = 0.0;
            if (enabled && initialised)
                desired = juce::jlimit (-18.0, 18.0, targetLufs - energyToLufs (avgEnergy));

            double g = (double) gainDb.load();
            g += juce::jlimit (-8.0 * dt, 4.0 * dt, desired - g);
            gainDb = (float) g;
            return g;
        }

    private:
        double avgEnergy = 0.0;
        bool initialised = false;
    };

    //==========================================================================
    /** Limiter con lookahead di 1,5 ms: il picco non supera mai il tetto. */
    class Limiter
    {
    public:
        void prepare (double sampleRate)
        {
            look = juce::jmax (8, (int) std::ceil (sampleRate * 0.0015));
            releaseCoef = 1.0f - (float) std::exp (-1.0 / (0.08 * sampleRate));
            targets.assign ((size_t) look, 1.0f);
            averaged.assign ((size_t) look, 1.0f);
            delayL.assign ((size_t) look, 0.0f);
            delayR.assign ((size_t) look, 0.0f);
            reset();
        }

        void reset()
        {
            std::fill (targets.begin(), targets.end(), 1.0f);
            std::fill (averaged.begin(), averaged.end(), 1.0f);
            std::fill (delayL.begin(), delayL.end(), 0.0f);
            std::fill (delayR.begin(), delayR.end(), 0.0f);
            sum = (double) look;
            pos = 0;
            env = 1.0f;
        }

        int getLatencySamples() const { return look - 1; }

        void process (float* l, float* r, int n, float ceiling)
        {
            for (int i = 0; i < n; ++i)
            {
                const float peak = juce::jmax (std::abs (l[i]), std::abs (r[i]));
                targets[(size_t) pos] = peak > ceiling ? ceiling / peak : 1.0f;

                float m = 1.0f;
                for (int k = 0; k < look; ++k)
                    m = juce::jmin (m, targets[(size_t) k]);

                sum += (double) m - (double) averaged[(size_t) pos];
                averaged[(size_t) pos] = m;
                const float g = (float) (sum / (double) look);

                env = g < env ? g : env + (g - env) * releaseCoef;

                delayL[(size_t) pos] = l[i];
                delayR[(size_t) pos] = r[i];
                const int readPos = (pos + 1) % look;

                l[i] = juce::jlimit (-ceiling, ceiling, delayL[(size_t) readPos] * env);
                r[i] = juce::jlimit (-ceiling, ceiling, delayR[(size_t) readPos] * env);

                pos = readPos;
            }
        }

    private:
        std::vector<float> targets, averaged, delayL, delayR;
        double sum = 0.0;
        float env = 1.0f, releaseCoef = 0.001f;
        int look = 72, pos = 0;
    };
}
