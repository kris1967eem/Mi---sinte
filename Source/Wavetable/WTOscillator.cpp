#include "WTOscillator.h"
#include <algorithm>

namespace wavetable
{

void WTOscillator::prepare(double sampleRate)
{
    if (sampleRate > 0.0)
        sr = sampleRate;

    phase = 0.0f;
    inc = 0.0f;
    currentMip = 0;
    oneShotFinished = false;
    smoothedPosition = targetPosition;
    // Coeficiente adaptado a tasa de control (~16 muestras por paso -> ~5 ms de suavizado)
    posSmoothCoef = static_cast<float>(1.0 - std::exp(-16.0 / (0.005 * sr)));
    updateControl();
}

void WTOscillator::setWavetable(std::shared_ptr<const WavetableData> wt)
{
    wavetable = std::move(wt);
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
    warpMode = std::clamp(mode, 0, 4);
}

void WTOscillator::setWarpAmount(float amt)
{
    warpAmount = std::clamp(amt, 0.0f, 1.0f);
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

    inc = std::clamp(dt01, 0.0f, 0.49f);

    if (wavetable)
    {
        float bwFactor = 1.0f;
        switch (warpMode)
        {
            case 1:
            case 2: bwFactor = 1.0f + 2.5f * warpAmount; break;
            case 3: bwFactor = 1.0f + 7.0f * warpAmount; break;
            case 4: bwFactor = 1.0f + 5.0f * warpAmount; break;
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
    smoothedPosition = targetPosition;
    updateControl();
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

float WTOscillator::processSample()
{
    if (ptr0 == nullptr || (oneShot && oneShotFinished))
        return 0.0f;

    const float p = (warpMode != 0 && warpAmount > 0.001f)
                        ? warpPhase(phase, warpMode, warpAmount)
                        : phase;

    float s = readSampleFast(ptr0, p);
    if (cachedFrac > 0.0005f && ptr1 != nullptr && ptr1 != ptr0)
    {
        const float s1 = readSampleFast(ptr1, p);
        s += (s1 - s) * cachedFrac;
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
