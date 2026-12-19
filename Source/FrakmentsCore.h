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
    inline constexpr int kFragRawLen       = 16384;                  // ~371 ms de ventana limpia
    inline constexpr int kMaxCloudFrags    = 36;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kNumNoiseBands    = 16;
    inline constexpr int kGrainsPerNode    = 8;                      // 8 granos solapados ultra-suaves
    inline constexpr int kWindowSize       = 2048;
    inline constexpr int kExpTableSize     = 512;
    inline constexpr float kC4Hz           = 261.625565f;
    inline constexpr float kTwoPi          = 6.2831853071795864769f;
    inline constexpr double kTwoPiD        = 6.2831853071795864769;

    struct FrakmentsTables
    {
        float winGauss[kWindowSize + 1] {};
        float cutoffTable[kExpTableSize] {};

        FrakmentsTables()
        {
            constexpr double sigma = 0.36;
            const double edge = std::exp (-0.5 * std::pow (1.0 / sigma, 2.0));
            for (int i = 0; i <= kWindowSize; ++i)
            {
                const double x = (2.0 * (double) i / (double) kWindowSize) - 1.0;
                const double g = (std::exp (-0.5 * (x * x) / (sigma * sigma)) - edge) / (1.0 - edge);
                winGauss[i] = (float) std::max (0.0, g);
            }
            for (int i = 0; i < kExpTableSize; ++i)
            {
                const double t = (double) i / (double) (kExpTableSize - 1);
                cutoffTable[i] = (float) (110.0 * std::pow (19500.0 / 110.0, t));
            }
        }

        float lookupCutoff (float norm01) const noexcept
        {
            const float p = std::clamp (norm01, 0.0f, 1.0f) * (float) (kExpTableSize - 1);
            const int idx = std::clamp ((int) p, 0, kExpTableSize - 2);
            return cutoffTable[idx] + (cutoffTable[idx + 1] - cutoffTable[idx]) * (p - (float) idx);
        }

        static const FrakmentsTables& get() { static const FrakmentsTables t; return t; }
    };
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
        float organic = 0.25f;
        float spread = 0.45f;
        float fmAmt = 0.0f;
        float fmRatio = 1.0f;
        float pan = 0.0f;
        juce::Colour colour { 0xff2ee6a6 };
        juce::String name;
    };

    struct BakedAudio
    {
        uint64_t cloudGeneration = 0;
        int cloudIndex = -1;
        float straighten = 0.0f;
        float detail = 1.0f;
        float refFreqHz = kC4Hz;
        float bakedSampleRate = 44100.0f;
        float noisiness = 0.2f;
        std::vector<float> audioL;
        std::vector<float> audioR;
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
    inline void estimatePitchCmndf (const float* samples, int numSamples, double sr, float& outHz, float& outClarity)
    {
        outHz = kC4Hz; outClarity = 0.0f;
        if (samples == nullptr || numSamples < 512 || sr <= 0.0) return;

        const int winN = std::min (8192, numSamples);
        const int minLag = std::max (4, (int) std::floor (sr / 1200.0));
        const int maxLag = std::min (winN / 2 - 2, (int) std::ceil (sr / 35.0));
        if (maxLag <= minLag + 2) return;

        std::vector<double> cmndf ((size_t) (maxLag + 1), 1.0);
        const int nCmp = winN - maxLag;
        double runningSum = 0.0;

        for (int tau = 1; tau <= maxLag; ++tau)
        {
            double dSum = 0.0;
            for (int n = 0; n < nCmp; n += 2) { const double dv = (double) samples[n] - (double) samples[n + tau]; dSum += dv * dv; }
            runningSum += dSum;
            cmndf[(size_t) tau] = (runningSum > 1.0e-12) ? (dSum * (double) tau / runningSum) : 1.0;
        }

        int bestTau = -1; double minVal = 1.0;
        for (int tau = minLag + 1; tau < maxLag; ++tau)
        {
            const double cur = cmndf[(size_t) tau];
            if (cur < 0.16 && cur <= cmndf[(size_t) (tau - 1)] && cur <= cmndf[(size_t) (tau + 1)]) { bestTau = tau; minVal = cur; break; }
        }
        if (bestTau < 0)
            for (int tau = minLag + 1; tau < maxLag; ++tau)
                if (cmndf[(size_t) tau] < minVal) { minVal = cmndf[(size_t) tau]; bestTau = tau; }

        if (bestTau <= minLag || minVal >= 0.38) return;

        const double s0 = cmndf[(size_t) (bestTau - 1)], s1 = cmndf[(size_t) bestTau], s2 = cmndf[(size_t) (bestTau + 1)];
        const double denom = 2.0 * (2.0 * s1 - s2 - s0);
        double tauExact = (double) bestTau + ((std::abs (denom) > 1.0e-9) ? std::clamp ((s2 - s0) / denom, -0.5, 0.5) : 0.0);
        const float hz = (float) (sr / std::max (1.0, tauExact));
        if (hz >= 35.0f && hz <= 1200.0f) { outHz = hz; outClarity = std::clamp ((float) (1.0 - minVal), 0.0f, 1.0f); }
    }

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
            Fragment f; f.id = i; f.brightness = sp.bright; f.noisiness = sp.noise; f.energy = 0.78f;
            f.sourcePos01 = (float) i / 15.0f; f.cloudX = 0.07f + 0.86f * f.sourcePos01; f.cloudY = 0.15f + 0.70f * (1.0f - sp.bright);
            f.colour = juce::Colour::fromHSV (sp.hue, 0.80f, 0.92f, 1.0f); f.refFreqHz = kC4Hz; f.sampleRate = 44100.0f; f.isStereo = true;
            f.rawAudioL.assign ((size_t) kFragRawLen, 0.0f); f.rawAudioR.assign ((size_t) kFragRawLen, 0.0f); f.rawAudio.assign ((size_t) kFragRawLen, 0.0f);

            const float roll = 0.95f + (1.0f - sp.bright) * 1.45f;
            const double wBase = kTwoPiD * (double) kC4Hz / 44100.0;
            auto addTone = [&] (float ratio, float amp, float panPos, float phOff)
            {
                if (kC4Hz * ratio > 14000.0f || amp < 1.0e-4f) return;
                const double w = wBase * (double) ratio;
                const float gL = amp * std::cos ((panPos + 1.0f) * 0.78539816f), gR = amp * std::sin ((panPos + 1.0f) * 0.78539816f);
                for (int s = 0; s < kFragRawLen; ++s)
                {
                    const double arg = w * (double) s + (double) phOff;
                    const float mod = 1.0f + 0.18f * (float) std::sin (kTwoPiD * 1.8 * (double) s / 44100.0 + (double) phOff);
                    f.rawAudioL[(size_t) s] += gL * mod * (float) std::sin (arg);
                    f.rawAudioR[(size_t) s] += gR * mod * (float) std::sin (arg + (double) (panPos * 0.75f));
                }
            };

            for (int h = 1; h <= 24; ++h)
            {
                const float hz = kC4Hz * (float) h, oddW = ((h % 2) == 1) ? 1.0f : (1.0f - 0.52f * sp.oddMix);
                const float d1 = std::log2 (hz / sp.f1), d2 = std::log2 (hz / sp.f2);
                const float formBoost = 0.55f + 0.75f * std::exp (-d1 * d1 * 2.4f) + 0.52f * std::exp (-d2 * d2 * 2.8f);
                const float panPos = (h <= 2) ? 0.0f : (((h & 1) ? 1.0f : -1.0f) * sp.width * 0.75f);
                const float ph0 = (h == 1) ? 0.0f : std::fmod ((float) h * 0.6180339f + (float) i * 0.19f, 1.0f) * kTwoPi;
                addTone ((float) h, std::pow ((float) h, -roll) * oddW * formBoost, panPos, ph0);
            }
            double eSum = 0.0;
            for (int s = 0; s < kFragRawLen; ++s)
            {
                f.rawAudio[(size_t) s] = 0.5f * (f.rawAudioL[(size_t) s] + f.rawAudioR[(size_t) s]);
                eSum += 0.5 * ((double) f.rawAudioL[(size_t) s] * (double) f.rawAudioL[(size_t) s] + (double) f.rawAudioR[(size_t) s] * (double) f.rawAudioR[(size_t) s]);
            }
            const float invRms = 0.25f / (float) std::sqrt (std::max (1.0e-8, eSum / (double) kFragRawLen));
            for (int s = 0; s < kFragRawLen; ++s) { f.rawAudioL[(size_t) s] *= invRms; f.rawAudioR[(size_t) s] *= invRms; f.rawAudio[(size_t) s] *= invRms; }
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
        struct PitchSample { float hz; float weight; };
        std::vector<PitchSample> pitchCandidates;
        std::vector<Fragment> cloud; cloud.reserve (selectedCenters.size());

        for (int fi = 0; fi < (int) selectedCenters.size(); ++fi)
        {
            const int center = selectedCenters[(size_t) fi];
            const int rawLen = std::min (kFragRawLen, totalSamples);
            const int sliceStart = std::clamp (center - rawLen / 2, 0, std::max (0, totalSamples - rawLen));

            Fragment frag; frag.id = fi; frag.sampleRate = (float) sr; frag.isStereo = hasStereo;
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

            float estHz = kC4Hz, estClarity = 0.0f;
            const int pitchWin = std::min (6144, rawLen);
            estimatePitchCmndf (frag.rawAudio.data() + std::max (0, (rawLen - pitchWin) / 2), pitchWin, sr, estHz, estClarity);
            if (estClarity >= 0.70f && frag.energy >= 0.25f) pitchCandidates.push_back ({ estHz, estClarity * frag.energy * frag.energy });
            cloud.push_back (std::move (frag));
        }

        float globalRootHz = kC4Hz;
        if (! pitchCandidates.empty())
        {
            std::sort (pitchCandidates.begin(), pitchCandidates.end(), [] (const PitchSample& a, const PitchSample& b) { return a.hz < b.hz; });
            double totalW = 0.0, accW = 0.0, clusterW = 0.0;
            for (const auto& p : pitchCandidates) totalW += (double) p.weight;
            float medHz = kC4Hz;
            for (const auto& p : pitchCandidates) { accW += (double) p.weight; if (accW >= 0.5 * totalW) { medHz = p.hz; break; } }
            for (const auto& p : pitchCandidates) if (std::abs (12.0f * std::log2 (p.hz / std::max (1.0f, medHz))) <= 1.2f) clusterW += (double) p.weight;
            if (clusterW >= 0.45 * totalW && medHz >= 35.0f && medHz <= 1200.0f) globalRootHz = medHz;
        }

        float minB = 1.0f, maxB = 0.0f;
        for (const auto& f : cloud) { minB = std::min (minB, f.brightness); maxB = std::max (maxB, f.brightness); }
        const float bSpan = std::max (0.04f, maxB - minB);
        for (int i = 0; i < (int) cloud.size(); ++i)
        {
            auto& f = cloud[(size_t) i]; f.refFreqHz = globalRootHz;
            const float normB = std::clamp ((f.brightness - minB) / bSpan, 0.0f, 1.0f);
            const float hue = std::fmod (0.02f + normB * 0.52f + f.sourcePos01 * 0.34f + std::fmod ((float) i * 0.6180339f, 1.0f) * 0.14f, 1.0f);
            f.colour = juce::Colour::fromHSV (hue, std::clamp (0.94f - f.noisiness * 0.24f, 0.68f, 0.98f), std::clamp (0.72f + f.energy * 0.28f, 0.68f, 1.0f), 1.0f);
            f.cloudX = std::clamp (0.07f + 0.86f * f.sourcePos01 + 0.030f * std::cos ((float) i * 1.73205f), 0.06f, 0.94f);
            f.cloudY = std::clamp (0.14f + 0.72f * (1.0f - normB) + 0.055f * std::sin ((float) i * 2.39996f), 0.12f, 0.88f);
        }
        separateCloudOrbs (cloud); return cloud;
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
        audio->noisiness = frag.noisiness;

        const std::vector<float>& srcL = ! frag.rawAudioL.empty() ? frag.rawAudioL : frag.rawAudio;
        const std::vector<float>& srcR = ! frag.rawAudioR.empty() ? frag.rawAudioR : srcL;
        const int rawLen = (int) srcL.size();
        if (rawLen < 16) return audio;

        audio->audioL.resize ((size_t) rawLen);
        audio->audioR.resize ((size_t) rawLen);
        double energy = 0.0;
        for (int i = 0; i < rawLen; ++i)
            energy += 0.5 * ((double) srcL[(size_t) i] * (double) srcL[(size_t) i] + (double) srcR[(size_t) i] * (double) srcR[(size_t) i]);

        const float rms = (float) std::sqrt (energy / (double) rawLen);
        const float normGain = (rms > 1.0e-5f) ? std::clamp (0.24f / rms, 0.35f, 3.2f) : 1.0f;
        for (int i = 0; i < rawLen; ++i)
        {
            audio->audioL[(size_t) i] = srcL[(size_t) i] * normGain;
            audio->audioR[(size_t) i] = srcR[(size_t) i] * normGain;
        }
        return audio;
    }

    inline BakedNode bakeNode (const Fragment& frag, const TimelineNode& node, uint64_t cloudGeneration = 0)
    {
        BakedNode out;
        out.timelinePos = node.timelinePos; out.level = node.level; out.pitchSemis = node.pitchSemis;
        out.pitchRatio = std::exp2 (node.pitchSemis / 12.0f); out.straightenAmt = node.straighten;
        out.detailAmt = node.detail; out.noiseAmt = node.noise; out.organicAmt = node.organic;
        out.spreadAmt = node.spread; out.fmAmt = node.fmAmt; out.fmRatio = node.fmRatio; out.pan = node.pan;
        out.audio = bakeAudio (frag, node.cloudIndex, node.straighten, node.detail, cloudGeneration);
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
            frag.refFreqHz = (float) obj->getProperty ("refFreqHz"); if (frag.refFreqHz <= 20.0f) frag.refFreqHz = kC4Hz;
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

        void updateSelectedNodeFull (float level, float pitchSemis, float straighten, float detail, float noise, float organic,
                                     float spread, float fmAmt, float fmRatio, float pan)
        {
            if (selectedNode < 0 || selectedNode >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) selectedNode];
            n.level = juce::jlimit (0.0f, 1.5f, level); n.pitchSemis = juce::jlimit (-24.0f, 24.0f, pitchSemis);
            n.straighten = juce::jlimit (0.0f, 1.0f, straighten); n.detail = juce::jlimit (0.0f, 1.0f, detail);
            n.noise = juce::jlimit (0.0f, 1.0f, noise); n.organic = juce::jlimit (0.0f, 1.0f, organic);
            n.spread = juce::jlimit (0.0f, 1.0f, spread); n.fmAmt = juce::jlimit (0.0f, 1.0f, fmAmt);
            n.fmRatio = juce::jlimit (0.25f, 12.0f, fmRatio); n.pan = juce::jlimit (-1.0f, 1.0f, pan); rebake();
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

        void rebake()
        {
            auto next = std::make_shared<Snapshot>();
            next->generation = ++snapshotSeq; next->nodes.reserve (nodes.size());
            const auto prevSnap = snapshot;
            for (const auto& n : nodes)
            {
                if (cloud.empty()) break;
                const int ci = juce::jlimit (0, (int) cloud.size() - 1, n.cloudIndex);
                std::shared_ptr<const BakedAudio> reusedAudio;
                if (prevSnap != nullptr)
                    for (const auto& prevNode : prevSnap->nodes)
                        if (prevNode.audio != nullptr && prevNode.audio->cloudGeneration == cloudGeneration && prevNode.audio->cloudIndex == ci)
                        { reusedAudio = prevNode.audio; break; }
                BakedNode bn = bakeNode (cloud[(size_t) ci], n, cloudGeneration);
                if (reusedAudio != nullptr) bn.audio = reusedAudio;
                next->nodes.push_back (std::move (bn));
            }
            snapshot = next; uiRev.fetch_add (1, std::memory_order_relaxed);
            if (onSnapshotReady) onSnapshotReady (next);
        }

        std::vector<Fragment> cloud;
        std::vector<TimelineNode> nodes;
        int selectedNode = 0;
        uint64_t cloudGeneration = 0, snapshotSeq = 0;
        juce::String sampleName, samplePath;
        std::shared_ptr<const Snapshot> snapshot;
        std::atomic<uint32_t> uiRev { 1 };
    };

    class FrakmentsOscillator
    {
    public:
        static constexpr int kCtrlInterval = 32;

        FrakmentsOscillator() noexcept { tables = &FrakmentsTables::get(); }

        void prepare (double sr)
        {
            sampleRate = sr > 0.0 ? sr : 44100.0;
            tables = &FrakmentsTables::get();
            juce::dsp::ProcessSpec spec { sampleRate, 512, 1 };
            detailFilterL.prepare (spec); detailFilterR.prepare (spec);
            detailFilterL.setType (juce::dsp::StateVariableTPTFilterType::lowpass);
            detailFilterR.setType (juce::dsp::StateVariableTPTFilterType::lowpass);
            smoothDetailCutoff.reset (sampleRate, 0.015);
            smoothPos.reset (sampleRate, 0.010);
            reset (0.0f);
        }

        void reset (float startPhase01)
        {
            const uint32_t seedOff = (uint32_t) ((startPhase01 - std::floor (startPhase01)) * 65535.0f);
            rng = (0x9e3779b9u ^ (seedOff + 1u)) | 1u;
            for (auto& st : nodeState) { st = {}; }
            nodeGains.fill (0.0f);
            activeIdxA = 0; activeIdxB = -1;
            hasInitGains = false; hasInitControl = false;
            lastSnapGen = 0; ctrlCounter = 0;
            pmNoiseL = 0.0f; pmNoiseR = 0.0f; fmPhase = 0.0;
            detailFilterL.reset(); detailFilterR.reset();
            globalCtrl = {}; hasGlobalCtrl = false;
        }

        void processStereoSample (const Snapshot* snap, const Controls& ctrl, double baseDt, double voiceSeed, float& outL, float& outR) noexcept
        { globalCtrl = ctrl; hasGlobalCtrl = true; processStereoSampleInternal (snap, ctrl.pos, baseDt, voiceSeed, outL, outR); }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float& outL, float& outR) noexcept
        { hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, outL, outR); }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float, float& outL, float& outR) noexcept
        { hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, outL, outR); }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, double& outL, double& outR) noexcept
        { float fL = 0.0f, fR = 0.0f; hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, fL, fR); outL = fL; outR = fR; }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float, double& outL, double& outR) noexcept
        { float fL = 0.0f, fR = 0.0f; hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, fL, fR); outL = fL; outR = fR; }

        float processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float = 0.45f) noexcept
        { float fL = 0.0f, fR = 0.0f; hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, fL, fR); return 0.5f * (fL + fR); }

        void processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float, float& outL, float& outR) noexcept
        { hasGlobalCtrl = false; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, outL, outR); }

        void processChunk (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float, float* outL, float* outR, int numSamples) noexcept
        {
            hasGlobalCtrl = false;
            for (int i = 0; i < numSamples; ++i)
            { float l = 0.0f, r = 0.0f; processStereoSampleInternal (snap, pos01, baseDt, voiceSeed, l, r); if (outL) outL[i] += l; if (outR) outR[i] += r; }
        }

    private:
        struct MicroGrain
        {
            double readPos = 1.0, stepInc = 1.0;
            float envPhase = 0.0f, envInc = 0.0002f, panL = 1.0f, panR = 1.0f;
            bool active = false;
        };

        struct NodeVoiceState
        {
            std::array<MicroGrain, kGrainsPerNode> grains {};
            double spawnAcc = 0.0, driftPhase = 0.0;
            int nextSlot = 0;
            bool init = false;
        };

        float rand01() noexcept
        { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float) (rng >> 8) * (1.0f / 16777216.0f); }

        static float hermiteRead (const float* buf, int len, double pos) noexcept
        {
            if (buf == nullptr || len <= 4) return 0.0f;
            const double p = std::clamp (pos, 1.0, (double) (len - 3));
            const int idx = (int) p;
            const float f = (float) (p - (double) idx);
            const float y0 = buf[idx - 1], y1 = buf[idx], y2 = buf[idx + 1], y3 = buf[idx + 2];
            const float c1 = 0.5f * (y2 - y0);
            const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
            const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            return ((c3 * f + c2) * f + c1) * f + y1;
        }

        void processStereoSampleInternal (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float& outL, float& outR) noexcept
        {
            outL = 0.0f; outR = 0.0f;
            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0) return;

            if (snap->generation != lastSnapGen)
            {
                lastSnapGen = snap->generation; hasInitControl = false; hasInitGains = false;
                nodeGains.fill (0.0f); for (auto& st : nodeState) st = {};
            }

            if (! hasInitControl || --ctrlCounter <= 0)
            {
                updateControlBlock (snap, pos01, baseDt);
                ctrlCounter = kCtrlInterval;
            }

            const float* const wLut = tables->winGauss;
            float accL = 0.0f, accR = 0.0f;

            const int activeList[2] = { activeIdxA, activeIdxB };
            for (int slot = 0; slot < 2; ++slot)
            {
                const int ni = activeList[slot];
                if (ni < 0 || ni >= (int) snap->nodes.size()) continue;
                const float ng = nodeGains[(size_t) ni];
                const auto& node = snap->nodes[(size_t) ni];
                if (ng <= 1.0e-4f || node.audio == nullptr) continue;

                const auto& audio = *node.audio;
                const int len = (int) audio.audioL.size();
                if (len < 16) continue;

                auto& st = nodeState[(size_t) ni];
                const float straight = std::clamp (node.straightenAmt + (hasGlobalCtrl ? globalCtrl.straight : 0.0f), 0.0f, 1.0f);
                const float noise    = std::clamp (node.noiseAmt      + (hasGlobalCtrl ? globalCtrl.noise    : 0.0f), 0.0f, 1.0f);
                const float organic  = std::clamp (node.organicAmt    + (hasGlobalCtrl ? (globalCtrl.organic - 0.5f) : 0.0f), 0.0f, 1.0f);
                const float spread   = std::clamp (node.spreadAmt     + (hasGlobalCtrl ? (globalCtrl.spread  - 0.35f) : 0.0f), 0.0f, 1.0f);
                const float fmAmt    = std::clamp (node.fmAmt         + (hasGlobalCtrl ? globalCtrl.fmAmt    : 0.0f), 0.0f, 1.0f);
                const float fmRatio  = (hasGlobalCtrl && globalCtrl.fmAmt > 0.005f) ? globalCtrl.fmRatio : node.fmRatio;

                const double noteHz = baseDt * sampleRate;
                const double drift = std::sin (kTwoPiD * (st.driftPhase + voiceSeed * 0.37)) * 0.003 * (double) organic;
                const double step = std::clamp ((noteHz / std::max (20.0, (double) audio.refFreqHz)) * (double) node.pitchRatio * ((double) audio.bakedSampleRate / sampleRate) * (1.0 + drift), 0.0625, 12.0);

                // STRAIGHTEN: acorta y congela la ventana temporal en el centro para convertir el pad vivo en timbre estable
                const double durSec = (0.24 - 0.17 * (double) straight) + 0.06 * (double) organic;
                const double grainDur = std::clamp (sampleRate * durSec, 1400.0, (double) (len - 8));
                const double spawnPeriod = grainDur / (double) kGrainsPerNode;

                st.spawnAcc += 1.0;
                if (! st.init || st.spawnAcc >= spawnPeriod)
                {
                    st.spawnAcc = 0.0; st.init = true;
                    auto& g = st.grains[(size_t) st.nextSlot];
                    st.nextSlot = (st.nextSlot + 1) % kGrainsPerNode;

                    const double spanNeed = grainDur * step;
                    const double maxStart = std::max (2.0, (double) len - spanNeed - 4.0);
                    const double jitterSpan = (1.0 - 0.88 * (double) straight);
                    const double startPos = maxStart * (0.5 - 0.42 * jitterSpan + 0.84 * jitterSpan * (double) rand01());
                    g.readPos = std::clamp (startPos, 2.0, std::max (2.0, (double) (len - 4)));
                    g.stepInc = step;
                    g.envPhase = 0.0f; g.envInc = (float) (1.0 / std::max (64.0, grainDur));
                    const float gPan = ((st.nextSlot & 1) ? 1.0f : -1.0f) * spread * 0.72f;
                    g.panL = std::cos ((gPan + 1.0f) * 0.78539816f) * 1.41421356f;
                    g.panR = std::sin ((gPan + 1.0f) * 0.78539816f) * 1.41421356f;
                    g.active = true;
                }

                // NOISE + FM: modulación de fase vinculada a la frecuencia de la nota (ruido afinado real)
                double modOffsetL = 0.0, modOffsetR = 0.0;
                const double periodSamples = sampleRate / std::max (40.0, noteHz);
                if (noise > 0.003f)
                {
                    const float wL = rand01() * 2.0f - 1.0f, wR = rand01() * 2.0f - 1.0f;
                    const float pmAlpha = std::clamp (((float) noteHz * (2.5f + noise * 9.0f)) / (float) sampleRate, 0.01f, 0.85f);
                    pmNoiseL += (wL - pmNoiseL) * pmAlpha; pmNoiseR += (wR - pmNoiseR) * pmAlpha;
                    const double depth = (double) (noise * noise) * periodSamples * 1.75;
                    modOffsetL += (double) pmNoiseL * depth; modOffsetR += (double) pmNoiseR * depth;
                }
                if (fmAmt > 0.003f)
                {
                    fmPhase += baseDt * (double) node.pitchRatio * (double) fmRatio;
                    if (fmPhase >= 1.0) fmPhase -= 1.0;
                    const double fmOff = std::sin (kTwoPiD * fmPhase) * (double) fmAmt * periodSamples * 0.35;
                    modOffsetL += fmOff; modOffsetR += fmOff;
                }

                float nodeL = 0.0f, nodeR = 0.0f;
                for (int gi = 0; gi < kGrainsPerNode; ++gi)
                {
                    auto& g = st.grains[(size_t) gi];
                    if (! g.active) continue;
                    if (g.envPhase >= 1.0f || g.readPos >= (double) (len - 3)) { g.active = false; continue; }

                    const int wIdx = std::clamp ((int) (g.envPhase * (float) kWindowSize), 0, kWindowSize);
                    const float winAmp = wLut[wIdx] * 0.52f;
                    const float sL = hermiteRead (audio.audioL.data(), len, g.readPos + modOffsetL * step);
                    const float sR = hermiteRead (audio.audioR.data(), len, g.readPos + modOffsetR * step);

                    nodeL += sL * winAmp * g.panL;
                    nodeR += sR * winAmp * g.panR;
                    g.readPos += g.stepInc;
                    g.envPhase += g.envInc;
                }

                const float panAngle = (std::clamp (node.pan, -1.0f, 1.0f) + 1.0f) * 0.78539816f;
                const float scale = ng * node.level;
                const float width = 1.0f + 0.45f * organic;
                const float mid = 0.5f * (nodeL + nodeR), side = 0.5f * (nodeL - nodeR) * width;
                accL += (mid + side) * scale * (std::cos (panAngle) * 1.41421356f);
                accR += (mid - side) * scale * (std::sin (panAngle) * 1.41421356f);
            }

            // DETAIL: filtro paso bajo continuo suavizado muestra a muestra (0 clics)
            if (effDetailGlobal < 0.995f)
            {
                outL = detailFilterL.processSample (0, accL);
                outR = detailFilterR.processSample (0, accR);
            }
            else { outL = accL; outR = accR; }
        }

        void updateControlBlock (const Snapshot* snap, float pos01, double) noexcept
        {
            const auto& nodes = snap->nodes;
            const int count = std::min (kMaxTimelineNodes, (int) nodes.size());
            const float clampedPos = std::clamp (pos01, 0.0f, 1.0f);
            if (! hasInitGains) smoothPos.setCurrentAndTargetValue (clampedPos);
            else smoothPos.setTargetValue (clampedPos);
            const float pNow = smoothPos.skip (kCtrlInterval);

            int idxA = 0, idxB = 0; float t = 0.0f;
            if (count == 1 || pNow <= nodes[0].timelinePos) { idxA = idxB = 0; }
            else if (pNow >= nodes[(size_t) (count - 1)].timelinePos) { idxA = idxB = count - 1; }
            else
            {
                for (int i = 0; i < count - 1; ++i)
                    if (pNow >= nodes[(size_t) i].timelinePos && pNow <= nodes[(size_t) (i + 1)].timelinePos)
                    {
                        idxA = i; idxB = i + 1;
                        t = std::clamp ((pNow - nodes[(size_t) idxA].timelinePos) / std::max (1.0e-5f, nodes[(size_t) idxB].timelinePos - nodes[(size_t) idxA].timelinePos), 0.0f, 1.0f);
                        break;
                    }
            }
            activeIdxA = idxA; activeIdxB = (idxB != idxA) ? idxB : -1;

            const float alpha = (float) (1.0 - std::exp (-(double) kCtrlInterval / (0.010 * sampleRate)));
            const float wA = (idxA == idxB) ? 1.0f : std::cos (t * 1.5707963f);
            const float wB = (idxA == idxB) ? 0.0f : std::sin (t * 1.5707963f);
            if (! hasInitGains) { nodeGains.fill (0.0f); nodeGains[(size_t) idxA] = wA; if (idxB != idxA) nodeGains[(size_t) idxB] = wB; hasInitGains = true; }
            else
                for (int i = 0; i < count; ++i)
                {
                    const float targetW = (i == idxA) ? wA : ((i == idxB && idxB != idxA) ? wB : 0.0f);
                    nodeGains[(size_t) i] += (targetW - nodeGains[(size_t) i]) * alpha;
                }

            const float dtSec = (float) ((double) kCtrlInterval / std::max (8000.0, sampleRate));
            for (int i = 0; i < count; ++i) { nodeState[(size_t) i].driftPhase += 0.22 * (double) dtSec; if (nodeState[(size_t) i].driftPhase >= 1.0) nodeState[(size_t) i].driftPhase -= 1.0; }

            const float nodeDet = nodes[(size_t) idxA].detailAmt * wA + ((idxB != idxA) ? nodes[(size_t) idxB].detailAmt * wB : 0.0f);
            effDetailGlobal = std::clamp (nodeDet * (hasGlobalCtrl ? globalCtrl.detail : 1.0f), 0.0f, 1.0f);
            const float cutoff = tables->lookupCutoff (effDetailGlobal);
            if (! hasInitControl)
            {
                smoothDetailCutoff.setCurrentAndTargetValue (cutoff);
                detailFilterL.setCutoffFrequency (cutoff); detailFilterR.setCutoffFrequency (cutoff);
                detailFilterL.setResonance (0.707f); detailFilterR.setResonance (0.707f);
            }
            else
            {
                smoothDetailCutoff.setTargetValue (cutoff);
                const float cHz = smoothDetailCutoff.skip (kCtrlInterval);
                detailFilterL.setCutoffFrequency (cHz); detailFilterR.setCutoffFrequency (cHz);
            }
            hasInitControl = true;
        }

        const FrakmentsTables* tables = nullptr;
        double sampleRate = 44100.0, fmPhase = 0.0;
        int activeIdxA = 0, activeIdxB = -1, ctrlCounter = 0;
        std::array<float, kMaxTimelineNodes> nodeGains {};
        std::array<NodeVoiceState, kMaxTimelineNodes> nodeState {};
        bool hasInitGains = false, hasInitControl = false;
        uint64_t lastSnapGen = 0; uint32_t rng = 0x12345678u;
        float pmNoiseL = 0.0f, pmNoiseR = 0.0f, effDetailGlobal = 1.0f;
        Controls globalCtrl {}; bool hasGlobalCtrl = false;
        juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothPos;
        juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> smoothDetailCutoff;
        juce::dsp::StateVariableTPTFilter<float> detailFilterL, detailFilterR;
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
            const double c4Dt = (double) kC4Hz / sampleRate;
            const Snapshot* snapPtr = activeSnap.get();

            for (int i = 0; i < numSamples; ++i)
            {
                gain = activeNow ? std::min (1.0f, gain + attStep) : std::max (0.0f, gain - relStep);
                if (gain <= 0.0001f) break;
                float sL = 0.0f, sR = 0.0f;
                osc.processStereoSample (snapPtr, 0.5f, c4Dt, 0.35, 0.25f, sL, sR);
                const float g = gain * 0.45f;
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



