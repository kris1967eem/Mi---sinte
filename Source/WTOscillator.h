#pragma once

#include <memory>
#include <cmath>
#include <algorithm>
#include "WTData.h"

namespace wavetable
{

class WTOscillator
{
public:
    WTOscillator() = default;
    ~WTOscillator() = default;

    void prepare(double sampleRate);
    void setWavetable(std::shared_ptr<const WavetableData> wt);

    void setPosition(float pos01);
    void setInterpolation(float interp01);
    void setSpectralMode(bool spectral);
    void setOneShot(bool enabled);
    void setWarpMode(int mode);
    void setWarpAmount(float amt);
    void setHighQuality(bool hq);

    void setFrequency(float hz);
    void setIncrement(float dt01, double sampleRate);

    // Actualiza interpolacion de frame y punteros (llamar a tasa de control, p.ej. cada 16 muestras)
    void updateControl();

    float processSample();
    void process(float* outL, float* outR, int numSamples);

    void resetPhase(float phase01 = 0.0f);

    static inline float warpPhase(float p, int mode, float amt) noexcept
    {
        if (mode == 0 || amt <= 0.001f)
            return p;

        p = std::clamp(p, 0.0f, 0.9999999f);
        switch (mode)
        {
            case 1:
            {
                const float k = 0.85f * amt;
                return p * (1.0f - k) / (1.0f - k * p);
            }
            case 2:
            {
                const float k = 0.85f * amt;
                const float q = 1.0f - p;
                return 1.0f - q * (1.0f - k) / (1.0f - k * q);
            }
            case 3:
            {
                const float q = p * (1.0f + 7.0f * amt);
                return q - std::floor(q);
            }
            case 4:
            {
                const float t = 0.5f - 0.49f * amt;
                return p < t ? (0.5f * p / t) : (0.5f + 0.5f * (p - t) / (1.0f - t));
            }
            default:
                return p;
        }
    }

private:
    static inline float hermite4(float xm1, float x0, float x1, float x2, float t) noexcept
    {
        const float c0 = x0;
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + c0;
    }

    inline float readSampleFast(const float* data, float phase01) const noexcept;
    void refreshFramePointers() noexcept;

    std::shared_ptr<const WavetableData> wavetable;
    double sr = 44100.0;
    float dtCtrl = 16.0f / 44100.0f;
    float phase = 0.0f;
    float inc = 0.0f;
    float targetPosition = 0.0f;
    float smoothedPosition = 0.0f;
    float interpAmount = 1.0f;
    bool spectralMode = false;
    bool oneShot = false;
    bool oneShotFinished = false;
    int warpMode = 0;
    float warpAmount = 0.0f;
    bool highQuality = true;
    int currentMip = 0;

    // Estado cacheado a tasa de control para maxima velocidad en processSample()
    int cachedFm1 = 0;
    int cachedF0  = 0;
    int cachedF1  = 0;
    int cachedF2  = 0;
    float cachedFrac  = 0.0f;
    float cachedCubic = 0.0f;
    const float* ptrM1 = nullptr;
    const float* ptr0  = nullptr;
    const float* ptr1  = nullptr;
    const float* ptr2  = nullptr;
};

} // namespace wavetable
