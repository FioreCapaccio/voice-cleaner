#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>

//==============================================================================
/** Equalizzatore a tre bande per la voce: shelf sui bassi, campana sui medi, shelf sugli alti.
    Filtri biquad RBJ in forma trasposta, stereo. Le variazioni di guadagno sono smussate per
    evitare scatti quando si gira la manopola. Senza dipendenze da JUCE. */
class ThreeBandEq
{
public:
    static constexpr double lowFreq = 150.0, midFreq = 2000.0, highFreq = 7000.0;
    static constexpr double midQ = 0.7;
    static constexpr float maxGainDb = 12.0f;

    std::atomic<bool> enabled { true };
    std::atomic<float> gainDb[3] { { 0.0f }, { 0.0f }, { 0.0f } }; // basso, medio, alto

    void prepare (double sampleRate)
    {
        rate = sampleRate;
        for (int b = 0; b < 3; ++b)
            current[b] = target (b);
        for (auto& ch : state)
            for (auto& s : ch)
                s = {};
        updateCoefficients();
    }

    void setGainDb (int band, float db) { gainDb[band].store (std::clamp (db, -maxGainDb, maxGainDb)); }
    float getGainDb (int band) const { return gainDb[band].load(); }

    /** Elabora L e R sul posto. */
    void process (float* left, float* right, int n)
    {
        if (! enabled.load() || n <= 0)
            return;

        // avvicina i guadagni a quelli richiesti (circa 30 ms), poi ricalcola i coefficienti
        const double k = 1.0 - std::exp (-(double) n / (0.03 * rate));
        bool moving = false;
        for (int b = 0; b < 3; ++b)
        {
            const double t = target (b);
            current[b] += (t - current[b]) * k;
            if (std::abs (t - current[b]) < 0.005)
                current[b] = t;
            else
                moving = true;
        }
        if (moving || coefficientsStale)
            updateCoefficients();

        if (std::abs (current[0]) < 0.005 && std::abs (current[1]) < 0.005 && std::abs (current[2]) < 0.005)
            return; // trasparente: niente da fare

        for (int b = 0; b < 3; ++b)
        {
            run (coeffs[b], state[0][b], left, n);
            run (coeffs[b], state[1][b], right, n);
        }
    }

private:
    struct Coeffs { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    struct State { double z1 = 0, z2 = 0; };

    double target (int b) const { return (double) gainDb[b].load(); }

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
        coeffs[0] = shelf (lowFreq, current[0], false);
        coeffs[1] = peak (midFreq, midQ, current[1]);
        coeffs[2] = shelf (highFreq, current[2], true);
        coefficientsStale = false;
    }

    Coeffs shelf (double f0, double dB, bool high) const
    {
        const double A = std::pow (10.0, dB / 40.0);
        const double w0 = juce::MathConstants<double>::twoPi * f0 / rate;
        const double cw = std::cos (w0), sw = std::sin (w0);
        const double alpha = sw / 2.0 * std::sqrt (2.0); // pendenza S = 1
        const double tsa = 2.0 * std::sqrt (A) * alpha;

        double b0, b1, b2, a0, a1, a2;
        if (! high)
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

    Coeffs peak (double f0, double q, double dB) const
    {
        const double A = std::pow (10.0, dB / 40.0);
        const double w0 = juce::MathConstants<double>::twoPi * f0 / rate;
        const double cw = std::cos (w0), alpha = std::sin (w0) / (2.0 * q);
        const double a0 = 1 + alpha / A;
        return { (1 + alpha * A) / a0, -2 * cw / a0, (1 - alpha * A) / a0, -2 * cw / a0, (1 - alpha / A) / a0 };
    }

    double rate = 48000.0;
    double current[3] = { 0, 0, 0 };
    Coeffs coeffs[3];
    State state[2][3];
    bool coefficientsStale = true;
};
