#include "WTOscillator.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>

namespace wavetable
{

namespace
{
    constexpr int kFftOrder = 7; // 128 puntos (mipmap 4 tiene max 64 armonicos: cero aliasing)
    constexpr int kFftSize = 1 << kFftOrder;
    constexpr int kSinLutSize = 2048;

    const juce::dsp::FFT& getSharedFft()
    {
        static const juce::dsp::FFT fft(kFftOrder);
        return fft;
    }

    const juce::dsp::FFT& getHarmFft()
    {
        static const juce::dsp::FFT fft(WTOscillator::kHarmOrder);
        return fft;
    }

    const std::array<float, kSinLutSize>& getSinLut()
    {
        static const std::array<float, kSinLutSize> lut = []
        {
            std::array<float, kSinLutSize> table {};
            for (int i = 0; i < kSinLutSize; ++i)
                table[static_cast<size_t>(i)] = std::sin(juce::MathConstants<float>::twoPi
                                                         * static_cast<float>(i)
                                                         / static_cast<float>(kSinLutSize));
            return table;
        }();
        return lut;
    }

    inline float lookupSin(const float* lut, uint32_t ph) noexcept
    {
        constexpr uint32_t kShift = 21; // 32 - 11 bits -> indice 0..2047
        const uint32_t idx0 = ph >> kShift;
        const uint32_t idx1 = (idx0 + 1u) & static_cast<uint32_t>(kSinLutSize - 1);
        const float frac = static_cast<float>((ph >> 9) & 0xFFFu) * (1.0f / 4096.0f);
        const float a = lut[idx0];
        return a + (lut[idx1] - a) * frac;
    }

    inline float sampleWaveWrapped(const float* wave, int len, float phase01) noexcept
    {
        float p = phase01 - std::floor(phase01);
        if (p >= 1.0f) p -= 1.0f;
        if (p < 0.0f)  p += 1.0f;

        const float x = p * static_cast<float>(len);
        const int i0 = static_cast<int>(x) % len;
        const int i1 = (i0 + 1) % len;
        const float t = x - std::floor(x);
        return wave[i0] + (wave[i1] - wave[i0]) * t;
    }

    inline float softClipPeak(float s) noexcept
    {
        const float a = std::abs(s);
        if (a <= 0.95f)
            return s;
        const float excess = (a - 0.95f) / 0.07f;
        const float limited = 0.95f + 0.07f * std::tanh(excess);
        return (s < 0.0f) ? -limited : limited;
    }

    // Construye un ciclo band-limited exacto sub-Nyquist manteniendo forma de onda y RMS constante
    void buildBandLimitedCycleFromSpectrum(std::array<float, WTOscillator::kHarmSize * 2>& fftBuf,
                                           int harmMult,
                                           float inc,
                                           float* dstCycle) noexcept
    {
        constexpr int N = WTOscillator::kHarmSize;
        constexpr int maxBins = WTOscillator::kHarmMaxBins;

        getHarmFft().performRealOnlyForwardTransform(fftBuf.data(), true);

        float inEnergy = 0.0f;
        for (int k = 1; k <= maxBins; ++k)
        {
            const float re = fftBuf[static_cast<size_t>(2 * k)];
            const float im = fftBuf[static_cast<size_t>(2 * k + 1)];
            inEnergy += re * re + im * im;
        }

        fftBuf[0] = 0.0f;
        fftBuf[1] = 0.0f;

        const float safeInc = std::max(inc, 1.0e-5f);
        const float multF = static_cast<float>(std::max(1, harmMult));
        float outEnergy = 0.0f;
        int activeMax = 0;

        for (int k = 1; k <= N / 2; ++k)
        {
            float& re = fftBuf[static_cast<size_t>(2 * k)];
            float& im = fftBuf[static_cast<size_t>(2 * k + 1)];

            const float normFreq = static_cast<float>(k) * multF * safeInc;
            if (k > maxBins || normFreq >= 0.44f)
            {
                re = 0.0f;
                im = 0.0f;
                continue;
            }

            float gain = 1.0f;
            if (normFreq > 0.36f)
            {
                const float t = (normFreq - 0.36f) / 0.08f;
                gain = 0.5f * (1.0f + std::cos(juce::MathConstants<float>::pi * t));
            }

            re *= gain;
            im *= gain;
            outEnergy += re * re + im * im;
            activeMax = k;
        }

        if (inEnergy > 1.0e-12f && outEnergy > 1.0e-12f)
        {
            const float makeup = std::clamp(std::sqrt(inEnergy / outEnergy), 0.5f, 2.8f);
            for (int k = 1; k <= activeMax; ++k)
            {
                fftBuf[static_cast<size_t>(2 * k)]     *= makeup;
                fftBuf[static_cast<size_t>(2 * k + 1)] *= makeup;
            }
        }

        getHarmFft().performRealOnlyInverseTransform(fftBuf.data());

        for (int i = 0; i < N; ++i)
            dstCycle[i] = softClipPeak(fftBuf[static_cast<size_t>(i)]);
    }

    inline void computeHarmonicKeyParams(float amt, float inc,
                                         int& outH0, int& outH1,
                                         float& outW0, float& outW1) noexcept
    {
        // Key tracking: escala el rango 1x..8x asegurando al menos 2 armonicos limpios bajo Nyquist
        const int maxHarm = static_cast<int>(std::floor(
            std::clamp(0.22f / std::max(inc, 1.0e-4f), 2.0f, 8.0f)));
        const float u = std::clamp(amt, 0.0f, 1.0f) * static_cast<float>(maxHarm - 1);
        const int idx = std::min(static_cast<int>(u), std::max(0, maxHarm - 2));

        outH0 = 1 + idx;
        outH1 = std::min(outH0 + 1, maxHarm);
        const float frac = u - static_cast<float>(idx);

        // 60% meseta limpia en cada armonico entero + 40% transicion smoothstep equal-power
        const float lin = std::clamp((frac - 0.30f) / 0.40f, 0.0f, 1.0f);
        const float xf  = lin * lin * (3.0f - 2.0f * lin);
        const float theta = xf * juce::MathConstants<float>::halfPi;
        outW0 = std::cos(theta);
        outW1 = std::sin(theta);
    }

