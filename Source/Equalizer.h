#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>

//==============================================================================
/** Equalizzatore a cinque bande per la voce: shelf sui bassi, tre campane, shelf sugli alti. Di ogni banda si
    sceglie guadagno e frequenza (nel suo intervallo). Filtri biquad RBJ in forma trasposta, stereo; guadagni e
    frequenze si spostano in modo smussato per evitare scatti mentre si trascinano i punti del grafico. */
class Equalizer
{
public:
    static constexpr int numBands = 5;
    static constexpr float maxGainDb = 12.0f;

    struct BandInfo
    {
        const char* name;
        int type; // 0 shelf bassi, 1 campana, 2 shelf alti
        double defaultHz, minHz, maxHz, q;
    };
    static const BandInfo& info (int band)
    {
        static const BandInfo bands[numBands] {
            { "BASSI",     0,  150.0,   30.0,   500.0, 0.0 },
            { "CORPO",     1,  400.0,   80.0,  1200.0, 1.0 },
            { "PRESENZA",  1, 2000.0,  300.0,  5000.0, 0.7 },
            { "SIBILANTI", 1, 4500.0, 1500.0, 12000.0, 1.0 },
            { "ARIA",      2, 7000.0, 3000.0, 16000.0, 0.0 },
        };
        return bands[std::clamp (band, 0, numBands - 1)];
    }

    std::atomic<bool> enabled { true };

    Equalizer()
    {
        for (int b = 0; b < numBands; ++b)
            freqHz[b].store ((float) info (b).defaultHz);
    }

    void prepare (double sampleRate)
    {
        rate = sampleRate;
        for (int b = 0; b < numBands; ++b)
        {
            currentDb[b] = gainDb[b].load();
            currentHz[b] = freqHz[b].load();
        }
        for (auto& ch : state)
            for (auto& s : ch)
                s = {};
        updateCoefficients();
    }

    void setGainDb (int band, float db) { gainDb[band].store (std::clamp (db, -maxGainDb, maxGainDb)); }
    float getGainDb (int band) const { return gainDb[band].load(); }
    void setFreqHz (int band, float hz) { freqHz[band].store ((float) std::clamp ((double) hz, info (band).minHz, info (band).maxHz)); }
    float getFreqHz (int band) const { return freqHz[band].load(); }

    /** Elabora L e R sul posto. */
    void process (float* left, float* right, int n)
    {
        if (! enabled.load() || n <= 0)
            return;

        // avvicina guadagni e frequenze a quelli richiesti (circa 30 ms), poi ricalcola i coefficienti
        const double k = 1.0 - std::exp (-(double) n / (0.03 * rate));
        bool moving = false, flat = true;
        for (int b = 0; b < numBands; ++b)
        {
            const double tDb = gainDb[b].load(), tHz = freqHz[b].load();
            currentDb[b] += (tDb - currentDb[b]) * k;
            currentHz[b] *= std::pow (tHz / currentHz[b], k); // in scala logaritmica, come si sente
            if (std::abs (tDb - currentDb[b]) < 0.005 && std::abs (tHz / currentHz[b] - 1.0) < 1.0e-4)
            {
                currentDb[b] = tDb;
                currentHz[b] = tHz;
            }
            else
                moving = true;
            flat = flat && std::abs (currentDb[b]) < 0.005;
        }
        if (moving || coefficientsStale)
            updateCoefficients();
        if (flat)
            return; // trasparente: niente da fare

        for (int b = 0; b < numBands; ++b)
            if (std::abs (currentDb[b]) >= 0.005)
            {
                run (coeffs[b], state[0][b], left, n);
                run (coeffs[b], state[1][b], right, n);
            }
    }

    /** Risposta in dB alla frequenza hz con le impostazioni scelte: una banda o tutte (-1). Per il grafico. */
    double responseDb (double hz, int band = -1) const
    {
        double db = 0.0;
        for (int b = 0; b < numBands; ++b)
            if (band < 0 || band == b)
                db += bandResponseDb (b, freqHz[b].load(), gainDb[b].load(), hz);
        return db;
    }

    /** Risposta di una banda con frequenza e guadagno dati (anche diversi da quelli scelti). */
    double bandResponseDb (int band, double f0, double dB, double hz) const
    {
        const auto c = design (band, f0, dB);
        const auto z = std::polar (1.0, -2.0 * 3.14159265358979323846 * hz / rate); // z^-1
        const auto h = (c.b0 + c.b1 * z + c.b2 * z * z) / (1.0 + c.a1 * z + c.a2 * z * z);
        return 20.0 * std::log10 (std::max (std::abs (h), 1.0e-6));
    }

private:
    struct Coeffs { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    struct State { double z1 = 0, z2 = 0; };

    static void run (const Coeffs& c, State& s, float* x, int n)
    {
        for (int i = 0; i < n; ++i)
        {
            const double in = x[i];
            const double out = c.b0 * in + s.z1;
            s.z1 = c.b1 * in - c.a1 * out + s.z2;
            s.z2 = c.b2 * in - c.a2 * out;
            x[i] = (float) out;
        }
    }

    void updateCoefficients()
    {
        for (int b = 0; b < numBands; ++b)
            coeffs[b] = design (b, currentHz[b], currentDb[b]);
        coefficientsStale = false;
    }

    Coeffs design (int band, double f0, double dB) const
    {
        const auto& bi = info (band);
        f0 = std::min (f0, rate * 0.45);
        const double A = std::pow (10.0, dB / 40.0);
        const double w0 = 2.0 * 3.14159265358979323846 * f0 / rate;
        const double cw = std::cos (w0), sw = std::sin (w0);

        if (bi.type == 1) // campana
        {
            const double alpha = sw / (2.0 * bi.q);
            const double a0 = 1 + alpha / A;
            return { (1 + alpha * A) / a0, -2 * cw / a0, (1 - alpha * A) / a0, -2 * cw / a0, (1 - alpha / A) / a0 };
        }

        const double alpha = sw / 2.0 * std::sqrt (2.0); // shelf, pendenza S = 1
        const double tsa = 2.0 * std::sqrt (A) * alpha;
        double b0, b1, b2, a0, a1, a2;
        if (bi.type == 0)
        {
            b0 = A * ((A + 1) - (A - 1) * cw + tsa);
            b1 = 2 * A * ((A - 1) - (A + 1) * cw);
            b2 = A * ((A + 1) - (A - 1) * cw - tsa);
            a0 = (A + 1) + (A - 1) * cw + tsa;
            a1 = -2 * ((A - 1) + (A + 1) * cw);
            a2 = (A + 1) + (A - 1) * cw - tsa;
        }
        else
        {
            b0 = A * ((A + 1) + (A - 1) * cw + tsa);
            b1 = -2 * A * ((A - 1) + (A + 1) * cw);
            b2 = A * ((A + 1) + (A - 1) * cw - tsa);
            a0 = (A + 1) - (A - 1) * cw + tsa;
            a1 = 2 * ((A - 1) - (A + 1) * cw);
            a2 = (A + 1) - (A - 1) * cw - tsa;
        }
        return { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
    }

    std::atomic<float> gainDb[numBands] {}, freqHz[numBands] {};
    double rate = 48000.0;
    double currentDb[numBands] {}, currentHz[numBands] { 150, 400, 2000, 4500, 7000 };
    Coeffs coeffs[numBands];
    State state[2][numBands];
    bool coefficientsStale = true;
};
