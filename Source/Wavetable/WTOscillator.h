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
    static constexpr int kRevision = 2;   // si falta, la compilacion avisa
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
    static constexpr int kHarmOrder = 8;
    static constexpr int kHarmSize = 1 << kHarmOrder; // 256 muestras por ciclo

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

    static void renderPreviewWave(const float* srcWave, int srcSamples,
                                  int mode, float amt,
                                  float* dstWave, int dstSamples) noexcept;

    static void renderModalPreview(const float* srcWave, int srcSamples,
                                   int mode, float amt,
                                   float* dstWave, int dstSamples) noexcept
    {
        renderPreviewWave(srcWave, srcSamples, mode, amt, dstWave, dstSamples);
    }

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

    static inline float softClipPeak(float x) noexcept
    {
        constexpr float kThresh = 0.95f;
        const float ax = std::abs(x);
        if (ax <= kThresh)
            return x;
        const float excess = (ax - kThresh) / (1.0f - kThresh);
        const float limited = kThresh + (1.0f - kThresh) * std::tanh(excess);
        return (x >= 0.0f) ? limited : -limited;
    }

    inline bool isModalWarp() const noexcept
    {
        return warpMode == WarpInharmonic
            || warpMode == WarpFreqShift
            || warpMode == WarpVocal;
    }

    inline bool isHarmonicWarp() const noexcept
    {
        return warpMode == WarpHarmonicKey
            || warpMode == WarpStackHarmonicPlus;
    }

    inline float readSampleFast(const float* data, float phase01) const noexcept;
    inline float readMorphed(float phase01) const noexcept;
    inline float readHarmonic(const float* cycle, float phase01) const noexcept;

    void refreshFramePointers() noexcept;
    void syncModalPhasesFromMaster() noexcept;
    void updateModalSpectrum() noexcept;
    void updateModalIncrements() noexcept;
    float processModalSample() noexcept;

    void updateHarmonicCycles() noexcept;
    float processHarmonicSample() noexcept;

    void updateCombStats() noexcept;
    float processComb3xSample() noexcept;
    float processStackOctaveSample() noexcept;
    float processNoiseWarpSample() noexcept;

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
    // Las cachés de los modos caros se reconstruyen como mucho cada 128 muestras
    static constexpr int kRebuildInterval = 128;
    int harmCooldown = 0;
    int modalCooldown = 0;
    std::array<float, kModalHarmonics> inharmonicRatio {};
    float inharmonicRatioPower = -1.0f;

    int oneShotCycles = 0;   // ciclos ya reproducidos en ONE SHOT

    // Un frame del WAV original por ciclo (minimo 16 para que una tabla de un ciclo se oiga)
    float oneShotSpan() const noexcept
    {
        const int frames = wavetable != nullptr ? wavetable->sourceNumFrames : 0;
        return static_cast<float>((frames > 16 ? frames : 16) - 1);
    }
    int warpMode = 0;
    float warpAmount = 0.0f;
    bool highQuality = true;
    bool snapPosition = true;   // hasta la primera muestra de cada nota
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

    // Estado del banco aditivo modal (Inharmonic / Freq Shift / Vocal)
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

    // Cache band-limited para Harmonic Key (11) y Stack Harmonic+ (13)
    std::array<float, kHarmSize> harmCycle0 {};
    std::array<float, kHarmSize> harmCycle1 {};
    int harmH0 = 1;
    int harmH1 = 1;
    float harmCos = 1.0f;
    float harmSin = 0.0f;
    float harmBlend = 0.0f;
    bool harmCacheDirty = true;
    const WavetableData* lastHarmWt = nullptr;
    int lastHarmMode = -1;
    int lastHarmF0 = -1;
    int lastHarmF1 = -1;
    float lastHarmFrac = -1.0f;
    bool lastHarmSpectral = false;
    float lastHarmInc = -1.0f;
    int lastBuiltH0 = -1;
    int lastBuiltH1 = -1;

    // Cache de compensacion RMS para Comb 3x (14)
    float combG = 0.0f;
    float combT1 = 0.0f;
    float combT2 = 0.0f;
    float combT3 = 0.0f;
    float combMean = 0.0f;
    float combRawMean = 0.0f;
    float combScale = 1.0f;
    bool combCacheDirty = true;

    // Estado por voz para modo Noise (15)
    uint32_t noiseState = 0x12345678u;
    float noiseLp = 0.0f;
};

} // namespace wavetable
