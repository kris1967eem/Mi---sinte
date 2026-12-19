#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_graphics/juce_graphics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>
#include "NoiseSamplerEngine.h"
#include "FrakmentsParams.h"

namespace frakments
{
    inline constexpr int kAnalysisFftOrder = 12;
    inline constexpr int kAnalysisFftSize  = 1 << kAnalysisFftOrder; // 4096
    inline constexpr int kPartFftOrder     = 13;
    inline constexpr int kPartFftSize      = 1 << kPartFftOrder;     // 8192
    inline constexpr int kFragRawLen       = 32768;                  // ~0.75 s: equilibrio entre precisión y calidez viva
    inline constexpr int kMaxPartials      = 64;                     // 64 parciales espectrales
    inline constexpr int kEnvFrames        = 16;                     // 16 frames rápidos de evolución temporal
    inline constexpr int kMaxCloudFrags    = 36;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kNumNoiseBands    = 16;
    inline constexpr int kSinLutBits       = 12;
    inline constexpr int kSinLutSize       = 1 << kSinLutBits;
    inline constexpr int kSinLutMask       = kSinLutSize - 1;
    inline constexpr float kC3Hz           = 261.625565f;            // C3 en Ableton Live (MIDI 60)
    inline constexpr float kTwoPi          = 6.2831853071795864769f;
    inline constexpr double kTwoPiD        = 6.2831853071795864769;
    inline constexpr double kPhaseScale32  = 4294967296.0;

    inline const std::array<float, kSinLutSize + 1>& getSinLut() noexcept
    {
        static const std::array<float, kSinLutSize + 1> lut = []
        {
            std::array<float, kSinLutSize + 1> t {};
            for (int i = 0; i <= kSinLutSize; ++i)
                t[(size_t) i] = (float) std::sin (kTwoPiD * (double) i / (double) kSinLutSize);
            return t;
        }();
        return lut;
    }
    inline const std::array<float, kSinLutSize + 1>& getCosLut() noexcept
    {
        static const std::array<float, kSinLutSize + 1> lut = []
        {
            std::array<float, kSinLutSize + 1> t {};
            for (int i = 0; i <= kSinLutSize; ++i)
                t[(size_t) i] = (float) std::cos (kTwoPiD * (double) i / (double) kSinLutSize);
            return t;
        }();
        return lut;
    }

    inline uint32_t phase01To32 (double ph01) noexcept
    {
        const double w = ph01 - std::floor (ph01);
        return (uint32_t) (w * kPhaseScale32);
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
        float refFreqHz = kC3Hz;
        float detectedFreqHz = kC3Hz;
        float sampleRate = 44100.0f;
        bool isStereo = false;
        std::vector<float> rawAudio;
        std::vector<float> rawAudioL;
        std::vector<float> rawAudioR;
        std::array<float, kNumNoiseBands> noiseEnv {};
    };

    struct TimelineNode
    {
        int cloudIndex = 0;
        float timelinePos = 0.0f;
        float level = 1.0f;
        float pitchSemis = 0.0f;
        float straighten = 0.0f;
        float detail = 1.0f;
        float noise = 0.0f;
        float organic = 0.25f;
        float spread = 0.45f;
        float fmAmt = 0.0f;
        float fmRatio = 1.0f;
        float pan = 0.0f;
        float sizeMs = 550.0f;
        juce::Colour colour { 0xff2ee6a6 };
        juce::String name;
    };

    struct Partial
    {
        float naturalRatio = 1.0f;  // Frecuencia relativa respecto a C3 (1:1 con el sample original)
        float harmonicIdx  = 1.0f;  // Armónico entero destino para Straighten
        float straightGain = 1.0f;  // Atenuación anti-colisión cuando varios parciales van al mismo armónico
        float ampL = 0.0f;
        float ampR = 0.0f;
        float diffRad = 0.0f;
        std::array<float, kEnvFrames> timeEnv {};
    };

    struct BakedAudio
    {
        uint64_t cloudGeneration = 0;
        int cloudIndex = -1;
        float refFreqHz = kC3Hz;
        float detectedFreqHz = kC3Hz;
        float bakedSampleRate = 44100.0f;
        float noisiness = 0.2f;
        int numPartials = 0;
        std::array<Partial, kMaxPartials> partials {};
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
        float organicAmt = 0.25f;
        float spreadAmt = 0.45f;
        float fmAmt = 0.0f;
        float fmRatio = 1.0f;
        float pan = 0.0f;
        std::shared_ptr<const BakedAudio> audio;
    };

    struct Snapshot { uint64_t generation = 0; std::vector<BakedNode> nodes; };
    struct DisplayState { std::atomic<float> playhead01 { -1.0f }; std::atomic<int> activeVoices { 0 }; };

    inline void separateCloudOrbs (std::vector<Fragment>& cloud)
    {
        const int n = (int) cloud.size();
        if (n <= 1) return;
        constexpr float kAspectX = 3.1f, kMinDist = 0.225f;

        for (int iter = 0; iter < 36; ++iter)
        {
            for (int i = 0; i < n; ++i)
                for (int j = i + 1; j < n; ++j)
                {
                    float dx = (cloud[(size_t) j].cloudX - cloud[(size_t) i].cloudX) * kAspectX;
                    float dy = (cloud[(size_t) j].cloudY - cloud[(size_t) i].cloudY);
                    float d = std::hypot (dx, dy);
                    if (d < 1.0e-5f) { dx = 0.02f; dy = 0.01f; d = 0.022f; }
                    if (d < kMinDist)
                    {
                        const float push = (kMinDist - d) * 0.42f / d;
                        const float px = (dx * push) / kAspectX, py = dy * push;
                        cloud[(size_t) i].cloudX -= px; cloud[(size_t) i].cloudY -= py;
                        cloud[(size_t) j].cloudX += px; cloud[(size_t) j].cloudY += py;
                    }
                }
            for (auto& f : cloud) { f.cloudX = std::clamp (f.cloudX, 0.06f, 0.94f); f.cloudY = std::clamp (f.cloudY, 0.12f, 0.88f); }
        }
    }

    inline std::vector<Fragment> createDefaultCloud()
    {
        std::vector<Fragment> cloud; cloud.reserve (16);
        struct PresetSpec { float bright, noise, f1, f2, oddMix, chordMix, width, hue; };
        static constexpr PresetSpec kSpecs[16] =
        {
            { 0.14f, 0.03f,  260.0f,  620.0f, 0.25f, 0.00f, 0.22f, 0.03f },
            { 0.22f, 0.04f,  340.0f,  840.0f, 0.45f, 0.00f, 0.28f, 0.09f },
            { 0.28f, 0.05f,  300.0f,  980.0f, 0.60f, 0.20f, 0.36f, 0.15f },
            { 0.35f, 0.04f,  520.0f, 1100.0f, 0.35f, 0.00f, 0.32f, 0.21f },
            { 0.42f, 0.06f,  620.0f, 1400.0f, 0.55f, 0.35f, 0.42f, 0.28f },
            { 0.48f, 0.05f,  450.0f, 1650.0f, 0.70f, 0.00f, 0.38f, 0.35f },
            { 0.55f, 0.06f,  740.0f, 1950.0f, 0.45f, 0.45f, 0.48f, 0.42f },
            { 0.62f, 0.05f,  580.0f, 2200.0f, 0.40f, 0.15f, 0.40f, 0.49f },
            { 0.68f, 0.07f,  820.0f, 2550.0f, 0.65f, 0.50f, 0.52f, 0.56f },
            { 0.74f, 0.06f,  950.0f, 2850.0f, 0.50f, 0.25f, 0.44f, 0.62f },
            { 0.80f, 0.08f,  680.0f, 3200.0f, 0.35f, 0.40f, 0.55f, 0.68f },
            { 0.85f, 0.07f, 1100.0f, 3600.0f, 0.60f, 0.30f, 0.48f, 0.74f },
            { 0.90f, 0.06f,  800.0f, 4100.0f, 0.25f, 0.20f, 0.42f, 0.80f },
            { 0.94f, 0.09f, 1300.0f, 4700.0f, 0.75f, 0.45f, 0.58f, 0.86f },
            { 0.58f, 0.08f,  420.0f, 1850.0f, 0.50f, 0.60f, 0.60f, 0.92f },
            { 0.40f, 0.05f,  350.0f, 1300.0f, 0.80f, 0.25f, 0.35f, 0.97f }
        };

        constexpr int kDefaultLen = 32768;
        for (int i = 0; i < 16; ++i)
        {
            const auto& sp = kSpecs[i];
            Fragment f; f.id = i; f.brightness = sp.bright; f.noisiness = sp.noise; f.energy = 0.78f;
            f.sourcePos01 = (float) i / 15.0f; f.cloudX = 0.07f + 0.86f * f.sourcePos01; f.cloudY = 0.15f + 0.70f * (1.0f - sp.bright);
            f.colour = juce::Colour::fromHSV (sp.hue, 0.80f, 0.92f, 1.0f); f.refFreqHz = kC3Hz; f.sampleRate = 44100.0f; f.isStereo = true;
            f.rawAudioL.assign ((size_t) kDefaultLen, 0.0f); f.rawAudioR.assign ((size_t) kDefaultLen, 0.0f); f.rawAudio.assign ((size_t) kDefaultLen, 0.0f);

            const float roll = 0.95f + (1.0f - sp.bright) * 1.45f;
            const double wBase = kTwoPiD * (double) kC3Hz / 44100.0;
            auto addTone = [&] (float ratio, float amp, float panPos, float phOff)
            {
                if (kC3Hz * ratio > 14000.0f || amp < 1.0e-4f) return;
                const double w = wBase * (double) ratio;
                const float gL = amp * std::cos ((panPos + 1.0f) * 0.78539816f), gR = amp * std::sin ((panPos + 1.0f) * 0.78539816f);
                for (int s = 0; s < kDefaultLen; ++s)
                {
                    const double arg = w * (double) s + (double) phOff;
                    const float mod = 1.0f + 0.18f * (float) std::sin (kTwoPiD * 1.4 * (double) s / 44100.0 + (double) phOff);
                    f.rawAudioL[(size_t) s] += gL * mod * (float) std::sin (arg);
                    f.rawAudioR[(size_t) s] += gR * mod * (float) std::sin (arg + (double) (panPos * 0.75f));
                }
            };

            for (int h = 1; h <= 24; ++h)
            {
                const float hz = kC3Hz * (float) h, oddW = ((h % 2) == 1) ? 1.0f : (1.0f - 0.52f * sp.oddMix);
                const float d1 = std::log2 (hz / sp.f1), d2 = std::log2 (hz / sp.f2);
                const float formBoost = 0.55f + 0.75f * std::exp (-d1 * d1 * 2.4f) + 0.52f * std::exp (-d2 * d2 * 2.8f);
                const float panPos = (h <= 2) ? 0.0f : (((h & 1) ? 1.0f : -1.0f) * sp.width * 0.75f);
                const float ph0 = (h == 1) ? 0.0f : std::fmod ((float) h * 0.6180339f + (float) i * 0.19f, 1.0f) * kTwoPi;
                addTone ((float) h, std::pow ((float) h, -roll) * oddW * formBoost, panPos, ph0);
            }
            double eSum = 0.0;
            for (int s = 0; s < kDefaultLen; ++s)
            {
                f.rawAudio[(size_t) s] = 0.5f * (f.rawAudioL[(size_t) s] + f.rawAudioR[(size_t) s]);
                eSum += 0.5 * ((double) f.rawAudioL[(size_t) s] * (double) f.rawAudioL[(size_t) s] + (double) f.rawAudioR[(size_t) s] * (double) f.rawAudioR[(size_t) s]);
            }
            const float invRms = 0.25f / (float) std::sqrt (std::max (1.0e-8, eSum / (double) kDefaultLen));
            for (int s = 0; s < kDefaultLen; ++s) { f.rawAudioL[(size_t) s] *= invRms; f.rawAudioR[(size_t) s] *= invRms; f.rawAudio[(size_t) s] *= invRms; }
            cloud.push_back (std::move (f));
        }
        separateCloudOrbs (cloud);
        return cloud;
    }

