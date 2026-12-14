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

    static void renderModalPreview(const float* srcWave, int srcSamples,
                                   int mode, float amt,
                                   float* dstWave, int dstSamples) noexcept;

    static void renderPreviewWave(const float* srcWave, int srcSamples,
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

    static inline float wrapPhase01(float p) noexcept
    {
        p -= std::floor(p);
        if (p >= 1.0f) p -= 1.0f;
        if (p < 0.0f)  p += 1.0f;
        return p;
    }

    inline bool isModalWarp() const noexcept
    {
        return warpMode == WarpInharmonic
            || warpMode == WarpFreqShift
            || warpMode == WarpVocal;
    }

    inline float readSampleFast(const float* data, float phase01) const noexcept;
    inline float readSampleLinear(const float* data, float phase01) const noexcept;
    inline float readDryMixFast(float phase01) const noexcept;
    inline float readDryMixLinear(float phase01) const noexcept;

    void refreshFramePointers() noexcept;
    void refreshHarmonicKeyState() noexcept;
    void refreshOctavePointers() noexcept;
    void refreshStackHarmonicState() noexcept;
    void refreshComb3xCalibration() noexcept;

    void syncModalPhasesFromMaster() noexcept;
    void updateModalSpectrum() noexcept;
    void updateModalIncrements() noexcept;
    float processModalSample() noexcept;

    inline float evalComb3x(float phase01, bool hq) const noexcept;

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

    // Estado cacheado a tasa de control para maxima velocidad en processSample()
    int cachedF0 = 0;
    int cachedF1 = 0;
    float cachedFrac = 0.0f;
    const float* ptr0 = nullptr;
    const float* ptr1 = nullptr;

    // Feedback para Phase PM
    float pmPrev0 = 0.0f;
    float pmPrev1 = 0.0f;

    // Banco aditivo modal (exclusivo para Inharmonic / Freq Shift / Vocal)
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

    // Harmonic Key (escala armonica con la onda real y key tracking)
    int hKeyH0 = 1;
    int hKeyH1 = 2;
    float hKeyW0 = 1.0f;
    float hKeyW1 = 0.0f;
    int hKeyMipA = 0;
    int hKeyMipB = 0;
    const float* hKeyPtr0A = nullptr;
    const float* hKeyPtr1A = nullptr;
    const float* hKeyPtr0B = nullptr;
    const float* hKeyPtr1B = nullptr;
    float hKeyNorm = 1.0f;
    bool hKeyDirty = true;
    const WavetableData* lastHKeyWt = nullptr;
    int lastHKeyF0 = -1;
    int lastHKeyF1 = -1;
    float lastHKeyFrac = -1.0f;
    float lastHKeyWarp = -1.0f;
    float lastHKeyInc = -1.0f;
    bool lastHKeySpectral = false;

    // Stack Octave+
    int octMip = 0;
    const float* octPtr0 = nullptr;
    const float* octPtr1 = nullptr;

    // Stack Harmonic+
    int harmH0 = 2;
    int harmH1 = 3;
    float harmW0 = 1.0f;
    float harmW1 = 0.0f;
    int harmMipA = 0;
    int harmMipB = 0;
    const float* harmPtr0A = nullptr;
    const float* harmPtr1A = nullptr;
    const float* harmPtr0B = nullptr;
    const float* harmPtr1B = nullptr;
    float harmNorm = 1.0f;
    float stackTotalNorm = 1.0f;
    float stackFadeIn = 0.0f;
    bool stackDirty = true;
    const WavetableData* lastStackWt = nullptr;
    int lastStackF0 = -1;
    int lastStackF1 = -1;
    float lastStackFrac = -1.0f;
    float lastStackWarp = -1.0f;
    float lastStackInc = -1.0f;
    bool lastStackSpectral = false;

    // Comb 3x
    float combT1 = 0.012f;
    float combT2 = 0.013f;
    float combT3 = 0.014f;
    float combG = 0.0f;
    float combDc = 0.0f;
    float combGain = 1.0f;
    bool combDirty = true;
    const WavetableData* lastCombWt = nullptr;
    int lastCombF0 = -1;
    int lastCombF1 = -1;
    int lastCombMip = -1;
    float lastCombFrac = -1.0f;
    float lastCombWarp = -1.0f;
    bool lastCombSpectral = false;

    // Noise (ex-Spirit)
    uint32_t noiseState = 0x13579BDFu;
    float noiseLp = 0.0f;
};

} // namespace wavetable
