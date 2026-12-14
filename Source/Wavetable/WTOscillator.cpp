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

    constexpr int kHarmMaxBins = WTOscillator::kHarmSize / 2 - 1; // 127 bins
    constexpr int kHarmMip = 3; // mip 3 soporta hasta 128 armonicos sin aliasing en kHarmSize=256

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

    inline float nextBipolarNoise(uint32_t& state) noexcept
    {
        uint32_t x = state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state = (x != 0u) ? x : 0x6D2B79F5u;
        return static_cast<float>(static_cast<int32_t>(state)) * (1.0f / 2147483648.0f);
    }

    void buildBandLimitedCycleFromSpectrum(const std::array<float, WTOscillator::kHarmSize * 2>& fwdSpec,
                                           float rawEnergy,
                                           int mult,
                                           float inc,
                                           bool isStackFilter,
                                           float* dstCycle) noexcept
    {
        std::array<float, WTOscillator::kHarmSize * 2> work {};

        // Eliminar DC y Nyquist; mantener solo parciales por debajo de Nyquist del multiplo
        work[0] = 0.0f;
        work[1] = 0.0f;

        float keptEnergy = 0.0f;
        const float fMult = static_cast<float>(std::max(1, mult));
        const float nyqLimit = 0.44f;
        const float taperStart = 0.36f;

        for (int k = 1; k <= kHarmMaxBins; ++k)
        {
            const float normFreq = static_cast<float>(k) * fMult * inc;
            if (normFreq >= nyqLimit)
                break;

            float gain = 1.0f;
            if (normFreq > taperStart)
            {
                const float u = (normFreq - taperStart) / (nyqLimit - taperStart);
                gain = 0.5f * (1.0f + std::cos(juce::MathConstants<float>::pi * u));
            }

            if (isStackFilter && k > 10)
            {
                // Preserva intactos los 10 primeros parciales definitorios de la onda
                // y suaviza los parciales superiores para fundirse con la fundamental 1x
                const float excess = static_cast<float>(k - 10) / 10.0f;
                gain /= (1.0f + excess * excess);
            }

            const size_t reIdx = static_cast<size_t>(2 * k);
            const size_t imIdx = reIdx + 1u;
            const float re = fwdSpec[reIdx] * gain;
            const float im = fwdSpec[imIdx] * gain;
            work[reIdx] = re;
            work[imIdx] = im;
            keptEnergy += re * re + im * im;
        }

        const float maxMakeup = isStackFilter ? 2.4f : 3.5f;
        const float eq = (keptEnergy > 1.0e-10f && rawEnergy > 1.0e-10f)
                           ? std::clamp(std::sqrt(rawEnergy / keptEnergy), 0.5f, maxMakeup)
                           : 1.0f;

        if (std::abs(eq - 1.0f) > 1.0e-4f)
        {
            for (int k = 1; k <= kHarmMaxBins; ++k)
            {
                const size_t reIdx = static_cast<size_t>(2 * k);
                const size_t imIdx = reIdx + 1u;
                work[reIdx] *= eq;
                work[imIdx] *= eq;
            }
        }

        getHarmFft().performRealOnlyInverseTransform(work.data());
        for (int i = 0; i < WTOscillator::kHarmSize; ++i)
            dstCycle[i] = work[static_cast<size_t>(i)];
    }

    template <typename ReadFn>
    inline float evalComb3xCore(ReadFn&& readFn, float p, float g, float t1, float t2, float t3) noexcept
    {
        auto rd = [&readFn](float ph) noexcept -> float
        {
            float w = ph - std::floor(ph);
            if (w < 0.0f)
                w += 1.0f;
            return readFn(w);
        };

        const float g2 = g * g;
        const float g3 = g2 * g;

        const float y = rd(p)
            + g  * (rd(p - t1) + rd(p - t2) + rd(p - t3))
            + g2 * (rd(p - t1 - t2) + rd(p - t1 - t3) + rd(p - t2 - t3))
            + g3 *  rd(p - t1 - t2 - t3);
        return y;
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

void WTOscillator::renderPreviewWave(const float* srcWave, int srcSamples,
                                     int mode, float amt,
                                     float* dstWave, int dstSamples) noexcept
{
    if (srcWave == nullptr || dstWave == nullptr || srcSamples <= 0 || dstSamples <= 0)
        return;

    auto readSrc = [srcWave, srcSamples](float ph) noexcept -> float
    {
        float w = ph - std::floor(ph);
        if (w < 0.0f)
            w += 1.0f;
        const float x = w * static_cast<float>(srcSamples);
        const int i0 = static_cast<int>(x) % srcSamples;
        const int i1 = (i0 + 1) % srcSamples;
        const float frac = x - std::floor(x);
        return srcWave[i0] + (srcWave[i1] - srcWave[i0]) * frac;
    };

    if (mode == WarpOff || amt <= 0.001f)
    {
        for (int i = 0; i < dstSamples; ++i)
            dstWave[i] = readSrc(static_cast<float>(i) / static_cast<float>(dstSamples));
        return;
    }

    // Modos modales aditivos (Inharmonic, Freq Shift, Vocal)
    if (mode == WarpInharmonic || mode == WarpFreqShift || mode == WarpVocal)
    {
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
            phOff[idx] = (mag > 1.0e-5f) ? std::atan2(re, -im) : 0.0f;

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
                const float base = readSrc(static_cast<float>(i) / static_cast<float>(dstSamples));
                dstWave[i] = base + (dstWave[i] - base) * blend;
            }
        }
        return;
    }

    // Harmonic Key (11) y Stack Harmonic+ (13)
    if (mode == WarpHarmonicKey || mode == WarpStackHarmonicPlus)
    {
        constexpr float kPreviewInc = 110.0f / 44100.0f;
        std::array<float, kHarmSize * 2> fwdSpec {};
        for (int i = 0; i < kHarmSize; ++i)
            fwdSpec[static_cast<size_t>(i)] = readSrc(static_cast<float>(i) / static_cast<float>(kHarmSize));

        getHarmFft().performRealOnlyForwardTransform(fwdSpec.data(), true);

        float rawEnergy = 0.0f;
        for (int k = 1; k <= kHarmMaxBins; ++k)
        {
            const float re = fwdSpec[static_cast<size_t>(2 * k)];
            const float im = fwdSpec[static_cast<size_t>(2 * k + 1)];
            rawEnergy += re * re + im * im;
        }

        const int maxHarm = 8;
        std::array<float, kHarmSize> cycBase {};
        std::array<float, kHarmSize> cyc0 {};
        std::array<float, kHarmSize> cyc1 {};

        auto readCyc = [](const std::array<float, kHarmSize>& cyc, float ph) noexcept -> float
        {
            float w = ph - std::floor(ph);
            if (w < 0.0f)
                w += 1.0f;
            const float x = w * static_cast<float>(kHarmSize);
            const int i0 = static_cast<int>(x) & (kHarmSize - 1);
            const int i1 = (i0 + 1) & (kHarmSize - 1);
            const float f = x - std::floor(x);
            return cyc[static_cast<size_t>(i0)] + (cyc[static_cast<size_t>(i1)] - cyc[static_cast<size_t>(i0)]) * f;
        };

        if (mode == WarpHarmonicKey)
        {
            const float pos = amt * static_cast<float>(maxHarm - 1);
            const int step = std::min(static_cast<int>(pos), maxHarm - 2);
            const float frac = pos - static_cast<float>(step);
            const int h0 = 1 + step;
            const int h1 = std::min(h0 + 1, maxHarm);
            const float u = std::clamp((frac - 0.30f) / 0.40f, 0.0f, 1.0f);
            const float t = u * u * (3.0f - 2.0f * u);
            const float c = std::cos(t * juce::MathConstants<float>::halfPi);
            const float s = std::sin(t * juce::MathConstants<float>::halfPi);

            buildBandLimitedCycleFromSpectrum(fwdSpec, rawEnergy, h0, kPreviewInc, false, cyc0.data());
            if (h1 != h0)
                buildBandLimitedCycleFromSpectrum(fwdSpec, rawEnergy, h1, kPreviewInc, false, cyc1.data());

            const float dryBlend = (amt < 0.05f) ? (amt * 20.0f) : 1.0f;
            for (int i = 0; i < dstSamples; ++i)
            {
                const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
                const float y0 = readCyc(cyc0, ph * static_cast<float>(h0));
                const float y = (h1 != h0 && t > 0.0005f)
                                    ? (c * y0 + s * readCyc(cyc1, ph * static_cast<float>(h1)))
                                    : y0;
                if (dryBlend < 0.9999f)
                {
                    const float base = readSrc(ph);
                    dstWave[i] = softClipPeak(base + (y - base) * dryBlend);
                }
                else
                {
                    dstWave[i] = softClipPeak(y);
                }
            }
            return;
        }

        // Stack Harmonic+ (13)
        float stackPresence = 1.0f;
        int h0 = 2;
        int h1 = 2;
        float t = 0.0f;

        if (amt <= 0.08f)
        {
            stackPresence = std::sin(std::clamp((amt - 0.001f) / 0.079f, 0.0f, 1.0f)
                                     * juce::MathConstants<float>::halfPi);
        }
        else
        {
            const float normW = std::clamp((amt - 0.08f) / 0.92f, 0.0f, 1.0f);
            const float pos = normW * static_cast<float>(maxHarm - 2);
            const int step = std::min(static_cast<int>(pos), maxHarm - 3);
            const float frac = pos - static_cast<float>(step);
            h0 = 2 + step;
            h1 = std::min(h0 + 1, maxHarm);
            constexpr float kEdge = 0.37f;
            const float u = std::clamp((frac - kEdge) / (1.0f - 2.0f * kEdge), 0.0f, 1.0f);
            t = u * u * (3.0f - 2.0f * u);
        }

        const float c = std::cos(t * juce::MathConstants<float>::halfPi);
        const float s = std::sin(t * juce::MathConstants<float>::halfPi);
        const float effH = static_cast<float>(h0) + static_cast<float>(h1 - h0) * t;
        const float effWeight = stackPresence * (0.76f / std::pow(0.5f * effH, 0.38f));
        const float invNorm = 1.0f / std::sqrt(1.0f + effWeight * effWeight);
        const float dryBlend = (amt < 0.04f) ? std::clamp((amt - 0.001f) / 0.039f, 0.0f, 1.0f) : 1.0f;

        buildBandLimitedCycleFromSpectrum(fwdSpec, rawEnergy, 1, kPreviewInc, false, cycBase.data());
        buildBandLimitedCycleFromSpectrum(fwdSpec, rawEnergy, h0, kPreviewInc, true, cyc0.data());
        if (h1 != h0)
            buildBandLimitedCycleFromSpectrum(fwdSpec, rawEnergy, h1, kPreviewInc, true, cyc1.data());

        for (int i = 0; i < dstSamples; ++i)
        {
            const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
            const float base = readCyc(cycBase, ph);
            const float y0 = readCyc(cyc0, ph * static_cast<float>(h0));
            const float stack = (h1 != h0 && t > 0.0005f)
                                    ? (c * y0 + s * readCyc(cyc1, ph * static_cast<float>(h1)))
                                    : y0;
            float out = (base + effWeight * stack) * invNorm;
            if (dryBlend < 0.9999f)
            {
                const float raw = readSrc(ph);
                out = raw + (out - raw) * dryBlend;
            }
            dstWave[i] = softClipPeak(out);
        }
        return;
    }

    // Stack Octave+ (12)
    if (mode == WarpStackOctavePlus)
    {
        const float mix = (amt < 0.08f)
                              ? std::sin(std::clamp(amt / 0.08f, 0.0f, 1.0f) * juce::MathConstants<float>::halfPi)
                              : 1.0f;
        const float stackGain = 0.78f * mix;
        const float invNorm = 1.0f / std::sqrt(1.0f + stackGain * stackGain);
        const float phShift = 0.5f * amt;

        for (int i = 0; i < dstSamples; ++i)
        {
            const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
            const float base = readSrc(ph);
            const float oct  = readSrc(ph * 2.0f + phShift);
            dstWave[i] = softClipPeak((base + stackGain * oct) * invNorm);
        }
        return;
    }

    // Comb 3x (14)
    if (mode == WarpComb3x)
    {
        const float g = 0.65f * std::min(1.0f, amt * 1.4f);
        const float baseDelay = 0.03f + 0.44f * amt;
        const float t1 = baseDelay;
        const float t2 = std::fmod(baseDelay * 1.6180339f, 1.0f);
        const float t3 = std::fmod(baseDelay * 2.4142135f, 1.0f);

        float rawSum = 0.0f, rawSq = 0.0f;
        float combSum = 0.0f, combSq = 0.0f;
        for (int i = 0; i < 64; ++i)
        {
            const float ph = static_cast<float>(i) / 64.0f;
            const float r = readSrc(ph);
            const float c = evalComb3xCore(readSrc, ph, g, t1, t2, t3);
            rawSum += r;
            rawSq  += r * r;
            combSum += c;
            combSq  += c * c;
        }
        const float rMean = rawSum * (1.0f / 64.0f);
        const float cMean = combSum * (1.0f / 64.0f);
        const float rVar  = std::max(1.0e-8f, rawSq * (1.0f / 64.0f) - rMean * rMean);
        const float cVar  = std::max(1.0e-8f, combSq * (1.0f / 64.0f) - cMean * cMean);
        const float scale = std::clamp(std::sqrt(rVar / cVar), 0.12f, 8.0f);

        for (int i = 0; i < dstSamples; ++i)
        {
            const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
            const float c = evalComb3xCore(readSrc, ph, g, t1, t2, t3);
            dstWave[i] = softClipPeak((c - cMean) * scale + rMean);
        }
        return;
    }

    // Noise (15)
    if (mode == WarpNoise)
    {
        uint32_t rng = 0x9E3779B9u;
        float lp = 0.0f;
        const float nMix = 0.28f * amt;
        const float dMix = 1.0f - nMix;
        const float invNorm = 1.0f / std::sqrt(dMix * dMix + nMix * nMix);
        const float jit = 0.035f * amt * amt;

        for (int i = 0; i < dstSamples; ++i)
        {
            const float n = nextBipolarNoise(rng);
            lp += 0.35f * (n - lp);
            const float ph = static_cast<float>(i) / static_cast<float>(dstSamples);
            const float base = readSrc(ph + jit * lp);
            dstWave[i] = softClipPeak((base * dMix + lp * nMix) * invNorm);
        }
        return;
    }

    // Fallback de fase / amplitud estandar (modos 1..4, 7..9)
    float pm0 = 0.0f, pm1 = 0.0f;
    for (int i = 0; i < dstSamples; ++i)
    {
        const float p0 = static_cast<float>(i) / static_cast<float>(dstSamples);
        const float p  = warpPhase(p0, mode, amt, 0.5f * (pm0 + pm1));
        float s = readSrc(p);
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
    harmCacheDirty = true;
    lastHarmWt = nullptr;
    lastHarmMode = -1;
    lastBuiltH0 = -1;
    lastBuiltH1 = -1;
    lastBuiltBase = false;
    combCacheDirty = true;

    const uintptr_t addr = reinterpret_cast<uintptr_t>(this);
    noiseState = static_cast<uint32_t>((addr ^ (addr >> 17)) | 1u) ^ 0xA511E9B3u;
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
        harmCacheDirty = true;
        combCacheDirty = true;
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
        harmCacheDirty = true;
        combCacheDirty = true;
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
        harmCacheDirty = true;
        combCacheDirty = true;
        if (!wasModal && isModalWarp())
        {
            syncModalPhasesFromMaster();
            updateModalSpectrum();
        }
    }
}

