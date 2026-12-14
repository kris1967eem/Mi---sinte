#pragma once

#include <memory>
#include <cmath>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstddef>
#include "WTData.h"

namespace wavetable
{

class WTOscillator
{
public:
    enum WarpMode
    {
        WarpOff               = 0,
        WarpBendPlus          = 1,
        WarpBendMinus         = 2,
        WarpSync              = 3,
        WarpSqueeze           = 4,
        WarpInharmonic        = 5,
        WarpFreqShift         = 6,
        WarpFold              = 7,
        WarpMirror            = 8,
        WarpPhasePM           = 9,
        WarpVocal             = 10,
        WarpFormant           = WarpVocal, // Alias de compatibilidad
        WarpHarmonicKey       = 11,
        WarpStackOctavePlus   = 12,
        WarpStackHarmonicPlus = 13,
        WarpComb3x            = 14,
        WarpNoise             = 15,
        WarpSpirit            = WarpNoise, // Alias de compatibilidad
        kNumWarpModes         = 16
    };

    static constexpr int kModalHarmonics = 48;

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

    static float computeFormantGain(float freqHz, float amt01) noexcept;
    static float computeHarmonicKeyGain(int harmonicIndex, float fundHz, float amt01) noexcept;
    static float computeComb3xGain(int harmonicIndex, float amt01) noexcept;

    static inline int stackHarmonicForAmount(float amt01) noexcept
    {
        const float a = std::clamp(amt01, 0.0f, 1.0f);
        if (a <= 0.08f)
            return 2;
        const float norm = (a - 0.08f) / 0.92f;
        return std::clamp(2 + static_cast<int>(norm * 6.999f), 2, 8);
    }

    static void renderModalPreview(const float* srcWave, int srcSamples,
                                   int mode, float amt,
                                   float* dstWave, int dstSamples) noexcept;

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
                const float split = std::max(0.5f, 1.0f - 0.5f * amt);
                if (p < split)
                    return p / split;
                const float rem = std::max(1.0e-5f, 1.0f - split);
                return std::clamp(1.0f - (p - split) / rem, 0.0f, 0.9999999f);
            }
            case WarpPhasePM:
            {
                const float q = p + 0.45f * amt * pmFeedback;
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
            const float drive = 1.0f + 5.0f * amt;
            const float u = 0.25f * (s * drive) + 0.25f;
            const float fracU = u - std::floor(u);
            return 1.0f - 4.0f * std::abs(fracU - 0.5f);
        }
        return s;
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

    inline bool isModalWarp() const noexcept
    {
        return warpMode == WarpInharmonic
            || warpMode == WarpFreqShift
            || warpMode == WarpVocal
            || warpMode == WarpHarmonicKey
            || warpMode == WarpComb3x;
    }

    inline float readSampleFast(const float* data, float phase01) const noexcept;
    void refreshFramePointers() noexcept;
    void refreshStackPointers() noexcept;
    void updateMipLevels() noexcept;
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
    int warpMode = 0;
    float warpAmount = 0.0f;
    bool highQuality = true;
    int currentMip = 0;
    int stackMip0 = 0;
    int stackMip1 = 0;

    // Estado para transicion limpia en Stack Harmonic+
    int stackActiveHarm = 2;
    int stackPrevHarm = 2;
    float stackHarmXf = 1.0f;
    float stackHarmXfStep = 0.004f;

    // Estado cacheado a tasa de control para maxima velocidad en processSample()
    int cachedF0 = 0;
    int cachedF1 = 0;
    float cachedFrac = 0.0f;
    const float* ptr0 = nullptr;
    const float* ptr1 = nullptr;
    const float* stackPtr0_A = nullptr;
    const float* stackPtr1_A = nullptr;
    const float* stackPtr0_B = nullptr;
    const float* stackPtr1_B = nullptr;

    // Feedback para Phase PM
    float pmPrev0 = 0.0f;
    float pmPrev1 = 0.0f;

    // Estado por voz para Noise / Spirit (FM con ruido suavizado)
    uint32_t spiritRng = 0x9E3779B9u;
    float spiritSlow = 0.0f;
    float spiritFast = 0.0f;
    float spiritSlowCoef = 0.006f;
    float spiritFastCoef = 0.28f;
    float spiritSlowGain = 1.0f;
    float spiritFastGain = 1.0f;

    // Estado del banco aditivo modal
    std::array<float, kModalHarmonics> modalAmp {};
    std::array<float, kModalHarmonics> modalEffAmp {};
    std::array<uint32_t, kModalHarmonics> modalPhase {};
    std::array<uint32_t, kModalHarmonics> modalPhaseOff {};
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