    inline std::vector<Fragment> analyzeSampleToCloud (const SamplerData& data)
    {
        if (data.numSamples < 32 || data.ch0.empty()) return {};
        const int totalSamples = data.numSamples;
        const double sr = data.sampleRate > 0.0 ? data.sampleRate : 44100.0;
        const bool hasStereo = (data.numChannels > 1 && (int) data.ch1.size() >= totalSamples);

        auto readL = [&] (int idx) noexcept { return data.ch0[(size_t) std::clamp (idx, 0, totalSamples - 1)]; };
        auto readR = [&] (int idx) noexcept { const int ci = std::clamp (idx, 0, totalSamples - 1); return hasStereo ? data.ch1[(size_t) ci] : data.ch0[(size_t) ci]; };

        constexpr int kScanSteps = 160;
        struct WinInfo { int center; float rms; };
        std::vector<WinInfo> wins; wins.reserve (kScanSteps);
        float maxRms = 0.0f;
        const int rmsSpan = std::min (totalSamples, 2048);

        for (int c = 0; c < kScanSteps; ++c)
        {
            const int center = (totalSamples <= 1) ? 0 : (int) std::round ((double) c / (double) (kScanSteps - 1) * (double) (totalSamples - 1));
            const int st = std::clamp (center - rmsSpan / 2, 0, std::max (0, totalSamples - rmsSpan));
            double e = 0.0; int cnt = 0;
            for (int i = 0; i < rmsSpan; i += 4)
            { const float sl = readL (st + i), srV = readR (st + i); e += 0.5 * ((double) sl * (double) sl + (double) srV * (double) srV); ++cnt; }
            const float rms = (float) std::sqrt (e / (double) std::max (1, cnt));
            maxRms = std::max (maxRms, rms); wins.push_back ({ center, rms });
        }
        if (maxRms < 1.0e-7f) return {};

        std::vector<int> candidateCenters;
        for (const auto& w : wins) if (w.rms >= maxRms * 0.012f) candidateCenters.push_back (w.center);
        if (candidateCenters.empty()) candidateCenters.push_back (totalSamples / 2);

        std::vector<int> selectedCenters;
        const int targetCount = std::min (kMaxCloudFrags, (int) candidateCenters.size());
        for (int i = 0; i < targetCount; ++i)
        {
            const int idx = (targetCount == 1) ? 0 : (int) std::round ((double) i / (double) (targetCount - 1) * (double) (candidateCenters.size() - 1));
            selectedCenters.push_back (candidateCenters[(size_t) idx]);
        }

        juce::dsp::FFT fft (kAnalysisFftOrder);
        std::vector<float> fftBuf ((size_t) (kAnalysisFftSize * 2), 0.0f);
        const int numBins = kAnalysisFftSize / 2;
        const float binHz = (float) (sr / (double) kAnalysisFftSize);
        std::vector<Fragment> cloud; cloud.reserve (selectedCenters.size());

        for (int fi = 0; fi < (int) selectedCenters.size(); ++fi)
        {
            const int center = selectedCenters[(size_t) fi];
            const int rawLen = std::min (kFragRawLen, totalSamples);
            const int sliceStart = std::clamp (center - rawLen / 2, 0, std::max (0, totalSamples - rawLen));

            Fragment frag; frag.id = fi; frag.sampleRate = (float) sr; frag.isStereo = hasStereo;
            frag.refFreqHz = kC3Hz; // C3 = pitch original 1:1 del sample
            frag.sourcePos01 = (float) center / (float) std::max (1, totalSamples - 1);
            frag.rawAudio.resize ((size_t) rawLen); frag.rawAudioL.resize ((size_t) rawLen); frag.rawAudioR.resize ((size_t) rawLen);

            double rmsAcc = 0.0;
            for (int i = 0; i < rawLen; ++i)
            {
                const float sl = readL (sliceStart + i), srV = readR (sliceStart + i);
                frag.rawAudioL[(size_t) i] = sl; frag.rawAudioR[(size_t) i] = srV; frag.rawAudio[(size_t) i] = hasStereo ? 0.5f * (sl + srV) : sl;
                rmsAcc += 0.5 * ((double) sl * (double) sl + (double) srV * (double) srV);
            }
            frag.energy = std::clamp ((float) std::sqrt (rmsAcc / (double) std::max (1, rawLen)) / std::max (1.0e-6f, maxRms), 0.14f, 1.0f);

            std::vector<float> avgMag ((size_t) numBins, 0.0f);
            const int anaSubLen = std::min (kAnalysisFftSize, rawLen);
            std::fill (fftBuf.begin(), fftBuf.end(), 0.0f);
            const int padOff = (kAnalysisFftSize - anaSubLen) / 2, subSt = std::max (0, (rawLen - anaSubLen) / 2);
            for (int i = 0; i < anaSubLen; ++i)
            {
                const float wAna = 0.5f * (1.0f - std::cos (kTwoPi * (float) i / (float) std::max (1, anaSubLen - 1)));
                fftBuf[(size_t) (padOff + i)] = frag.rawAudio[(size_t) (subSt + i)] * wAna;
            }
            fft.performRealOnlyForwardTransform (fftBuf.data());
            for (int b = 1; b < numBins; ++b) avgMag[(size_t) b] = std::hypot (fftBuf[(size_t) (2 * b)], fftBuf[(size_t) (2 * b + 1)]);

            double sumMag = 0.0, weightedLogFreq = 0.0, logMagSum = 0.0, linMagSum = 0.0;
            for (int b = 2; b < numBins; ++b)
            {
                const float hz = (float) b * binHz;
                if (hz >= 40.0f && hz <= 16000.0f)
                {
                    const float m = avgMag[(size_t) b]; sumMag += (double) m;
                    weightedLogFreq += (std::log2 ((double) hz / 40.0) / std::log2 (16000.0 / 40.0)) * (double) m;
                    linMagSum += (double) m + 1.0e-7; logMagSum += std::log ((double) m + 1.0e-7);
                }
            }
            frag.brightness = (sumMag > 1.0e-8) ? std::clamp ((float) (weightedLogFreq / sumMag), 0.0f, 1.0f) : 0.5f;
            const int flatCount = std::max (1, numBins - 4);
            const float flatness = (linMagSum > 1.0e-8) ? std::clamp ((float) (std::exp (logMagSum / (double) flatCount) / (linMagSum / (double) flatCount)), 0.0f, 1.0f) : 0.2f;
            frag.noisiness = std::clamp (flatness * 1.75f, 0.04f, 0.92f);
            cloud.push_back (std::move (frag));
        }

        float minB = 1.0f, maxB = 0.0f;
        for (const auto& f : cloud) { minB = std::min (minB, f.brightness); maxB = std::max (maxB, f.brightness); }
        const float bSpan = std::max (0.04f, maxB - minB);
        for (int i = 0; i < (int) cloud.size(); ++i)
        {
            auto& f = cloud[(size_t) i];
            const float normB = std::clamp ((f.brightness - minB) / bSpan, 0.0f, 1.0f);
            const float hue = std::fmod (0.02f + normB * 0.52f + f.sourcePos01 * 0.34f + std::fmod ((float) i * 0.6180339f, 1.0f) * 0.14f, 1.0f);
            f.colour = juce::Colour::fromHSV (hue, std::clamp (0.94f - f.noisiness * 0.24f, 0.68f, 0.98f), std::clamp (0.72f + f.energy * 0.28f, 0.68f, 1.0f), 1.0f);
            f.cloudX = std::clamp (0.07f + 0.86f * f.sourcePos01 + 0.030f * std::cos ((float) i * 1.73205f), 0.06f, 0.94f);
            f.cloudY = std::clamp (0.14f + 0.72f * (1.0f - normB) + 0.055f * std::sin ((float) i * 2.39996f), 0.12f, 0.88f);
        }
        separateCloudOrbs (cloud); return cloud;
    }

