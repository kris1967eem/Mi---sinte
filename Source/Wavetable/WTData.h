#pragma once

#include <juce_core/juce_core.h>
#include <vector>
#include <memory>
#include <cmath>

namespace wavetable
{

// ============================================================================
//  WavetableData
//  Contiene la tabla en dominio temporal ('data') y su version de fase
//  coherente para morphing espectral ('spectralData'), ambas con 6 mipmaps.
// ============================================================================
struct WavetableData
{
    static constexpr int kFrames = 256;
    static constexpr int kSamples = 2048;
    static constexpr int kMips = 10;   // hasta 2 armonicos: sin aliasing en agudos
    static constexpr int kSizePerFrame = kMips * kSamples;
    static constexpr int kTotalFloats = kFrames * kSizePerFrame;

    std::vector<float> data;
    std::vector<float> spectralData;
    juce::String name;
    int sourceNumFrames = 0;
    double sourceSampleRate = 44100.0;

    WavetableData()
    {
        data.resize(static_cast<size_t>(kTotalFloats), 0.0f);
        spectralData.resize(static_cast<size_t>(kTotalFloats), 0.0f);
    }

    inline const float* frame(int f, int mip) const noexcept
    {
        const int ff = juce::jlimit(0, kFrames - 1, f);
        const int mm = juce::jlimit(0, kMips - 1, mip);
        return data.data() + static_cast<size_t>(ff * kSizePerFrame + mm * kSamples);
    }

    inline float* frameWrite(int f, int mip) noexcept
    {
        const int ff = juce::jlimit(0, kFrames - 1, f);
        const int mm = juce::jlimit(0, kMips - 1, mip);
        return data.data() + static_cast<size_t>(ff * kSizePerFrame + mm * kSamples);
    }

    inline const float* spectralFrame(int f, int mip) const noexcept
    {
        const int ff = juce::jlimit(0, kFrames - 1, f);
        const int mm = juce::jlimit(0, kMips - 1, mip);
        return spectralData.data() + static_cast<size_t>(ff * kSizePerFrame + mm * kSamples);
    }

    inline float* spectralFrameWrite(int f, int mip) noexcept
    {
        const int ff = juce::jlimit(0, kFrames - 1, f);
        const int mm = juce::jlimit(0, kMips - 1, mip);
        return spectralData.data() + static_cast<size_t>(ff * kSizePerFrame + mm * kSamples);
    }

    static int mipForFrequency(float freqHz, float sampleRate) noexcept
    {
        // Se admiten armonicos que, si se reflejan, caen por encima de 18 kHz (inaudible).
        // Antes se cortaba en 0.45*sr y algunas notas perdian hasta una octava de agudos.
        const float limit = juce::jmax(0.45f * sampleRate, sampleRate - 18000.0f);
        const float maxHarm = limit / juce::jmax(freqHz, 1.0f);
        int m = 0;
        while (m < kMips - 1 && static_cast<float>(1024 >> m) > maxHarm)
            ++m;
        return m;
    }

};

using WavetablePtr = std::shared_ptr<const WavetableData>;

} // namespace wavetable
