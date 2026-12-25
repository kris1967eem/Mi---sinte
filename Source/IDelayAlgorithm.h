#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "CircularDelayBuffer.h"
#include "DelayParameters.h"
#include "DelayTimeCalculator.h"

struct DelayAlgorithmParams
{
    float timeMsL  = 300.0f;
    float timeMsR  = 300.0f;
    float feedback = 0.35f;

    float simpleStereoOffsetMs = 0.0f;
    float simpleWidth          = 1.0f;
    float simpleHighCutHz      = 20000.0f;
    float simpleLowCutHz       = 20.0f;

    float pingPongCross        = 1.0f;
    float pingPongSpread       = 1.0f;
    bool  pingPongMonoSum      = false;

    float tapeDrive            = 0.3f;
    float tapeWowFlutter       = 0.2f;
    float tapeAge              = 0.3f;

    float filterCutoffHz       = 2000.0f;
    float filterResonance      = 0.3f;
    int   filterMode           = 0;
    float filterLfoDepth       = 0.0f;

    float reverseSmoothness    = 0.5f;
    float reverseMix           = 1.0f;
    float reversePitchSemitones = 0.0f;

    float grainSizeMs          = 100.0f;
    float grainDensity         = 20.0f;
    float grainPitchSemitones  = 0.0f;
    float grainSpray           = 0.2f;

    float tonalNote   = 23.0f;
    float tonalReso   = 0.8f;
    float tonalBright = 0.6f;
    float tonalAmount = 0.8f;
};

class IDelayAlgorithm
{
public:
    virtual ~IDelayAlgorithm() = default;

    virtual void prepare (double sampleRate, int maxBlockSize) = 0;
    virtual void reset() = 0;
    virtual void setParameters (const DelayAlgorithmParams& params) = 0;
    virtual void process (const float* inL, const float* inR,
                          float* wetL, float* wetR, int numSamples) noexcept = 0;

    virtual int getLatencySamples() const noexcept { return 0; }
    virtual const char* getName() const noexcept = 0;
};

namespace DelayDsp
{
    inline constexpr float kMaxFeedback = 0.95f;
    inline constexpr float kPi = 3.14159265358979f;

    inline int getMaxDelaySamples (double sampleRate) noexcept
    {
        return (int) std::ceil (sampleRate * 5.2);
    }

    struct TptOnePole
    {
        void reset() noexcept { s = 0.0f; }

        void setCutoff (float hz, double sampleRate) noexcept
        {
            const double fc = std::clamp ((double) hz, 1.0, 0.49 * sampleRate);
            const double g = std::tan (3.14159265358979 * fc / sampleRate);
            G = (float) (g / (1.0 + g));
        }

        float processLow (float x) noexcept
        {
            const float v = (x - s) * G;
            const float lp = v + s;
            s = lp + v;
            return lp;
        }

        float G = 0.5f;
        float s = 0.0f;
    };

    struct TwoStageFilter
    {
        void reset() noexcept { a.reset(); b.reset(); }

        void setCutoff (float hz, double sampleRate) noexcept
        {
            a.setCutoff (hz, sampleRate);
            b.G = a.G;
        }

        float lowpass (float x) noexcept
        {
            return b.processLow (a.processLow (x));
        }

        float highpass (float x) noexcept
        {
            const float h1 = x - a.processLow (x);
            return h1 - b.processLow (h1);
        }

        TptOnePole a, b;
    };

    struct NoiseGenerator
    {
        explicit NoiseGenerator (std::uint32_t seed = 0x1234abcdu) noexcept : state (seed) {}

        float next() noexcept
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return (float) (std::int32_t) state * (1.0f / 2147483648.0f);
        }

        std::uint32_t state;
    };
}