void WTOscillator::setWarpAmount(float amt)
{
    const float clamped = std::clamp(amt, 0.0f, 1.0f);
    if (std::abs(warpAmount - clamped) > 1.0e-5f)
    {
        warpAmount = clamped;
        modalIncsDirty = true;
        harmCacheDirty = true;
        combCacheDirty = true;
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
        harmCacheDirty = true;
    }

    if (wavetable)
    {
        float bwFactor = 1.0f;
        switch (warpMode)
        {
            case WarpBendPlus:
            case WarpBendMinus:       bwFactor = 1.0f + 2.5f * warpAmount; break;
            case WarpSync:            bwFactor = 1.0f + 7.0f * warpAmount; break;
            case WarpSqueeze:         bwFactor = 1.0f + 5.0f * warpAmount; break;
            case WarpFold:            bwFactor = 1.0f + 4.0f * warpAmount; break;
            case WarpMirror:          bwFactor = 1.0f / std::max(0.5f, 1.0f - 0.5f * warpAmount); break;
            case WarpPhasePM:         bwFactor = 1.0f + 4.0f * warpAmount; break;
            case WarpStackOctavePlus: bwFactor = (warpAmount > 0.001f) ? 2.0f : 1.0f; break;
            case WarpNoise:           bwFactor = 1.0f + 2.0f * warpAmount; break;
            default: break;
        }
        const float hz = inc * static_cast<float>(sr) * bwFactor;
        const int newMip = WavetableData::mipForFrequency(hz, static_cast<float>(sr));
        if (newMip != currentMip)
        {
            currentMip = newMip;
            combCacheDirty = true;
            refreshFramePointers();
        }
    }
}