    inline std::shared_ptr<const BakedAudio> bakeAudio (const Fragment& frag, int cloudIdx, uint64_t cloudGeneration = 0,
                                                        float customSizeMs = -1.0f, bool autoPitch = false)
    {
        auto audio = std::make_shared<BakedAudio>();
        audio->cloudGeneration = cloudGeneration; audio->cloudIndex = cloudIdx;
        audio->refFreqHz = frag.refFreqHz > 20.0f ? frag.refFreqHz : kC3Hz;
        audio->bakedSampleRate = frag.sampleRate > 0.0f ? frag.sampleRate : 44100.0f;
        audio->noisiness = frag.noisiness;

        const std::vector<float>& fullL = ! frag.rawAudioL.empty() ? frag.rawAudioL : frag.rawAudio;
        const std::vector<float>& fullR = ! frag.rawAudioR.empty() ? frag.rawAudioR : fullL;
        const int fullLen = (int) fullL.size();
        if (fullLen < 16) return audio;

        int subStart = 0;
        int rawLen = fullLen;
        if (customSizeMs > 10.0f)
        {
            const int targetSamples = std::clamp ((int) std::round (customSizeMs * 0.001f * audio->bakedSampleRate), std::min (512, fullLen), fullLen);
            subStart = std::max (0, (fullLen - targetSamples) / 2);
            rawLen = targetSamples;
        }
        const float* srcL = fullL.data() + subStart;
        const float* srcR = fullR.data() + subStart;

        juce::dsp::FFT fft (kPartFftOrder);
        const int numBins = kPartFftSize / 2;
        const float binHz = audio->bakedSampleRate / (float) kPartFftSize;
        const int anaWinLen = std::min (4096, rawLen);

        std::vector<float> win ((size_t) anaWinLen, 0.0f);
        for (int n = 0; n < anaWinLen; ++n)
        {
            const float x = (float) n / (float) std::max (1, anaWinLen - 1);
            win[(size_t) n] = 0.42f - 0.50f * std::cos (kTwoPi * x) + 0.08f * std::cos (2.0f * kTwoPi * x);
        }

        std::array<std::vector<float>, kEnvFrames> frameMags;
        std::vector<double> powL ((size_t) numBins, 0.0), powR ((size_t) numBins, 0.0);
        std::vector<double> crossRe ((size_t) numBins, 0.0), crossIm ((size_t) numBins, 0.0);
        std::vector<float> fftL ((size_t) (kPartFftSize * 2), 0.0f), fftR ((size_t) (kPartFftSize * 2), 0.0f);

        for (int f = 0; f < kEnvFrames; ++f)
        {
            frameMags[(size_t) f].assign ((size_t) numBins, 0.0f);
            const double fracPos = (double) f / (double) (kEnvFrames - 1);
            const int st = std::clamp ((int) std::round (fracPos * (double) std::max (0, rawLen - anaWinLen)), 0, std::max (0, rawLen - anaWinLen));
            const int padOff = (kPartFftSize - anaWinLen) / 2;
            std::fill (fftL.begin(), fftL.end(), 0.0f); std::fill (fftR.begin(), fftR.end(), 0.0f);
            for (int n = 0; n < anaWinLen; ++n)
            {
                const float w = win[(size_t) n];
                fftL[(size_t) (padOff + n)] = srcL[st + n] * w;
                fftR[(size_t) (padOff + n)] = srcR[st + n] * w;
            }
            fft.performRealOnlyForwardTransform (fftL.data());
            fft.performRealOnlyForwardTransform (fftR.data());
            for (int b = 1; b < numBins; ++b)
            {
                const double lre = (double) fftL[(size_t) (2 * b)], lim = (double) fftL[(size_t) (2 * b + 1)];
                const double rre = (double) fftR[(size_t) (2 * b)], rim = (double) fftR[(size_t) (2 * b + 1)];
                const double pL = lre * lre + lim * lim, pR = rre * rre + rim * rim;
                frameMags[(size_t) f][(size_t) b] = (float) std::sqrt (0.5 * (pL + pR));
                powL[(size_t) b] += pL / (double) kEnvFrames; powR[(size_t) b] += pR / (double) kEnvFrames;
                crossRe[(size_t) b] += (lre * rre + lim * rim) / (double) kEnvFrames;
                crossIm[(size_t) b] += (lim * rre - lre * rim) / (double) kEnvFrames;
            }
        }

        std::vector<float> avgMag ((size_t) numBins, 0.0f);
        float maxMag = 0.0f;
        for (int b = 1; b < numBins; ++b)
        { avgMag[(size_t) b] = (float) std::sqrt (0.5 * (powL[(size_t) b] + powR[(size_t) b])); maxMag = std::max (maxMag, avgMag[(size_t) b]); }
        if (maxMag < 1.0e-7f) return audio;

        const int maxBin = std::min (numBins - 4, (int) std::floor (16000.0f / binHz));
        struct PeakCand { int bin; float hz; float ampL; float ampR; float score; float diffRad; };
        std::vector<PeakCand> cands;

        for (int b = 3; b <= maxBin; ++b)
        {
            const float mc = avgMag[(size_t) b];
            if (mc < maxMag * 0.0014f || mc < avgMag[(size_t) (b - 1)] || mc <= avgMag[(size_t) (b + 1)]) continue;
            const float lA = std::log (avgMag[(size_t) (b - 1)] + 1.0e-9f), lB = std::log (mc + 1.0e-9f), lC = std::log (avgMag[(size_t) (b + 1)] + 1.0e-9f);
            const float den = lA - 2.0f * lB + lC;
            const float delta = (std::abs (den) > 1.0e-7f) ? std::clamp (0.5f * (lA - lC) / den, -0.5f, 0.5f) : 0.0f;
            const float pkHz = ((float) b + delta) * binHz;
            if (pkHz < 30.0f) continue;

            const float airRoll = 1.0f / (1.0f + std::pow (pkHz / 9500.0f, 1.35f));
            const double crossMag = std::hypot (crossRe[(size_t) b], crossIm[(size_t) b]);
            const float diffRad = (frag.isStereo && crossMag > 1.0e-14) ? (float) std::atan2 (-crossIm[(size_t) b], crossRe[(size_t) b]) : 0.0f;
            cands.push_back ({ b, pkHz, (float) std::sqrt (powL[(size_t) b]) * airRoll, (float) std::sqrt (powR[(size_t) b]) * airRoll, mc * airRoll, diffRad });
        }

        std::sort (cands.begin(), cands.end(), [] (const PeakCand& a, const PeakCand& b) { return a.score > b.score; });
        std::vector<PeakCand> kept;
        for (const auto& c : cands)
        {
            bool tooClose = false;
            for (const auto& k : kept)
                if (std::abs (c.hz - k.hz) < std::max (6.0f, std::min (c.hz, k.hz) * 0.015f)) { tooClose = true; break; }
            if (! tooClose) { kept.push_back (c); if ((int) kept.size() >= kMaxPartials) break; }
        }
        if (kept.empty()) return audio;

        // Localizar el pico fundamental dominante (más fuerte en la zona grave/media) y ponerlo en p = 0
        int fundIdx = 0;
        float bestFundScore = -1.0f;
        for (int idx = 0; idx < (int) kept.size(); ++idx)
        {
            const float fScore = kept[(size_t) idx].score / (1.0f + kept[(size_t) idx].hz / 320.0f);
            if (fScore > bestFundScore) { bestFundScore = fScore; fundIdx = idx; }
        }
        const PeakCand fundPeak = kept[(size_t) fundIdx];
        kept.erase (kept.begin() + fundIdx);
        std::sort (kept.begin(), kept.end(), [] (const PeakCand& a, const PeakCand& b) { return a.hz < b.hz; });
        kept.insert (kept.begin(), fundPeak);

        double totalPow = 0.0;
        for (const auto& k : kept) totalPow += 0.5 * (k.ampL * k.ampL + k.ampR * k.ampR);
        const float normGain = (totalPow > 1.0e-12) ? (0.40f / (float) std::sqrt (totalPow)) : 0.0f;

        const float rootHz = autoPitch ? std::clamp (kept[0].hz, 55.0f, 1046.5f) : audio->refFreqHz;

        // Detección de fundamental (f0) por coincidencia armónica sobre los picos espectrales ya extraídos
        float detectedHz = rootHz;
        {
            float maxPeakScore = 0.0f;
            for (const auto& k : kept)
                maxPeakScore = std::max (maxPeakScore, k.score);

            std::vector<PeakCand> strong;
            strong.reserve (kept.size());
            double totalScore = 0.0;
            for (const auto& k : kept)
            {
                if (k.score >= maxPeakScore * 0.08f && k.hz >= 35.0f && k.hz <= 4200.0f)
                {
                    strong.push_back (k);
                    totalScore += (double) k.score;
                }
            }

            if (strong.size() == 1)
            {
                detectedHz = std::clamp (strong[0].hz, 27.5f, 4186.0f);
            }
            else if (strong.size() > 1 && totalScore > 1.0e-9)
            {
                auto top = strong;
                std::sort (top.begin(), top.end(), [] (const PeakCand& a, const PeakCand& b) { return a.score > b.score; });
                if (top.size() > 12)
                    top.resize (12);

                std::vector<float> f0Cands;
                f0Cands.reserve (top.size() * 3);
                for (const auto& t : top)
                    for (int div = 1; div <= 3; ++div)
                    {
                        const float f = t.hz / (float) div;
                        if (f >= 35.0f && f <= 2000.0f)
                            f0Cands.push_back (f);
                    }

                float bestF0 = top[0].hz;
                double bestVal = -1.0;

                for (float f0 : f0Cands)
                {
                    double matchedEnergy = 0.0, oddEnergy = 0.0, evenEnergy = 0.0, hasFund = 0.0;
                    for (const auto& p : strong)
                    {
                        const int h = std::max (1, (int) std::round (p.hz / f0));
                        if (h > 24) continue;
                        const float err = std::abs (p.hz - (float) h * f0) / std::max (p.hz, 1.0f);
                        if (err <= 0.035f)
                        {
                            const double fit = 1.0 - (double) (err / 0.035f) * 0.5;
                            const double w = (double) p.score * fit;
                            matchedEnergy += w;
                            if (h == 1) hasFund += (double) p.score;
                            if ((h & 1) == 1) oddEnergy += w;
                            else evenEnergy += w;
                        }
                    }

                    // Penaliza hipótesis una octava demasiado baja que solo aciertan armónicos pares
                    const double evenOnlyPenalty = (evenEnergy > 0.0 && oddEnergy < evenEnergy * 0.12) ? 0.58 : 1.0;
                    const double fundBonus = 1.0 + 0.18 * (hasFund / (double) std::max (maxPeakScore, 1.0e-7f));
                    const double val = (matchedEnergy / totalScore) * evenOnlyPenalty * fundBonus;

                    if (val > bestVal + 1.0e-6 || (std::abs (val - bestVal) <= 1.0e-6 && f0 > bestF0))
                    {
                        bestVal = val;
                        bestF0 = f0;
                    }
                }

                // Refinamiento ponderado usando los armónicos coincidentes
                double num = 0.0, den = 0.0;
                for (const auto& p : strong)
                {
                    const int h = std::max (1, (int) std::round (p.hz / bestF0));
                    if (h >= 1 && h <= 16 && std::abs (p.hz - (float) h * bestF0) / std::max (p.hz, 1.0f) <= 0.035f)
                    {
                        const double w = (double) p.score / std::sqrt ((double) h);
                        num += ((double) p.hz / (double) h) * w;
                        den += w;
                    }
                }
                if (den > 0.0)
                    bestF0 = (float) (num / den);

                detectedHz = std::clamp (bestF0, 27.5f, 4186.0f);
            }
            else if (! kept.empty())
            {
                detectedHz = std::clamp (kept[0].hz, 27.5f, 4186.0f);
            }
        }
        audio->detectedFreqHz = detectedHz;
        const int count = (int) kept.size();

        for (int p = 0; p < count; ++p)
        {
            const auto& k = kept[(size_t) p];
            Partial& dst = audio->partials[(size_t) p];
            dst.naturalRatio = k.hz / rootHz;
            // Cuantización suave al semitono más cercano (12-TET) para Straighten musical sin ring mod
            const float semisFromRoot = 12.0f * std::log2 (std::max (0.05f, dst.naturalRatio));
            dst.harmonicIdx = std::exp2 (std::round (semisFromRoot) / 12.0f);
            dst.straightGain = 1.0f;

            dst.ampL = k.ampL * normGain; dst.ampR = k.ampR * normGain; dst.diffRad = k.diffRad;

            float meanEnv = 0.0f;
            for (int f = 0; f < kEnvFrames; ++f)
            {
                const int b0 = std::max (1, k.bin - 1), b1 = std::min (numBins - 1, k.bin + 1);
                const float pkVal = std::max ({ frameMags[(size_t) f][(size_t) b0], frameMags[(size_t) f][(size_t) k.bin], frameMags[(size_t) f][(size_t) b1] });
                dst.timeEnv[(size_t) f] = pkVal; meanEnv += pkVal;
            }
            meanEnv /= (float) kEnvFrames;
            for (int f = 0; f < kEnvFrames; ++f)
                dst.timeEnv[(size_t) f] = (meanEnv > 1.0e-7f) ? std::clamp (dst.timeEnv[(size_t) f] / meanEnv, 0.12f, 2.4f) : 1.0f;
        }
        audio->numPartials = count;
        return audio;
    }

