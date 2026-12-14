#include "WTOscillator.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <atomic>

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

    uint32_t nextSpiritSeed() noexcept
    {
        static std::atomic<uint32_t> counter { 0x13579BDFu };
        uint32_t z = counter.fetch_add(0x9E3779B9u, std::memory_order_relaxed);
        z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
        z = (z ^ (z >> 13)) * 0xC2B2AE35u;
        z = z ^ (z >> 16);
        return (z != 0u) ? z : 0x9E3779B9u;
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

float WTOscillator::computeHarmonicKeyGain(int harmonicIndex, float fundHz, float amt01) noexcept
{
    // Filtro armonico resonante suave con key tracking (sin aislar parciales disonantes)
    const float safeFund = std::max(20.0f, fundHz);
    const float octFromC4 = std::clamp(std::log2(safeFund / 261.6256f), -3.0f, 3.0f);
    const float maxCutoffK = std::clamp(18.0f * std::exp2(-0.28f * octFromC4), 6.0f, 30.0f);

    const float a = std::clamp(amt01, 0.0f, 1.0f);
    const float k = static_cast<float>(harmonicIndex);

    // Barrido continuo desde los primeros armonicos hasta maxCutoffK
    const float cutoffK = 1.4f + (a * a * 0.65f + a * 0.35f) * (maxCutoffK - 1.4f);
    const float widthK = std::max(1.25f, 0.30f * cutoffK);

    // Paso bajo suave de 2 polos en el dominio armonico (conserva la fundamental y cuerpo)
    const float ratio = k / cutoffK;
    const float lp = 1.0f / (1.0f + ratio * ratio * ratio * ratio);

    // Pico resonante ancho y musical alrededor de cutoffK
    const float dist = (k - cutoffK) / widthK;
    const float resPeak = (1.15f * a) / (1.0f + dist * dist);

    // Enfasis suave en octavas y quintas naturales (k = 1, 2, 3, 4, 6, 8...) sin suprimir el resto
    const float anchor = (harmonicIndex == 1) ? 0.55f : 0.12f;
    const float shaped = std::max(anchor, lp * 0.85f + resPeak);

    // Transicion limpia desde ganancia unitaria en amt -> 0
    return 1.0f + (shaped - 1.0f) * std::min(1.0f, a * 2.5f);
}

float WTOscillator::computeComb3xGain(int harmonicIndex, float amt01) noexcept
{
    const float a = std::clamp(amt01, 0.0f, 1.0f);
    const float g = 0.62f * std::pow(a, 0.65f);
    if (g <= 1.0e-4f)
        return 1.0f;

    const float tau1 = 0.025f + 0.445f * a;
    const float tau2 = tau1 * 1.498f;
    const float tau3 = tau1 * 2.236f;
    const float k = static_cast<float>(harmonicIndex);

    auto stageMag = [g, k](float tau) noexcept
    {
        const float theta = juce::MathConstants<float>::twoPi * k * tau;
        const float denomSq = std::max(1.0e-4f, 1.0f + g * g - 2.0f * g * std::cos(theta));
        return (1.0f - g) / std::sqrt(denomSq);
    };

    const float m = stageMag(tau1) * stageMag(tau2) * stageMag(tau3);
    return std::clamp(0.14f + 0.86f * m, 0.14f, 1.25f);
}

void WTOscillator::renderModalPreview(const float* srcWave, int srcSamples,
                                      int mode, float amt,
                                      float* dstWave, int dstSamples) noexcept
{
    if (srcWave == nullptr || dstWave == nullptr || srcSamples <= 0 || dstSamples <= 0)
        return;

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
    const bool hasAmpShape = (mode == WarpVocal || mode == WarpHarmonicKey || mode == WarpComb3x);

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

        if (hasAmpShape)
        {
            float gain = 1.0f;
            if (mode == WarpVocal)
                gain = computeFormantGain(static_cast<float>(k) * kPreviewRefHz, amt);
            else if (mode == WarpHarmonicKey)
                gain = computeHarmonicKeyGain(k, kPreviewRefHz, amt);
            else if (mode == WarpComb3x)
                gain = computeComb3xGain(k, amt);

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

    if (hasAmpShape && shapedEnergy > 1.0e-9f)
    {
        const float makeup = std::clamp(std::sqrt(rawEnergy / shapedEnergy), 0.80f, 5.5f);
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

void WTOscillator::prepare(double sampleRate)
{
    if (sampleRate > 0.0)
        sr = sampleRate;

    phase = 0.0f;
    inc = 0.0f;
    currentMip = 0;
    stackMip0 = 0;
    stackMip1 = 0;
    stackActiveHarm = stackHarmonicForAmount(warpAmount);
    stackPrevHarm = stackActiveHarm;
    stackHarmXf = 1.0f;
    stackHarmXfStep = static_cast<float>(1.0 / (0.006 * sr));
    oneShotFinished = false;
    pmPrev0 = 0.0f;
    pmPrev1 = 0.0f;
    smoothedPosition = targetPosition;
    lastFftWt = nullptr;
    modalIncsDirty = true;

    spiritRng = nextSpiritSeed();
    spiritSlow = 0.0f;
    spiritFast = 0.0f;
    spiritSlowCoef = static_cast<float>(1.0 - std::exp(-juce::MathConstants<double>::twoPi * 45.0 / sr));
    spiritFastCoef = static_cast<float>(1.0 - std::exp(-juce::MathConstants<double>::twoPi * 2400.0 / sr));
    spiritSlowGain = std::sqrt((2.0f - spiritSlowCoef) / std::max(1.0e-5f, spiritSlowCoef));
    spiritFastGain = std::sqrt((2.0f - spiritFastCoef) / std::max(1.0e-5f, spiritFastCoef));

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
    }
    updateMipLevels();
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
        if (warpMode == WarpStackHarmonicPlus)
        {
            stackActiveHarm = stackHarmonicForAmount(warpAmount);
            stackPrevHarm = stackActiveHarm;
            stackHarmXf = 1.0f;
        }
        if (!wasModal && isModalWarp())
        {
            syncModalPhasesFromMaster();
            updateModalSpectrum();
        }
        updateMipLevels();
    }
}

void WTOscillator::setWarpAmount(float amt)
{
    const float clamped = std::clamp(amt, 0.0f, 1.0f);
    if (std::abs(warpAmount - clamped) > 1.0e-5f)
    {
        warpAmount = clamped;
        modalIncsDirty = true;
        if (warpMode == WarpStackHarmonicPlus)
        {
            const int targetH = stackHarmonicForAmount(warpAmount);
            if (targetH != stackActiveHarm)
            {
                stackPrevHarm = stackActiveHarm;
                stackActiveHarm = targetH;
                stackHarmXf = 0.0f;
            }
        }
        updateMipLevels();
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

void WTOscillator::updateMipLevels() noexcept
{
    if (!wavetable)
        return;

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
        case WarpNoise:     bwFactor = 1.0f + 1.8f * warpAmount; break;
        default: break;
    }

    const float baseHz = inc * static_cast<float>(sr);
    const int newMip = WavetableData::mipForFrequency(baseHz * bwFactor, static_cast<float>(sr));

    int newStack0 = newMip;
    int newStack1 = newMip;
    if (warpMode == WarpStackOctavePlus)
    {
        newStack0 = WavetableData::mipForFrequency(baseHz * 2.0f, static_cast<float>(sr));
        newStack1 = newStack0;
    }
    else if (warpMode == WarpStackHarmonicPlus)
    {
        newStack0 = WavetableData::mipForFrequency(baseHz * static_cast<float>(stackActiveHarm), static_cast<float>(sr));
        newStack1 = WavetableData::mipForFrequency(baseHz * static_cast<float>(stackPrevHarm), static_cast<float>(sr));
    }

    if (newMip != currentMip || newStack0 != stackMip0 || newStack1 != stackMip1)
    {
        currentMip = newMip;
        stackMip0 = newStack0;
        stackMip1 = newStack1;
        refreshFramePointers();
    }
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
    }

    updateMipLevels();
}

void WTOscillator::resetPhase(float phase01)
{
    phase = phase01 - std::floor(phase01);
    oneShotFinished = false;
    pmPrev0 = 0.0f;
    pmPrev1 = 0.0f;
    spiritSlow = 0.0f;
    spiritFast = 0.0f;
    stackActiveHarm = stackHarmonicForAmount(warpAmount);
    stackPrevHarm = stackActiveHarm;
    stackHarmXf = 1.0f;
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

void WTOscillator::refreshStackPointers() noexcept
{
    if (!wavetable)
    {
        stackPtr0_A = nullptr;
        stackPtr1_A = nullptr;
        stackPtr0_B = nullptr;
        stackPtr1_B = nullptr;
        return;
    }

    if (spectralMode)
    {
        stackPtr0_A = wavetable->spectralFrame(cachedF0, stackMip0);
        stackPtr1_A = wavetable->spectralFrame(cachedF1, stackMip0);
        stackPtr0_B = wavetable->spectralFrame(cachedF0, stackMip1);
        stackPtr1_B = wavetable->spectralFrame(cachedF1, stackMip1);
    }
    else
    {
        stackPtr0_A = wavetable->frame(cachedF0, stackMip0);
        stackPtr1_A = wavetable->frame(cachedF1, stackMip0);
        stackPtr0_B = wavetable->frame(cachedF0, stackMip1);
        stackPtr1_B = wavetable->frame(cachedF1, stackMip1);
    }
}

void WTOscillator::refreshFramePointers() noexcept
{
    if (!wavetable)
    {
        ptr0 = nullptr;
        ptr1 = nullptr;
        refreshStackPointers();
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

    refreshStackPointers();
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
    const float fundHz = std::max(20.0f, inc * static_cast<float>(sr));
    const bool hasAmpShape = (warpMode == WarpVocal
                              || warpMode == WarpHarmonicKey
                              || warpMode == WarpComb3x);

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
            if (hasAmpShape)
            {
                float gain = 1.0f;
                if (warpMode == WarpVocal)
                    gain = computeFormantGain(dtK * static_cast<float>(sr), warpAmount);
                else if (warpMode == WarpHarmonicKey)
                    gain = computeHarmonicKeyGain(k, fundHz, warpAmount);
                else if (warpMode == WarpComb3x)
                    gain = computeComb3xGain(k, warpAmount);

                const float eff = amp * gain;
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

    if (hasAmpShape && shapedEnergy > 1.0e-9f)
    {
        const float makeup = std::clamp(std::sqrt(rawEnergy / shapedEnergy), 0.80f, 5.5f);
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
    cachedF0 = std::min(static_cast<int>(fpos), WavetableData::kFrames - 1);
    cachedF1 = std::min(cachedF0 + 1, WavetableData::kFrames - 1);
    const float rawFrac = fpos - static_cast<float>(cachedF0);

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
    float phaseStep = inc;

    if (isModalWarp() && warpAmount > 0.001f)
    {
        const float modal = processModalSample();
        if (warpAmount < 0.05f)
        {
            float base = readSampleFast(ptr0, phase);
            if (cachedFrac > 0.0005f && ptr1 != nullptr && ptr1 != ptr0)
                base += (readSampleFast(ptr1, phase) - base) * cachedFrac;
            const float blend = warpAmount * 20.0f;
            s = base + (modal - base) * blend;
        }
        else
        {
            s = modal;
        }
    }
    else if (warpMode == WarpStackOctavePlus && warpAmount > 0.001f)
    {
        float base = readSampleFast(ptr0, phase);
        if (cachedFrac > 0.0005f && ptr1 != nullptr && ptr1 != ptr0)
            base += (readSampleFast(ptr1, phase) - base) * cachedFrac;

        const float* sPtr0 = (stackPtr0_A != nullptr) ? stackPtr0_A : ptr0;
        const float* sPtr1 = (stackPtr1_A != nullptr) ? stackPtr1_A : ptr1;

        const float pOctRaw = phase * 2.0f + 0.25f * warpAmount;
        const float pOct = pOctRaw - std::floor(pOctRaw);
        float oct = readSampleFast(sPtr0, pOct);
        if (cachedFrac > 0.0005f && sPtr1 != nullptr && sPtr1 != sPtr0)
            oct += (readSampleFast(sPtr1, pOct) - oct) * cachedFrac;

        const float theta = warpAmount * (0.36f * juce::MathConstants<float>::pi);
        const float c = std::cos(theta);
        const float sn = std::sin(theta);
        const float norm = 1.0f / std::sqrt(c * c + sn * sn + 0.35f * c * sn);
        s = (base * c + oct * sn) * norm;
    }
    else if (warpMode == WarpStackHarmonicPlus && warpAmount > 0.001f)
    {
        float base = readSampleFast(ptr0, phase);
        if (cachedFrac > 0.0005f && ptr1 != nullptr && ptr1 != ptr0)
            base += (readSampleFast(ptr1, phase) - base) * cachedFrac;

        const float* sPtr0A = (stackPtr0_A != nullptr) ? stackPtr0_A : ptr0;
        const float* sPtr1A = (stackPtr1_A != nullptr) ? stackPtr1_A : ptr1;
        const float pCurrRaw = phase * static_cast<float>(stackActiveHarm);
        const float pCurr = pCurrRaw - std::floor(pCurrRaw);
        float sh = readSampleFast(sPtr0A, pCurr);
        if (cachedFrac > 0.0005f && sPtr1A != nullptr && sPtr1A != sPtr0A)
            sh += (readSampleFast(sPtr1A, pCurr) - sh) * cachedFrac;

        if (stackHarmXf < 1.0f && stackPrevHarm != stackActiveHarm)
        {
            const float* sPtr0B = (stackPtr0_B != nullptr) ? stackPtr0_B : ptr0;
            const float* sPtr1B = (stackPtr1_B != nullptr) ? stackPtr1_B : ptr1;
            const float pPrevRaw = phase * static_cast<float>(stackPrevHarm);
            const float pPrev = pPrevRaw - std::floor(pPrevRaw);
            float shPrev = readSampleFast(sPtr0B, pPrev);
            if (cachedFrac > 0.0005f && sPtr1B != nullptr && sPtr1B != sPtr0B)
                shPrev += (readSampleFast(sPtr1B, pPrev) - shPrev) * cachedFrac;

            const float angle = stackHarmXf * juce::MathConstants<float>::halfPi;
            sh = shPrev * std::cos(angle) + sh * std::sin(angle);
            stackHarmXf = std::min(1.0f, stackHarmXf + stackHarmXfStep);
            if (stackHarmXf >= 1.0f)
                stackPrevHarm = stackActiveHarm;
        }

        const float mixIn = std::clamp(warpAmount / 0.08f, 0.0f, 1.0f);
        const float baseGain = 1.0f - (1.0f - 0.76f) * mixIn;
        const float harmGain = 0.76f * mixIn;
        s = base * baseGain + sh * harmGain;
    }
    else if (warpMode == WarpNoise && warpAmount > 0.001f)
    {
        uint32_t x = spiritRng;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        spiritRng = (x != 0u) ? x : 0x9E3779B9u;
        const float rnd = (static_cast<float>(spiritRng & 0x00FFFFFFu) * (1.0f / 8388608.0f)) - 1.0f;

        spiritSlow += spiritSlowCoef * (rnd - spiritSlow);
        spiritFast += spiritFastCoef * (rnd - spiritFast);
        const float normSlow = spiritSlow * spiritSlowGain;
        const float normFast = spiritFast * spiritFastGain;

        const float fmMod = 1.0f + 0.035f * warpAmount * normSlow
                                 + 0.36f * (warpAmount * warpAmount) * normFast;
        phaseStep = inc * std::clamp(fmMod, 0.1f, 2.8f);

        s = readSampleFast(ptr0, phase);
        if (cachedFrac > 0.0005f && ptr1 != nullptr && ptr1 != ptr0)
            s += (readSampleFast(ptr1, phase) - s) * cachedFrac;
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

        s = readSampleFast(ptr0, p);
        if (cachedFrac > 0.0005f && ptr1 != nullptr && ptr1 != ptr0)
        {
            const float s1 = readSampleFast(ptr1, p);
            s += (s1 - s) * cachedFrac;
        }

        s = applySampleWarp(s, warpMode, warpAmount);

        pmPrev1 = pmPrev0;
        pmPrev0 = s;
    }

    phase += phaseStep;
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
