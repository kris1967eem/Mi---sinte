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
    inline constexpr int kFragRawLen       = 16384;                  // ~371 ms de audio real por grano
    inline constexpr int kMaxPartials      = 48;
    inline constexpr int kEnvFrames        = 8;                      // 8 frames temporales de evolucion real
    inline constexpr int kMaxCloudFrags    = 36;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kNumNoiseBands    = 16;
    inline constexpr int kSinLutBits       = 12;
    inline constexpr int kSinLutSize       = 1 << kSinLutBits;
    inline constexpr int kSinLutMask       = kSinLutSize - 1;
    inline constexpr int kCosLutOffset     = kSinLutSize / 4;
    inline constexpr float kC4Hz           = 261.625565f;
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

        float refFreqHz = kC4Hz;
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
        float organic = 0.0f;
        float pan = 0.0f;
        juce::Colour colour { 0xff2ee6a6 };
        juce::String name;
    };

    struct Partial
    {
        float freqRatio = 1.0f;
        float ampL = 0.0f;
        float ampR = 0.0f;
        float cosDiffLR = 1.0f;
        float sinDiffLR = 0.0f;
        float diffRad = 0.0f;
        float cohPhase01 = 0.0f;
        std::array<float, kEnvFrames> timeEnv { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    };

    struct BakedAudio
    {
        uint64_t cloudGeneration = 0;
        int cloudIndex = -1;
        float straighten = 0.0f;
        float detail = 1.0f;
        float refFreqHz = kC4Hz;
        float bakedSampleRate = 44100.0f;
        float noiseBright = 0.5f;
        float noiseWarmth = 0.5f;
        float p0Boost = 1.0f;
        int numPartials = 0;
        std::array<Partial, kMaxPartials> partials {};
        std::vector<float> grainL;
        std::vector<float> grainR;
        float grainMix = 0.35f;
    };

    struct BakedNode
    {
        float timelinePos = 0.0f;
        float level = 1.0f;
        float pitchSemis = 0.0f;
        float pitchRatio = 1.0f;
        float detailAmt = 1.0f;
        float noiseAmt = 0.0f;
        float organicAmt = 0.0f;
        float pan = 0.0f;
        std::shared_ptr<const BakedAudio> audio;
    };

    struct Snapshot
    {
        uint64_t generation = 0;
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
        const int minLag = std::max (4, (int) std::floor (sr / 780.0));
        const int maxLag = std::min (winN / 2 - 2, (int) std::ceil (sr / 55.0));
        if (maxLag <= minLag + 2)
            return;

        std::vector<double> diff ((size_t) (maxLag + 1), 0.0);
        std::vector<double> cmndf ((size_t) (maxLag + 1), 1.0);
        const int nCmp = winN - maxLag;

        double runningSum = 0.0;
        for (int tau = 1; tau <= maxLag; ++tau)
        {
            double dSum = 0.0;
            for (int n = 0; n < nCmp; n += 2)
            {
                const double dv = (double) samples[n] - (double) samples[n + tau];
                dSum += dv * dv;
            }
            diff[(size_t) tau] = dSum;
            runningSum += dSum;
            cmndf[(size_t) tau] = (runningSum > 1.0e-12) ? (dSum * (double) tau / runningSum) : 1.0;
        }

        int bestTau = -1;
        double minVal = 1.0;
        for (int tau = minLag + 1; tau < maxLag; ++tau)
        {
            const double cur = cmndf[(size_t) tau];
            if (cur < 0.16 && cur <= cmndf[(size_t) (tau - 1)] && cur <= cmndf[(size_t) (tau + 1)])
            {
                bestTau = tau;
                minVal = cur;
                break;
            }
        }

        if (bestTau < 0)
        {
            for (int tau = minLag + 1; tau < maxLag; ++tau)
            {
                if (cmndf[(size_t) tau] < minVal)
                {
                    minVal = cmndf[(size_t) tau];
                    bestTau = tau;
                }
            }
        }

        if (bestTau <= minLag || minVal >= 0.35)
            return;

        const double s0 = cmndf[(size_t) (bestTau - 1)];
        const double s1 = cmndf[(size_t) bestTau];
        const double s2 = cmndf[(size_t) (bestTau + 1)];
        const double denom = 2.0 * (2.0 * s1 - s2 - s0);
        double tauExact = (double) bestTau;
        if (std::abs (denom) > 1.0e-9)
            tauExact += std::clamp ((s2 - s0) / denom, -0.5, 0.5);

        const float hz = (float) (sr / std::max (1.0, tauExact));
        if (hz >= 50.0f && hz <= 780.0f)
        {
            outHz = hz;
            outClarity = std::clamp ((float) (1.0 - minVal), 0.0f, 1.0f);
        }
    }

    inline void separateCloudOrbs (std::vector<Fragment>& cloud)
    {
        const int n = (int) cloud.size();
        if (n <= 1)
            return;

        constexpr float kAspectX = 3.1f;
        constexpr float kMinDist = 0.225f;

        for (int iter = 0; iter < 36; ++iter)
        {
            for (int i = 0; i < n; ++i)
            {
                for (int j = i + 1; j < n; ++j)
                {
                    float dx = (cloud[(size_t) j].cloudX - cloud[(size_t) i].cloudX) * kAspectX;
                    float dy = (cloud[(size_t) j].cloudY - cloud[(size_t) i].cloudY);
                    float d = std::hypot (dx, dy);

                    if (d < 1.0e-5f)
                    {
                        const float ang = (float) ((i * 7 + j * 13) % 16) * 0.392699f;
                        dx = std::cos (ang) * 0.02f;
                        dy = std::sin (ang) * 0.02f;
                        d = 0.02f;
                    }

                    if (d < kMinDist)
                    {
                        const float push = (kMinDist - d) * 0.42f / d;
                        const float px = (dx * push) / kAspectX;
                        const float py = dy * push;
                        cloud[(size_t) i].cloudX -= px;
                        cloud[(size_t) i].cloudY -= py;
                        cloud[(size_t) j].cloudX += px;
                        cloud[(size_t) j].cloudY += py;
                    }
                }
            }

            for (auto& f : cloud)
            {
                f.cloudX = std::clamp (f.cloudX, 0.06f, 0.94f);
                f.cloudY = std::clamp (f.cloudY, 0.12f, 0.88f);
            }
        }
    }
    inline std::vector<Fragment> createDefaultCloud()
    {
        std::vector<Fragment> cloud;
        cloud.reserve (16);

        struct PresetSpec
        {
            float bright;
            float noise;
            float formant1Hz;
            float formant2Hz;
            float oddMix;
            float chordMix;
            float width;
            float hue;
        };

        static constexpr PresetSpec kSpecs[16] =
        {
            { 0.14f, 0.03f,  320.0f,  720.0f, 0.25f, 0.00f, 0.22f, 0.03f },
            { 0.22f, 0.04f,  420.0f,  980.0f, 0.45f, 0.00f, 0.28f, 0.09f },
            { 0.28f, 0.05f,  360.0f, 1150.0f, 0.60f, 0.20f, 0.36f, 0.15f },
            { 0.35f, 0.04f,  620.0f, 1250.0f, 0.35f, 0.00f, 0.32f, 0.21f },
            { 0.42f, 0.06f,  720.0f, 1600.0f, 0.55f, 0.35f, 0.42f, 0.28f },
            { 0.48f, 0.05f,  520.0f, 1850.0f, 0.70f, 0.00f, 0.38f, 0.35f },
            { 0.55f, 0.06f,  840.0f, 2200.0f, 0.45f, 0.45f, 0.48f, 0.42f },
            { 0.62f, 0.05f,  680.0f, 2500.0f, 0.40f, 0.15f, 0.40f, 0.49f },
            { 0.68f, 0.07f,  950.0f, 2900.0f, 0.65f, 0.50f, 0.52f, 0.56f },
            { 0.74f, 0.06f, 1100.0f, 3200.0f, 0.50f, 0.25f, 0.44f, 0.62f },
            { 0.80f, 0.08f,  760.0f, 3600.0f, 0.35f, 0.40f, 0.55f, 0.68f },
            { 0.85f, 0.07f, 1300.0f, 4100.0f, 0.60f, 0.30f, 0.48f, 0.74f },
            { 0.90f, 0.06f,  900.0f, 4600.0f, 0.25f, 0.20f, 0.42f, 0.80f },
            { 0.94f, 0.09f, 1500.0f, 5200.0f, 0.75f, 0.45f, 0.58f, 0.86f },
            { 0.58f, 0.08f,  480.0f, 2100.0f, 0.50f, 0.60f, 0.60f, 0.92f },
            { 0.40f, 0.05f,  390.0f, 1450.0f, 0.80f, 0.25f, 0.35f, 0.97f }
        };

        for (int i = 0; i < 16; ++i)
        {
            const auto& sp = kSpecs[i];
            Fragment f;
            f.id = i;
            f.brightness = sp.bright;
            f.noisiness = sp.noise;
            f.energy = 0.78f;
            f.sourcePos01 = (float) i / 15.0f;
            f.cloudX = 0.07f + 0.86f * f.sourcePos01;
            f.cloudY = 0.15f + 0.70f * (1.0f - sp.bright);
            f.colour = juce::Colour::fromHSV (sp.hue, 0.80f, 0.92f, 1.0f);
            f.refFreqHz = kC4Hz;
            f.sampleRate = 44100.0f;
            f.isStereo = true;

            f.rawAudioL.assign ((size_t) kFragRawLen, 0.0f);
            f.rawAudioR.assign ((size_t) kFragRawLen, 0.0f);
            f.rawAudio.assign ((size_t) kFragRawLen, 0.0f);

            const float roll = 0.95f + (1.0f - sp.bright) * 1.45f;
            const double wBase = kTwoPiD * (double) kC4Hz / 44100.0;

            auto addTone = [&] (float ratio, float amp, float panPos, float phOff)
            {
                const float hz = kC4Hz * ratio;
                if (hz > 14000.0f || amp < 1.0e-4f)
                    return;

                const double w = wBase * (double) ratio;
                const float gL = amp * std::cos ((panPos + 1.0f) * 0.78539816f);
                const float gR = amp * std::sin ((panPos + 1.0f) * 0.78539816f);
                const float lrPhase = panPos * 0.75f;

                for (int s = 0; s < kFragRawLen; ++s)
                {
                    const double arg = w * (double) s + (double) phOff;
                    const float mod = 1.0f + 0.18f * (float) std::sin (kTwoPiD * 1.8 * (double) s / 44100.0 + (double) phOff);
                    f.rawAudioL[(size_t) s] += gL * mod * (float) std::sin (arg);
                    f.rawAudioR[(size_t) s] += gR * mod * (float) std::sin (arg + (double) lrPhase);
                }
            };

            for (int h = 1; h <= 20; ++h)
            {
                const float hz = kC4Hz * (float) h;
                const bool isOdd = (h % 2) == 1;
                const float oddW = isOdd ? 1.0f : (1.0f - 0.52f * sp.oddMix);

                const float d1 = std::log2 (hz / sp.formant1Hz);
                const float d2 = std::log2 (hz / sp.formant2Hz);
                const float formBoost = 0.55f
                                      + 0.75f * std::exp (-d1 * d1 * 2.4f)
                                      + 0.52f * std::exp (-d2 * d2 * 2.8f);

                const float baseMag = std::pow ((float) h, -roll) * oddW * formBoost;
                const float panPos = (h <= 2) ? 0.0f : (((h & 1) ? 1.0f : -1.0f) * sp.width * 0.75f);
                const float ph0 = (h == 1) ? 0.0f : std::fmod ((float) h * 0.6180339f + (float) i * 0.19f, 1.0f) * kTwoPi;
                addTone ((float) h, baseMag, panPos, ph0);
            }

            if (sp.chordMix > 0.05f)
            {
                addTone (1.5f,   0.38f * sp.chordMix,  sp.width * 0.65f, 0.7f);
                addTone (2.25f,  0.20f * sp.chordMix, -sp.width * 0.70f, 1.9f);
                addTone (3.0f,   0.22f * sp.chordMix,  sp.width * 0.50f, 2.8f);
                if (sp.chordMix > 0.38f)
                    addTone (1.189207f, 0.24f * sp.chordMix, -sp.width * 0.55f, 1.2f);
            }

            double eSum = 0.0;
            for (int s = 0; s < kFragRawLen; ++s)
            {
                const float m = 0.5f * (f.rawAudioL[(size_t) s] + f.rawAudioR[(size_t) s]);
                f.rawAudio[(size_t) s] = m;
                eSum += 0.5 * ((double) f.rawAudioL[(size_t) s] * (double) f.rawAudioL[(size_t) s]
                             + (double) f.rawAudioR[(size_t) s] * (double) f.rawAudioR[(size_t) s]);
            }
            const float invRms = 0.25f / (float) std::sqrt (std::max (1.0e-8, eSum / (double) kFragRawLen));
            for (int s = 0; s < kFragRawLen; ++s)
            {
                f.rawAudioL[(size_t) s] *= invRms;
                f.rawAudioR[(size_t) s] *= invRms;
                f.rawAudio[(size_t) s]  *= invRms;
            }

            for (int b = 0; b < kNumNoiseBands; ++b)
            {
                const float bn = (float) b / (float) (kNumNoiseBands - 1);
                const float d = bn - sp.bright;
                f.noiseEnv[(size_t) b] = std::exp (-d * d * 4.2f) * (0.35f + 0.65f * sp.noise);
            }
            cloud.push_back (std::move (f));
        }

        separateCloudOrbs (cloud);
        return cloud;
    }

    inline std::vector<Fragment> analyzeSampleToCloud (const SamplerData& data)
    {
        if (data.numSamples < 32 || data.ch0.empty())
            return {};

        const int totalSamples = data.numSamples;
        const double sr = data.sampleRate > 0.0 ? data.sampleRate : 44100.0;
        const bool hasStereo = (data.numChannels > 1 && (int) data.ch1.size() >= totalSamples);

        auto readL = [&] (int idx) noexcept -> float
        {
            return data.ch0[(size_t) std::clamp (idx, 0, totalSamples - 1)];
        };

        auto readR = [&] (int idx) noexcept -> float
        {
            const int ci = std::clamp (idx, 0, totalSamples - 1);
            return hasStereo ? data.ch1[(size_t) ci] : data.ch0[(size_t) ci];
        };

        auto readMono = [&] (int idx, bool useLeftOnly) noexcept -> float
        {
            const int ci = std::clamp (idx, 0, totalSamples - 1);
            const float l = data.ch0[(size_t) ci];
            return (hasStereo && ! useLeftOnly) ? 0.5f * (l + data.ch1[(size_t) ci]) : l;
        };

        constexpr int kScanSteps = 160;
        struct WinInfo { int center; float rms; };
        std::vector<WinInfo> wins;
        wins.reserve (kScanSteps);
        float maxRms = 0.0f;

        const int rmsSpan = std::min (totalSamples, 2048);
        for (int c = 0; c < kScanSteps; ++c)
        {
            const int center = (totalSamples <= 1) ? 0
                : (int) std::round ((double) c / (double) (kScanSteps - 1) * (double) (totalSamples - 1));
            const int st = std::clamp (center - rmsSpan / 2, 0, std::max (0, totalSamples - rmsSpan));
            double e = 0.0;
            int cnt = 0;
            for (int i = 0; i < rmsSpan; i += 4)
            {
                const float sl = readL (st + i);
                const float srV = readR (st + i);
                e += 0.5 * ((double) sl * (double) sl + (double) srV * (double) srV);
                ++cnt;
            }
            const float rms = (float) std::sqrt (e / (double) std::max (1, cnt));
            maxRms = std::max (maxRms, rms);
            wins.push_back ({ center, rms });
        }

        if (maxRms < 1.0e-7f)
            return {};

        const float thresh = maxRms * 0.010f;
        std::vector<int> candidateCenters;
        for (const auto& w : wins)
        {
            if (w.rms >= thresh)
                candidateCenters.push_back (w.center);
        }
        if (candidateCenters.empty())
            candidateCenters.push_back (totalSamples / 2);

        std::vector<int> selectedCenters;
        const int targetCount = std::min (kMaxCloudFrags, (int) candidateCenters.size());
        for (int i = 0; i < targetCount; ++i)
        {
            const int idx = (targetCount == 1) ? 0
                : (int) std::round ((double) i / (double) (targetCount - 1) * (double) (candidateCenters.size() - 1));
            selectedCenters.push_back (candidateCenters[(size_t) idx]);
        }

        juce::dsp::FFT fft (kAnalysisFftOrder);
        std::vector<float> fftBuf ((size_t) (kAnalysisFftSize * 2), 0.0f);
        const int numBins = kAnalysisFftSize / 2;
        const float binHz = (float) (sr / (double) kAnalysisFftSize);

        struct PitchSample { float hz; float weight; };
        std::vector<PitchSample> pitchCandidates;
        std::vector<Fragment> cloud;
        cloud.reserve (selectedCenters.size());

        for (int fi = 0; fi < (int) selectedCenters.size(); ++fi)
        {
            const int center = selectedCenters[(size_t) fi];
            const int rawLen = std::min (kFragRawLen, totalSamples);
            const int sliceStart = std::clamp (center - rawLen / 2, 0, std::max (0, totalSamples - rawLen));

            bool useLeftOnly = false;             if (hasStereo)
            {
                double dotLR = 0.0, eL = 0.0, eR = 0.0;
                for (int i = 0; i < rawLen; i += 4)
                {
                    const int ci = sliceStart + i;
                    const double l = (double) data.ch0[(size_t) ci];
                    const double r = (double) data.ch1[(size_t) ci];
                    dotLR += l * r;
                    eL += l * l;
                    eR += r * r;
                }
                if (dotLR < -0.35 * std::sqrt (std::max (1.0e-12, eL * eR)))
                    useLeftOnly = true;
            }

            Fragment frag;
            frag.id = fi;
            frag.sampleRate = (float) sr;
            frag.isStereo = hasStereo;
            frag.sourcePos01 = (float) center / (float) std::max (1, totalSamples - 1);
            frag.rawAudio.resize ((size_t) rawLen);
            frag.rawAudioL.resize ((size_t) rawLen);
            frag.rawAudioR.resize ((size_t) rawLen);

            double rmsAcc = 0.0;
            for (int i = 0; i < rawLen; ++i)
            {
                const float sl = readL (sliceStart + i);
                const float srV = readR (sliceStart + i);
                frag.rawAudioL[(size_t) i] = sl;
                frag.rawAudioR[(size_t) i] = srV;
                frag.rawAudio[(size_t) i]  = readMono (sliceStart + i, useLeftOnly);
                rmsAcc += 0.5 * ((double) sl * (double) sl + (double) srV * (double) srV);
            }
            const float fragRms = (float) std::sqrt (rmsAcc / (double) std::max (1, rawLen));
            frag.energy = std::clamp (fragRms / std::max (1.0e-6f, maxRms), 0.14f, 1.0f);

            std::vector<float> avgMag ((size_t) numBins, 0.0f);
            const int anaSubLen = std::min (kAnalysisFftSize, rawLen);
            const int anaFrames = (rawLen >= kAnalysisFftSize * 2) ? 3 : 1;

            for (int sub = 0; sub < anaFrames; ++sub)
            {
                const int subSt = (anaFrames > 1)
                    ? (int) std::round ((double) sub / (double) (anaFrames - 1) * (double) (rawLen - anaSubLen))
                    : std::max (0, (rawLen - anaSubLen) / 2);

                std::fill (fftBuf.begin(), fftBuf.end(), 0.0f);
                const int padOff = (kAnalysisFftSize - anaSubLen) / 2;
                for (int i = 0; i < anaSubLen; ++i)
                {
                    const float wAna = 0.5f * (1.0f - std::cos (kTwoPi * (float) i / (float) std::max (1, anaSubLen - 1)));
                    fftBuf[(size_t) (padOff + i)] = frag.rawAudio[(size_t) (subSt + i)] * wAna;
                }
                fft.performRealOnlyForwardTransform (fftBuf.data());
                for (int b = 1; b < numBins; ++b)
                    avgMag[(size_t) b] += std::hypot (fftBuf[(size_t) (2 * b)], fftBuf[(size_t) (2 * b + 1)]) / (float) anaFrames;
            }

            double sumMag = 0.0, weightedLogFreq = 0.0, logMagSum = 0.0, linMagSum = 0.0;
            for (int b = 2; b < numBins; ++b)
            {
                const float hz = (float) b * binHz;
                if (hz >= 40.0f && hz <= 16000.0f)
                {
                    const float m = avgMag[(size_t) b];
                    const double logF = std::log2 ((double) hz / 40.0) / std::log2 (16000.0 / 40.0);
                    sumMag += (double) m;
                    weightedLogFreq += logF * (double) m;
                    linMagSum += (double) m + 1.0e-7;
                    logMagSum += std::log ((double) m + 1.0e-7);
                }
            }

            frag.brightness = (sumMag > 1.0e-8) ? std::clamp ((float) (weightedLogFreq / sumMag), 0.0f, 1.0f) : 0.5f;
            const int flatCount = std::max (1, numBins - 4);
            const float flatness = (linMagSum > 1.0e-8)
                ? std::clamp ((float) (std::exp (logMagSum / (double) flatCount) / (linMagSum / (double) flatCount)), 0.0f, 1.0f)
                : 0.2f;
            frag.noisiness = std::clamp (flatness * 1.75f, 0.04f, 0.92f);

            float maxBand = 1.0e-6f;
            for (int band = 0; band < kNumNoiseBands; ++band)
            {
                const int b0 = std::clamp ((int) std::floor (2.0f * std::pow ((float) (numBins / 2), (float) band / (float) kNumNoiseBands)), 2, numBins - 1);
                const int b1 = std::clamp ((int) std::ceil  (2.0f * std::pow ((float) (numBins / 2), (float) (band + 1) / (float) kNumNoiseBands)), b0 + 1, numBins);
                double sumB = 0.0;
                for (int b = b0; b < b1; ++b)
                    sumB += (double) avgMag[(size_t) b];
                frag.noiseEnv[(size_t) band] = (float) (sumB / (double) std::max (1, b1 - b0));
                maxBand = std::max (maxBand, frag.noiseEnv[(size_t) band]);
            }
            for (int band = 0; band < kNumNoiseBands; ++band)
                frag.noiseEnv[(size_t) band] /= maxBand;

            float estHz = kC4Hz, estClarity = 0.0f;
            const int pitchWin = std::min (4096, rawLen);
            estimatePitchCmndf (frag.rawAudio.data() + std::max (0, (rawLen - pitchWin) / 2), pitchWin, sr, estHz, estClarity);
            if (estClarity >= 0.78f && frag.energy >= 0.16f)
                pitchCandidates.push_back ({ estHz, estClarity * frag.energy });

            cloud.push_back (std::move (frag));
        }

        float globalRootHz = kC4Hz;
        if ((int) pitchCandidates.size() >= std::max (2, (int) cloud.size() / 4))
        {
            std::sort (pitchCandidates.begin(), pitchCandidates.end(),
                       [] (const PitchSample& a, const PitchSample& b) { return a.hz < b.hz; });
            double totalW = 0.0, accW = 0.0, clusterW = 0.0;
            for (const auto& p : pitchCandidates)
                totalW += (double) p.weight;
            float medHz = kC4Hz;
            for (const auto& p : pitchCandidates)
            {
                accW += (double) p.weight;
                if (accW >= 0.5 * totalW)
                {
                    medHz = p.hz;
                    break;
                }
            }
            for (const auto& p : pitchCandidates)
            {
                if (std::abs (12.0f * std::log2 (p.hz / std::max (1.0f, medHz))) <= 1.5f)
                    clusterW += (double) p.weight;
            }
            if (clusterW >= 0.62 * totalW && medHz >= 55.0f && medHz <= 750.0f)
                globalRootHz = medHz;
        }

        float minB = 1.0f, maxB = 0.0f;
        for (const auto& f : cloud)
        {
            minB = std::min (minB, f.brightness);
            maxB = std::max (maxB, f.brightness);
        }
        const float bSpan = std::max (0.04f, maxB - minB);

        for (int i = 0; i < (int) cloud.size(); ++i)
        {
            auto& f = cloud[(size_t) i];
            f.refFreqHz = globalRootHz;
            const float normB = std::clamp ((f.brightness - minB) / bSpan, 0.0f, 1.0f);
            const float hue = std::fmod (0.02f + normB * 0.52f + f.sourcePos01 * 0.34f
                                         + std::fmod ((float) i * 0.6180339f, 1.0f) * 0.14f, 1.0f);
            f.colour = juce::Colour::fromHSV (hue,
                                              std::clamp (0.94f - f.noisiness * 0.24f, 0.68f, 0.98f),
                                              std::clamp (0.72f + f.energy * 0.28f, 0.68f, 1.0f),
                                              1.0f);
            f.cloudX = std::clamp (0.07f + 0.86f * f.sourcePos01 + 0.030f * std::cos ((float) i * 1.73205f), 0.06f, 0.94f);
            f.cloudY = std::clamp (0.14f + 0.72f * (1.0f - normB) + 0.055f * std::sin ((float) i * 2.39996f), 0.12f, 0.88f);
        }

        separateCloudOrbs (cloud);
        return cloud;
    }


inline std::shared_ptr<const BakedAudio> bakeAudio (const Fragment& frag, int cloudIdx,
                                                        float straighten, float detail,
                                                        uint64_t cloudGeneration = 0)
    {
        auto audio = std::make_shared<BakedAudio>();
        audio->cloudGeneration = cloudGeneration;
        audio->cloudIndex = cloudIdx;
        audio->straighten = straighten;
        audio->detail = detail;
        audio->refFreqHz = frag.refFreqHz > 20.0f ? frag.refFreqHz : kC4Hz;
        audio->bakedSampleRate = frag.sampleRate > 0.0f ? frag.sampleRate : 44100.0f;

        const std::vector<float>& srcL = ! frag.rawAudioL.empty() ? frag.rawAudioL : frag.rawAudio;
        const std::vector<float>& srcR = ! frag.rawAudioR.empty() ? frag.rawAudioR : srcL;
        const int rawLen = (int) srcL.size();
        if (rawLen < 16)
            return audio;

        audio->grainL = srcL;
        audio->grainR = srcR;
        audio->grainMix = (1.0f - straighten * 0.85f) * (0.35f + 0.35f * detail);

        juce::dsp::FFT fft (kPartFftOrder);
        const int numBins = kPartFftSize / 2;
        const float binHz = audio->bakedSampleRate / (float) kPartFftSize;
        const int anaWinLen = std::min (2048, rawLen);

        std::vector<float> win ((size_t) anaWinLen, 0.0f);
        for (int n = 0; n < anaWinLen; ++n)
        {
            const float x = (float) n / (float) std::max (1, anaWinLen - 1);
            win[(size_t) n] = 0.5f * (1.0f - std::cos (kTwoPi * x));
        }

        std::array<std::vector<float>, kEnvFrames> frameMags;
        std::vector<double> powL ((size_t) numBins, 0.0);
        std::vector<double> powR ((size_t) numBins, 0.0);
        std::vector<double> crossRe ((size_t) numBins, 0.0);
        std::vector<double> crossIm ((size_t) numBins, 0.0);
        std::vector<float> fftL ((size_t) (kPartFftSize * 2), 0.0f);
        std::vector<float> fftR ((size_t) (kPartFftSize * 2), 0.0f);

        for (int f = 0; f < kEnvFrames; ++f)
        {
            frameMags[(size_t) f].assign ((size_t) numBins, 0.0f);
            const double fracPos = (double) f / (double) (kEnvFrames - 1);
            const int st = std::clamp ((int) std::round (fracPos * (double) std::max (0, rawLen - anaWinLen)), 0, std::max (0, rawLen - anaWinLen));
            const int padOff = (kPartFftSize - anaWinLen) / 2;

            std::fill (fftL.begin(), fftL.end(), 0.0f);
            std::fill (fftR.begin(), fftR.end(), 0.0f);
            for (int n = 0; n < anaWinLen; ++n)
            {
                const float w = win[(size_t) n];
                fftL[(size_t) (padOff + n)] = srcL[(size_t) (st + n)] * w;
                fftR[(size_t) (padOff + n)] = srcR[(size_t) (st + n)] * w;
            }
            fft.performRealOnlyForwardTransform (fftL.data());
            fft.performRealOnlyForwardTransform (fftR.data());

            for (int b = 1; b < numBins; ++b)
            {
                const double lre = (double) fftL[(size_t) (2 * b)];
                const double lim = (double) fftL[(size_t) (2 * b + 1)];
                const double rre = (double) fftR[(size_t) (2 * b)];
                const double rim = (double) fftR[(size_t) (2 * b + 1)];
                const double pL = lre * lre + lim * lim;
                const double pR = rre * rre + rim * rim;

                frameMags[(size_t) f][(size_t) b] = (float) std::sqrt (0.5 * (pL + pR));
                powL[(size_t) b] += pL / (double) kEnvFrames;
                powR[(size_t) b] += pR / (double) kEnvFrames;
                crossRe[(size_t) b] += (lre * rre + lim * rim) / (double) kEnvFrames;
                crossIm[(size_t) b] += (lim * rre - lre * rim) / (double) kEnvFrames;
            }
        }

        std::vector<float> avgMag ((size_t) numBins, 0.0f);
        float maxMag = 0.0f;
        for (int b = 1; b < numBins; ++b)
        {
            avgMag[(size_t) b] = (float) std::sqrt (0.5 * (powL[(size_t) b] + powR[(size_t) b]));
            maxMag = std::max (maxMag, avgMag[(size_t) b]);
        }
        if (maxMag < 1.0e-7f)
            return audio;

        struct PeakCand { int bin; float hz; float ampL; float ampR; float score; float diffRad; };
        std::vector<PeakCand> cands;
        const int maxBin = std::min (numBins - 3, (int) std::floor (16000.0f / binHz));

        for (int b = 2; b <= maxBin; ++b)
        {
            const float mc = avgMag[(size_t) b];
            if (mc < maxMag * 0.0015f)
                continue;
            if (mc < avgMag[(size_t) (b - 1)] || mc <= avgMag[(size_t) (b + 1)])
                continue;

            const float pkHz = (float) b * binHz;
            const float warmWeight = 1.0f / (1.0f + std::pow (pkHz / 3200.0f, 1.35f));
            const float aL = (float) std::sqrt (powL[(size_t) b]);
            const float aR = (float) std::sqrt (powR[(size_t) b]);
            const double crossMag = std::hypot (crossRe[(size_t) b], crossIm[(size_t) b]);
            float diffRad = (frag.isStereo && crossMag > 1.0e-14)
                ? (float) std::atan2 (-crossIm[(size_t) b], crossRe[(size_t) b])
                : 0.0f;

            cands.push_back ({ b, pkHz, aL, aR, mc * warmWeight, diffRad });
        }

        std::sort (cands.begin(), cands.end(),
                   [] (const PeakCand& a, const PeakCand& b) { return a.score > b.score; });

        std::vector<PeakCand> kept;
        for (const auto& c : cands)
        {
            bool tooClose = false;
            for (const auto& k : kept)
            {
                if (std::abs (c.hz - k.hz) < std::max (14.0f, std::min (c.hz, k.hz) * 0.032f))
                {
                    tooClose = true;
                    break;
                }
            }
            if (! tooClose)
            {
                kept.push_back (c);
                if ((int) kept.size() >= kMaxPartials)
                    break;
            }
        }

        if (kept.empty())
            return audio;

        std::sort (kept.begin(), kept.end(),
                   [] (const PeakCand& a, const PeakCand& b) { return a.hz < b.hz; });

        double totalPow = 0.0;
        for (const auto& k : kept)
            totalPow += 0.5 * (k.ampL * k.ampL + k.ampR * k.ampR);
        const float normGain = (totalPow > 1.0e-12) ? (0.32f / (float) std::sqrt (totalPow)) : 0.0f;

        const int count = (int) kept.size();
        audio->numPartials = count;
        const float activeSpan = std::clamp (detail, 0.0f, 1.0f) * (float) std::max (1, count - 1);

        for (int p = 0; p < count; ++p)
        {
            const auto& k = kept[(size_t) p];
            const float wDet = (p == 0) ? 1.0f : std::clamp (activeSpan - (float) (p - 1), 0.0f, 1.0f);
            Partial& dst = audio->partials[(size_t) p];

            float ratio = k.hz / audio->refFreqHz;
            if (straighten > 0.01f)
            {
                const float nearestHarm = std::max (1.0f, std::round (ratio));
                ratio = ratio + (nearestHarm - ratio) * (straighten * 0.85f);
            }

            dst.freqRatio = ratio;
            dst.ampL = k.ampL * normGain * wDet;
            dst.ampR = k.ampR * normGain * wDet;
            dst.diffRad = k.diffRad;
            dst.cosDiffLR = std::cos (k.diffRad);
            dst.sinDiffLR = std::sin (k.diffRad);
            dst.cohPhase01 = (p == 0) ? 0.0f : std::fmod ((float) p * 0.6180339f, 1.0f);

            float meanEnv = 0.0f;
            for (int f = 0; f < kEnvFrames; ++f)
            {
                const int b0 = std::max (1, k.bin - 1);
                const int b1 = std::min (numBins - 1, k.bin + 1);
                const float pkVal = std::max ({ frameMags[(size_t) f][(size_t) b0],
                                                frameMags[(size_t) f][(size_t) k.bin],
                                                frameMags[(size_t) f][(size_t) b1] });
                dst.timeEnv[(size_t) f] = pkVal;
                meanEnv += pkVal;
            }
            meanEnv /= (float) kEnvFrames;
            for (int f = 0; f < kEnvFrames; ++f)
            {
                const float rel = (meanEnv > 1.0e-7f) ? std::clamp (dst.timeEnv[(size_t) f] / meanEnv, 0.15f, 2.2f) : 1.0f;
                dst.timeEnv[(size_t) f] = rel * (1.0f - straighten) + 1.0f * straighten;
            }
        }

        return audio;
    }

    inline BakedNode bakeNode (const Fragment& frag, const TimelineNode& node, uint64_t cloudGeneration = 0)
    {
        BakedNode out;
        out.timelinePos = node.timelinePos;
        out.level       = node.level;
        out.pitchSemis  = node.pitchSemis;
        out.pitchRatio  = std::exp2 (node.pitchSemis / 12.0f);
        out.detailAmt   = node.detail;
        out.noiseAmt    = node.noise;
        out.organicAmt  = node.organic;
        out.pan         = node.pan;
        out.audio       = bakeAudio (frag, node.cloudIndex, node.straighten, node.detail, cloudGeneration);
        return out;
    }

    class FrakmentsStore
    {
    public:
        std::function<void (std::shared_ptr<const Snapshot>)> onSnapshotReady;
        std::function<void (const Fragment&)> onPreviewStart;
        std::function<void()> onPreviewStop;

        FrakmentsStore()
        {
            resetToDefault();
        }

        void resetToDefault()
        {
            ++cloudGeneration;
            cloud = createDefaultCloud();
            sampleName = "ABYSSAL DEFAULT";
            samplePath.clear();
            autoPopulateFour();
        }

        bool loadFromSamplerData (const SamplerData& data, const juce::String& fullPath)
        {
            auto analyzed = analyzeSampleToCloud (data);
            if (analyzed.empty())
                return false;

            ++cloudGeneration;
            cloud = std::move (analyzed);
            sampleName = data.name;
            samplePath = fullPath;
            autoPopulateFour();
            return true;
        }

        static juce::File getGrainsDirectory()
        {
            auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                           .getChildFile ("MiSinte")
                           .getChildFile ("Grains");
            if (! dir.exists())
                dir.createDirectory();
            return dir;
        }

        bool loadGrainFile (const juce::File& file, float pos01 = 0.5f)
        {
            if (! file.existsAsFile())
                return false;

            auto xml = juce::parseXML (file);
            if (xml == nullptr || ! xml->hasTagName ("FRAKMENT_GRAIN"))
                return false;

            Fragment frag;
            frag.id          = (int) cloud.size();
            frag.refFreqHz   = (float) xml->getDoubleAttribute ("refFreqHz", (double) kC4Hz);
            frag.sampleRate  = (float) xml->getDoubleAttribute ("sampleRate", 44100.0);
            frag.brightness  = (float) xml->getDoubleAttribute ("brightness", 0.5);
            frag.noisiness   = (float) xml->getDoubleAttribute ("noisiness", 0.2);
            frag.energy      = (float) xml->getDoubleAttribute ("energy", 0.8);
            frag.isStereo    = xml->getBoolAttribute ("isStereo", true);
            frag.sourcePos01 = pos01;
            frag.colour      = juce::Colour::fromString (xml->getStringAttribute ("colour", "ff2ee6a6"));

            juce::MemoryBlock mbL, mbR;
            if (mbL.fromBase64Encoding (xml->getStringAttribute ("audioL")) && mbL.getSize() >= sizeof (float) * 16)
            {
                const int n = (int) (mbL.getSize() / sizeof (float));
                frag.rawAudioL.resize ((size_t) n);
                std::memcpy (frag.rawAudioL.data(), mbL.getData(), (size_t) n * sizeof (float));
                frag.rawAudio = frag.rawAudioL;
            }
            if (mbR.fromBase64Encoding (xml->getStringAttribute ("audioR")) && mbR.getSize() >= sizeof (float) * 16)
            {
                const int n = (int) (mbR.getSize() / sizeof (float));
                frag.rawAudioR.resize ((size_t) n);
                std::memcpy (frag.rawAudioR.data(), mbR.getData(), (size_t) n * sizeof (float));
            }
            if (frag.rawAudioR.empty())
                frag.rawAudioR = frag.rawAudioL;

            if (frag.rawAudioL.size() < 16)
                return false;

            ++cloudGeneration;
            cloud.push_back (frag);
            const int newCloudIdx = (int) cloud.size() - 1;
            const int nodeIdx = addNode (newCloudIdx, pos01);
            if (nodeIdx >= 0 && nodeIdx < (int) nodes.size())
            {
                nodes[(size_t) nodeIdx].name       = xml->getStringAttribute ("name", file.getFileNameWithoutExtension());
                nodes[(size_t) nodeIdx].level      = (float) xml->getDoubleAttribute ("level", 1.0);
                nodes[(size_t) nodeIdx].pitchSemis = (float) xml->getDoubleAttribute ("pitchSemis", 0.0);
                nodes[(size_t) nodeIdx].straighten = (float) xml->getDoubleAttribute ("straighten", 0.0);
                nodes[(size_t) nodeIdx].detail     = (float) xml->getDoubleAttribute ("detail", 1.0);
                nodes[(size_t) nodeIdx].noise      = (float) xml->getDoubleAttribute ("noise", 0.0);
                nodes[(size_t) nodeIdx].organic    = (float) xml->getDoubleAttribute ("organic", 0.25);
                nodes[(size_t) nodeIdx].pan        = (float) xml->getDoubleAttribute ("pan", 0.0);
                rebake();
            }
            return true;
        }

        bool saveNodeToGrainFile (int nodeIdx, const juce::File& file) const
        {
            if (nodeIdx < 0 || nodeIdx >= (int) nodes.size() || cloud.empty())
                return false;

            const auto& n = nodes[(size_t) nodeIdx];
            const int ci = juce::jlimit (0, (int) cloud.size() - 1, n.cloudIndex);
            const auto& frag = cloud[(size_t) ci];

            juce::XmlElement xml ("FRAKMENT_GRAIN");
            xml.setAttribute ("name",       n.name.isNotEmpty() ? n.name : file.getFileNameWithoutExtension());
            xml.setAttribute ("refFreqHz",  (double) frag.refFreqHz);
            xml.setAttribute ("sampleRate", (double) frag.sampleRate);
            xml.setAttribute ("brightness", (double) frag.brightness);
            xml.setAttribute ("noisiness",  (double) frag.noisiness);
            xml.setAttribute ("energy",     (double) frag.energy);
            xml.setAttribute ("isStereo",   frag.isStereo);
            xml.setAttribute ("colour",     n.colour.toString());
            xml.setAttribute ("level",      (double) n.level);
            xml.setAttribute ("pitchSemis", (double) n.pitchSemis);
            xml.setAttribute ("straighten", (double) n.straighten);
            xml.setAttribute ("detail",     (double) n.detail);
            xml.setAttribute ("noise",      (double) n.noise);
            xml.setAttribute ("organic",    (double) n.organic);
            xml.setAttribute ("pan",        (double) n.pan);

            const auto& aL = ! frag.rawAudioL.empty() ? frag.rawAudioL : frag.rawAudio;
            const auto& aR = ! frag.rawAudioR.empty() ? frag.rawAudioR : aL;
            if (! aL.empty())
            {
                juce::MemoryBlock mbL (aL.data(), aL.size() * sizeof (float));
                xml.setAttribute ("audioL", mbL.toBase64Encoding());
            }
            if (! aR.empty())
            {
                juce::MemoryBlock mbR (aR.data(), aR.size() * sizeof (float));
                xml.setAttribute ("audioR", mbR.toBase64Encoding());
            }

            return xml.writeTo (file);
        }

        void startOrbPreview (int cloudIdx)
        {
            if (cloud.empty() || ! onPreviewStart)
                return;

            const int ci = juce::jlimit (0, (int) cloud.size() - 1, cloudIdx);
            onPreviewStart (cloud[(size_t) ci]);
        }

        void stopOrbPreview()
        {
            if (onPreviewStop)
                onPreviewStop();
        }

        void autoPopulateFour()
        {
            nodes.clear();
            if (cloud.empty())
            {
                rebake();
                return;
            }

            static constexpr float kPos[4] = { 0.04f, 0.35f, 0.67f, 0.96f };
            for (int i = 0; i < 4; ++i)
            {
                const int idx = ((int) cloud.size() == 1) ? 0
                    : (int) std::round ((double) i / 3.0 * (double) (cloud.size() - 1));
                TimelineNode n;
                n.cloudIndex  = idx;
                n.timelinePos = kPos[i];
                n.level       = 1.0f;
                n.pitchSemis  = 0.0f;
                n.straighten  = 0.0f;
                n.detail      = 1.0f;
                n.noise       = 0.0f;
                n.organic     = 0.25f;
                n.pan         = 0.0f;
                n.colour      = cloud[(size_t) idx].colour;
                n.name        = "Grain " + juce::String (idx + 1);
                nodes.push_back (n);
            }
            selectedNode = 0;
            rebake();
        }

        void randomizeTimeline (uint32_t seed)
        {
            if (cloud.empty())
                return;

            juce::Random rng ((juce::int64) seed);
            nodes.clear();
            const int count = 3 + rng.nextInt (4);
            for (int i = 0; i < count; ++i)
            {
                const int idx = rng.nextInt ((int) cloud.size());
                TimelineNode n;
                n.cloudIndex  = idx;
                n.timelinePos = (count == 1) ? 0.5f : std::clamp ((float) i / (float) (count - 1) + (rng.nextFloat() - 0.5f) * 0.08f, 0.02f, 0.98f);
                n.level       = 0.85f + rng.nextFloat() * 0.25f;
                static constexpr float kMusicalPitches[5] = { -12.0f, 0.0f, 0.0f, 0.0f, 12.0f };
                n.pitchSemis  = kMusicalPitches[rng.nextInt (5)];
                n.straighten  = rng.nextFloat() * 0.25f;
                n.detail      = 0.78f + rng.nextFloat() * 0.22f;
                n.noise       = rng.nextFloat() * 0.08f;
                n.organic     = rng.nextFloat() * 0.45f;
                n.pan         = (rng.nextFloat() - 0.5f) * 0.6f;
                n.colour      = cloud[(size_t) idx].colour;
                n.name        = "Grain " + juce::String (idx + 1);
                nodes.push_back (n);
            }
            sortAndTrack (0);
            rebake();
        }

        int addNode (int cloudIdx, float pos01)
        {
            if (cloud.empty() || (int) nodes.size() >= kMaxTimelineNodes)
                return selectedNode;

            const int ci = juce::jlimit (0, (int) cloud.size() - 1, cloudIdx);
            TimelineNode n;
            n.cloudIndex  = ci;
            n.timelinePos = juce::jlimit (0.0f, 1.0f, pos01);
            n.organic     = 0.25f;
            n.colour      = cloud[(size_t) ci].colour;
            n.name        = "Grain " + juce::String (ci + 1);
            nodes.push_back (n);
            const int newIdx = (int) nodes.size() - 1;
            sortAndTrack (newIdx);
            rebake();
            return selectedNode;
        }

        void moveNode (int idx, float newPos01)
        {
            if (idx < 0 || idx >= (int) nodes.size())
                return;
            nodes[(size_t) idx].timelinePos = juce::jlimit (0.0f, 1.0f, newPos01);
            sortAndTrack (idx);
            rebake();
        }

        void removeNode (int idx)
        {
            if (idx < 0 || idx >= (int) nodes.size() || nodes.size() <= 1)
                return;
            nodes.erase (nodes.begin() + idx);
            selectedNode = juce::jlimit (0, (int) nodes.size() - 1, selectedNode);
            rebake();
        }

        void updateSelectedNode (float level, float pitchSemis, float straighten)
        {
            if (selectedNode < 0 || selectedNode >= (int) nodes.size())
                return;
            auto& n = nodes[(size_t) selectedNode];
            n.level      = juce::jlimit (0.0f, 1.5f, level);
            n.pitchSemis = juce::jlimit (-24.0f, 24.0f, pitchSemis);
            n.straighten = juce::jlimit (0.0f, 1.0f, straighten);
            rebake();
        }

        void updateSelectedNode (float level, float pitchSemis, float straighten,
                                 float detail, float noise, float organic, float pan = 0.0f)
        {
            if (selectedNode < 0 || selectedNode >= (int) nodes.size())
                return;
            auto& n = nodes[(size_t) selectedNode];
            n.level      = juce::jlimit (0.0f, 1.5f, level);
            n.pitchSemis = juce::jlimit (-24.0f, 24.0f, pitchSemis);
            n.straighten = juce::jlimit (0.0f, 1.0f, straighten);
            n.detail     = juce::jlimit (0.0f, 1.0f, detail);
            n.noise      = juce::jlimit (0.0f, 1.0f, noise);
            n.organic    = juce::jlimit (0.0f, 1.0f, organic);
            n.pan        = juce::jlimit (-1.0f, 1.0f, pan);
            rebake();
        }

        void selectNode (int idx)
        {
            if (nodes.empty()) { selectedNode = -1; return; }
            selectedNode = juce::jlimit (0, (int) nodes.size() - 1, idx);
            uiRev.fetch_add (1, std::memory_order_relaxed);
        }

        int getSelectedNodeIndex() const { return selectedNode; }
        const TimelineNode* getSelectedNode() const
        {
            if (selectedNode >= 0 && selectedNode < (int) nodes.size())
                return &nodes[(size_t) selectedNode];
            return nullptr;
        }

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
                s << n.cloudIndex << "," << n.timelinePos << "," << n.level << ","
                  << n.pitchSemis << "," << n.straighten << "," << n.detail << ","
                  << n.noise << "," << n.organic << "," << n.pan;
            }
            return s;
        }

        void deserialiseNodes (const juce::String& text)
        {
            if (text.isEmpty() || cloud.empty())
                return;

            std::vector<TimelineNode> parsed;
            const auto rows = juce::StringArray::fromTokens (text, ";", "");
            for (const auto& row : rows)
            {
                const auto cols = juce::StringArray::fromTokens (row, ",", "");
                if (cols.size() < 8)
                    continue;
                TimelineNode n;
                n.cloudIndex  = juce::jlimit (0, (int) cloud.size() - 1, cols[0].getIntValue());
                n.timelinePos = juce::jlimit (0.0f, 1.0f, cols[1].getFloatValue());
                n.level       = juce::jlimit (0.0f, 1.5f, cols[2].getFloatValue());
                n.pitchSemis  = juce::jlimit (-24.0f, 24.0f, cols[3].getFloatValue());
                n.straighten  = juce::jlimit (0.0f, 1.0f, cols[4].getFloatValue());
                n.detail      = juce::jlimit (0.0f, 1.0f, cols[5].getFloatValue());
                n.noise       = juce::jlimit (0.0f, 1.0f, cols[6].getFloatValue());
                n.organic     = juce::jlimit (0.0f, 1.0f, cols[7].getFloatValue());
                n.pan         = (cols.size() >= 9) ? juce::jlimit (-1.0f, 1.0f, cols[8].getFloatValue()) : 0.0f;
                n.colour      = cloud[(size_t) n.cloudIndex].colour;
                n.name        = "Grain " + juce::String (n.cloudIndex + 1);
                parsed.push_back (n);
            }
            if (! parsed.empty())
            {
                nodes = std::move (parsed);
                sortAndTrack (0);
                rebake();
            }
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

            std::sort (nodes.begin(), nodes.end(), [] (const TimelineNode& a, const TimelineNode& b)
            {
                return a.timelinePos < b.timelinePos;
            });

            selectedNode = 0;
            for (int i = 0; i < (int) nodes.size(); ++i)
            {
                if (std::abs (nodes[(size_t) i].timelinePos - targetPos) < 1.0e-5f
                    && nodes[(size_t) i].cloudIndex == targetCid)
                {
                    selectedNode = i;
                    break;
                }
            }
        }

        void rebake()
        {
            auto next = std::make_shared<Snapshot>();
            next->generation = ++snapshotSeq;
            next->nodes.reserve (nodes.size());

            const auto prevSnap = snapshot;
            for (const auto& n : nodes)
            {
                if (cloud.empty()) break;
                const int ci = juce::jlimit (0, (int) cloud.size() - 1, n.cloudIndex);

                std::shared_ptr<const BakedAudio> reusedAudio;
                if (prevSnap != nullptr)
                {
                    for (const auto& prevNode : prevSnap->nodes)
                    {
                        if (prevNode.audio != nullptr
                            && prevNode.audio->cloudGeneration == cloudGeneration
                            && prevNode.audio->cloudIndex == ci
                            && std::abs (prevNode.audio->straighten - n.straighten) < 1.0e-4f
                            && std::abs (prevNode.audio->detail - n.detail) < 1.0e-4f)
                        {
                            reusedAudio = prevNode.audio;
                            break;
                        }
                    }
                }

                BakedNode bn = bakeNode (cloud[(size_t) ci], n, cloudGeneration);
                if (reusedAudio != nullptr)
                    bn.audio = reusedAudio;
                next->nodes.push_back (std::move (bn));
            }

            snapshot = next;
            uiRev.fetch_add (1, std::memory_order_relaxed);
            if (onSnapshotReady)
                onSnapshotReady (next);
        }

        std::vector<Fragment> cloud;
        std::vector<TimelineNode> nodes;
        int selectedNode = 0;
        uint64_t cloudGeneration = 0;
        uint64_t snapshotSeq = 0;
        juce::String sampleName;
        juce::String samplePath;
        std::shared_ptr<const Snapshot> snapshot;
        std::atomic<uint32_t> uiRev { 1 };
    };
 class FrakmentsOscillator
    {
    public:
        static constexpr int kCtrlInterval = 64;
        static constexpr int kChorusGroups = 8;

        FrakmentsOscillator() noexcept
        {
            cosLut = getCosLut().data();
            sinLut = getSinLut().data();
        }

        void prepare (double sr)
        {
            sampleRate = sr > 0.0 ? sr : 44100.0;
            cosLut = getCosLut().data();
            sinLut = getSinLut().data();
            cachedDecaySec = -1.0f;
            cachedSampleRate = -1.0;
            reset (0.0f);
        }

        void reset (float startPhase01)
        {
            const float phStart = startPhase01 - std::floor (startPhase01);
            for (int p = 0; p < kMaxPartials; ++p)
            {
                const float coh = (p == 0) ? 0.0f
                    : std::fmod ((float) p * 0.61803398875f + (float) (p * p) * 0.03125f, 1.0f);
                partPhases32[(size_t) p] = phase01To32 ((double) phStart + (double) coh);
                partInc32[(size_t) p] = 0u;
                partDiffLR32[(size_t) p] = 0u;
                partIncs[(size_t) p] = 0.0;
                partGainL[(size_t) p] = 0.0f;
                partGainR[(size_t) p] = 0.0f;
                partDiffRad[(size_t) p] = 0.0f;
                nqU[(size_t) p] = 0.0f;
                nqV[(size_t) p] = 0.0f;
                nqAlpha[(size_t) p] = 0.02f;
                nqNorm[(size_t) p] = 1.0f;
            }
            for (int g = 0; g < kChorusGroups; ++g)
            {
                chorusPhase[(size_t) g] = std::fmod ((double) phStart + (double) g * 0.125, 1.0);
                grpDrift32[(size_t) g] = phase01To32 ((double) g * 0.137 + (double) phStart);
                grpDriftInc32[(size_t) g] = 0u;
            }
            nodeState = {};
            nodeGains.fill (0.0f);
            hasInitGains = false;
            hasInitControl = false;
            driftActive = false;
            lastSnapGen = 0;
            ctrlCounter = 0;
            activePartialCount = 0;
            effNoise = 0.0f;
            effOrganic = 0.0f;
            envCursor = 0.0f;
            envDir = 1.0f;
            fmModPhase32 = 0u;
            rngState = 0x9e3779b9u ^ (uint32_t) (phStart * 65535.0f + 1.0f);
        }

        void processStereoSample (const Snapshot* snap, const Controls& ctrl, double baseDt, double voiceSeed,
                                  float& outL, float& outR) noexcept
        {
            processStereoSample (snap, ctrl.pos, baseDt, voiceSeed, 0.45f, outL, outR, &ctrl);
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  float& outL, float& outR) noexcept
        {
            processStereoSample (snap, pos01, baseDt, voiceSeed, 0.45f, outL, outR, nullptr);
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  float decaySec, float& outL, float& outR, const Controls* globalCtrl = nullptr) noexcept
        {
            outL = 0.0f;
            outR = 0.0f;

            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0)
                return;

            if (snap->generation != lastSnapGen)
            {
                lastSnapGen = snap->generation;
                hasInitControl = false;
                hasInitGains = false;
                nodeGains.fill (0.0f);
                nodeState = {};
            }

            if (! hasInitControl || --ctrlCounter <= 0)
            {
                rebuildControlBlock (snap, pos01, baseDt, voiceSeed, decaySec);
                ctrlCounter = kCtrlInterval;
            }

            const float* const cLut = cosLut;
            const float* const sLut = sinLut;
            float accL = 0.0f, accR = 0.0f;
            const int count = std::min (kMaxTimelineNodes, (int) snap->nodes.size());

            // Controles globales opcionales desde SynthVoice
            const float gStraight = (globalCtrl != nullptr) ? std::clamp (globalCtrl->straight, 0.0f, 1.0f) : 0.0f;
            const float gDetail   = (globalCtrl != nullptr) ? std::clamp (globalCtrl->detail, 0.0f, 1.0f)   : 1.0f;
            const float gNoise    = (globalCtrl != nullptr) ? std::clamp (globalCtrl->noise, 0.0f, 1.0f)    : 0.0f;
            const float gOrganic  = (globalCtrl != nullptr) ? std::clamp (globalCtrl->organic, 0.0f, 1.0f)  : 0.0f;
            const float gSpread   = (globalCtrl != nullptr) ? std::clamp (globalCtrl->spread, 0.0f, 1.0f)   : 0.35f;
            const float gFmAmt    = (globalCtrl != nullptr) ? std::clamp (globalCtrl->fmAmt, 0.0f, 1.0f)    : 0.0f;
            const float gFmRatio  = (globalCtrl != nullptr) ? std::clamp (globalCtrl->fmRatio, 0.25f, 12.0f) : 1.0f;

            // Oscilador FM global suave
            int32_t fmPhaseOffset32 = 0;
            if (gFmAmt > 0.002f)
            {
                const uint32_t fmInc = (uint32_t) (std::min (0.45, baseDt * (double) gFmRatio) * kPhaseScale32);
                fmModPhase32 += fmInc;
                const float fmSin = sLut[fmModPhase32 >> 20];
                fmPhaseOffset32 = (int32_t) ((double) fmSin * (double) (gFmAmt * 0.18f) * kPhaseScale32);
            }

            // Avance ping-pong sobre la envolvente temporal real (8 frames)
            const float envSpeedScale = (1.0f - gStraight * 0.9f);
            const float envStep = (float) (3.2 * (double) envSpeedScale / std::max (1.0, sampleRate));
            envCursor += envStep * envDir;
            if (envCursor >= (float) (kEnvFrames - 1))
            {
                envCursor = (float) (kEnvFrames - 1);
                envDir = -1.0f;
            }
            else if (envCursor <= 0.0f)
            {
                envCursor = 0.0f;
                envDir = 1.0f;
            }

            const int envIdx0 = std::clamp ((int) envCursor, 0, kEnvFrames - 2);
            const int envIdx1 = envIdx0 + 1;
            const float envFrac = envCursor - (float) envIdx0;

            for (int ni = 0; ni < count; ++ni)
            {
                const float ng = nodeGains[(size_t) ni];
                const auto& node = snap->nodes[(size_t) ni];
                if (ng <= 1.0e-5f || node.audio == nullptr)
                    continue;

                auto& st = nodeState[(size_t) ni];
                const auto& audio = *node.audio;
                const int pn = std::min (kMaxPartials, audio.numPartials);
                const float panAngle = (std::clamp (node.pan, -1.0f, 1.0f) + 1.0f) * 0.78539816f;
                const float panL = std::cos (panAngle) * 1.41421356f;
                const float panR = std::sin (panAngle) * 1.41421356f;
                const float scale = ng * node.level;
                const float noise = std::clamp (std::max (node.noiseAmt, gNoise), 0.0f, 1.0f);
                const float organic = std::clamp (std::max (node.organicAmt, gOrganic), 0.0f, 1.0f);
                const float tonalMix = std::cos (noise * 1.5707963f);
                const float noiseMix = std::sin (noise * 1.5707963f);
                const float detailSpan = gDetail * (float) std::max (1, pn - 1);

                float nodeL = 0.0f, nodeR = 0.0f;
                for (int p = 0; p < pn; ++p)
                {
                    const uint32_t inc = st.inc[(size_t) p];
                    if (inc == 0u) continue;

                    const float wDetGlobal = (p == 0 || globalCtrl == nullptr) ? 1.0f
                        : std::clamp (detailSpan - (float) (p - 1), 0.0f, 1.0f);
                    if (wDetGlobal <= 0.001f) continue;

                    uint32_t modInc = inc;
                    if (organic > 0.005f && p > 0)
                    {
                        const int grp = p & (kChorusGroups - 1);
                        const uint32_t dPh = grpDrift32[(size_t) grp];
                        const float lfo = sLut[dPh >> 20];
                        const double detuneFactor = 1.0 + (double) (lfo * 0.0022f * organic);
                        modInc = (uint32_t) ((double) inc * detuneFactor);
                    }

                    const uint32_t ph = st.phase[(size_t) p];
                    st.phase[(size_t) p] = ph + modInc;
                    const uint32_t localFm = (p < 4) ? (uint32_t) (fmPhaseOffset32 / (p + 1)) : 0u;
                    const uint32_t phModL = ph + localFm;
                    const uint32_t phModR = phModL + st.diff[(size_t) p];

                    const uint32_t iL = phModL >> 20;
                    const float fL = (float) (phModL & 0xFFFFFu) * (1.0f / 1048576.0f);
                    const float cL = cLut[iL] + (cLut[iL + 1u] - cLut[iL]) * fL;

                    const uint32_t iR = phModR >> 20;
                    const float fR = (float) (phModR & 0xFFFFFu) * (1.0f / 1048576.0f);
                    const float cR = cLut[iR] + (cLut[iR + 1u] - cLut[iR]) * fR;

                    float sigL = cL, sigR = cR;

                    if (noise > 0.002f)
                    {
                        const uint32_t x1 = xorshift (st.rng[(size_t) p]);
                        const uint32_t x2 = xorshift (st.rng[(size_t) p]);
                        const float w1 = (float) (int32_t) x1 * (1.0f / 2147483648.0f);
                        const float w2 = (float) (int32_t) x2 * (1.0f / 2147483648.0f);
                        const float a = st.noiseAlpha[(size_t) p];
                        st.noiseU[(size_t) p] += (w1 - st.noiseU[(size_t) p]) * a;
                        st.noiseV[(size_t) p] += (w2 - st.noiseV[(size_t) p]) * a;
                        const float norm = st.noiseNorm[(size_t) p];
                        const float u = st.noiseU[(size_t) p] * norm;
                        const float v = st.noiseV[(size_t) p] * norm;
                        const float nL = (u * cL - v * sLut[iL]) * 0.70710678f;
                        const float nR = (u * cR - v * sLut[iR]) * 0.70710678f;
                        sigL = cL * tonalMix + nL * noiseMix;
                        sigR = cR * tonalMix + nR * noiseMix;
                    }

                    const auto& tEnv = audio.partials[(size_t) p].timeEnv;
                    const float rawDynAmp = tEnv[(size_t) envIdx0] + (tEnv[(size_t) envIdx1] - tEnv[(size_t) envIdx0]) * envFrac;
                    const float dynAmp = rawDynAmp * (1.0f - gStraight) + 1.0f * gStraight;

                    nodeL += sigL * st.gainL[(size_t) p] * dynAmp * wDetGlobal;
                    nodeR += sigR * st.gainR[(size_t) p] * dynAmp * wDetGlobal;
                }

                // Capa hibrida de audio real del grano (devuelve el cuerpo, aire y timbre reconocible del sample)
                const int gLen = (int) audio.grainL.size();
                if (gLen > 64 && audio.grainMix > 0.01f && st.grainStep > 0.0)
                {
                    const double span = (double) (gLen - 2);
                    const double halfSpan = span * 0.5;

                    st.grainPosA += st.grainStep;
                    if (st.grainPosA >= span) st.grainPosA -= span;

                    double posB = st.grainPosA + halfSpan;
                    if (posB >= span) posB -= span;

                    auto readGrainHann = [&] (double pos, float& gL, float& gR) noexcept
                    {
                        const int idx0 = (int) pos;
                        const float frac = (float) (pos - (double) idx0);
                        const float sL0 = audio.grainL[(size_t) idx0];
                        const float sL1 = audio.grainL[(size_t) (idx0 + 1)];
                        const float sR0 = audio.grainR[(size_t) idx0];
                        const float sR1 = audio.grainR[(size_t) (idx0 + 1)];

                        const float normP = (float) (pos / span);
                        const uint32_t wIdx = (uint32_t) (normP * (float) kSinLutSize) & kSinLutMask;
                        const float hann = 0.5f * (1.0f - cLut[wIdx]);

                        gL = (sL0 + (sL1 - sL0) * frac) * hann;
                        gR = (sR0 + (sR1 - sR0) * frac) * hann;
                    };

                    float gAL = 0.0f, gAR = 0.0f, gBL = 0.0f, gBR = 0.0f;
                    readGrainHann (st.grainPosA, gAL, gAR);
                    readGrainHann (posB, gBL, gBR);

                    const float gMix = audio.grainMix * tonalMix * (1.0f - gStraight * 0.8f) * 0.65f;
                    nodeL = nodeL * (1.0f - gMix * 0.35f) + (gAL + gBL) * gMix;
                    nodeR = nodeR * (1.0f - gMix * 0.35f) + (gAR + gBR) * gMix;
                }

                // Anchura estereo M/S controlada por Organic y Spread
                const float width = 0.45f + 0.85f * gSpread + 0.45f * organic;
                const float mid = 0.5f * (nodeL + nodeR);
                const float side = 0.5f * (nodeL - nodeR) * width;
                accL += (mid + side) * scale * panL;
                accR += (mid - side) * scale * panR;
            }

            for (int g = 0; g < kChorusGroups; ++g)
                grpDrift32[(size_t) g] += grpDriftInc32[(size_t) g];

            outL = accL;
            outR = accR;
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  double& outL, double& outR) noexcept
        {
            float fL = 0.0f, fR = 0.0f;
            processStereoSample (snap, pos01, baseDt, voiceSeed, 0.45f, fL, fR, nullptr);
            outL = (double) fL;
            outR = (double) fR;
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  float decaySec, double& outL, double& outR) noexcept
        {
            float fL = 0.0f, fR = 0.0f;
            processStereoSample (snap, pos01, baseDt, voiceSeed, decaySec, fL, fR, nullptr);
            outL = (double) fL;
            outR = (double) fR;
        }

        float processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                             float decaySec = 0.45f) noexcept
        {
            float fL = 0.0f, fR = 0.0f;
            processStereoSample (snap, pos01, baseDt, voiceSeed, decaySec, fL, fR, nullptr);
            return 0.5f * (fL + fR);
        }

        void processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                            float decaySec, float& outL, float& outR) noexcept
        {
            processStereoSample (snap, pos01, baseDt, voiceSeed, decaySec, outL, outR, nullptr);
        }

        void processChunk (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                           float decaySec, float* outL, float* outR, int numSamples) noexcept
        {
            for (int i = 0; i < numSamples; ++i)
            {
                float l = 0.0f, r = 0.0f;
                processStereoSample (snap, pos01, baseDt, voiceSeed, decaySec, l, r, nullptr);
                if (outL != nullptr) outL[i] += l;
                if (outR != nullptr) outR[i] += r;
            }
        }

    private:
        struct NodeVoiceState
        {
            std::array<uint32_t, kMaxPartials> phase {}, inc {}, diff {};
            std::array<float, kMaxPartials> gainL {}, gainR {}, noiseU {}, noiseV {}, noiseAlpha {}, noiseNorm {};
            std::array<uint32_t, kMaxPartials> rng {};
            double grainPosA = 0.0;
            double grainStep = 0.0;
        };

        static uint32_t xorshift (uint32_t& x) noexcept
        {
            if (x == 0u) x = 0x6d2b79f5u;
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            return x;
        }

        void rebuildControlBlock (const Snapshot* snap, float pos01, double baseDt,
                                  double voiceSeed, float decaySec) noexcept
        {
            const auto& nodes = snap->nodes;
            const int count = std::min (kMaxTimelineNodes, (int) nodes.size());

            int idxA = 0, idxB = 0;
            float t = 0.0f;

            if (count == 1 || pos01 <= nodes[0].timelinePos)
            {
                idxA = idxB = 0;
                t = 0.0f;
            }
            else if (pos01 >= nodes[(size_t) (count - 1)].timelinePos)
            {
                idxA = idxB = count - 1;
                t = 0.0f;
            }
            else
            {
                for (int i = 0; i < count - 1; ++i)
                {
                    if (pos01 >= nodes[(size_t) i].timelinePos && pos01 <= nodes[(size_t) (i + 1)].timelinePos)
                    {
                        idxA = i;
                        idxB = i + 1;
                        const float span = std::max (1.0e-5f, nodes[(size_t) idxB].timelinePos - nodes[(size_t) idxA].timelinePos);
                        t = std::clamp ((pos01 - nodes[(size_t) idxA].timelinePos) / span, 0.0f, 1.0f);
                        break;
                    }
                }
            }

            if (std::abs (decaySec - cachedDecaySec) > 1.0e-4f || std::abs (sampleRate - cachedSampleRate) > 0.5)
            {
                cachedDecaySec = decaySec;
                cachedSampleRate = sampleRate;
                const double dtCtrl = (double) kCtrlInterval;
                juce::ignoreUnused (decaySec);
                cachedGainAlpha = (float) (1.0 - std::exp (-dtCtrl / (0.008 * sampleRate)));
                cachedCIn = cachedGainAlpha;
                cachedCOut = cachedGainAlpha;

                for (int g = 0; g < kChorusGroups; ++g)
                {
                    const double rateHz = 0.22 + 0.14 * (double) g + 0.05 * voiceSeed;
                    grpDriftInc32[(size_t) g] = (uint32_t) ((rateHz / sampleRate) * kPhaseScale32);
                }
            }

            const float wA = (idxA == idxB) ? 1.0f : std::cos (t * 1.5707963f);
            const float wB = (idxA == idxB) ? 0.0f : std::sin (t * 1.5707963f);

            std::array<float, kMaxTimelineNodes> targetW {};
            targetW[(size_t) idxA] = wA;
            if (idxB != idxA)
                targetW[(size_t) idxB] = wB;

            if (! hasInitGains)
            {
                for (int i = 0; i < count; ++i)
                    nodeGains[(size_t) i] = targetW[(size_t) i];
                for (int i = count; i < kMaxTimelineNodes; ++i)
                    nodeGains[(size_t) i] = 0.0f;
                hasInitGains = true;
            }
            else
            {
                const float cIn = cachedCIn;
                const float cOut = cachedCOut;
                for (int i = 0; i < count; ++i)
                {
                    const float tg = targetW[(size_t) i];
                    float& g = nodeGains[(size_t) i];
                    const float coef = (tg >= g) ? cIn : cOut;
                    g += (tg - g) * coef;
                }
            }

            float sumSq = 0.0f;
            for (int i = 0; i < count; ++i)
                sumSq += nodeGains[(size_t) i] * nodeGains[(size_t) i];
            const float gainNorm = (sumSq > 1.0f) ? (1.0f / std::sqrt (sumSq)) : 1.0f;
            for (int i = 0; i < count; ++i)
                nodeGains[(size_t) i] *= gainNorm;

            activePartialCount = 0;
            const double targetNoteHz = baseDt * sampleRate;

            for (int i = 0; i < count; ++i)
            {
                const auto& bn = nodes[(size_t) i];
                auto& st = nodeState[(size_t) i];
                const float ng = nodeGains[(size_t) i] * gainNorm;
                if (bn.audio == nullptr || ng <= 1.0e-5f)
                {
                    st.gainL.fill (0.0f);
                    st.gainR.fill (0.0f);
                    st.inc.fill (0u);
                    st.grainStep = 0.0;
                    continue;
                }

                const auto& ba = *bn.audio;
                const int pn = std::min (kMaxPartials, ba.numPartials);

                const double refHz = std::max (20.0, (double) ba.refFreqHz);
                const double pitchScale = (targetNoteHz / refHz) * (double) bn.pitchRatio;
                const double srRatio = (double) ba.bakedSampleRate / sampleRate;
                st.grainStep = std::clamp (pitchScale * srRatio, 0.125, 8.0);

                for (int p = 0; p < pn; ++p)
                {
                    const auto& pr = ba.partials[(size_t) p];
                    const double inc = baseDt * (double) bn.pitchRatio * (double) pr.freqRatio;
                    const float aa = inc > 0.39 ? std::clamp ((float) ((0.47 - inc) / 0.08), 0.0f, 1.0f) : 1.0f;
                    const double safeInc = (inc > 0.0 && inc < 0.49) ? inc : 0.0;
                    st.inc[(size_t) p] = safeInc > 0.0 ? (uint32_t) (safeInc * kPhaseScale32) : 0u;
                    st.diff[(size_t) p] = (uint32_t) (int32_t) ((double) pr.diffRad * (kPhaseScale32 / kTwoPiD));
                    st.gainL[(size_t) p] = pr.ampL * aa;
                    st.gainR[(size_t) p] = pr.ampR * aa;
                    if (st.rng[(size_t) p] == 0u)
                        st.rng[(size_t) p] = 0x9e3779b9u ^ (uint32_t) ((i + 1) * 7919 + (p + 1) * 104729);
                    const double hz = safeInc * sampleRate;
                    const double bwHz = std::clamp (0.068 * hz * (0.45 + 0.85 * (double) bn.noiseAmt), 22.0, 260.0);
                    const double a = std::clamp (1.0 - std::exp (-kTwoPiD * bwHz / sampleRate), 0.002, 0.35);
                    st.noiseAlpha[(size_t) p] = (float) a;
                    st.noiseNorm[(size_t) p] = (float) std::sqrt (3.0 * (2.0 - a) / a);
                    if (st.phase[(size_t) p] == 0u)
                        st.phase[(size_t) p] = phase01To32 (std::fmod ((double) (i + 1) * 0.173 + (double) p * 0.61803398875, 1.0));
                }
                for (int p = pn; p < kMaxPartials; ++p)
                {
                    st.inc[(size_t) p] = 0u;
                    st.gainL[(size_t) p] = st.gainR[(size_t) p] = 0.0f;
                }
                activePartialCount = std::max (activePartialCount, pn);
            }
            hasInitControl = true;
        }

        const float* cosLut = nullptr;
        const float* sinLut = nullptr;
        double sampleRate = 44100.0;
        double cachedSampleRate = -1.0;
        float cachedDecaySec = -1.0f;
        float cachedCIn = 0.0f;
        float cachedCOut = 0.0f;
        float cachedGainAlpha = 0.1f;
        float envCursor = 0.0f;
        float envDir = 1.0f;
        uint32_t fmModPhase32 = 0u;
        std::array<float, kMaxTimelineNodes>  nodeGains {};
        std::array<NodeVoiceState, kMaxTimelineNodes> nodeState {};
        std::array<uint32_t, kMaxPartials>    partPhases32 {};
        std::array<uint32_t, kMaxPartials>    partInc32 {};
        std::array<uint32_t, kMaxPartials>    partDiffLR32 {};
        std::array<double, kMaxPartials>      partIncs {};
        std::array<float, kMaxPartials>       partGainL {};
        std::array<float, kMaxPartials>       partGainR {};
        std::array<float, kMaxPartials>       partDiffRad {};
        std::array<float, kMaxPartials>       nqU {};
        std::array<float, kMaxPartials>       nqV {};
        std::array<float, kMaxPartials>       nqAlpha {};
        std::array<float, kMaxPartials>       nqNorm {};
        std::array<double, kChorusGroups>     chorusPhase {};
        std::array<uint32_t, kChorusGroups>   grpDrift32 {};
        std::array<uint32_t, kChorusGroups>   grpDriftInc32 {};
        bool hasInitGains = false;
        bool hasInitControl = false;
        bool driftActive = false;
        uint64_t lastSnapGen = 0;
        int ctrlCounter = 0;
        int activePartialCount = 0;
        float effNoise = 0.0f;
        float effOrganic = 0.0f;
        uint32_t rngState = 0x12345678u;
    };

    class FrakmentsPreviewPlayer
    {
    public:
        void prepare (double sr)
        {
            sampleRate = sr > 0.0 ? sr : 44100.0;
            osc.prepare (sampleRate);
            gain = 0.0f;
            wantActive = false;
        }

        void trigger (const Fragment& frag)
        {
            TimelineNode temp;
            temp.cloudIndex  = frag.id;
            temp.timelinePos = 0.5f;
            temp.level       = 1.0f;
            temp.pitchSemis  = 0.0f;
            temp.straighten  = 0.0f;
            temp.detail      = 1.0f;
            temp.noise       = 0.0f;
            temp.organic     = 0.25f;
            temp.pan         = 0.0f;
            temp.colour      = frag.colour;

            auto prevSnap = std::make_shared<Snapshot>();
            prevSnap->generation = ++previewSeq;
            prevSnap->nodes.push_back (bakeNode (frag, temp, previewSeq));
            start (std::move (prevSnap));
        }

        void trigger (std::shared_ptr<const Snapshot> snap)
        {
            start (std::move (snap));
        }

        void release()
        {
            stop();
        }

        void start (std::shared_ptr<const Snapshot> snap)
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            pendingSnap = std::move (snap);
            hasPending = true;
            wantActive = true;
        }

        void stop()
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            wantActive = false;
        }

        void process (juce::AudioBuffer<float>& out) noexcept
        {
            bool activeNow = false;
            {
                const juce::SpinLock::ScopedTryLockType sl (lock);
                if (sl.isLocked())
                {
                    if (hasPending)
                    {
                        activeSnap = pendingSnap;
                        pendingSnap.reset();
                        hasPending = false;
                        osc.reset (0.0f);
                    }
                    activeNow = wantActive;
                }
                else
                {
                    activeNow = wantActive;
                }
            }

            if ((! activeNow && gain <= 0.0001f) || activeSnap == nullptr)
                return;

            const int numSamples = out.getNumSamples();
            if (numSamples <= 0 || out.getNumChannels() <= 0)
                return;

            float* outL = out.getWritePointer (0);
            float* outR = (out.getNumChannels() > 1) ? out.getWritePointer (1) : nullptr;

            const float attStep = (float) (1.0 / (0.012 * sampleRate));
            const float relStep = (float) (1.0 / (0.080 * sampleRate));
            const double c4Dt = (double) kC4Hz / sampleRate;
            const Snapshot* snapPtr = activeSnap.get();

            for (int i = 0; i < numSamples; ++i)
            {
                if (activeNow)
                    gain = std::min (1.0f, gain + attStep);
                else
                    gain = std::max (0.0f, gain - relStep);

                if (gain <= 0.0001f)
                    break;

                float sL = 0.0f, sR = 0.0f;
                osc.processStereoSample (snapPtr, 0.5f, c4Dt, 0.35, 0.25f, sL, sR, nullptr);
                const float g = gain * 0.38f;
                outL[i] += sL * g;
                if (outR != nullptr)
                    outR[i] += sR * g;
            }
        }

    private:
        juce::SpinLock lock;
        std::shared_ptr<const Snapshot> activeSnap;
        std::shared_ptr<const Snapshot> pendingSnap;
        bool hasPending = false;
        bool wantActive = false;
        float gain = 0.0f;
        double sampleRate = 44100.0;
        uint64_t previewSeq = 1;
        FrakmentsOscillator osc;
    };
}
