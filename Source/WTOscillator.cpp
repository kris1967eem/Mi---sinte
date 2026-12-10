#include "WTOscillator.h"
#include <algorithm>
#include <cmath>

namespace wavetable
{

void WTOscillator::prepare(double sampleRate)
{
    if (sampleRate > 0.0)
        sr = sampleRate;

    dtCtrl = 16.0f / static_cast<float>(sr);
    phase = 0.0f;
    inc = 0.0f;
    currentMip = 0;
    oneShotFinished = false;
    smoothedPosition = targetPosition;
    updateControl();
}

void WTOscillator::setWavetable(std::shared_ptr<const WavetableData> wt)
{
    wavetable = std::move(wt);
    updateControl();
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
    {
        sr = sampleRate;
        dtCtrl = 16.0f / static_cast<float>(sr);
    }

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
        ptrM1 = nullptr;
        ptr0  = nullptr;
        ptr1  = nullptr;
        ptr2  = nullptr;
        return;
    }

    if (spectralMode)
    {
        ptrM1 = wavetable->spectralFrame(cachedFm1, currentMip);
        ptr0  = wavetable->spectralFrame(cachedF0,  currentMip);
        ptr1  = wavetable->spectralFrame(cachedF1,  currentMip);
        ptr2  = wavetable->spectralFrame(cachedF2,  currentMip);
    }
    else
    {
        ptrM1 = wavetable->frame(cachedFm1, currentMip);
        ptr0  = wavetable->frame(cachedF0,  currentMip);
        ptr1  = wavetable->frame(cachedF1,  currentMip);
        ptr2  = wavetable->frame(cachedF2,  currentMip);
    }
}

void WTOscillator::updateControl()
{
    if (interpAmount <= 0.001f)
    {
        smoothedPosition = targetPosition;
    }
    else
    {
        // Suavizado progresivo de posicion: ~1 ms abajo hasta ~35 ms al maximo
        const float tauSec = 0.001f + 0.034f * interpAmount * interpAmount;
        const float coef = dtCtrl / (tauSec + dtCtrl);
        smoothedPosition += (targetPosition - smoothedPosition) * coef;
    }

    const int srcFrames = (wavetable != nullptr && wavetable->sourceNumFrames > 0)
        ? std::clamp(wavetable->sourceNumFrames, 1, WavetableData::kFrames)
        : WavetableData::kFrames;

    if (srcFrames <= 1)
    {
        cachedFm1 = cachedF0 = cachedF1 = cachedF2 = 0;
        cachedFrac  = 0.0f;
        cachedCubic = 0.0f;
        refreshFramePointers();
        return;
    }

    const int minSteps = std::min(srcFrames, 16);
    int effSteps = srcFrames;
    if (interpAmount < 0.35f)
    {
        const float open01 = interpAmount / 0.35f;
        effSteps = std::max(1, static_cast<int>(std::lround(
            static_cast<float>(minSteps) + static_cast<float>(srcFrames - minSteps) * open01)));
    }

    const float kpos = smoothedPosition * static_cast<float>(effSteps - 1);
    int k0 = 0;
    int k1 = 0;
    float frac  = 0.0f;
    float cubic = 0.0f;

    if (interpAmount <= 0.001f)
    {
        // 0%: salto directo y seco por pasos discretos (sin crossfade)
        k0 = std::clamp(static_cast<int>(std::round(kpos)), 0, effSteps - 1);
        k1 = k0;
    }
    else if (interpAmount < 0.35f)
    {
        // 1%..35%: los pasos se abren hasta la resolucion completa y empieza el crossfade
        k0 = std::clamp(static_cast<int>(kpos), 0, effSteps - 1);
        k1 = std::min(k0 + 1, effSteps - 1);
        const float rawFrac = kpos - static_cast<float>(k0);
        const float width = std::max(0.03f, interpAmount / 0.35f);
        frac = std::clamp((rawFrac - 0.5f) / width + 0.5f, 0.0f, 1.0f);
    }
    else
    {
        // 35%..100%: transicion continua que pasa de lineal a cubica Catmull-Rom de 4 frames
        k0 = std::clamp(static_cast<int>(kpos), 0, effSteps - 1);
        k1 = std::min(k0 + 1, effSteps - 1);
        frac  = kpos - static_cast<float>(k0);
        cubic = std::clamp((interpAmount - 0.35f) / 0.65f, 0.0f, 1.0f);
    }

    auto keyToFrame = [effSteps](int k) noexcept
    {
        if (effSteps <= 1)
            return 0;
        const int kk = std::clamp(k, 0, effSteps - 1);
        return std::clamp(static_cast<int>(std::lround(
            static_cast<double>(kk) * (WavetableData::kFrames - 1) / static_cast<double>(effSteps - 1))),
            0, WavetableData::kFrames - 1);
    };

    cachedFm1   = keyToFrame(k0 - 1);
    cachedF0    = keyToFrame(k0);
    cachedF1    = keyToFrame(k1);
    cachedF2    = keyToFrame(k1 + 1);
    cachedFrac  = frac;
    cachedCubic = cubic;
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
        const float sLin = s + (s1 - s) * cachedFrac;
        if (cachedCubic > 0.001f && ptrM1 != nullptr && ptr2 != nullptr)
        {
            const float sm1 = (ptrM1 == ptr0) ? s  : readSampleFast(ptrM1, p);
            const float s2  = (ptr2  == ptr1) ? s1 : readSampleFast(ptr2,  p);
            const float sCub = hermite4(sm1, s, s1, s2, cachedFrac);
            s = sLin + (sCub - sLin) * cachedCubic;
        }
        else
        {
            s = sLin;
        }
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