    inline BakedNode bakeNode (const Fragment& frag, const TimelineNode& node, uint64_t cloudGeneration = 0)
    {
        BakedNode out;
        out.timelinePos = node.timelinePos; out.level = node.level; out.pitchSemis = node.pitchSemis;
        out.pitchRatio = std::exp2 (node.pitchSemis / 12.0f); out.straightenAmt = node.straighten;
        out.detailAmt = node.detail; out.noiseAmt = node.noise; out.organicAmt = node.organic;
        out.spreadAmt = node.spread; out.fmAmt = node.fmAmt; out.fmRatio = node.fmRatio; out.pan = node.pan;
        out.audio = bakeAudio (frag, node.cloudIndex, cloudGeneration);
        return out;
    }

    class FrakmentsStore
    {
    public:
        std::function<void (std::shared_ptr<const Snapshot>)> onSnapshotReady;
        std::function<void (const Fragment&)> onPreviewStart;
        std::function<void()> onPreviewStop;

        FrakmentsStore() { resetToDefault(); }

        static juce::File getGrainsDirectory()
        {
            auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                           .getChildFile ("DIFFRAKT").getChildFile ("Grains");
            if (! dir.exists()) dir.createDirectory();
            return dir;
        }

        void resetToDefault()
        {
            ++cloudGeneration;
            cloud = createDefaultCloud();
            sampleName = "ABYSSAL DEFAULT";
            samplePath.clear();
            autoPopulateTwelve();
        }

        bool loadFromSamplerData (const SamplerData& data, const juce::String& fullPath)
        {
            auto analyzed = analyzeSampleToCloud (data);
            if (analyzed.empty()) return false;
            ++cloudGeneration;
            cloud = std::move (analyzed);
            sampleName = data.name;
            samplePath = fullPath;
            autoPopulateTwelve();
            return true;
        }

        bool saveNodeToGrainFile (int nodeIdx, const juce::File& targetFile) const
        {
            if (nodeIdx < 0 || nodeIdx >= (int) nodes.size() || cloud.empty()) return false;
            const auto& n = nodes[(size_t) nodeIdx];
            const int ci = juce::jlimit (0, (int) cloud.size() - 1, n.cloudIndex);
            const auto& frag = cloud[(size_t) ci];

            auto obj = std::make_unique<juce::DynamicObject>();
            obj->setProperty ("version", 2);
            obj->setProperty ("name", n.name.isNotEmpty() ? n.name : ("Grain_" + juce::String (nodeIdx + 1)));
            obj->setProperty ("level", n.level); obj->setProperty ("pitchSemis", n.pitchSemis);
            obj->setProperty ("straighten", n.straighten); obj->setProperty ("detail", n.detail);
            obj->setProperty ("noise", n.noise); obj->setProperty ("organic", n.organic);
            obj->setProperty ("spread", n.spread); obj->setProperty ("fmAmt", n.fmAmt);
            obj->setProperty ("fmRatio", n.fmRatio); obj->setProperty ("pan", n.pan);
            obj->setProperty ("colour", n.colour.toString());
            obj->setProperty ("refFreqHz", frag.refFreqHz); obj->setProperty ("sampleRate", frag.sampleRate);
            obj->setProperty ("brightness", frag.brightness); obj->setProperty ("noisiness", frag.noisiness);
            obj->setProperty ("energy", frag.energy); obj->setProperty ("isStereo", frag.isStereo);

            const auto& srcL = ! frag.rawAudioL.empty() ? frag.rawAudioL : frag.rawAudio;
            const auto& srcR = ! frag.rawAudioR.empty() ? frag.rawAudioR : srcL;
            if (! srcL.empty()) { juce::MemoryBlock mbL (srcL.data(), srcL.size() * sizeof (float)); obj->setProperty ("audioL_b64", mbL.toBase64Encoding()); }
            if (! srcR.empty()) { juce::MemoryBlock mbR (srcR.data(), srcR.size() * sizeof (float)); obj->setProperty ("audioR_b64", mbR.toBase64Encoding()); }
            return targetFile.replaceWithText (juce::JSON::toString (juce::var (obj.release()), true));
        }


        bool loadGrainFile (const juce::File& file, float dropPos01 = 0.5f)
        {
            if (! file.existsAsFile()) return false;
            const auto parsed = juce::JSON::parse (file.loadFileAsString());
            auto* obj = parsed.getDynamicObject();
            if (obj == nullptr) return false;

            Fragment frag; frag.id = (int) cloud.size();
            frag.refFreqHz = (float) obj->getProperty ("refFreqHz"); if (frag.refFreqHz <= 20.0f) frag.refFreqHz = kC3Hz;
            frag.sampleRate = (float) obj->getProperty ("sampleRate"); if (frag.sampleRate <= 1000.0f) frag.sampleRate = 44100.0f;
            frag.brightness = (float) obj->getProperty ("brightness"); frag.noisiness = (float) obj->getProperty ("noisiness");
            frag.energy = std::max (0.2f, (float) obj->getProperty ("energy")); frag.isStereo = (bool) obj->getProperty ("isStereo");
            frag.sourcePos01 = juce::jlimit (0.0f, 1.0f, dropPos01);
            frag.cloudX = juce::jlimit (0.08f, 0.92f, dropPos01); frag.cloudY = juce::jlimit (0.15f, 0.85f, 1.0f - frag.brightness);
            const juce::String colStr = obj->getProperty ("colour").toString();
            frag.colour = colStr.isNotEmpty() ? juce::Colour::fromString (colStr) : juce::Colour (0xff2ee6a6);

            juce::MemoryBlock mbL, mbR;
            if (mbL.fromBase64Encoding (obj->getProperty ("audioL_b64").toString()) && mbL.getSize() >= sizeof (float))
            { const size_t n = mbL.getSize() / sizeof (float); frag.rawAudioL.resize (n); std::memcpy (frag.rawAudioL.data(), mbL.getData(), n * sizeof (float)); }
            if (mbR.fromBase64Encoding (obj->getProperty ("audioR_b64").toString()) && mbR.getSize() >= sizeof (float))
            { const size_t n = mbR.getSize() / sizeof (float); frag.rawAudioR.resize (n); std::memcpy (frag.rawAudioR.data(), mbR.getData(), n * sizeof (float)); }
            if (frag.rawAudioL.empty()) return false;
            if (frag.rawAudioR.empty()) frag.rawAudioR = frag.rawAudioL;
            frag.rawAudio.resize (frag.rawAudioL.size());
            for (size_t i = 0; i < frag.rawAudioL.size(); ++i) frag.rawAudio[i] = 0.5f * (frag.rawAudioL[i] + frag.rawAudioR[i]);

            ++cloudGeneration;
            if ((int) cloud.size() >= kMaxCloudFrags) cloud.back() = std::move (frag);
            else cloud.push_back (std::move (frag));

            const int newCloudIdx = (int) cloud.size() - 1;
            TimelineNode n; n.cloudIndex = newCloudIdx; n.timelinePos = juce::jlimit (0.0f, 1.0f, dropPos01);
            n.level = obj->hasProperty ("level") ? (float) obj->getProperty ("level") : 1.0f;
            n.pitchSemis = obj->hasProperty ("pitchSemis") ? (float) obj->getProperty ("pitchSemis") : 0.0f;
            n.straighten = obj->hasProperty ("straighten") ? (float) obj->getProperty ("straighten") : 0.0f;
            n.detail = obj->hasProperty ("detail") ? (float) obj->getProperty ("detail") : 1.0f;
            n.noise = obj->hasProperty ("noise") ? (float) obj->getProperty ("noise") : 0.0f;
            n.organic = obj->hasProperty ("organic") ? (float) obj->getProperty ("organic") : 0.25f;
            n.spread = obj->hasProperty ("spread") ? (float) obj->getProperty ("spread") : 0.45f;
            n.fmAmt = obj->hasProperty ("fmAmt") ? (float) obj->getProperty ("fmAmt") : 0.0f;
            n.fmRatio = obj->hasProperty ("fmRatio") ? (float) obj->getProperty ("fmRatio") : 1.0f;
            n.pan = obj->hasProperty ("pan") ? (float) obj->getProperty ("pan") : 0.0f;
            n.colour = cloud[(size_t) newCloudIdx].colour;
            n.name = obj->hasProperty ("name") ? obj->getProperty ("name").toString() : file.getFileNameWithoutExtension();

            if ((int) nodes.size() >= kMaxTimelineNodes) nodes.back() = std::move (n);
            else nodes.push_back (std::move (n));
            sortAndTrack ((int) nodes.size() - 1); rebake(); return true;
        }


