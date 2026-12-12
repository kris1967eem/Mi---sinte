#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <cmath>
#include <algorithm>
#include "WTData.h"

namespace wavetable
{

class WTOscillator
{
public:
    enum WarpMode : int
    {
        WarpOff = 0,
        WarpBendPlus = 1,
        WarpBendMinus = 2,
        WarpSync = 3,
        WarpSqueeze = 4,
        WarpInharmonic = 5,
        WarpFreqShift = 6,
        WarpFold = 7,
        WarpMirror = 8,
        WarpPhasePM = 9,
        WarpFormant = 10,
        kNumWarpModes = 11
    };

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

    static inline float warpPhase(float p, int mode, float amt, float pmFeedback = 0.0f) noexcept
    {
        if (mode == WarpOff || amt <= 0.001f)
            return p;

        p = std::clamp(p, 0.0f, 0.9999999f);
        switch (mode)
        {
            case WarpBendPlus:
            {
                const float k = 0.85f * amt;
                return p * (1.0f - k) / (1.0f - k * p);
            }
            case WarpBendMinus:
            {
                const float k = 0.85f * amt;
                const float q = 1.0f - p;
                return 1.0f - q * (1.0f - k) / (1.0f - k * q);
            }
            case WarpSync:
            {
                const float q = p * (1.0f + 7.0f * amt);
                return q - std::floor(q);
            }
            case WarpSqueeze:
            {
                const float t = 0.5f - 0.49f * amt;
                return p < t ? (0.5f * p / t) : (0.5f + 0.5f * (p - t) / (1.0f - t));
            }
            case WarpMirror:
            {
                const float t = std::max(0.15f, 1.0f - 0.85f * amt);
                const float res = (p < t) ? (p / t)
                                          : (1.0f - (p - t) / std::max(0.001f, 1.0f - t));
                return std::clamp(res, 0.0f, 0.9999999f);
            }
            case WarpPhasePM:
            {
                const float q = p + 0.65f * amt * pmFeedback;
                return q - std::floor(q);
            }
            default:
                return p;
        }
    }

    static inline float applySampleWarp(float s, int mode, float amt) noexcept
    {
        if (mode == WarpFold && amt > 0.001f)
        {
            const float drive = 1.0f + 6.0f * amt;
            const float u = 0.25f * (s * drive) + 0.25f;
            const float fracU = u - std::floor(u);
            return 1.0f - 4.0f * std::abs(fracU - 0.5f);
        }
        return s;
    }

    static float computeFormantGain(float freqHz, float amt01) noexcept;

    static void renderModalPreview(const float* frameSamples,
                                   int numFrameSamples,
                                   int mode,
                                   float amt,
                                   float* outSamples,
                                   int outCount) noexcept;

private:
    static constexpr int kModalHarmonics = 48;

    static inline float hermite4(float xm1, float x0, float x1, float x2, float t) noexcept
    {
        const float c0 = x0;
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + c0;
    }

    inline bool isModalWarp() const noexcept
    {
        return warpMode == WarpInharmonic || warpMode == WarpFreqShift || warpMode == WarpFormant;
    }

    inline float readSampleFast(const float* data, float phase01) const noexcept;
    void refreshFramePointers() noexcept;
    void syncModalPhasesFromMaster() noexcept;
    void updateModalSpectrum() noexcept;
    void updateModalIncrements() noexcept;
    float processModalSample() noexcept;

    std::shared_ptr<const WavetableData> wavetable;
    double sr = 44100.0;
    float phase = 0.0f;
    float inc = 0.0f;
    float targetPosition = 0.0f;
    float smoothedPosition = 0.0f;
    float posSmoothCoef = 0.08f;
    float interpAmount = 1.0f;
    bool spectralMode = false;
    bool oneShot = false;
    bool oneShotFinished = false;
    int warpMode = WarpOff;
    float warpAmount = 0.0f;
    bool highQuality = true;
    int currentMip = 0;

    // Estado cacheado a tasa de control para maxima velocidad en processSample()
    int cachedF0 = 0;
    int cachedF1 = 0;
    float cachedFrac = 0.0f;
    const float* ptr0 = nullptr;
    const float* ptr1 = nullptr;

    // Estado para Self-FM (Phase PM)
    float pmPrev0 = 0.0f;
    float pmPrev1 = 0.0f;

    // Banco modal sin aliasing para Inharmonic, Freq Shift y Formant
    std::array<float, kModalHarmonics> modalAmp {};
    std::array<float, kModalHarmonics> modalEffAmp {};
    std::array<uint32_t, kModalHarmonics> modalPhaseOff {};
    std::array<uint32_t, kModalHarmonics> modalPhase {};
    std::array<uint32_t, kModalHarmonics> modalInc {};
    int modalMaxHarmonic = 0;
    bool modalIncsDirty = true;

    const WavetableData* lastFftWt = nullptr;
    int lastFftF0 = -1;
    int lastFftF1 = -1;
    float lastFftFrac = -1.0f;
    bool lastFftSpectral = false;
};

} // namespace wavetable