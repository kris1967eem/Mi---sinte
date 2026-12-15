#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_graphics/juce_graphics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>
#include "NoiseSamplerEngine.h"

namespace frakments
{
    inline constexpr int kAnalysisFftOrder = 12;
    inline constexpr int kAnalysisFftSize  = 1 << kAnalysisFftOrder; // 4096 para color y brillo
    inline constexpr int kPartFftOrder     = 13;
    inline constexpr int kPartFftSize      = 1 << kPartFftOrder;     // 8192 (~5.38 Hz/bin a 44.1 kHz)
    inline constexpr int kFragRawLen       = 16384;                  // ~371 ms de audio capturado por grano
    inline constexpr int kMaxCloudFrags    = 36;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kMaxPartials      = 64;
    inline constexpr int kNumPartialFrames = 8;
    inline constexpr int kSineLutBits      = 12;
    inline constexpr int kSineLutSize      = 1 << kSineLutBits;      // 4096 muestras
    inline constexpr int kSineLutMask      = kSineLutSize - 1;
    inline constexpr int kControlBlock     = 16;
    inline constexpr int kChorusBufSize    = 1024;
    inline constexpr int kChorusMask       = kChorusBufSize - 1;
    inline constexpr float kC4Hz           = 261.625565f;

    inline const std::array<float, kSineLutSize + 1>& getSineLut() noexcept
    {
        static const std::array<float, kSineLutSize + 1> lut = []
        {
            std::array<float, kSineLutSize + 1> t {};
            for (int idx = 0; idx <= kSineLutSize; ++idx)
                t[(size_t) idx] = std::sin (6.28318530717958647692 * (double) idx / (double) kSineLutSize);
            return t;
        }();
        return lut;
    }

    inline float lookupSine32 (const float* lut, uint32_t ph32) noexcept
    {
        const uint32_t idx = ph32 >> (32 - kSineLutBits);
        const float fr = (float) (ph32 & 0xFFFFFu) * (1.0f / 1048576.0f);
        const float a = lut[idx];
        return a + (lut[idx + 1u] - a) * fr;
    }

    inline void computeNodePanMatrix (float pan, float& gLL, float& gLR, float& gRL, float& gRR) noexcept
    {
        const float p = std::clamp (pan, -1.0f, 1.0f);
        const float angle = (p + 1.0f) * 0.7853981633974483f;
        constexpr float kSqrt2 = 1.4142135623730951f;
        const float cL = std::cos (angle) * kSqrt2;
        const float cR = std::sin (angle) * kSqrt2;

        if (p <= 0.0f)
        {
            gRR = cR;
            gRL = 0.0f;
            gLR = 0.7071067811865475f * (1.0f - cR);
            gLL = cL - gLR;
        }
        else
        {
            gLL = cL;
            gLR = 0.0f;
            gRL = 0.7071067811865475f * (1.0f - cL);
            gRR = cR - gRL;
        }
    }

    struct Fragment
    {
        int id = 0;
        juce::Colour colour { 0xff2ee6a6 };
        float cloudX = 0.5f;
        float cloudY = 0.5f;
        float sourcePos01 = 0.0f;
        float brightness = 0.5f;
        float noisiness = 0.2f;
        float energy = 0.5f;

        float refFreqHz = kC4Hz;
        float sampleRate = 44100.0f;
        std::vector<float> rawL;
        std::vector<float> rawR;
    };

    struct TimelineNode
    {
        int cloudIndex = 0;
        float timelinePos = 0.0f;  // 0..1
        float level = 1.0f;        // 0..1.5
        float pitchSemis = 0.0f;   // -24..+24
        float straighten = 0.0f;   // 0..1 (default 0.0)
        float detail = 1.0f;       // 0..1 (default 1.0)
        float noise = 0.0f;        // 0..1 (default 0.0)
        float organic = 0.0f;      // 0..1 (default 0.0)
        float pan = 0.0f;          // -1..+1 (default 0.0)
        juce::Colour colour { 0xff2ee6a6 };
    };

    struct PartialData
    {
        float freqHz = kC4Hz;
        float meanAmpL = 0.0f;
        float meanAmpR = 0.0f;
        float flatAmpL = 0.0f;
        float flatAmpR = 0.0f;
        uint32_t phaseOffsetR32 = 0;
        float baseBandwidth = 0.0f;
        std::array<float, kNumPartialFrames> ampL {};
        std::array<float, kNumPartialFrames> ampR {};
        std::array<float, kNumPartialFrames> freqScale {};
    };

    struct BakedAudio
    {
        uint64_t sampleRevision = 0;
        int cloudIndex = -1;
        float refFreqHz = kC4Hz;
        float frameRateHz = 2.7f;
        int numPartials = 0;
        std::array<PartialData, kMaxPartials> partials {};
    };

    struct BakedNode
    {
        float timelinePos = 0.0f;
        float level = 1.0f;
        float pitchSemis = 0.0f;
        float pitchRatio = 1.0f;
        float straightenAmt = 0.0f;
        float detailAmt = 1.0f;
        float noiseAmt = 0.0f;
        float organicAmt = 0.0f;
        float panAmt = 0.0f;
        std::shared_ptr<const BakedAudio> audio;
    };

    struct Snapshot
    {
        std::vector<BakedNode> nodes;
    };

    struct DisplayState
    {
        std::atomic<float> playhead01 { -1.0f };
        std::atomic<int>   activeVoices { 0 };
    };

    inline void estimatePitchCmndf (const float* samples, int numSamples, double sr,
                                    float& outHz, float& outClarity)
    {
        outHz = kC4Hz;
        outClarity = 0.0f;
        if (samples == nullptr || numSamples < 512 || sr <= 0.0)
            return;

        const int winN = std::min (4096, numSamples);
        const int minLag = std::max (4, (int) std::floor (sr
