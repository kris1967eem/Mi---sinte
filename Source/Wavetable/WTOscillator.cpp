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

        if (mode == WarpFormant)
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

    if (mode == WarpFormant && shapedEnergy > 1.0e-9f)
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
            default: break;
        }
        const float hz = inc * static_cast<float>(sr) * bwFactor;
        const int newMip = WavetableData::mipForFrequency(hz, static_cast<float>(sr));
        if (newMip != currentMip)
        {
            currentMip = newMip;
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
    const bool isFormant = (warpMode == WarpFormant);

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
            if (isFormant)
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

    if (isFormant && shapedEnergy > 1.0e-9f)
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