void WTOscillator::resetPhase(float phase01)
{
    phase = phase01 - std::floor(phase01);
    oneShotFinished = false;
    pmPrev0 = 0.0f;
    pmPrev1 = 0.0f;
    smoothedPosition = targetPosition;
    noiseLp = 0.0f;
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

void WTOscillator::updateHarmonicCycles() noexcept
{
    harmCacheDirty = false;
    if (!wavetable)
        return;

    const float safeInc = (inc > 1.0e-5f) ? inc : (110.0f / static_cast<float>(std::max(1.0, sr)));
    const int maxHarm = std::clamp(static_cast<int>(std::floor(0.22f / safeInc)), 2, 8);
    const bool isStack = (warpMode == WarpStackHarmonicPlus);

    if (isStack)
    {
        float stackPresence = 1.0f;
        int h0 = 2;
        int h1 = 2;
        float t = 0.0f;

        if (warpAmount <= 0.08f)
        {
            stackPresence = std::sin(std::clamp((warpAmount - 0.001f) / 0.079f, 0.0f, 1.0f)
                                     * juce::MathConstants<float>::halfPi);
        }
        else if (maxHarm > 2)
        {
            const float normW = std::clamp((warpAmount - 0.08f) / 0.92f, 0.0f, 1.0f);
            const float pos = normW * static_cast<float>(maxHarm - 2);
            const int step = std::min(static_cast<int>(pos), maxHarm - 3);
            const float frac = pos - static_cast<float>(step);
            h0 = 2 + step;
            h1 = std::min(h0 + 1, maxHarm);
            constexpr float kEdge = 0.37f;
            const float u = std::clamp((frac - kEdge) / (1.0f - 2.0f * kEdge), 0.0f, 1.0f);
            t = u * u * (3.0f - 2.0f * u);
        }

        harmH0 = h0;
        harmH1 = h1;
        harmBlend = t;
        harmCos = std::cos(t * juce::MathConstants<float>::halfPi);
        harmSin = std::sin(t * juce::MathConstants<float>::halfPi);

        const float effH = static_cast<float>(h0) + static_cast<float>(h1 - h0) * t;
        harmEffWeight = stackPresence * (0.76f / std::pow(0.5f * effH, 0.38f));
        harmInvNorm = 1.0f / std::sqrt(1.0f + harmEffWeight * harmEffWeight);
    }
    else
    {
        const float pos = warpAmount * static_cast<float>(maxHarm - 1);
        const int step = std::min(static_cast<int>(pos), maxHarm - 2);
        const float frac = pos - static_cast<float>(step);
        const int h0 = 1 + step;
        const int h1 = std::min(h0 + 1, maxHarm);
        const float u = std::clamp((frac - 0.30f) / 0.40f, 0.0f, 1.0f);
        const float t = u * u * (3.0f - 2.0f * u);

        harmH0 = h0;
        harmH1 = h1;
        harmBlend = t;
        harmCos = std::cos(t * juce::MathConstants<float>::halfPi);
        harmSin = std::sin(t * juce::MathConstants<float>::halfPi);
        harmEffWeight = 0.0f;
        harmInvNorm = 1.0f;
    }

    const bool frameChanged = (lastHarmWt != wavetable.get()
                               || lastHarmMode != warpMode
                               || lastHarmF0 != cachedF0
                               || lastHarmF1 != cachedF1
                               || lastHarmSpectral != spectralMode
                               || std::abs(cachedFrac - lastHarmFrac) >= 0.002f
                               || lastHarmInc <= 0.0f
                               || std::abs(safeInc - lastHarmInc) > lastHarmInc * 0.015f);

    const bool needH0 = frameChanged || (harmH0 != lastBuiltH0);
    const bool needH1 = (harmH1 != harmH0) && (frameChanged || (harmH1 != lastBuiltH1));
    const bool needBase = isStack && (frameChanged || !lastBuiltBase);

    if (!needH0 && !needH1 && !needBase)
        return;

    lastHarmWt = wavetable.get();
    lastHarmMode = warpMode;
    lastHarmF0 = cachedF0;
    lastHarmF1 = cachedF1;
    lastHarmFrac = cachedFrac;
    lastHarmSpectral = spectralMode;
    lastHarmInc = safeInc;

    constexpr int kStride = WavetableData::kSamples / kHarmSize;
    const float* f0 = spectralMode ? wavetable->spectralFrame(cachedF0, kHarmMip)
                                   : wavetable->frame(cachedF0, kHarmMip);
    const float* f1 = spectralMode ? wavetable->spectralFrame(cachedF1, kHarmMip)
                                   : wavetable->frame(cachedF1, kHarmMip);

    std::array<float, kHarmSize * 2> fwdSpec {};
    const bool doMix = (cachedFrac > 0.0005f && f1 != nullptr && f1 != f0);
    for (int i = 0; i < kHarmSize; ++i)
    {
        const int idx = i * kStride;
        const float s0 = f0[idx];
        fwdSpec[static_cast<size_t>(i)] = doMix ? (s0 + (f1[idx] - s0) * cachedFrac) : s0;
    }

    getHarmFft().performRealOnlyForwardTransform(fwdSpec.data(), true);

    float rawEnergy = 0.0f;
    for (int k = 1; k <= kHarmMaxBins; ++k)
    {
        const float re = fwdSpec[static_cast<size_t>(2 * k)];
        const float im = fwdSpec[static_cast<size_t>(2 * k + 1)];
        rawEnergy += re * re + im * im;
    }

    if (needBase)
    {
        buildBandLimitedCycleFromSpectrum(fwdSpec, rawEnergy, 1, safeInc, false, stackBaseCycle.data());
        lastBuiltBase = true;
    }
    else if (!isStack)
    {
        lastBuiltBase = false;
    }

    if (needH0)
    {
        buildBandLimitedCycleFromSpectrum(fwdSpec, rawEnergy, harmH0, safeInc, isStack, harmCycle0.data());
        lastBuiltH0 = harmH0;
    }

    if (needH1)
    {
        buildBandLimitedCycleFromSpectrum(fwdSpec, rawEnergy, harmH1, safeInc, isStack, harmCycle1.data());
        lastBuiltH1 = harmH1;
    }
    else if (harmH1 == harmH0)
    {
        lastBuiltH1 = harmH1;
    }
}

void WTOscillator::updateCombStats() noexcept
{
    combCacheDirty = false;
    if (ptr0 == nullptr)
        return;

    combG = 0.65f * std::min(1.0f, warpAmount * 1.4f);
    const float baseDelay = 0.03f + 0.44f * warpAmount;
    combT1 = baseDelay;
    combT2 = std::fmod(baseDelay * 1.6180339f, 1.0f);
    combT3 = std::fmod(baseDelay * 2.4142135f, 1.0f);

    auto readDry = [this](float ph) noexcept -> float
    {
        return readMorphed(ph);
    };

    float rawSum = 0.0f, rawSq = 0.0f;
    float cSum = 0.0f, cSq = 0.0f;
    for (int i = 0; i < 64; ++i)
    {
        const float ph = static_cast<float>(i) / 64.0f;
        const float r = readDry(ph);
        const float c = evalComb3xCore(readDry, ph, combG, combT1, combT2, combT3);
        rawSum += r;
        rawSq  += r * r;
        cSum   += c;
        cSq    += c * c;
    }

    combRawMean = rawSum * (1.0f / 64.0f);
    combMean = cSum * (1.0f / 64.0f);
    const float rVar = std::max(1.0e-8f, rawSq * (1.0f / 64.0f) - combRawMean * combRawMean);
    const float cVar = std::max(1.0e-8f, cSq * (1.0f / 64.0f) - combMean * combMean);
    combScale = std::clamp(std::sqrt(rVar / cVar), 0.12f, 8.0f);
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

    if (newF0 != cachedF0 || newF1 != cachedF1 || std::abs(frac - cachedFrac) > 0.0005f)
    {
        cachedF0 = newF0;
        cachedF1 = newF1;
        cachedFrac = frac;
        harmCacheDirty = true;
        combCacheDirty = true;
    }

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

inline float WTOscillator::readMorphed(float phase01) const noexcept
{
    float p = phase01 - std::floor(phase01);
    if (p < 0.0f)
        p += 1.0f;

    float s = readSampleFast(ptr0, p);
    if (cachedFrac > 0.0005f && ptr1 != nullptr && ptr1 != ptr0)
        s += (readSampleFast(ptr1, p) - s) * cachedFrac;
    return s;
}

inline float WTOscillator::readHarmonic(const float* cycle, float phase01) const noexcept
{
    float p = phase01 - std::floor(phase01);
    if (p < 0.0f)
        p += 1.0f;

    const float x = p * static_cast<float>(kHarmSize);
    const int i1 = static_cast<int>(x);
    const float t = x - static_cast<float>(i1);
    const int i1m = i1 & (kHarmSize - 1);
    const int i2 = (i1 + 1) & (kHarmSize - 1);

    if (!highQuality)
        return cycle[i1m] + (cycle[i2] - cycle[i1m]) * t;

    const int i0 = (i1 - 1 + kHarmSize) & (kHarmSize - 1);
    const int i3 = (i1 + 2) & (kHarmSize - 1);
    return hermite4(cycle[i0], cycle[i1m], cycle[i2], cycle[i3], t);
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

float WTOscillator::processHarmonicKeySample() noexcept
{
    if (harmCacheDirty)
        updateHarmonicCycles();

    const float y0 = readHarmonic(harmCycle0.data(), phase * static_cast<float>(harmH0));
    float y = y0;
    if (harmH1 != harmH0 && harmBlend > 0.0005f)
    {
        const float y1 = readHarmonic(harmCycle1.data(), phase * static_cast<float>(harmH1));
        y = harmCos * y0 + harmSin * y1;
    }

    if (warpAmount < 0.05f)
    {
        const float base = readMorphed(phase);
        const float blend = warpAmount * 20.0f;
        return softClipPeak(base + (y - base) * blend);
    }

    return softClipPeak(y);
}

float WTOscillator::processStackHarmonicSample() noexcept
{
    if (harmCacheDirty)
        updateHarmonicCycles();

    const float base = readHarmonic(stackBaseCycle.data(), phase);
    const float y0 = readHarmonic(harmCycle0.data(), phase * static_cast<float>(harmH0));
    float stack = y0;
    if (harmH1 != harmH0 && harmBlend > 0.0005f)
    {
        const float y1 = readHarmonic(harmCycle1.data(), phase * static_cast<float>(harmH1));
        stack = harmCos * y0 + harmSin * y1;
    }

    float out = (base + harmEffWeight * stack) * harmInvNorm;
    if (warpAmount < 0.04f)
    {
        const float raw = readMorphed(phase);
        const float blend = std::clamp((warpAmount - 0.001f) / 0.039f, 0.0f, 1.0f);
        out = raw + (out - raw) * blend;
    }

    return softClipPeak(out);
}

float WTOscillator::processStackOctaveSample() noexcept
{
    const float mix = (warpAmount < 0.08f)
                          ? std::sin(std::clamp(warpAmount / 0.08f, 0.0f, 1.0f) * juce::MathConstants<float>::halfPi)
                          : 1.0f;
    const float stackGain = 0.78f * mix;
    const float invNorm = 1.0f / std::sqrt(1.0f + stackGain * stackGain);
    const float phShift = 0.5f * warpAmount;

    const float base = readMorphed(phase);
    const float oct  = readMorphed(phase * 2.0f + phShift);
    return softClipPeak((base + stackGain * oct) * invNorm);
}

float WTOscillator::processComb3xSample() noexcept
{
    if (combCacheDirty)
        updateCombStats();

    auto readDry = [this](float ph) noexcept -> float
    {
        return readMorphed(ph);
    };

    const float rawComb = evalComb3xCore(readDry, phase, combG, combT1, combT2, combT3);
    return softClipPeak((rawComb - combMean) * combScale + combRawMean);
}

float WTOscillator::processNoiseWarpSample() noexcept
{
    const float n = nextBipolarNoise(noiseState);
    noiseLp += 0.35f * (n - noiseLp);

    const float nMix = 0.28f * warpAmount;
    const float dMix = 1.0f - nMix;
    const float invNorm = 1.0f / std::sqrt(dMix * dMix + nMix * nMix);
    const float jit = 0.035f * warpAmount * warpAmount * noiseLp;

    const float base = readMorphed(phase + jit);
    return softClipPeak((base * dMix + noiseLp * nMix) * invNorm);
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
            const float base = readMorphed(phase);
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
        s = processHarmonicKeySample();
    }
    else if (warpMode == WarpStackHarmonicPlus && warpAmount > 0.001f)
    {
        s = processStackHarmonicSample();
    }
    else if (warpMode == WarpStackOctavePlus && warpAmount > 0.001f)
    {
        s = processStackOctaveSample();
    }
    else if (warpMode == WarpComb3x && warpAmount > 0.001f)
    {
        s = processComb3xSample();
    }
    else if (warpMode == WarpNoise && warpAmount > 0.001f)
    {
        s = processNoiseWarpSample();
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

        s = readMorphed(p);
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