        void startOrbPreview (int cloudIdx) { if (! cloud.empty() && onPreviewStart) onPreviewStart (cloud[(size_t) juce::jlimit (0, (int) cloud.size() - 1, cloudIdx)]); }
        void stopOrbPreview() { if (onPreviewStop) onPreviewStop(); }

        void autoPopulateTwelve()
        {
            nodes.clear();
            if (cloud.empty()) { rebake(); return; }
            const int numNodes = std::min (12, std::max (4, (int) cloud.size()));
            for (int i = 0; i < numNodes; ++i)
            {
                const int idx = (numNodes == 1) ? 0 : (int) std::round ((double) i / (double) (numNodes - 1) * (double) (cloud.size() - 1));
                const float pos = (numNodes == 1) ? 0.5f : 0.02f + 0.96f * ((float) i / (float) (numNodes - 1));
                TimelineNode n; n.cloudIndex = idx; n.timelinePos = pos; n.colour = cloud[(size_t) idx].colour; n.name = "Grain " + juce::String (idx + 1);
                nodes.push_back (n);
            }
            selectedNode = 0; rebake();
        }
        void autoPopulateFour() { autoPopulateTwelve(); }

        void randomizeTimeline (uint32_t seed)
        {
            if (cloud.empty()) return;
            juce::Random rng ((juce::int64) seed);
            nodes.clear();
            const int count = 6 + rng.nextInt (7);
            for (int i = 0; i < count; ++i)
            {
                const int idx = rng.nextInt ((int) cloud.size());
                TimelineNode n; n.cloudIndex = idx;
                n.timelinePos = (count == 1) ? 0.5f : std::clamp ((float) i / (float) (count - 1) + (rng.nextFloat() - 0.5f) * 0.05f, 0.02f, 0.98f);
                n.level = 0.85f + rng.nextFloat() * 0.25f;
                static constexpr float kMusicalPitches[5] = { -12.0f, 0.0f, 0.0f, 0.0f, 12.0f };
                n.pitchSemis = kMusicalPitches[rng.nextInt (5)];
                n.straighten = rng.nextFloat() * 0.25f; n.detail = 0.75f + rng.nextFloat() * 0.25f;
                n.noise = rng.nextFloat() * 0.12f; n.organic = 0.15f + rng.nextFloat() * 0.35f;
                n.spread = 0.25f + rng.nextFloat() * 0.45f; n.pan = (rng.nextFloat() - 0.5f) * 0.5f;
                n.colour = cloud[(size_t) idx].colour; n.name = "Grain " + juce::String (idx + 1);
                nodes.push_back (n);
            }
            sortAndTrack (0); rebake();
        }

        int addNode (int cloudIdx, float pos01)
        {
            if (cloud.empty() || (int) nodes.size() >= kMaxTimelineNodes) return selectedNode;
            const int ci = juce::jlimit (0, (int) cloud.size() - 1, cloudIdx);
            TimelineNode n; n.cloudIndex = ci; n.timelinePos = juce::jlimit (0.0f, 1.0f, pos01);
            n.colour = cloud[(size_t) ci].colour; n.name = "Grain " + juce::String (ci + 1);
            nodes.push_back (n); sortAndTrack ((int) nodes.size() - 1); rebake(); return selectedNode;
        }


        void moveNode (int idx, float newPos01) { if (idx >= 0 && idx < (int) nodes.size()) { nodes[(size_t) idx].timelinePos = juce::jlimit (0.0f, 1.0f, newPos01); sortAndTrack (idx); rebake(); } }
        void removeNode (int idx) { if (idx >= 0 && idx < (int) nodes.size() && nodes.size() > 1) { nodes.erase (nodes.begin() + idx); selectedNode = juce::jlimit (0, (int) nodes.size() - 1, selectedNode); rebake(); } }

        void updateSelectedNode (float level, float pitchSemis, float pan)
        {
            if (selectedNode < 0 || selectedNode >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) selectedNode];
            n.level = juce::jlimit (0.0f, 1.5f, level); n.pitchSemis = juce::jlimit (-24.0f, 24.0f, pitchSemis); n.pan = juce::jlimit (-1.0f, 1.0f, pan); rebake();
        }

