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
        float f1, f2, f3;
    };

    // Vocales continuas: U -> O -> A -> E -> I
    static constexpr std::array<VowelFormants, 5> kVowels {{
        { 300.0f,  870.0f, 2240.0f }, // U
        { 460.0f,  820.0f, 2480.0f }, // O
        { 750.0f, 1250.0f, 2600.0f }, // A
        { 530.0f, 1850.0f, 2550.0f }, // E
        { 280.0f, 2250.0f, 3000.0f }  // I
    }};

    const float pos = std::clamp(amt01, 0.0f, 1.0f) * 4.0f;
    const int i0 = std::min(static_cast<int>(pos), 3);
    const int i1 = i0 + 1;
    const float t = pos - static_cast<float>(i0);

    const auto& v0 = kVowels[static_cast<size_t>(i0)];
    const auto& v1 = kVowels[static_cast<size_t>(i1)];

    const float f1 = v0.f1 + (v1.f1 - v0.f1) * t;
    const float f2 = v0.f2 + (v1.f2 - v0.f2) * t;
    const float f3 = v0.f3 + (v1.f3 - v0.f3) * t;

    const float bw1 = std::max(70.0f, f1 * 0.16f);
    const float bw2 = std::max(95.0f, f2 * 0.12f);
    const float bw3 = std::max(140.0f, f3 * 0.11f);

    const float d1 = (freqHz - f1) / bw1;
    const float d2 = (freqHz - f2) / bw2;
    const float d3 = (freqHz - f3) / bw3;

    const float r1 = 1.0f / (1.0f + d1 * d1);
    const float r2 = 0.78f / (1.0f + d2 * d2);
    const float r3 = 0.42f / (1.0f + d3 * d3);

    return 0.04f + r1 + r2 + r3;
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
            case WarpFold:      bwFactor = 1.0f + 5.0f * warpAmount; break;
            case WarpMirror:    bwFactor = 1.0f / std::max(0.25f, 1.0f - 0.75f * warpAmount); break;
            case WarpPhasePM:   bwFactor = 1.0f + 5.0f * warpAmount; break;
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

    getSharedFft().performRealOnlyForwardTransform(fftBuf.data(), false);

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
    modalIncsDirty = true;
}