    inline void computeStackHarmonicParams(float amt,
                                           int& outH0, int& outH1,
                                           float& outW0, float& outW1,
                                           float& outFadeIn) noexcept
    {
        outFadeIn = std::clamp(amt / 0.06f, 0.0f, 1.0f);
        const float u = std::clamp((amt - 0.04f) / 0.96f, 0.0f, 1.0f) * 6.0f;
        const int idx = std::min(static_cast<int>(u), 5);
        outH0 = 2 + idx;
        outH1 = outH0 + 1;
        const float frac = u - static_cast<float>(idx);

        const float lin = std::clamp((frac - 0.30f) / 0.40f, 0.0f, 1.0f);
        const float xf  = lin * lin * (3.0f - 2.0f * lin);
        const float theta = xf * juce::MathConstants<float>::halfPi;
        outW0 = std::cos(theta);
        outW1 = std::sin(theta);
    }

    inline void computeComb3xParams(float amt,
                                    float& outT1, float& outT2, float& outT3,
                                    float& outG) noexcept
    {
        outG = 0.68f * std::clamp(amt / 0.10f, 0.0f, 1.0f);
        outT1 = 0.012f * std::pow(30.0f, std::clamp(amt, 0.0f, 1.0f));
        outT2 = outT1 * 1.09f;
        outT3 = outT1 * 1.19f;
    }
}

float WTOscillator::computeFormantGain(float freqHz, float amt01) noexcept
{
    struct VowelFormants
    {
        float f[3];
        float bw[3];
        float g[3];
    };

    // Vocales U -> O -> A -> E -> I
    static constexpr VowelFormants kVowels[5] =
    {
        { { 300.0f,  870.0f, 2240.0f }, { 70.0f, 110.0f, 170.0f }, { 1.00f, 0.45f, 0.18f } }, // U
        { { 460.0f,  820.0f, 2480.0f }, { 75.0f, 110.0f, 180.0f }, { 1.00f, 0.55f, 0.22f } }, // O
        { { 750.0f, 1250.0f, 2600.0f }, { 90.0f, 125.0f, 190.0f }, { 1.00f, 0.70f, 0.30f } }, // A
        { { 530.0f, 1850.0f, 2550.0f }, { 75.0f, 130.0f, 185.0f }, { 0.95f, 0.78f, 0.36f } }, // E
        { { 280.0f, 2250.0f, 3000.0f }, { 65.0f, 140.0f, 210.0f }, { 1.00f, 0.68f, 0.42f } }  // I
    };

    const float pos = std::clamp(amt01, 0.0f, 1.0f) * 4.0f;
    const int idx0 = std::min(static_cast<int>(pos), 3);
    const int idx1 = idx0 + 1;
    const float t = pos - static_cast<float>(idx0);

    const auto& v0 = kVowels[idx0];
    const auto& v1 = kVowels[idx1];

    float total = 0.05f;
    for (int i = 0; i < 3; ++i)
    {
        const float fc = v0.f[i] + (v1.f[i] - v0.f[i]) * t;
        const float bw = v0.bw[i] + (v1.bw[i] - v0.bw[i]) * t;
        const float g  = v0.g[i] + (v1.g[i] - v0.g[i]) * t;
        const float d  = (freqHz - fc) / bw;
        total += g / (1.0f + d * d);
    }

    return total;
}

void WTOscillator::renderModalPreview(const float* srcWave, int srcSamples,
                                      int mode, float amt,
                                      float* dstWave, int dstSamples) noexcept
{
    if (srcWave == nullptr || dstWave == nullptr || srcSamples <= 0 || dstSamples <= 0)
        return;

    if (mode == WarpHarmonicKey)
    {
        renderPreviewWave(srcWave, srcSamples, mode, amt, dstWave, dstSamples);
        return;
    }

    const int stride = std::max(1, srcSamples / kFftSize);
    std::array<float, kFftSize * 2> fftBuf {};
    for (int i = 0; i < kFftSize; ++i)
    {
        const int idx = (i * stride) % srcSamples;
        fftBuf[static_cast<size_t>(i)] = srcWave[idx];
    }

    getSharedFft().performRealOnlyForwardTransform(fftBuf.data(), true);

    std::fill_n(dstWave, dstSamples, 0.0f);

    constexpr float kNorm = 2.0f / static_cast<float>(kFftSize);
    constexpr float kPreviewRefHz = 110.0f;

    std::array<float, kModalHarmonics> amps {};
    std::array<float, kModalHarmonics> effAmps {};
    std::array<float, kModalHarmonics> phOff {};

    float rawEnergy = 0.0f;
    float shapedEnergy = 0.0f;

    for (int k = 1; k <= kModalHarmonics; ++k)
    {
        const float re = fftBuf[static_cast<size_t>(2 * k)];
        const float im = fftBuf[static_cast<size_t>(2 * k + 1)];
        const float mag = std::hypot(re, im) * kNorm;
        const size_t idx = static_cast<size_t>(k - 1);
        amps[idx] = mag;

        if (mag > 1.0e-5f)
            phOff[idx] = std::atan2(re, -im);
        else
            phOff[idx] = 0.0f;

        if (mode == WarpVocal)
        {
            const float gain = computeFormantGain(static_cast<float>(k) * kPreviewRefHz, amt);
            const float e = mag * gain;
            effAmps[idx] = e;
            rawEnergy += mag * mag;
            shapedEnergy += e * e;
        }
        else
        {
            effAmps[idx] = mag;
        }
    }

    if (mode == WarpVocal && shapedEnergy > 1.0e-9f)
    {
        const float makeup = std::clamp(std::sqrt(rawEnergy / shapedEnergy), 0.75f, 2.2f);
        for (float& e : effAmps)
            e *= makeup;
    }

    const float expPower = 1.0f + 0.75f * amt;
    const float shiftPartials = ((amt * amt) * 1200.0f) / kPreviewRefHz;

    for (int k = 1; k <= kModalHarmonics; ++k)
    {
        const size_t idx = static_cast<size_t>(k - 1);
        const float a = effAmps[idx];
        if (a <= 1.0e-5f)
            continue;

        float mult = static_cast<float>(k);
        if (mode == WarpInharmonic)
            mult = std::pow(static_cast<float>(k), expPower);
        else if (mode == WarpFreqShift)
            mult = static_cast<float>(k) + shiftPartials;

        const float ph0 = phOff[idx];
        for (int i = 0; i < dstSamples; ++i)
        {
            const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
            dstWave[i] += a * std::sin(juce::MathConstants<float>::twoPi * mult * ph + ph0);
        }
    }

    if (amt < 0.05f)
    {
        const float blend = std::clamp(amt * 20.0f, 0.0f, 1.0f);
        for (int i = 0; i < dstSamples; ++i)
        {
            const int srcIdx = (i * srcSamples) / dstSamples;
            const float base = srcWave[srcIdx];
            dstWave[i] = base + (dstWave[i] - base) * blend;
        }
    }
}

void WTOscillator::renderPreviewWave(const float* srcWave, int srcSamples,
                                     int mode, float amt,
                                     float* dstWave, int dstSamples) noexcept
{
    if (srcWave == nullptr || dstWave == nullptr || srcSamples <= 0 || dstSamples <= 0)
        return;

    if (mode == WarpOff || amt <= 0.001f)
    {
        for (int i = 0; i < dstSamples; ++i)
        {
            const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
            dstWave[i] = sampleWaveWrapped(srcWave, srcSamples, ph);
        }
        return;
    }

    if (mode == WarpInharmonic || mode == WarpFreqShift || mode == WarpVocal)
    {
        renderModalPreview(srcWave, srcSamples, mode, amt, dstWave, dstSamples);
        return;
    }

    constexpr float kPreviewInc = 110.0f / 44100.0f;

    if (mode == WarpHarmonicKey || mode == WarpStackHarmonicPlus)
    {
        int h0 = 1, h1 = 2;
        float w0 = 1.0f, w1 = 0.0f, fadeIn = 1.0f;
        if (mode == WarpHarmonicKey)
            computeHarmonicKeyParams(amt, kPreviewInc, h0, h1, w0, w1);
        else
            computeStackHarmonicParams(amt, h0, h1, w0, w1, fadeIn);

        std::array<float, kHarmSize * 2> fftA {};
        std::array<float, kHarmSize * 2> fftB {};
        for (int i = 0; i < kHarmSize; ++i)
        {
            const float ph = static_cast<float>(i) / static_cast<float>(kHarmSize);
            const float s = sampleWaveWrapped(srcWave, srcSamples, ph);
            fftA[static_cast<size_t>(i)] = s;
            fftB[static_cast<size_t>(i)] = s;
        }

        std::array<float, kHarmSize> cycA {};
        std::array<float, kHarmSize> cycB {};
        buildBandLimitedCycleFromSpectrum(fftA, h0, kPreviewInc, cycA.data());
        buildBandLimitedCycleFromSpectrum(fftB, h1, kPreviewInc, cycB.data());

        if (mode == WarpHarmonicKey)
        {
            for (int i = 0; i < dstSamples; ++i)
            {
                const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
                const float sA = sampleWaveWrapped(cycA.data(), kHarmSize, ph * static_cast<float>(h0));
                const float sB = sampleWaveWrapped(cycB.data(), kHarmSize, ph * static_cast<float>(h1));
                dstWave[i] = softClipPeak(w0 * sA + w1 * sB);
            }
        }
        else
        {
            const float harmMix = fadeIn * 0.85f;
            const float totalNorm = 1.0f / std::sqrt(1.0f + harmMix * harmMix);
            for (int i = 0; i < dstSamples; ++i)
            {
                const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
                const float b  = sampleWaveWrapped(srcWave, srcSamples, ph);
                const float sA = sampleWaveWrapped(cycA.data(), kHarmSize, ph * static_cast<float>(h0));
                const float sB = sampleWaveWrapped(cycB.data(), kHarmSize, ph * static_cast<float>(h1));
                dstWave[i] = softClipPeak((b + harmMix * (w0 * sA + w1 * sB)) * totalNorm);
            }
        }
        return;
    }

    if (mode == WarpStackOctavePlus)
    {
        const float baseGain = 1.0f - 0.28f * amt;
        const float octGain  = 0.72f * amt;
        const float norm = 1.0f / std::sqrt(baseGain * baseGain + octGain * octGain);
        for (int i = 0; i < dstSamples; ++i)
        {
            const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
            const float b = sampleWaveWrapped(srcWave, srcSamples, ph);
            const float o = sampleWaveWrapped(srcWave, srcSamples, ph * 2.0f);
            dstWave[i] = (b * baseGain + o * octGain) * norm;
        }
        return;
    }

    if (mode == WarpComb3x)
    {
        float t1 = 0.012f, t2 = 0.013f, t3 = 0.014f, g = 0.0f;
        computeComb3xParams(amt, t1, t2, t3, g);
        const float g2 = g * g;
        const float g3 = g2 * g;

        auto evalRaw = [&] (float ph) noexcept -> float
        {
            const float x0   = sampleWaveWrapped(srcWave, srcSamples, ph);
            const float x1   = sampleWaveWrapped(srcWave, srcSamples, ph - t1);
            const float x2   = sampleWaveWrapped(srcWave, srcSamples, ph - t2);
            const float x3   = sampleWaveWrapped(srcWave, srcSamples, ph - t3);
            const float x12  = sampleWaveWrapped(srcWave, srcSamples, ph - t1 - t2);
            const float x13  = sampleWaveWrapped(srcWave, srcSamples, ph - t1 - t3);
            const float x23  = sampleWaveWrapped(srcWave, srcSamples, ph - t2 - t3);
            const float x123 = sampleWaveWrapped(srcWave, srcSamples, ph - t1 - t2 - t3);
            return x0 + g * (x1 + x2 + x3) + g2 * (x12 + x13 + x23) + g3 * x123;
        };

        constexpr int kProbe = 64;
        std::array<float, kProbe> wetVals {};
        float sumDry2 = 0.0f;
        float sumWet = 0.0f;
        for (int m = 0; m < kProbe; ++m)
        {
            const float ph = static_cast<float>(m) / static_cast<float>(kProbe);
            const float d = sampleWaveWrapped(srcWave, srcSamples, ph);
            const float y = evalRaw(ph);
            wetVals[static_cast<size_t>(m)] = y;
            sumDry2 += d * d;
            sumWet += y;
        }

        const float dc = sumWet / static_cast<float>(kProbe);
        float sumWetAc2 = 0.0f;
        for (int m = 0; m < kProbe; ++m)
        {
            const float ac = wetVals[static_cast<size_t>(m)] - dc;
            sumWetAc2 += ac * ac;
        }

        const float rmsDry = std::sqrt(sumDry2 / static_cast<float>(kProbe));
        const float rmsWet = std::sqrt(sumWetAc2 / static_cast<float>(kProbe));
        const float gain = (rmsDry > 1.0e-5f && rmsWet > 1.0e-5f)
                         ? std::clamp(rmsDry / rmsWet, 0.12f, 8.0f)
                         : 1.0f;

        for (int i = 0; i < dstSamples; ++i)
        {
            const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
            dstWave[i] = softClipPeak((evalRaw(ph) - dc) * gain);
        }
        return;
    }

    if (mode == WarpNoise)
    {
        uint32_t rng = 0x51A79E23u;
        float lp = 0.0f;
        for (int i = 0; i < dstSamples; ++i)
        {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            const float white = static_cast<float>(static_cast<int32_t>(rng)) * (1.0f / 2147483648.0f);
            lp += 0.35f * (white - lp);
            const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
            dstWave[i] = sampleWaveWrapped(srcWave, srcSamples, ph + 0.28f * amt * lp);
        }
        return;
    }

    float pm0 = 0.0f;
    float pm1 = 0.0f;
    for (int i = 0; i < dstSamples; ++i)
    {
        const float p0 = static_cast<float>(i) / static_cast<float>(dstSamples);
        const float p  = warpPhase(p0, mode, amt, 0.5f * (pm0 + pm1));
        float s = sampleWaveWrapped(srcWave, srcSamples, p);
        s = applySampleWarp(s, mode, amt);
        pm1 = pm0;
        pm0 = s;
        dstWave[i] = s;
    }
}

void WTOscillator::prepare(double sampleRate)
{
    if (sampleRate > 0.0)
        sr = sampleRate;

    phase = 0.0f;
    inc = 0.0f;
    currentMip = 0;
    oneShotFinished = false;
    pmPrev0 = 0.0f;
    pmPrev1 = 0.0f;
    smoothedPosition = targetPosition;
    lastFftWt = nullptr;
    modalIncsDirty = true;

    lastHarmCycleWt = nullptr;
    cachedMultA = -1;
    cachedMultB = -1;
    harmCycleDirty = true;
    hKeyDirty = true;
    stackDirty = true;

    lastCombWt = nullptr;
    combDirty = true;

    noiseState = 0x13579BDFu;
    noiseLp = 0.0f;

    // Coeficiente adaptado a tasa de control (~16 muestras por paso -> ~5 ms de suavizado)
    posSmoothCoef = static_cast<float>(1.0 - std::exp(-16.0 / (0.005 * sr)));
    updateControl();
}

void WTOscillator::setWavetable(std::shared_ptr<const WavetableData> wt)
{
    if (wavetable != wt)
    {
        wavetable = std::move(wt);
        lastFftWt = nullptr;
        lastHarmCycleWt = nullptr;
        lastCombWt = nullptr;
        harmCycleDirty = true;
        hKeyDirty = true;
        stackDirty = true;
        combDirty = true;
    }
    refreshFramePointers();
}

void WTOscillator::setPosition(float pos01)
{
    targetPosition = std::clamp(pos01, 0.0f, 1.0f);
}

void WTOscillator::setInterpolation(float interp01)
{
    interpAmount = std::clamp(interp01, 0.0f, 1.0f);
}

void WTOscillator::setSpectralMode(bool spectral)
{
    if (spectralMode != spectral)
    {
        spectralMode = spectral;
        harmCycleDirty = true;
        hKeyDirty = true;
        stackDirty = true;
        combDirty = true;
        refreshFramePointers();
    }
}

void WTOscillator::setOneShot(bool enabled)
{
    oneShot = enabled;
}

void WTOscillator::setWarpMode(int mode)
{
    const int clamped = std::clamp(mode, 0, kNumWarpModes - 1);
    if (warpMode != clamped)
    {
        const bool wasModal = isModalWarp();
        warpMode = clamped;
        modalIncsDirty = true;
        hKeyDirty = true;
        stackDirty = true;
        combDirty = true;

        if (!wasModal && isModalWarp())
        {
            syncModalPhasesFromMaster();
            updateModalSpectrum();
        }
        if (warpMode == WarpStackOctavePlus)
            refreshOctavePointers();
    }
}

void WTOscillator::setWarpAmount(float amt)
{
    const float clamped = std::clamp(amt, 0.0f, 1.0f);
    if (std::abs(warpAmount - clamped) > 1.0e-5f)
    {
        warpAmount = clamped;
        modalIncsDirty = true;
        hKeyDirty = true;
        stackDirty = true;
        combDirty = true;
    }
}

void WTOscillator::setHighQuality(bool hq)
{
    highQuality = hq;
}

void WTOscillator::setFrequency(float hz)
{
    if (sr <= 0.0)
        return;

    const float clamped = std::clamp(hz, 1.0f, static_cast<float>(sr) * 0.49f);
    setIncrement(clamped / static_cast<float>(sr), sr);
}

void WTOscillator::setIncrement(float dt01, double sampleRate)
{
    if (sampleRate > 0.0)
        sr = sampleRate;

    const float clampedInc = std::clamp(dt01, 0.0f, 0.49f);
    if (std::abs(clampedInc - inc) > 1.0e-7f)
    {
        inc = clampedInc;
        modalIncsDirty = true;
        harmCycleDirty = true;
        hKeyDirty = true;
        stackDirty = true;
    }

    if (wavetable)
    {
        float bwFactor = 1.0f;
        switch (warpMode)
        {
            case WarpBendPlus:
            case WarpBendMinus: bwFactor = 1.0f + 2.5f * warpAmount; break;
            case WarpSync:      bwFactor = 1.0f + 7.0f * warpAmount; break;
            case WarpSqueeze:   bwFactor = 1.0f + 5.0f * warpAmount; break;
            case WarpFold:      bwFactor = 1.0f + 4.0f * warpAmount; break;
            case WarpMirror:    bwFactor = 1.0f / std::max(0.5f, 1.0f - 0.5f * warpAmount); break;
            case WarpPhasePM:   bwFactor = 1.0f + 4.0f * warpAmount; break;
            case WarpNoise:     bwFactor = 1.0f + 3.0f * warpAmount; break;
            default: break;
        }
        const float hz = inc * static_cast<float>(sr) * bwFactor;
        const int newMip = WavetableData::mipForFrequency(hz, static_cast<float>(sr));
        if (newMip != currentMip)
        {
            currentMip = newMip;
            combDirty = true;
            refreshFramePointers();
        }

        if (warpMode == WarpStackOctavePlus)
            refreshOctavePointers();
    }
}

void WTOscillator::resetPhase(float phase01)
{
    phase = wrapPhase01(phase01);
    oneShotFinished = false;
    pmPrev0 = 0.0f;
    pmPrev1 = 0.0f;
    noiseLp = 0.0f;
    smoothedPosition = targetPosition;
    syncModalPhasesFromMaster();
    updateControl();
}

void WTOscillator::syncModalPhasesFromMaster() noexcept
{
    for (int k = 1; k <= kModalHarmonics; ++k)
    {
        const double phK = static_cast<double>(phase) * static_cast<double>(k);
        const double wrapped = phK - std::floor(phK);
        modalPhase[static_cast<size_t>(k - 1)] = static_cast<uint32_t>(wrapped * 4294967296.0);
    }
}

void WTOscillator::refreshFramePointers() noexcept
{
    if (!wavetable)
    {
        ptr0 = nullptr;
        ptr1 = nullptr;
        octPtr0 = nullptr;
        octPtr1 = nullptr;
        return;
    }

    if (spectralMode)
    {
        ptr0 = wavetable->spectralFrame(cachedF0, currentMip);
        ptr1 = wavetable->spectralFrame(cachedF1, currentMip);
    }
    else
    {
        ptr0 = wavetable->frame(cachedF0, currentMip);
        ptr1 = wavetable->frame(cachedF1, currentMip);
    }

    if (warpMode == WarpStackOctavePlus)
        refreshOctavePointers();
}

void WTOscillator::buildSingleHarmonicCycle(int harmMult, std::array<float, kHarmSize>& dstCycle) noexcept
{
    if (!wavetable)
        return;

    constexpr int kHarmMip = 3; // mip 3 tiene max 128 armonicos -> 0 aliasing en FFT 256
    constexpr int kStride = WavetableData::kSamples / kHarmSize;

    const float* f0 = spectralMode ? wavetable->spectralFrame(cachedF0, kHarmMip)
                                   : wavetable->frame(cachedF0, kHarmMip);
    const float* f1 = spectralMode ? wavetable->spectralFrame(cachedF1, kHarmMip)
                                   : wavetable->frame(cachedF1, kHarmMip);

    std::array<float, kHarmSize * 2> fftBuf {};
    const bool doMix = (cachedFrac > 0.0005f && f1 != nullptr && f1 != f0);
    for (int i = 0; i < kHarmSize; ++i)
    {
        const int idx = i * kStride;
        const float s0 = f0[idx];
        fftBuf[static_cast<size_t>(i)] = doMix ? (s0 + (f1[idx] - s0) * cachedFrac) : s0;
    }

    buildBandLimitedCycleFromSpectrum(fftBuf, harmMult, inc, dstCycle.data());
}

void WTOscillator::refreshHarmonicCycles(int multA, int multB) noexcept
{
    harmCycleDirty = false;
    if (!wavetable)
        return;

    const bool frameOrPitchChanged =
        (lastHarmCycleWt != wavetable.get()
         || lastHarmCycleF0 != cachedF0
         || lastHarmCycleF1 != cachedF1
         || lastHarmCycleSpectral != spectralMode
         || std::abs(cachedFrac - lastHarmCycleFrac) >= 0.003f
         || std::abs(inc - lastHarmCycleInc) >= 0.00025f);

    if (frameOrPitchChanged)
    {
        lastHarmCycleWt = wavetable.get();
        lastHarmCycleF0 = cachedF0;
        lastHarmCycleF1 = cachedF1;
        lastHarmCycleFrac = cachedFrac;
        lastHarmCycleInc = inc;
        lastHarmCycleSpectral = spectralMode;
        cachedMultA = -1;
        cachedMultB = -1;
    }

    if (cachedMultA != multA)
    {
        cachedMultA = multA;
        buildSingleHarmonicCycle(multA, harmCycleA);
    }

    if (cachedMultB != multB)
    {
        cachedMultB = multB;
        buildSingleHarmonicCycle(multB, harmCycleB);
    }
}

void WTOscillator::refreshHarmonicKeyState() noexcept
{
    hKeyDirty = false;
    computeHarmonicKeyParams(warpAmount, inc, hKeyH0, hKeyH1, hKeyW0, hKeyW1);
    refreshHarmonicCycles(hKeyH0, hKeyH1);
}

void WTOscillator::refreshOctavePointers() noexcept
{
    if (!wavetable)
    {
        octPtr0 = nullptr;
        octPtr1 = nullptr;
        return;
    }

    const float hz = inc * static_cast<float>(sr) * 2.0f;
    octMip = WavetableData::mipForFrequency(hz, static_cast<float>(sr));
    if (spectralMode)
    {
        octPtr0 = wavetable->spectralFrame(cachedF0, octMip);
        octPtr1 = wavetable->spectralFrame(cachedF1, octMip);
    }
    else
    {
        octPtr0 = wavetable->frame(cachedF0, octMip);
        octPtr1 = wavetable->frame(cachedF1, octMip);
    }
}

void WTOscillator::refreshStackHarmonicState() noexcept
{
    stackDirty = false;
    computeStackHarmonicParams(warpAmount, harmH0, harmH1, harmW0, harmW1, stackFadeIn);

    const float effW0 = (static_cast<float>(harmH0) * inc < 0.44f) ? harmW0 : 0.0f;
    const float effW1 = (static_cast<float>(harmH1) * inc < 0.44f) ? harmW1 : 0.0f;
    harmW0 = effW0;
    harmW1 = effW1;

    const float harmMix = stackFadeIn * 0.85f * std::hypot(harmW0, harmW1);
    stackMixScale = 1.0f / std::sqrt(1.0f + harmMix * harmMix);

    refreshHarmonicCycles(harmH0, harmH1);
}

void WTOscillator::refreshComb3xCalibration() noexcept
{
    combDirty = false;
    if (!wavetable || ptr0 == nullptr)
    {
        combDc = 0.0f;
        combGain = 1.0f;
        return;
    }

    computeComb3xParams(warpAmount, combT1, combT2, combT3, combG);

    if (lastCombWt == wavetable.get()
        && lastCombF0 == cachedF0
        && lastCombF1 == cachedF1
        && lastCombMip == currentMip
        && lastCombSpectral == spectralMode
        && std::abs(cachedFrac - lastCombFrac) < 0.002f
        && std::abs(warpAmount - lastCombWarp) < 0.002f)
    {
        return;
    }

    lastCombWt = wavetable.get();
    lastCombF0 = cachedF0;
    lastCombF1 = cachedF1;
    lastCombMip = currentMip;
    lastCombFrac = cachedFrac;
    lastCombWarp = warpAmount;
    lastCombSpectral = spectralMode;

    constexpr int kProbe = 64;
    std::array<float, kProbe> wetVals {};
    float sumDry2 = 0.0f;
    float sumWet = 0.0f;

    for (int m = 0; m < kProbe; ++m)
    {
        const float ph = static_cast<float>(m) / static_cast<float>(kProbe);
        const float d = readDryMixLinear(ph);
        const float y = evalComb3x(ph, false);
        wetVals[static_cast<size_t>(m)] = y;
        sumDry2 += d * d;
        sumWet += y;
    }

    combDc = sumWet / static_cast<float>(kProbe);
    float sumWetAc2 = 0.0f;
    for (int m = 0; m < kProbe; ++m)
    {
        const float ac = wetVals[static_cast<size_t>(m)] - combDc;
        sumWetAc2 += ac * ac;
    }

    const float rmsDry = std::sqrt(sumDry2 / static_cast<float>(kProbe));
    const float rmsWet = std::sqrt(sumWetAc2 / static_cast<float>(kProbe));
    combGain = (rmsDry > 1.0e-5f && rmsWet > 1.0e-5f)
             ? std::clamp(rmsDry / rmsWet, 0.12f, 8.0f)
             : 1.0f;
}

void WTOscillator::updateModalSpectrum() noexcept
{
    if (!wavetable)
    {
        modalMaxHarmonic = 0;
        return;
    }

    if (lastFftWt == wavetable.get()
        && lastFftF0 == cachedF0
        && lastFftF1 == cachedF1
        && lastFftSpectral == spectralMode
        && std::abs(cachedFrac - lastFftFrac) < 0.005f)
    {
        return;
    }

    lastFftWt = wavetable.get();
    lastFftF0 = cachedF0;
    lastFftF1 = cachedF1;
    lastFftFrac = cachedFrac;
    lastFftSpectral = spectralMode;
    modalIncsDirty = true;

    constexpr int kFftMip = 4; // max 64 armonicos -> seguro hasta 128 muestras
    constexpr int kStride = WavetableData::kSamples / kFftSize;

    const float* f0 = spectralMode ? wavetable->spectralFrame(cachedF0, kFftMip)
                                   : wavetable->frame(cachedF0, kFftMip);
    const float* f1 = spectralMode ? wavetable->spectralFrame(cachedF1, kFftMip)
                                   : wavetable->frame(cachedF1, kFftMip);

    std::array<float, kFftSize * 2> fftBuf {};
    const bool doMix = (cachedFrac > 0.0005f && f1 != nullptr && f1 != f0);
    for (int i = 0; i < kFftSize; ++i)
    {
        const int idx = i * kStride;
        const float s0 = f0[idx];
        fftBuf[static_cast<size_t>(i)] = doMix ? (s0 + (f1[idx] - s0) * cachedFrac) : s0;
    }

    getSharedFft().performRealOnlyForwardTransform(fftBuf.data(), true);

    constexpr float kNorm = 2.0f / static_cast<float>(kFftSize);
    int highest = 0;

    for (int k = 1; k <= kModalHarmonics; ++k)
    {
        const float re = fftBuf[static_cast<size_t>(2 * k)];
        const float im = fftBuf[static_cast<size_t>(2 * k + 1)];
        const float mag = std::hypot(re, im) * kNorm;

        const size_t idx = static_cast<size_t>(k - 1);
        modalAmp[idx] = mag;
        modalEffAmp[idx] = mag;
        if (mag > 1.0e-5f)
        {
            highest = k;
            float ph0 = std::atan2(re, -im) / juce::MathConstants<float>::twoPi;
            if (ph0 < 0.0f)
                ph0 += 1.0f;
            modalPhaseOff[idx] = static_cast<uint32_t>(static_cast<double>(ph0) * 4294967296.0);
        }
        else
        {
            modalPhaseOff[idx] = 0u;
        }
    }

    modalMaxHarmonic = highest;
}

void WTOscillator::updateModalIncrements() noexcept
{
    modalIncsDirty = false;

    const float expPower = 1.0f + 0.75f * warpAmount;
    const float shiftHz = (warpAmount * warpAmount) * 1200.0f;
    const float shiftDt = (sr > 0.0) ? (shiftHz / static_cast<float>(sr)) : 0.0f;
    const bool isVocal = (warpMode == WarpVocal);

    float rawEnergy = 0.0f;
    float shapedEnergy = 0.0f;

    for (int k = 1; k <= kModalHarmonics; ++k)
    {
        float dtK = 0.0f;
        if (warpMode == WarpInharmonic)
            dtK = inc * std::pow(static_cast<float>(k), expPower);
        else if (warpMode == WarpFreqShift)
            dtK = inc * static_cast<float>(k) + shiftDt;
        else
            dtK = inc * static_cast<float>(k);

        const size_t idx = static_cast<size_t>(k - 1);
        const float amp = modalAmp[idx];

        if (dtK > 0.0f && dtK < 0.45f)
        {
            modalInc[idx] = static_cast<uint32_t>(static_cast<double>(dtK) * 4294967296.0);
            if (isVocal)
            {
                const float freqHz = dtK * static_cast<float>(sr);
                const float eff = amp * computeFormantGain(freqHz, warpAmount);
                modalEffAmp[idx] = eff;
                rawEnergy += amp * amp;
                shapedEnergy += eff * eff;
            }
            else
            {
                modalEffAmp[idx] = amp;
            }
        }
        else
        {
            modalInc[idx] = 0u;
            modalEffAmp[idx] = 0.0f;
        }
    }

    if (isVocal && shapedEnergy > 1.0e-9f)
    {
        const float makeup = std::clamp(std::sqrt(rawEnergy / shapedEnergy), 0.75f, 2.2f);
        for (int k = 0; k < modalMaxHarmonic; ++k)
            modalEffAmp[static_cast<size_t>(k)] *= makeup;
    }
}

void WTOscillator::updateControl()
{
    if (interpAmount <= 0.001f)
        smoothedPosition = targetPosition;
    else
        smoothedPosition += (targetPosition - smoothedPosition) * posSmoothCoef;

    const float fpos = smoothedPosition * static_cast<float>(WavetableData::kFrames - 1);
    const int newF0 = std::min(static_cast<int>(fpos), WavetableData::kFrames - 1);
    const int newF1 = std::min(newF0 + 1, WavetableData::kFrames - 1);
    const float rawFrac = fpos - static_cast<float>(newF0);

    float frac = 0.0f;
    if (interpAmount > 0.001f)
    {
        if (interpAmount < 0.5f)
        {
            const float width = std::max(0.02f, interpAmount * 2.0f);
            frac = std::clamp((rawFrac - 0.5f) / width + 0.5f, 0.0f, 1.0f);
        }
        else
        {
            const float s = (interpAmount - 0.5f) * 2.0f;
            const float smooth = rawFrac * rawFrac * (3.0f - 2.0f * rawFrac);
            frac = rawFrac + (smooth - rawFrac) * s;
        }
    }

    if (newF0 != cachedF0 || newF1 != cachedF1 || std::abs(frac - cachedFrac) > 1.0e-5f)
    {
        harmCycleDirty = true;
        hKeyDirty = true;
        stackDirty = true;
        combDirty = true;
    }

    cachedF0 = newF0;
    cachedF1 = newF1;
    cachedFrac = frac;
    refreshFramePointers();

    if (isModalWarp() && warpAmount > 0.001f)
    {
        updateModalSpectrum();
        if (modalIncsDirty)
            updateModalIncrements();
    }
}

inline float WTOscillator::readSampleFast(const float* data, float phase01) const noexcept
{
    constexpr int N = WavetableData::kSamples;
    const float x = phase01 * static_cast<float>(N);
    const int i1 = static_cast<int>(x);
    const float t = x - static_cast<float>(i1);
    const int i1m = i1 & (N - 1);
    const int i2 = (i1 + 1) & (N - 1);

    if (!highQuality)
        return data[i1m] + (data[i2] - data[i1m]) * t;

    const int i0 = (i1 - 1 + N) & (N - 1);
    const int i3 = (i1 + 2) & (N - 1);
    return hermite4(data[i0], data[i1m], data[i2], data[i3], t);
}

inline float WTOscillator::readSampleLinear(const float* data, float phase01) const noexcept
{
    constexpr int N = WavetableData::kSamples;
    const float x = phase01 * static_cast<float>(N);
    const int i1 = static_cast<int>(x);
    const float t = x - static_cast<float>(i1);
    const int i1m = i1 & (N - 1);
    const int i2 = (i1 + 1) & (N - 1);
    return data[i1m] + (data[i2] - data[i1m]) * t;
}

inline float WTOscillator::readDryMixFast(float phase01) const noexcept
{
    float s = readSampleFast(ptr0, phase01);
    if (cachedFrac > 0.0005f && ptr1 != nullptr && ptr1 != ptr0)
        s += (readSampleFast(ptr1, phase01) - s) * cachedFrac;
    return s;
}

inline float WTOscillator::readDryMixLinear(float phase01) const noexcept
{
    float s = readSampleLinear(ptr0, phase01);
    if (cachedFrac > 0.0005f && ptr1 != nullptr && ptr1 != ptr0)
        s += (readSampleLinear(ptr1, phase01) - s) * cachedFrac;
    return s;
}

inline float WTOscillator::readHarmCycleFast(const std::array<float, kHarmSize>& cycle, float phase01) const noexcept
{
    constexpr int N = kHarmSize;
    const float x = phase01 * static_cast<float>(N);
    const int i1 = static_cast<int>(x);
    const float t = x - static_cast<float>(i1);
    const int i1m = i1 & (N - 1);
    const int i2 = (i1 + 1) & (N - 1);

    if (!highQuality)
        return cycle[static_cast<size_t>(i1m)]
             + (cycle[static_cast<size_t>(i2)] - cycle[static_cast<size_t>(i1m)]) * t;

    const int i0 = (i1 - 1 + N) & (N - 1);
    const int i3 = (i1 + 2) & (N - 1);
    return hermite4(cycle[static_cast<size_t>(i0)],
                    cycle[static_cast<size_t>(i1m)],
                    cycle[static_cast<size_t>(i2)],
                    cycle[static_cast<size_t>(i3)],
                    t);
}

inline float WTOscillator::evalComb3x(float phase01, bool hq) const noexcept
{
    auto sampleAt = [this, hq] (float ph) noexcept -> float
    {
        const float w = wrapPhase01(ph);
        return hq ? readDryMixFast(w) : readDryMixLinear(w);
    };

    const float g  = combG;
    const float g2 = g * g;
    const float g3 = g2 * g;

    const float x0   = sampleAt(phase01);
    const float x1   = sampleAt(phase01 - combT1);
    const float x2   = sampleAt(phase01 - combT2);
    const float x3   = sampleAt(phase01 - combT3);
    const float x12  = sampleAt(phase01 - combT1 - combT2);
    const float x13  = sampleAt(phase01 - combT1 - combT3);
    const float x23  = sampleAt(phase01 - combT2 - combT3);
    const float x123 = sampleAt(phase01 - combT1 - combT2 - combT3);

    return x0 + g * (x1 + x2 + x3) + g2 * (x12 + x13 + x23) + g3 * x123;
}

float WTOscillator::processModalSample() noexcept
{
    if (modalIncsDirty)
        updateModalIncrements();

    const float* lut = getSinLut().data();
    float sum = 0.0f;

    for (int k = 0; k < modalMaxHarmonic; ++k)
    {
        const uint32_t dp = modalInc[static_cast<size_t>(k)];
        const float amp = modalEffAmp[static_cast<size_t>(k)];
        if (dp == 0u || amp <= 1.0e-5f)
            continue;

        const uint32_t p = modalPhase[static_cast<size_t>(k)] + dp;
        modalPhase[static_cast<size_t>(k)] = p;
        sum += amp * lookupSin(lut, p + modalPhaseOff[static_cast<size_t>(k)]);
    }

    return sum;
}

float WTOscillator::processSample()
{
    if (ptr0 == nullptr || (oneShot && oneShotFinished))
        return 0.0f;

    float s = 0.0f;

    if (isModalWarp() && warpAmount > 0.001f)
    {
        const float modal = processModalSample();
        if (warpAmount < 0.05f)
        {
            const float base = readDryMixFast(phase);
            const float blend = warpAmount * 20.0f;
            s = base + (modal - base) * blend;
        }
        else
        {
            s = modal;
        }
    }
    else if (warpMode == WarpHarmonicKey && warpAmount > 0.001f)
    {
        if (hKeyDirty || harmCycleDirty)
            refreshHarmonicKeyState();

        float out = 0.0f;
        if (hKeyW0 > 0.0005f)
        {
            const float sA = (hKeyH0 == 1)
                           ? readDryMixFast(phase)
                           : readHarmCycleFast(harmCycleA, wrapPhase01(phase * static_cast<float>(hKeyH0)));
            out += hKeyW0 * sA;
        }
        if (hKeyW1 > 0.0005f)
        {
            const float sB = readHarmCycleFast(harmCycleB, wrapPhase01(phase * static_cast<float>(hKeyH1)));
            out += hKeyW1 * sB;
        }

        s = softClipPeak(out);
    }
    else if (warpMode == WarpStackOctavePlus && warpAmount > 0.001f)
    {
        if (octPtr0 == nullptr)
            refreshOctavePointers();

        const float base = readDryMixFast(phase);
        float oct = 0.0f;
        if (octPtr0 != nullptr && inc * 2.0f < 0.48f)
        {
            const float octPh = wrapPhase01(phase * 2.0f);
            oct = readSampleFast(octPtr0, octPh);
            if (cachedFrac > 0.0005f && octPtr1 != nullptr && octPtr1 != octPtr0)
                oct += (readSampleFast(octPtr1, octPh) - oct) * cachedFrac;
        }

        const float baseGain = 1.0f - 0.28f * warpAmount;
        const float octGain  = 0.72f * warpAmount;
        const float norm = 1.0f / std::sqrt(baseGain * baseGain + octGain * octGain);
        s = (base * baseGain + oct * octGain) * norm;
    }
    else if (warpMode == WarpStackHarmonicPlus && warpAmount > 0.001f)
    {
        if (stackDirty || harmCycleDirty)
            refreshStackHarmonicState();

        const float base = readDryMixFast(phase);
        float harm = 0.0f;
        if (harmW0 > 0.0005f)
            harm += harmW0 * readHarmCycleFast(harmCycleA, wrapPhase01(phase * static_cast<float>(harmH0)));
        if (harmW1 > 0.0005f)
            harm += harmW1 * readHarmCycleFast(harmCycleB, wrapPhase01(phase * static_cast<float>(harmH1)));

        s = softClipPeak((base + (stackFadeIn * 0.85f) * harm) * stackMixScale);
    }
    else if (warpMode == WarpComb3x && warpAmount > 0.001f)
    {
        if (combDirty)
            refreshComb3xCalibration();

        s = softClipPeak((evalComb3x(phase, true) - combDc) * combGain);
    }
    else if (warpMode == WarpNoise && warpAmount > 0.001f)
    {
        noiseState ^= noiseState << 13;
        noiseState ^= noiseState >> 17;
        noiseState ^= noiseState << 5;
        const float white = static_cast<float>(static_cast<int32_t>(noiseState)) * (1.0f / 2147483648.0f);
        noiseLp += 0.35f * (white - noiseLp);
        const float p = wrapPhase01(phase + 0.28f * warpAmount * noiseLp);
        s = readDryMixFast(p);
    }
    else
    {
        float p = phase;
        if (warpMode == WarpPhasePM && warpAmount > 0.001f)
        {
            const float fb = 0.5f * (pmPrev0 + pmPrev1);
            p = warpPhase(phase, WarpPhasePM, warpAmount, fb);
        }
        else if (warpMode != WarpOff && warpMode != WarpFold && warpAmount > 0.001f)
        {
            p = warpPhase(phase, warpMode, warpAmount);
        }

        s = readDryMixFast(p);
        s = applySampleWarp(s, warpMode, warpAmount);

        pmPrev1 = pmPrev0;
        pmPrev0 = s;
    }

    phase += inc;
    if (oneShot)
    {
        if (phase >= 1.0f)
        {
            phase = 1.0f;
            oneShotFinished = true;
        }
    }
    else if (phase >= 1.0f)
    {
        phase -= std::floor(phase);
    }

    return s;
}

void WTOscillator::process(float* outL, float* outR, int numSamples)
{
    if (!wavetable)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            outL[i] = 0.0f;
            outR[i] = 0.0f;
        }
        return;
    }

    updateControl();

    for (int i = 0; i < numSamples; ++i)
    {
        if ((i & 15) == 0 && i > 0)
            updateControl();

        const float s = processSample();
        outL[i] = s;
        outR[i] = s;
    }
}

} // namespace wavetable