        void updateSelectedNode (float level, float pitchSemis, float straighten, float detail, float noise, float organic, float pan = 0.0f)
        {
            if (selectedNode < 0 || selectedNode >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) selectedNode];
            n.level = juce::jlimit (0.0f, 1.5f, level); n.pitchSemis = juce::jlimit (-24.0f, 24.0f, pitchSemis);
            n.straighten = juce::jlimit (0.0f, 1.0f, straighten); n.detail = juce::jlimit (0.0f, 1.0f, detail);
            n.noise = juce::jlimit (0.0f, 1.0f, noise); n.organic = juce::jlimit (0.0f, 1.0f, organic); n.pan = juce::jlimit (-1.0f, 1.0f, pan); rebake();
        }

        bool isAutoPitch() const noexcept { return autoPitch; }
        void setAutoPitch (bool enabled)
        {
            if (autoPitch == enabled) return;
            autoPitch = enabled;
            ++cloudGeneration;
            rebake();
        }

        void updateSelectedNodeFull (float level, float pitchSemis, float straighten, float detail, float noise, float organic,
                                     float spread, float fmAmt, float fmRatio, float pan, float sizeMs = 550.0f)
        {
            if (selectedNode < 0 || selectedNode >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) selectedNode];
            const float clampedSize = juce::jlimit (40.0f, 1100.0f, sizeMs);
            const bool sizeChanged = std::abs (n.sizeMs - clampedSize) > 1.0f;
            n.level = juce::jlimit (0.0f, 1.5f, level); n.pitchSemis = juce::jlimit (-24.0f, 24.0f, pitchSemis);
            n.straighten = juce::jlimit (0.0f, 1.0f, straighten); n.detail = juce::jlimit (0.0f, 1.0f, detail);
            n.noise = juce::jlimit (0.0f, 1.0f, noise); n.organic = juce::jlimit (0.0f, 1.0f, organic);
            n.spread = juce::jlimit (0.0f, 1.0f, spread); n.fmAmt = juce::jlimit (0.0f, 1.0f, fmAmt);
            n.fmRatio = juce::jlimit (0.25f, 12.0f, fmRatio); n.pan = juce::jlimit (-1.0f, 1.0f, pan);
            n.sizeMs = clampedSize;
            rebake (sizeChanged ? selectedNode : -1);
        }

        float autoPitchSelectedNodeToC3()
        {
            if (selectedNode < 0 || selectedNode >= (int) nodes.size() || cloud.empty())
                return 0.0f;
            auto& n = nodes[(size_t) selectedNode];
            const int ci = juce::jlimit (0, (int) cloud.size() - 1, n.cloudIndex);
            float detHz = cloud[(size_t) ci].detectedFreqHz;
            if (snapshot != nullptr && selectedNode < (int) snapshot->nodes.size()
                && snapshot->nodes[(size_t) selectedNode].audio != nullptr)
                detHz = snapshot->nodes[(size_t) selectedNode].audio->detectedFreqHz;
            if (detHz <= 20.0f)
                return n.pitchSemis;
            const float targetSemis = std::clamp (12.0f * std::log2 (kC3Hz / detHz), -24.0f, 24.0f);
            n.pitchSemis = std::round (targetSemis * 100.0f) * 0.01f;
            rebake();
            return n.pitchSemis;
        }

        void selectNode (int idx) { if (nodes.empty()) { selectedNode = -1; return; } selectedNode = juce::jlimit (0, (int) nodes.size() - 1, idx); uiRev.fetch_add (1, std::memory_order_relaxed); }
        int getSelectedNodeIndex() const { return selectedNode; }
        const TimelineNode* getSelectedNode() const { return (selectedNode >= 0 && selectedNode < (int) nodes.size()) ? &nodes[(size_t) selectedNode] : nullptr; }
        const std::vector<Fragment>& getCloud() const { return cloud; }
        const std::vector<TimelineNode>& getNodes() const { return nodes; }
        const juce::String& getSampleName() const { return sampleName; }
        const juce::String& getSamplePath() const { return samplePath; }
        std::shared_ptr<const Snapshot> getSnapshot() const { return snapshot; }
        uint32_t getUiRevision() const { return uiRev.load (std::memory_order_relaxed); }


        juce::String serialiseNodes() const
        {
            juce::String s;
            for (size_t i = 0; i < nodes.size(); ++i)
            {
                const auto& n = nodes[i];
                if (i > 0) s << ";";
                s << n.cloudIndex << "," << n.timelinePos << "," << n.level << "," << n.pitchSemis << ","
                  << n.straighten << "," << n.detail << "," << n.noise << "," << n.organic << ","
                  << n.pan << "," << n.spread << "," << n.fmAmt << "," << n.fmRatio;
            }
            return s;
        }

        void deserialiseNodes (const juce::String& text)
        {
            if (text.isEmpty() || cloud.empty()) return;
            std::vector<TimelineNode> parsed;
            for (const auto& row : juce::StringArray::fromTokens (text, ";", ""))
            {
                const auto cols = juce::StringArray::fromTokens (row, ",", "");
                if (cols.size() < 8) continue;
                TimelineNode n;
                n.cloudIndex = juce::jlimit (0, (int) cloud.size() - 1, cols[0].getIntValue());
                n.timelinePos = juce::jlimit (0.0f, 1.0f, cols[1].getFloatValue());
                n.level = juce::jlimit (0.0f, 1.5f, cols[2].getFloatValue());
                n.pitchSemis = juce::jlimit (-24.0f, 24.0f, cols[3].getFloatValue());
                n.straighten = juce::jlimit (0.0f, 1.0f, cols[4].getFloatValue());
                n.detail = juce::jlimit (0.0f, 1.0f, cols[5].getFloatValue());
                n.noise = juce::jlimit (0.0f, 1.0f, cols[6].getFloatValue());
                n.organic = juce::jlimit (0.0f, 1.0f, cols[7].getFloatValue());
                n.pan = (cols.size() >= 9) ? juce::jlimit (-1.0f, 1.0f, cols[8].getFloatValue()) : 0.0f;
                n.spread = (cols.size() >= 10) ? juce::jlimit (0.0f, 1.0f, cols[9].getFloatValue()) : 0.45f;
                n.fmAmt = (cols.size() >= 11) ? juce::jlimit (0.0f, 1.0f, cols[10].getFloatValue()) : 0.0f;
                n.fmRatio = (cols.size() >= 12) ? juce::jlimit (0.25f, 12.0f, cols[11].getFloatValue()) : 1.0f;
                n.colour = cloud[(size_t) n.cloudIndex].colour; n.name = "Grain " + juce::String (n.cloudIndex + 1);
                parsed.push_back (n);
            }
            if (! parsed.empty()) { nodes = std::move (parsed); sortAndTrack (0); rebake(); }
        }

        DisplayState display;


    private:
        void sortAndTrack (int trackIdx)
        {
            if (nodes.empty()) { selectedNode = -1; return; }
            for (size_t i = 0; i < nodes.size(); ++i)
                nodes[i].colour = cloud[(size_t) juce::jlimit (0, (int) cloud.size() - 1, nodes[i].cloudIndex)].colour;
            const auto targetPos = nodes[(size_t) juce::jlimit (0, (int) nodes.size() - 1, trackIdx)].timelinePos;
            const int targetCid  = nodes[(size_t) juce::jlimit (0, (int) nodes.size() - 1, trackIdx)].cloudIndex;
            std::sort (nodes.begin(), nodes.end(), [] (const TimelineNode& a, const TimelineNode& b) { return a.timelinePos < b.timelinePos; });
            selectedNode = 0;
            for (int i = 0; i < (int) nodes.size(); ++i)
                if (std::abs (nodes[(size_t) i].timelinePos - targetPos) < 1.0e-5f && nodes[(size_t) i].cloudIndex == targetCid) { selectedNode = i; break; }
        }

        void rebake (int forceNodeIdx = -1)
        {
            auto next = std::make_shared<Snapshot>();
            next->generation = ++snapshotSeq; next->nodes.reserve (nodes.size());
            const auto prevSnap = snapshot;
            for (int idx = 0; idx < (int) nodes.size(); ++idx)
            {
                const auto& n = nodes[(size_t) idx];
                if (cloud.empty()) break;
                const int ci = juce::jlimit (0, (int) cloud.size() - 1, n.cloudIndex);
                std::shared_ptr<const BakedAudio> reusedAudio;
                if (idx != forceNodeIdx && prevSnap != nullptr && idx < (int) prevSnap->nodes.size())
                {
                    const auto& prevNode = prevSnap->nodes[(size_t) idx];
                    if (prevNode.audio != nullptr && prevNode.audio->cloudGeneration == cloudGeneration && prevNode.audio->cloudIndex == ci)
                        reusedAudio = prevNode.audio;
                }

                BakedNode bn;
                bn.timelinePos = n.timelinePos; bn.level = n.level; bn.pitchSemis = n.pitchSemis;
                bn.pitchRatio = std::exp2 (n.pitchSemis / 12.0f); bn.straightenAmt = n.straighten;
                bn.detailAmt = n.detail; bn.noiseAmt = n.noise; bn.organicAmt = n.organic;
                bn.spreadAmt = n.spread; bn.fmAmt = n.fmAmt; bn.fmRatio = n.fmRatio; bn.pan = n.pan;
                bn.audio = (reusedAudio != nullptr) ? reusedAudio : bakeAudio (cloud[(size_t) ci], ci, cloudGeneration, n.sizeMs, autoPitch);
                if (bn.audio != nullptr)
                    cloud[(size_t) ci].detectedFreqHz = bn.audio->detectedFreqHz;
                next->nodes.push_back (std::move (bn));
            }
            snapshot = next; uiRev.fetch_add (1, std::memory_order_relaxed);
            if (onSnapshotReady) onSnapshotReady (next);
        }

        std::vector<Fragment> cloud;
        std::vector<TimelineNode> nodes;
        int selectedNode = 0;
        bool autoPitch = false;
        uint64_t cloudGeneration = 0, snapshotSeq = 0;
        juce::String sampleName, samplePath;
        std::shared_ptr<const Snapshot> snapshot;
        std::atomic<uint32_t> uiRev { 1 };
    };


    class FrakmentsOscillator
    {
    public:
        static constexpr int kCtrlInterval = 32;
        static constexpr int kChorusGroups = 8;

        FrakmentsOscillator() noexcept { cosLut = getCosLut().data(); sinLut = getSinLut().data(); }

        void prepare (double sr)
        {
            sampleRate = sr > 0.0 ? sr : 44100.0;
            cosLut = getCosLut().data(); sinLut = getSinLut().data();
            cachedSampleRate = -1.0;
            reset (0.0f);
        }

        void reset (float startPhase01)
        {
            const float phStart = startPhase01 - std::floor (startPhase01);
            for (int g = 0; g < kChorusGroups; ++g)
            {
                chorusPhase[(size_t) g] = std::fmod ((double) phStart + (double) g * 0.125, 1.0);
                driftWalk[(size_t) g] = 0.0f;
                driftVel[(size_t) g] = 0.0f;
            }

            nodeState = {};
            nodeGains.fill (0.0f);
            activeIdxA = 0; activeIdxB = -1;
            hasInitGains = false; hasInitControl = false;
            lastNodeCount = 0; ctrlCounter = 0;
            envTimeCursor = 0.0f; envDirection = 1.0f;
            fmPhase = 0u; globalCtrl = {}; hasGlobalCtrl = false;
            driftRng = 0x9e3779b9u ^ (uint32_t) (phStart * 65535.0f);
        }

        void processStereoSample (const Snapshot* snap, const Controls& ctrl, double baseDt, double voiceSeed, float& outL, float& outR) noexcept
        { globalCtrl = ctrl; hasGlobalCtrl = true; processStereoSampleInternal (snap, ctrl.pos, baseDt, voiceSeed, 0.45f, outL, outR); }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float& outL, float& outR) noexcept
        { hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, 0.45f, outL, outR); }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float decaySec, float& outL, float& outR) noexcept
        { hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, decaySec, outL, outR); }


        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, double& outL, double& outR) noexcept
        { float fL = 0.0f, fR = 0.0f; hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, 0.45f, fL, fR); outL = fL; outR = fR; }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float decaySec, double& outL, double& outR) noexcept
        { float fL = 0.0f, fR = 0.0f; hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, decaySec, fL, fR); outL = fL; outR = fR; }

        float processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float decaySec = 0.45f) noexcept
        { float fL = 0.0f, fR = 0.0f; hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, decaySec, fL, fR); return 0.5f * (fL + fR); }

        void processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float decaySec, float& outL, float& outR) noexcept
        { hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, decaySec, outL, outR); }

        void processChunk (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float decaySec, float* outL, float* outR, int numSamples) noexcept
        {
            hasGlobalCtrl = false;
            for (int i = 0; i < numSamples; ++i)
            { float l = 0.0f, r = 0.0f; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, decaySec, l, r); if (outL) outL[i] += l; if (outR) outR[i] += r; }
        }

    private:
        struct NodeVoiceState
        {
            std::array<uint32_t, kMaxPartials> phase {}, inc {}, diff {};
            std::array<float, kMaxPartials> gainL {}, gainR {}, gainStepL {}, gainStepR {};
            std::array<float, kMaxPartials> noiseU {}, noiseV {}, noiseAlpha {}, noiseNorm {};
            std::array<uint32_t, kMaxPartials> rng {};
            float panL = 1.0f, panR = 1.0f, panStepL = 0.0f, panStepR = 0.0f;
            float spread = 0.45f, spreadStep = 0.0f;
            float organic = 0.25f, organicStep = 0.0f;
            float noise = 0.0f, noiseStep = 0.0f;
            bool init = false;
        };

        static uint32_t xorshift (uint32_t& x) noexcept
        { if (x == 0u) x = 0x6d2b79f5u; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }


        void processStereoSampleInternal (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                          float decaySec, float& outL, float& outR) noexcept
        {
            outL = 0.0f; outR = 0.0f;
            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0) return;

            const int curCount = (int) snap->nodes.size();
            if (curCount != lastNodeCount)
            {
                lastNodeCount = curCount;
                hasInitControl = false; hasInitGains = false;
                nodeGains.fill (0.0f); nodeState = {};
            }

            if (! hasInitControl || --ctrlCounter <= 0)
            {
                rebuildControlBlock (snap, pos01, baseDt, voiceSeed, decaySec);
                ctrlCounter = kCtrlInterval;
            }

            const float* const cLut = cosLut;
            const float* const sLut = sinLut;
            float accL = 0.0f, accR = 0.0f;

            const int activeList[2] = { activeIdxA, activeIdxB };
            for (int slot = 0; slot < 2; ++slot)
            {
                const int ni = activeList[slot];
                if (ni < 0 || ni >= curCount) continue;
                const float ng = nodeGains[(size_t) ni];
                const auto& node = snap->nodes[(size_t) ni];
                if (ng <= 1.0e-4f || node.audio == nullptr) continue;

                auto& st = nodeState[(size_t) ni];
                const int pn = std::min (kMaxPartials, node.audio->numPartials);

                st.panL += st.panStepL; st.panR += st.panStepR;
                st.spread += st.spreadStep; st.organic += st.organicStep; st.noise += st.noiseStep;

                const float noise   = std::clamp (st.noise, 0.0f, 1.0f);
                const float organic = std::clamp (st.organic, 0.0f, 1.0f);
                const float spread  = std::clamp (st.spread, 0.0f, 1.0f);
                const float fmAmt   = std::clamp (node.fmAmt + (hasGlobalCtrl ? globalCtrl.fmAmt : 0.0f), 0.0f, 1.0f);
                const float fmRatio = (hasGlobalCtrl && globalCtrl.fmAmt > 0.005f) ? globalCtrl.fmRatio : node.fmRatio;

                const float tonalMix = std::cos (noise * 1.5707963f);
                const float noiseMix = std::sin (noise * 1.5707963f);

                uint32_t fmModOffset = 0u;
                if (fmAmt > 0.002f)
                {
                    const uint32_t fmInc = (uint32_t) (std::clamp (baseDt * (double) node.pitchRatio * (double) fmRatio, 0.0, 0.45) * kPhaseScale32);
                    fmPhase += fmInc;
                    fmModOffset = (uint32_t) (int32_t) ((double) sLut[fmPhase >> 20] * (double) fmAmt * 0.24 * kPhaseScale32);
                }

                const float stereoPanSpan = spread * 0.92f;
                const uint32_t spread32 = (uint32_t) ((double) (spread * 1.45f) * (kPhaseScale32 / kTwoPiD));
                float nodeL = 0.0f, nodeR = 0.0f;

                for (int p = 0; p < pn; ++p)
                {
                    st.gainL[(size_t) p] += st.gainStepL[(size_t) p];
                    st.gainR[(size_t) p] += st.gainStepR[(size_t) p];
                    const float gL = st.gainL[(size_t) p];
                    const float gR = st.gainR[(size_t) p];
                    const uint32_t inc = st.inc[(size_t) p];

                    if (inc == 0u || (gL + gR) <= 1.0e-5f) { st.phase[(size_t) p] += inc; continue; }

                    const uint32_t ph = st.phase[(size_t) p];
                    st.phase[(size_t) p] = ph + inc;

                    const uint32_t localFm = (p < 4) ? (fmModOffset >> p) : 0u;
                    const uint32_t spreadOff = (p > 0) ? ((p & 1) ? spread32 : (uint32_t) (-(int32_t) spread32)) : 0u;
                    const uint32_t phL = ph + localFm + spreadOff;
                    const uint32_t phR = ph + st.diff[(size_t) p] + localFm - spreadOff;

                    const uint32_t iL = phL >> 20, iR = phR >> 20;
                    const float cL = cLut[iL] + (cLut[iL + 1u] - cLut[iL]) * ((float) (phL & 0xFFFFFu) * (1.0f / 1048576.0f));
                    const float cR = cLut[iR] + (cLut[iR + 1u] - cLut[iR]) * ((float) (phR & 0xFFFFFu) * (1.0f / 1048576.0f));
                    float sigL = cL, sigR = cR;

                    if (noise > 0.005f)
                    {
                        const float w1 = (float) (int32_t) xorshift (st.rng[(size_t) p]) * (1.0f / 2147483648.0f);
                        const float w2 = (float) (int32_t) xorshift (st.rng[(size_t) p]) * (1.0f / 2147483648.0f);
                        const float a = st.noiseAlpha[(size_t) p];
                        st.noiseU[(size_t) p] += (w1 - st.noiseU[(size_t) p]) * a;
                        st.noiseV[(size_t) p] += (w2 - st.noiseV[(size_t) p]) * a;
                        const float norm = st.noiseNorm[(size_t) p] * 1.45f;
                        const float nL = (st.noiseU[(size_t) p] * norm * cL - st.noiseV[(size_t) p] * norm * sLut[iL]) * 0.70710678f;
                        const float nR = (st.noiseU[(size_t) p] * norm * cR - st.noiseV[(size_t) p] * norm * sLut[iR]) * 0.70710678f;
                        sigL = cL * tonalMix + nL * noiseMix;
                        sigR = cR * tonalMix + nR * noiseMix;
                    }

                    const float pPan = (p == 0) ? 0.0f : (((p & 1) ? 1.0f : -1.0f) * stereoPanSpan);
                    nodeL += sigL * gL * (1.0f - pPan * 0.45f);
                    nodeR += sigR * gR * (1.0f + pPan * 0.45f);
                }

                const float width = 1.0f + 0.55f * organic;
                const float mid = 0.5f * (nodeL + nodeR), side = 0.5f * (nodeL - nodeR) * width;
                accL += (mid + side) * ng * st.panL;
                accR += (mid - side) * ng * st.panR;
            }
            outL = accL; outR = accR;
        }

        void rebuildControlBlock (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float decaySec) noexcept
        {
            const auto& nodes = snap->nodes;
            const int count = std::min (kMaxTimelineNodes, (int) nodes.size());

            const float dtSec = (float) ((double) kCtrlInterval / std::max (8000.0, sampleRate));
            envTimeCursor += envDirection * dtSec * 14.0f;
            if (envTimeCursor >= (float) (kEnvFrames - 1)) { envTimeCursor = (float) (kEnvFrames - 1); envDirection = -1.0f; }
            else if (envTimeCursor <= 0.0f) { envTimeCursor = 0.0f; envDirection = 1.0f; }

            const int f0 = std::clamp ((int) envTimeCursor, 0, kEnvFrames - 2), f1 = f0 + 1;
            const float fAlpha = envTimeCursor - (float) f0;

            int idxA = 0, idxB = 0; float t = 0.0f;
            if (count == 1 || pos01 <= nodes[0].timelinePos) { idxA = idxB = 0; }
            else if (pos01 >= nodes[(size_t) (count - 1)].timelinePos) { idxA = idxB = count - 1; }
            else
            {
                for (int i = 0; i < count - 1; ++i)
                    if (pos01 >= nodes[(size_t) i].timelinePos && pos01 <= nodes[(size_t) (i + 1)].timelinePos)
                    {
                        idxA = i; idxB = i + 1;
                        t = std::clamp ((pos01 - nodes[(size_t) idxA].timelinePos) / std::max (1.0e-5f, nodes[(size_t) idxB].timelinePos - nodes[(size_t) idxA].timelinePos), 0.0f, 1.0f);
                        break;
                    }
            }
            activeIdxA = idxA; activeIdxB = (idxB != idxA) ? idxB : -1;

            if (std::abs (decaySec - cachedDecaySec) > 1.0e-4f || std::abs (sampleRate - cachedSampleRate) > 0.5)
            { cachedDecaySec = decaySec; cachedSampleRate = sampleRate; cachedGainAlpha = (float) (1.0 - std::exp (-(double) kCtrlInterval / (0.008 * sampleRate))); }

            const float wA = (idxA == idxB) ? 1.0f : std::cos (t * 1.5707963f);
            const float wB = (idxA == idxB) ? 0.0f : std::sin (t * 1.5707963f);
            if (! hasInitGains) { nodeGains.fill (0.0f); nodeGains[(size_t) idxA] = wA; if (idxB != idxA) nodeGains[(size_t) idxB] = wB; hasInitGains = true; }
            else
                for (int i = 0; i < count; ++i)
                { const float targetW = (i == idxA) ? wA : ((i == idxB && idxB != idxA) ? wB : 0.0f); nodeGains[(size_t) i] += (targetW - nodeGains[(size_t) i]) * cachedGainAlpha; }

            for (int g = 0; g < kChorusGroups; ++g)
            {
                const float rnd = (float) (int32_t) xorshift (driftRng) * (1.0f / 2147483648.0f);
                driftVel[(size_t) g] = driftVel[(size_t) g] * 0.955f + rnd * 0.085f;
                driftWalk[(size_t) g] = std::clamp (driftWalk[(size_t) g] * 0.988f + driftVel[(size_t) g] * 0.65f, -1.0f, 1.0f);
            }

            constexpr float invCtrl = 1.0f / (float) kCtrlInterval;
            const int activeList[2] = { activeIdxA, activeIdxB };
            for (int slot = 0; slot < 2; ++slot)
            {
                const int i = activeList[slot];
                if (i < 0 || i >= count) continue;
                const auto& bn = nodes[(size_t) i];
                auto& st = nodeState[(size_t) i];
                if (bn.audio == nullptr) continue;

                const auto& ba = *bn.audio;
                const int pn = std::min (kMaxPartials, ba.numPartials);

                const float globalDet   = hasGlobalCtrl ? globalCtrl.detail : 1.0f;
                const float effDetail   = std::clamp (bn.detailAmt * globalDet, 0.0f, 1.0f);
                const float effStraight = std::clamp (bn.straightenAmt + (hasGlobalCtrl ? globalCtrl.straight : 0.0f), 0.0f, 1.0f);
                const float effNoise    = std::clamp (bn.noiseAmt + (hasGlobalCtrl ? globalCtrl.noise : 0.0f), 0.0f, 1.0f);
                const float effOrganic  = std::clamp (bn.organicAmt + (hasGlobalCtrl ? (globalCtrl.organic - 0.5f) : 0.0f), 0.0f, 1.0f);
                const float effSpread   = std::clamp (bn.spreadAmt + (hasGlobalCtrl ? (globalCtrl.spread - 0.35f) : 0.0f), 0.0f, 1.0f);

                // DETAIL: a 0% deja únicamente p=0 (seno puro sin alterar frecuencia -> cero ring mod)
                const float activeDetail  = std::clamp ((effDetail - 0.02f) / 0.98f, 0.0f, 1.0f);
                const float detailCurve   = std::pow (activeDetail, 1.75f);
                const float maxActiveHarm = detailCurve * (float) std::max (1, pn - 1);
                const float pureSineBoost = std::clamp (1.0f - effDetail * 3.5f, 0.0f, 1.0f);

                const float panAngle = (std::clamp (bn.pan, -1.0f, 1.0f) + 1.0f) * 0.78539816f;
                const float tPanL = std::cos (panAngle) * 1.41421356f * bn.level;
                const float tPanR = std::sin (panAngle) * 1.41421356f * bn.level;

                if (! st.init)
                {
                    st.panL = tPanL; st.panR = tPanR; st.panStepL = st.panStepR = 0.0f;
                    st.spread = effSpread; st.spreadStep = 0.0f;
                    st.organic = effOrganic; st.organicStep = 0.0f;
                    st.noise = effNoise; st.noiseStep = 0.0f;
                }
                else
                {
                    st.panStepL = (tPanL - st.panL) * invCtrl; st.panStepR = (tPanR - st.panR) * invCtrl;
                    st.spreadStep = (effSpread - st.spread) * invCtrl;
                    st.organicStep = (effOrganic - st.organic) * invCtrl;
                    st.noiseStep = (effNoise - st.noise) * invCtrl;
                }

                for (int p = 0; p < pn; ++p)
                {
                    const auto& pr = ba.partials[(size_t) p];
                    const float wDet = (p == 0) ? 1.0f : (activeDetail <= 0.0f ? 0.0f : std::clamp (maxActiveHarm - (float) (p - 1), 0.0f, 1.0f));
                    const float ratioNow = (p == 0) ? pr.naturalRatio : (pr.naturalRatio + (pr.harmonicIdx - pr.naturalRatio) * effStraight);

                    const float driftVal = driftWalk[(size_t) ((p + (int) (voiceSeed * 7.0)) & 7)];
                    const float orgScale = effOrganic * (1.0f - effStraight * 0.85f);
                    const double detuneRatio = (p == 0) ? (1.0 + (double) driftVal * 0.0012 * (double) orgScale)
                                                        : (1.0 + (double) driftVal * 0.0085 * (double) orgScale);
                    const double inc = baseDt * (double) bn.pitchRatio * (double) ratioNow * detuneRatio;

                    const float aa = inc > 0.39 ? std::clamp ((float) ((0.47 - inc) / 0.08), 0.0f, 1.0f) : 1.0f;
                    const double safeInc = (inc > 0.0 && inc < 0.49) ? inc : 0.0;

                    const float rawEnv = pr.timeEnv[(size_t) f0] * (1.0f - fAlpha) + pr.timeEnv[(size_t) f1] * fAlpha;
                    const float dynEnv = rawEnv * (1.0f - effStraight) + 1.0f * effStraight;
                    const float orgAmp = (p == 0) ? 1.0f : std::clamp (1.0f + driftVal * 0.78f * orgScale, 0.15f, 1.85f);
                    const float envScale = aa * wDet * dynEnv * orgAmp;

                    float targetL = pr.ampL * envScale;
                    float targetR = pr.ampR * envScale;
                    if (p == 0 && pureSineBoost > 0.0f)
                    {
                        targetL = targetL * (1.0f - pureSineBoost) + 0.32f * pureSineBoost;
                        targetR = targetR * (1.0f - pureSineBoost) + 0.32f * pureSineBoost;
                    }

                    if (! st.init)
                    { st.gainL[(size_t) p] = targetL; st.gainR[(size_t) p] = targetR; st.gainStepL[(size_t) p] = st.gainStepR[(size_t) p] = 0.0f; }
                    else
                    { st.gainStepL[(size_t) p] = (targetL - st.gainL[(size_t) p]) * invCtrl; st.gainStepR[(size_t) p] = (targetR - st.gainR[(size_t) p]) * invCtrl; }

                    st.inc[(size_t) p] = safeInc > 0.0 ? (uint32_t) (safeInc * kPhaseScale32) : 0u;
                    st.diff[(size_t) p] = (uint32_t) (int32_t) ((double) pr.diffRad * (kPhaseScale32 / kTwoPiD));

                    if (effNoise > 0.005f)
                    {
                        if (st.rng[(size_t) p] == 0u) st.rng[(size_t) p] = 0x9e3779b9u ^ (uint32_t) ((i + 1) * 7919 + (p + 1) * 104729);
                        const double hz = safeInc * sampleRate;
                        const double bwHz = std::clamp (hz * (0.045 + 0.12 * (double) effNoise), 18.0, 440.0);
                        const double a = std::clamp (1.0 - std::exp (-kTwoPiD * bwHz / sampleRate), 0.002, 0.45);
                        st.noiseAlpha[(size_t) p] = (float) a;
                        st.noiseNorm[(size_t) p] = (float) std::sqrt (3.0 * (2.0 - a) / a);
                    }
                    if (st.phase[(size_t) p] == 0u)
                        st.phase[(size_t) p] = phase01To32 (std::fmod ((double) (i + 1) * 0.173 + (double) p * 0.61803398875, 1.0));
                }
                for (int p = pn; p < kMaxPartials; ++p)
                { st.inc[(size_t) p] = 0u; st.gainL[(size_t) p] = st.gainR[(size_t) p] = st.gainStepL[(size_t) p] = st.gainStepR[(size_t) p] = 0.0f; }
                st.init = true;
            }
            hasInitControl = true;
        }
        const float* cosLut = nullptr;
        const float* sinLut = nullptr;
        double sampleRate = 44100.0, cachedSampleRate = -1.0;
        float cachedDecaySec = -1.0f, cachedGainAlpha = 0.1f;
        int activeIdxA = 0, activeIdxB = -1, lastNodeCount = 0;
        std::array<float, kMaxTimelineNodes> nodeGains {};
        std::array<NodeVoiceState, kMaxTimelineNodes> nodeState {};
        std::array<double, kChorusGroups> chorusPhase {};
        std::array<float, kChorusGroups> driftWalk {};
        std::array<float, kChorusGroups> driftVel {};
        uint32_t driftRng = 0x9e3779b9u;
        bool hasInitGains = false, hasInitControl = false;
        int ctrlCounter = 0;
        float envTimeCursor = 0.0f, envDirection = 1.0f;
        uint32_t fmPhase = 0u;
        Controls globalCtrl {}; bool hasGlobalCtrl = false;
    };

    class FrakmentsPreviewPlayer
    {
    public:
        void prepare (double sr) { sampleRate = sr > 0.0 ? sr : 44100.0; osc.prepare (sampleRate); gain = 0.0f; wantActive = false; }
        void trigger (const Fragment& frag)
        {
            TimelineNode temp; temp.cloudIndex = frag.id; temp.timelinePos = 0.5f; temp.level = 1.0f;
            temp.detail = 1.0f; temp.organic = 0.25f; temp.spread = 0.45f; temp.colour = frag.colour;
            auto prevSnap = std::make_shared<Snapshot>(); prevSnap->generation = ++previewSeq;
            prevSnap->nodes.push_back (bakeNode (frag, temp, previewSeq));
            start (std::move (prevSnap));
        }
        void trigger (std::shared_ptr<const Snapshot> snap) { start (std::move (snap)); }
        void release() { stop(); }
        void start (std::shared_ptr<const Snapshot> snap) { const juce::SpinLock::ScopedLockType sl (lock); pendingSnap = std::move (snap); hasPending = true; wantActive = true; }
        void stop() { const juce::SpinLock::ScopedLockType sl (lock); wantActive = false; }
        void process (juce::AudioBuffer<float>& out) noexcept
        {
            bool activeNow = false;
            {
                const juce::SpinLock::ScopedTryLockType sl (lock);
                if (sl.isLocked()) { if (hasPending) { activeSnap = pendingSnap; pendingSnap.reset(); hasPending = false; osc.reset (0.0f); } activeNow = wantActive; }
                else activeNow = wantActive;
            }
            if ((! activeNow && gain <= 0.0001f) || activeSnap == nullptr) return;
            const int numSamples = out.getNumSamples();
            if (numSamples <= 0 || out.getNumChannels() <= 0) return;
            float* outL = out.getWritePointer (0);
            float* outR = (out.getNumChannels() > 1) ? out.getWritePointer (1) : nullptr;
            const float attStep = (float) (1.0 / (0.012 * sampleRate)), relStep = (float) (1.0 / (0.080 * sampleRate));
            const double c3Dt = (double) kC3Hz / sampleRate;
            const Snapshot* snapPtr = activeSnap.get();

            for (int i = 0; i < numSamples; ++i)
            {
                gain = activeNow ? std::min (1.0f, gain + attStep) : std::max (0.0f, gain - relStep);
                if (gain <= 0.0001f) break;
                float sL = 0.0f, sR = 0.0f;
                osc.processStereoSample (snapPtr, 0.5f, c3Dt, 0.35, 0.25f, sL, sR);
                const float g = gain * 0.42f;
                outL[i] += sL * g; if (outR != nullptr) outR[i] += sR * g;
            }
        }
    private:
        juce::SpinLock lock;
        std::shared_ptr<const Snapshot> activeSnap, pendingSnap;
        bool hasPending = false, wantActive = false;
        float gain = 0.0f; double sampleRate = 44100.0; uint64_t previewSeq = 1;
        FrakmentsOscillator osc;
    };
}