void WTOscillator::updateModalIncrements() noexcept
{
    modalIncsDirty = false;

    const float expPower = 1.0f + 1.0f * warpAmount;
    const float shiftHz = warpAmount * (300.0f + 1200.0f * warpAmount);
    const float shiftDt = (sr > 0.0) ? (shiftHz / static_cast<float>(sr)) : 0.0f;
    const float f0Hz = inc * static_cast<float>(sr);

    float rawEnergy = 0.0f;
    float shapedEnergy = 0.0f;

    for (int k = 1; k <= kModalHarmonics; ++k)
    {
        const size_t idx = static_cast<size_t>(k - 1);
        float dtK = 0.0f;

        if (warpMode == WarpInharmonic)
            dtK = inc * std::pow(static_cast<float>(k), expPower);
        else if (warpMode == WarpFreqShift)
            dtK = inc * static_cast<float>(k) + shiftDt;
        else
            dtK = inc * static_cast<float>(k);

        if (dtK > 0.0f && dtK < 0.45f)
            modalInc[idx] = static_cast<uint32_t>(static_cast<double>(dtK) * 4294967296.0);
        else
            modalInc[idx] = 0u;

        const float a = modalAmp[idx];
        if (warpMode == WarpFormant)
        {
            const float g = computeFormantGain(static_cast<float>(k) * f0Hz, warpAmount);
            const float ea = a * g;
            modalEffAmp[idx] = ea;
            rawEnergy += a * a;
            shapedEnergy += ea * ea;
        }
        else
        {
            modalEffAmp[idx] = a;
        }
    }

    if (warpMode == WarpFormant && shapedEnergy > 1.0e-7f)
    {
        const float comp = std::clamp(std::sqrt(rawEnergy / shapedEnergy), 0.75f, 2.2f);
        for (int k = 0; k < modalMaxHarmonic; ++k)
            modalEffAmp[static_cast<size_t>(k)] *= comp;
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
            p = warpPhase(phase, WarpPhasePM, warpAmount, 0.5f * (pmPrev0 + pmPrev1));
        else if (warpMode != WarpOff && warpMode != WarpFold && warpAmount > 0.001f)
            p = warpPhase(phase, warpMode, warpAmount);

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

void WTOscillator::renderModalPreview(const float* frameSamples,
                                      int numFrameSamples,
                                      int mode,
                                      float amt,
                                      float* outSamples,
                                      int outCount) noexcept
{
    if (frameSamples == nullptr || numFrameSamples <= 0 || outSamples == nullptr || outCount <= 0)
        return;

    std::array<float, kFftSize * 2> fftBuf {};
    for (int i = 0; i < kFftSize; ++i)
    {
        const int idx = (i * numFrameSamples) / kFftSize;
        fftBuf[static_cast<size_t>(i)] = frameSamples[std::clamp(idx, 0, numFrameSamples - 1)];
    }

    getSharedFft().performRealOnlyForwardTransform(fftBuf.data(), false);

    constexpr int kPreviewHarmonics = 36;
    constexpr float kNorm = 2.0f / static_cast<float>(kFftSize);
    constexpr float kPreviewRefHz = 110.0f;

    std::array<float, kPreviewHarmonics> amps {};
    std::array<float, kPreviewHarmonics> phases {};
    std::array<float, kPreviewHarmonics> freqs {};

    const float clampedAmt = std::clamp(amt, 0.0f, 1.0f);
    const float expPower = 1.0f + 1.0f * clampedAmt;
    const float shiftCycles = clampedAmt * 4.5f;

    float rawEnergy = 0.0f;
    float shapedEnergy = 0.0f;
    int activeCount = 0;

    for (int k = 1; k <= kPreviewHarmonics; ++k)
    {
        const float re = fftBuf[static_cast<size_t>(2 * k)];
        const float im = fftBuf[static_cast<size_t>(2 * k + 1)];
        const float mag = std::hypot(re, im) * kNorm;
        if (mag <= 1.0e-4f)
            continue;

        const size_t slot = static_cast<size_t>(activeCount++);
        float effMag = mag;
        float freqRatio = static_cast<float>(k);

        if (mode == WarpInharmonic)
        {
            freqRatio = std::pow(static_cast<float>(k), expPower);
        }
        else if (mode == WarpFreqShift)
        {
            freqRatio = static_cast<float>(k) + shiftCycles;
        }
        else if (mode == WarpFormant)
        {
            effMag = mag * computeFormantGain(static_cast<float>(k) * kPreviewRefHz, clampedAmt);
            rawEnergy += mag * mag;
            shapedEnergy += effMag * effMag;
        }

        amps[slot] = effMag;
        phases[slot] = std::atan2(re, -im);
        freqs[slot] = freqRatio;
    }

    if (mode == WarpFormant && shapedEnergy > 1.0e-7f)
    {
        const float comp = std::clamp(std::sqrt(rawEnergy / shapedEnergy), 0.75f, 2.2f);
        for (int h = 0; h < activeCount; ++h)
            amps[static_cast<size_t>(h)] *= comp;
    }

    const float* lut = getSinLut().data();
    constexpr float kInvTwoPi = 1.0f / juce::MathConstants<float>::twoPi;

    for (int i = 0; i < outCount; ++i)
    {
        const float p0 = static_cast<float>(i) / static_cast<float>(std::max(1, outCount - 1));
        float sum = 0.0f;
        for (int h = 0; h < activeCount; ++h)
        {
            const size_t sh = static_cast<size_t>(h);
            const float cyc = p0 * freqs[sh] + phases[sh] * kInvTwoPi;
            const float wrapped = cyc - std::floor(cyc);
            const uint32_t phU = static_cast<uint32_t>(wrapped * 4294967296.0f);
            sum += amps[sh] * lookupSin(lut, phU);
        }
        outSamples[i] = sum;
    }
}

} // namespace wavetable