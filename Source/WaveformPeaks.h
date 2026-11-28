#pragma once

#include <JuceHeader.h>

//==============================================================================
/** Picchi minimo/massimo a passi fissi di tempo (10 ms): bastano per disegnare la forma d'onda. */
class PeakSource
{
public:
    virtual ~PeakSource() = default;
    virtual int size() const = 0;
    virtual void get (int index, float& minimum, float& maximum) const = 0;
    virtual double bucketSeconds() const = 0;
};

//==============================================================================
/** Raccoglie i picchi dal thread audio mentre si registra. Il buffer e' allocato una volta sola
    (3 ore): dopo `start()` il thread audio non alloca e l'interfaccia puo' leggere in sicurezza
    i primi `size()` elementi, che il thread audio non riscrive piu'. */
class PeakCapture : public PeakSource
{
public:
    static constexpr int maxBuckets = 100 * 3600 * 3;

    PeakCapture() : data ((size_t) maxBuckets * 2, 0.0f) {}

    /** Thread messaggi: la raccolta riparte da zero al prossimo blocco audio. */
    void start (double sampleRate)
    {
        newBucketLength = juce::jmax (1, juce::roundToInt (sampleRate * 0.01));
        newBucketSeconds = (double) newBucketLength / juce::jmax (1.0, sampleRate);
        pendingStart.store (true, std::memory_order_release);
    }

    void stop() { active.store (false, std::memory_order_release); }

    /** Thread audio. Va chiamata a ogni blocco: se non si registra costa un controllo. */
    void push (const float* left, const float* right, int n)
    {
        if (pendingStart.exchange (false, std::memory_order_acq_rel))
        {
            bucketLength = newBucketLength;
            seconds.store (newBucketSeconds, std::memory_order_relaxed);
            filled = 0;
            accMin = 1.0e9f;
            accMax = -1.0e9f;
            count.store (0, std::memory_order_release);
            active.store (true, std::memory_order_release);
        }
        if (! active.load (std::memory_order_acquire))
            return;

        int c = count.load (std::memory_order_relaxed);
        for (int i = 0; i < n; ++i)
        {
            const float a = left[i], b = right[i];
            accMin = juce::jmin (accMin, a, b);
            accMax = juce::jmax (accMax, a, b);
            if (++filled >= bucketLength)
            {
                if (c >= maxBuckets)
                {
                    active.store (false, std::memory_order_release); // 3 ore: oltre non si disegna piu'
                    return;
                }
                data[(size_t) c * 2] = accMin;
                data[(size_t) c * 2 + 1] = accMax;
                ++c;
                count.store (c, std::memory_order_release);
                filled = 0;
                accMin = 1.0e9f;
                accMax = -1.0e9f;
            }
        }
    }

    int size() const override { return count.load (std::memory_order_acquire); }
    void get (int i, float& mn, float& mx) const override { mn = data[(size_t) i * 2]; mx = data[(size_t) i * 2 + 1]; }
    double bucketSeconds() const override { return seconds.load (std::memory_order_relaxed); }

private:
    std::vector<float> data;
    std::atomic<int> count { 0 };
    std::atomic<bool> active { false }, pendingStart { false };
    std::atomic<double> seconds { 0.01 };
    int newBucketLength = 480, bucketLength = 480, filled = 0;
    double newBucketSeconds = 0.01;
    float accMin = 1.0e9f, accMax = -1.0e9f;
};

//==============================================================================
/** Picchi di un file gia' registrato. */
class FilePeaks : public PeakSource
{
public:
    std::vector<float> data; // coppie min/max
    double seconds = 0.01;

    int size() const override { return (int) (data.size() / 2); }
    void get (int i, float& mn, float& mx) const override { mn = data[(size_t) i * 2]; mx = data[(size_t) i * 2 + 1]; }
    double bucketSeconds() const override { return seconds; }
};
