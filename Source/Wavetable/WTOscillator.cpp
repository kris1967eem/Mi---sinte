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
    posSmoothCoef = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * sr)));
}

void WTOscillator::setWavetable(std::shared_ptr<const WavetableData> wt)
{
    wavetable = std::move(wt);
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
    spectralMode = spectral;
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
    if (hz < 1.0f) hz = 1.0f;
    if (hz > static_cast<float>(sr) * 0.49f)
        hz = static_cast<float>(sr) * 0.49f;

    inc = hz / static_cast<float>(sr);

    if (wavetable)
    {
        // Compensar el aumento de ancho de banda del Warp para evitar aliasing
        float bwFactor = 1.0f;
        switch (warpMode)
        {
            case 1:
            case 2: bwFactor = 1.0f + 3.0f * warpAmount; break;
            case 3: bwFactor = 1.0f + 7.0f * warpAmount; break;
            case 4: bwFactor = 1.0f + 6.0f * warpAmount; break;
            default: break;
        }
        currentMip = WavetableData::mipForFrequency(hz * bwFactor, static_cast<float>(sr));
    }
}

void WTOscillator::resetPhase(float phase01)
{
    phase = phase01 - std::floor(phase01);
    oneShotFinished = false;
    smoothedPosition = targetPosition;
}

inline float WTOscillator::readSample(int frame, int mip, float phase01) const
{
    const float* data = spectralMode ? wavetable->spectralFrame(frame, mip)
                                     : wavetable->frame(frame, mip);
    constexpr int N = WavetableData::kSamples;

    const float p = std::clamp(phase01, 0.0f, 0.9999999f);
    const float x = p * static_cast<float>(N);
    const int i1 = static_cast<int>(x);
    const float t = x - static_cast<float>(i1);

    const int i0 = (i1 - 1 + N) & (N - 1);
    const int i2 = (i1 + 1) & (N - 1);
    const int i3 = (i1 + 2) & (N - 1);
    const int i1m = i1 & (N - 1);

    return hermite4(data[i0], data[i1m], data[i2], data[i3], t);
}

inline float WTOscillator::readFrame(int f0, int f1, float frac, int mip, float phase01, bool cubicFrame) const
{
    if (f0 == f1 || frac <= 0.0001f)
        return readSample(f0, mip, phase01);

    if (frac >= 0.9999f)
        return readSample(f1, mip, phase01);

    const float a = readSample(f0, mip, phase01);

    if (!cubicFrame)
    {
        const float b = readSample(f1, mip, phase01);
        return a + (b - a) * frac;
    }

    const int fm1 = std::max(0, f0 - 1);
    const int fp1 = std::min(WavetableData::kFrames - 1, f1 + 1);

    const float xm1 = readSample(fm1, mip, phase01);
    const float x0 = a;
    const float x1 = readSample(f1, mip, phase01);
    const float x2 = readSample(fp1, mip, phase01);

    return hermite4(xm1, x0, x1, x2, frac);
}

float WTOscillator::processSample()
{
    if (!wavetable)
        return 0.0f;

    if (oneShot && oneShotFinished)
        return 0.0f;

    if (interpAmount <= 0.001f)
        smoothedPosition = targetPosition;
    else
        smoothedPosition += (targetPosition - smoothedPosition) * posSmoothCoef;

    const float fpos = smoothedPosition * static_cast<float>(WavetableData::kFrames - 1);
    const int f0 = std::min(static_cast<int>(fpos), WavetableData::kFrames - 1);
    const int f1 = std::min(f0 + 1, WavetableData::kFrames - 1);
    const float rawFrac = fpos - static_cast<float>(f0);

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

    const bool cubicFrame = highQuality && (interpAmount >= 0.75f);
    const float p = warpPhase(phase, warpMode, warpAmount);
    const float s = readFrame(f0, f1, frac, currentMip, p, cubicFrame);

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

    for (int i = 0; i < numSamples; ++i)
    {
        const float s = processSample();
        outL[i] = s;
        outR[i] = s;
    }
}

} // namespace wavetable
