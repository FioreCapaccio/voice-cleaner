#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <cmath>

//==============================================================================
/** Compressore per la voce: stesso guadagno sui due canali (segue il più forte), ginocchio morbido di 6 dB,
    guadagno di compensazione (makeup) a parte. Sta dopo l'equalizzatore e prima del volume d'uscita e del limiter.

    shortcut: attacco (10 ms) e rilascio (150 ms) fissi, adatti al parlato; se serviranno altre voci
    (es. rilascio più lento per l'audiolibro) vanno resi regolabili. */
class Compressor
{
public:
    std::atomic<bool> enabled { false };
    std::atomic<float> thresholdDb { -20.0f }, ratio { 2.0f }, makeupDb { 0.0f };

    void prepare (double sampleRate)
    {
        attackCoef = (float) std::exp (-1.0 / (0.010 * sampleRate));
        releaseCoef = (float) std::exp (-1.0 / (0.150 * sampleRate));
        holdCoef = (float) std::exp (-1.0 / (0.060 * sampleRate));
        reset();
    }

    void reset() { reductionDb = 0.0f; envelope = 0.0f; }

    void process (float* left, float* right, int n)
    {
        if (! enabled.load() || n <= 0)
        {
            reductionDb = 0.0f;
            envelope = 0.0f;
            return;
        }

        const float thr = thresholdDb.load();
        const float slope = 1.0f / juce::jmax (1.0f, ratio.load()) - 1.0f; // 0 (nessuna compressione) .. -1 (limite)
        const float makeup = makeupDb.load();
        constexpr float knee = 6.0f;

        for (int i = 0; i < n; ++i)
        {
            // rilevatore di picco: sale subito, scende con 60 ms di rilascio (così un seno non "balla" fra i suoi picchi)
            const float peak = juce::jmax (std::abs (left[i]), std::abs (right[i]));
            envelope = juce::jmax (peak, envelope * holdCoef);
            const float levelDb = envelope > 1.0e-6f ? 20.0f * std::log10 (envelope) : -120.0f;
            const float over = levelDb - thr;

            float target = 0.0f; // riduzione richiesta, in dB (<= 0)
            if (2.0f * over > knee)
                target = slope * over;
            else if (2.0f * over > -knee)
                target = slope * (over + knee * 0.5f) * (over + knee * 0.5f) / (2.0f * knee);

            // più riduzione: attacco; meno riduzione: rilascio
            const float coef = target < reductionDb ? attackCoef : releaseCoef;
            reductionDb = coef * reductionDb + (1.0f - coef) * target;

            const float gain = std::pow (10.0f, (reductionDb + makeup) / 20.0f);
            left[i] *= gain;
            right[i] *= gain;
        }
    }

    /** Riduzione di guadagno in corso, in dB (<= 0). */
    float getReductionDb() const { return reductionDb; }

private:
    float attackCoef = 0.998f, releaseCoef = 0.9999f, holdCoef = 0.9997f, reductionDb = 0.0f, envelope = 0.0f;
};
