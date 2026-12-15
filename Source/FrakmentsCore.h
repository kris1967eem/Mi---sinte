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
    inline constexpr int kAnalysisFftSize  = 1 << kAnalysisFftOrder; // 4096 para analisis espectral/color
    inline constexpr int kPartFftOrder     = 13;
    inline constexpr int kPartFftSize      = 1 << kPartFftOrder;     // 8192 (~186 ms) para parciales limpios
    inline constexpr int kFragRawLen       = 16384;                  // ~371 ms de audio capturado por grano
    inline constexpr int kMaxPartials      = 48;
    inline constexpr int kMaxCloudFrags    = 36;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kNumNoiseBands    = 16;
    inline constexpr int kSinLutBits       = 12;
    inline constexpr int kSinLutSize       = 1 << kSinLutBits;       // 4096
    inline constexpr int kSinLutMask       = kSinLutSize - 1;
    inline constexpr int kCosLutOffset     = kSinLutSize / 4;        // 1024
    inline constexpr float kC4Hz           = 261.625565f;
    inline constexpr float kTwoPi          = 6.2831853071795864769f;
    inline constexpr double kTwoPiD        = 6.2831853071795864769;
    inline constexpr double kPhaseScale32  = 4294967296.0;           // 2^32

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
        float timelinePos = 0.0f;  // 0..1
        float level = 1.0f;        // 0..1.5
        float pitchSemis = 0.0f;   // -24..+24
        float straighten = 0.0f;   // 0..1 (0 = fiel al original, 1 = wavetable conservando acordes)
        float detail = 1.0f;       // 0..1 (1 = todos los parciales, 0 = onda senoidal pura)
        float noise = 0.0f;        // 0..1 (convierte progresivamente en ruido afinado)
        float organic = 0.0f;      // 0..1 (amplitud estereo y chorus dimensional)
        float pan = 0.0f;          // -1..+1
        juce::Colour colour { 0xff2ee6a6 };
    };

    struct Partial
    {
        float freqRatio = 1.0f;   // pkHz / refFreqHz
        float ampL = 0.0f;
        float ampR = 0.0f;
        float cosDiffLR = 1.0f;   // cos(phaseDiffLR)
        float sinDiffLR = 0.0f;   // sin(phaseDiffLR)
        float diffRad = 0.0f;     // fase diferencial L->R en radianes (-pi..pi)
        float cohPhase01 = 0.0f;  // Fase inicial coherente (0..1)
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

    // Nube de fabrica calida, musical y estereo real (formantes vocales, cuerdas, mallets y pads armonicos sin batidos)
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
                    f.rawAudioL[(size_t) s] += gL * (float) std::sin (arg);
                    f.rawAudioR[(size_t) s] += gR * (float) std::sin (arg + (double) lrPhase);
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
            const int ci = std::clamp (idx, 0, totalSamples - 1);
            return data.ch0[(size_t) ci];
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
            if (hasStereo && ! useLeftOnly)
                return 0.5f * (l + data.ch1[(size_t) ci]);
            return l;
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
        candidateCenters.reserve (kScanSteps);
        for (const auto& w : wins)
        {
            if (w.rms >= thresh)
                candidateCenters.push_back (w.center);
        }
        if (candidateCenters.empty())
            candidateCenters.push_back (totalSamples / 2);

        std::vector<int> selectedCenters;
        const int targetCount = std::min (kMaxCloudFrags, (int) candidateCenters.size());
        selectedCenters.reserve ((size_t) targetCount);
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
        pitchCandidates.reserve (selectedCenters.size());

        std::vector<Fragment> cloud;
        cloud.reserve (selectedCenters.size());

        for (int fi = 0; fi < (int) selectedCenters.size(); ++fi)
        {
            const int center = selectedCenters[(size_t) fi];
            const int rawLen = std::min (kFragRawLen, totalSamples);
            const int sliceStart = std::clamp (center - rawLen / 2, 0, std::max (0, totalSamples - rawLen));

            bool useLeftOnly = false;
            if (hasStereo)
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
                const double denom = std::sqrt (std::max (1.0e-12, eL * eR));
                if (dotLR < -0.35 * denom)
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
                const float sm = readMono (sliceStart + i, useLeftOnly);
                frag.rawAudioL[(size_t) i] = sl;
                frag.rawAudioR[(size_t) i] = srV;
                frag.rawAudio[(size_t) i]  = sm;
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
                {
                    const float re = fftBuf[(size_t) (2 * b)];
                    const float im = fftBuf[(size_t) (2 * b + 1)];
                    avgMag[(size_t) b] += std::hypot (re, im) / (float) anaFrames;
                }
            }

            double sumMag = 0.0;
            double weightedLogFreq = 0.0;
            double logMagSum = 0.0;
            double linMagSum = 0.0;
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

            frag.brightness = (sumMag > 1.0e-8)
                ? std::clamp ((float) (weightedLogFreq / sumMag), 0.0f, 1.0f)
                : 0.5f;

            const int flatCount = std::max (1, numBins - 4);
            const float geoMean = (float) std::exp (logMagSum / (double) flatCount);
            const float ariMean = (float) (linMagSum / (double) flatCount);
            const float flatness = (ariMean > 1.0e-8f) ? std::clamp (geoMean / ariMean, 0.0f, 1.0f) : 0.2f;
            frag.noisiness = std::clamp (flatness * 1.75f, 0.04f, 0.92f);

            float maxBand = 1.0e-6f;
            for (int band = 0; band < kNumNoiseBands; ++band)
            {
                const float t0 = (float) band / (float) kNumNoiseBands;
                const float t1 = (float) (band + 1) / (float) kNumNoiseBands;
                const int b0 = std::clamp ((int) std::floor (2.0f * std::pow ((float) (numBins / 2), t0)), 2, numBins - 1);
                const int b1 = std::clamp ((int) std::ceil  (2.0f * std::pow ((float) (numBins / 2), t1)), b0 + 1, numBins);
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
            const int pitchOff = std::max (0, (rawLen - pitchWin) / 2);
            estimatePitchCmndf (frag.rawAudio.data() + pitchOff, pitchWin, sr, estHz, estClarity);
            if (estClarity >= 0.78f && frag.energy >= 0.16f)
                pitchCandidates.push_back ({ estHz, estClarity * frag.energy });

            cloud.push_back (std::move (frag));
        }

        float globalRootHz = kC4Hz;
        if ((int) pitchCandidates.size() >= std::max (2, (int) cloud.size() / 4))
        {
            std::sort (pitchCandidates.begin(), pitchCandidates.end(),
                       [] (const PitchSample& a, const PitchSample& b) { return a.hz < b.hz; });

            double totalW = 0.0;
            for (const auto& p : pitchCandidates)
                totalW += (double) p.weight;

            double accW = 0.0;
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

            double clusterW = 0.0;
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
            const float sat = std::clamp (0.94f - f.noisiness * 0.24f, 0.68f, 0.98f);
            const float val = std::clamp (0.72f + f.energy * 0.28f, 0.68f, 1.0f);
            f.colour = juce::Colour::fromHSV (hue, sat, val, 1.0f);

            const float jitterY = 0.055f * std::sin ((float) i * 2.39996f);
            const float jitterX = 0.030f * std::cos ((float) i * 1.73205f);
            f.cloudX = std::clamp (0.07f + 0.86f * f.sourcePos01 + jitterX, 0.06f, 0.94f);
            f.cloudY = std::clamp (0.14f + 0.72f * (1.0f - normB) + jitterY, 0.12f, 0.88f);
        }

        separateCloudOrbs (cloud);
        return cloud;
    }

    // Extrae hasta 48 parciales estereo limpios mediante ventana Blackman (-58 dB), separacion en banda critica y control STRAIGHTEN/DETAIL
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

        double lowN = 0.0, highN = 0.0;
        for (int b = 0; b < kNumNoiseBands; ++b)
        {
            if (b < kNumNoiseBands / 2) lowN  += (double) frag.noiseEnv[(size_t) b];
            else                        highN += (double) frag.noiseEnv[(size_t) b];
        }
        const double totN = std::max (1.0e-5, lowN + highN);
        audio->noiseBright = std::clamp ((float) (highN / totN) * (0.45f + 0.75f * detail), 0.05f, 0.98f);
        audio->noiseWarmth = std::clamp ((float) (lowN  / totN), 0.1f, 0.95f);

        const std::vector<float>& srcL = ! frag.rawAudioL.empty() ? frag.rawAudioL : frag.rawAudio;
        const std::vector<float>& srcR = ! frag.rawAudioR.empty() ? frag.rawAudioR : srcL;
        const int rawLen = (int) srcL.size();
        if (rawLen < 16)
            return audio;

        std::vector<float> tiledL, tiledR;
        const float* dataL = srcL.data();
        const float* dataR = srcR.data();
        int workLen = rawLen;
        if (rawLen < 1024)
        {
            const int reps = std::max (2, (kPartFftSize + rawLen - 1) / rawLen);
            tiledL.resize ((size_t) (reps * rawLen));
            tiledR.resize ((size_t) (reps * rawLen));
            for (int r = 0; r < reps; ++r)
            {
                std::copy (srcL.begin(), srcL.end(), tiledL.begin() + (ptrdiff_t) (r * rawLen));
                std::copy (srcR.begin(), srcR.end(), tiledR.begin() + (ptrdiff_t) (r * rawLen));
            }
            dataL = tiledL.data();
            dataR = tiledR.data();
            workLen = (int) tiledL.size();
        }

        // 1. FFT 8192 con ventana Blackman de 4096 muestras (-58 dB) promediada en 5 tramos para suavizar vibratos sin dividir en bandas laterales
        juce::dsp::FFT fft (kPartFftOrder);
        const int numBins = kPartFftSize / 2;
        const float binHz = audio->bakedSampleRate / (float) kPartFftSize;
        const int anaWinLen = std::min (4096, workLen);
        const int numFrames = (workLen >= anaWinLen + 1024) ? 5 : 1;

        std::vector<double> powL ((size_t) numBins, 0.0);
        std::vector<double> powR ((size_t) numBins, 0.0);
        std::vector<double> crossRe ((size_t) numBins, 0.0);
        std::vector<double> crossIm ((size_t) numBins, 0.0);
        std::vector<float> fftL ((size_t) (kPartFftSize * 2), 0.0f);
        std::vector<float> fftR ((size_t) (kPartFftSize * 2), 0.0f);

        std::vector<float> win ((size_t) anaWinLen, 0.0f);
        for (int n = 0; n < anaWinLen; ++n)
        {
            const float x = (float) n / (float) std::max (1, anaWinLen - 1);
            win[(size_t) n] = 0.42f - 0.50f * std::cos (kTwoPi * x) + 0.08f * std::cos (2.0f * kTwoPi * x);
        }

        for (int f = 0; f < numFrames; ++f)
        {
            int st = 0;
            if (numFrames > 1)
            {
                const double fracPos = 0.14 + 0.72 * ((double) f / (double) (numFrames - 1));
                st = std::clamp ((int) std::round (fracPos * (double) (workLen - anaWinLen)), 0, std::max (0, workLen - anaWinLen));
            }
            else
            {
                st = std::max (0, (workLen - anaWinLen) / 2);
            }

            const int padOff = (kPartFftSize - anaWinLen) / 2;
            std::fill (fftL.begin(), fftL.end(), 0.0f);
            std::fill (fftR.begin(), fftR.end(), 0.0f);

            for (int n = 0; n < anaWinLen; ++n)
            {
                const float w = win[(size_t) n];
                fftL[(size_t) (padOff + n)] = dataL[st + n] * w;
                fftR[(size_t) (padOff + n)] = dataR[st + n] * w;
            }

            fft.performRealOnlyForwardTransform (fftL.data());
            fft.performRealOnlyForwardTransform (fftR.data());

            for (int b = 1; b < numBins; ++b)
            {
                const double lre = (double) fftL[(size_t) (2 * b)];
                const double lim = (double) fftL[(size_t) (2 * b + 1)];
                const double rre = (double) fftR[(size_t) (2 * b)];
                const double rim = (double) fftR[(size_t) (2 * b + 1)];

                powL[(size_t) b] += lre * lre + lim * lim;
                powR[(size_t) b] += rre * rre + rim * rim;
                crossRe[(size_t) b] += lre * rre + lim * rim;
                crossIm[(size_t) b] += lim * rre - lre * rim;
            }
        }

        const double invFrames = 1.0 / (double) numFrames;
        std::vector<float> mag ((size_t) numBins, 0.0f);
        float maxMag = 0.0f;
        for (int b = 1; b < numBins; ++b)
        {
            powL[(size_t) b] *= invFrames;
            powR[(size_t) b] *= invFrames;
            crossRe[(size_t) b] *= invFrames;
            crossIm[(size_t) b] *= invFrames;
            const float m = (float) std::sqrt (0.5 * (powL[(size_t) b] + powR[(size_t) b]));
            mag[(size_t) b] = m;
            maxMag = std::max (maxMag, m);
        }

        if (maxMag < 1.0e-7f)
            return audio;

        // 2. Estimacion del suelo espectral local para ignorar baches de ruido/reverberacion
        const int maxBin = std::min (numBins - 3, (int) std::floor (17500.0f / binHz));
        std::vector<float> localFloor ((size_t) numBins, 0.0f);
        for (int b = 3; b <= maxBin; ++b)
        {
            double sum0 = 0.0;
            int cnt0 = 0;
            for (int off = -13; off <= 13; ++off)
            {
                if (std::abs (off) < 4)
                    continue;
                const int nb = b + off;
                if (nb >= 2 && nb < numBins)
                {
                    sum0 += (double) mag[(size_t) nb];
                    ++cnt0;
                }
            }
            const double mean0 = (cnt0 > 0) ? (sum0 / (double) cnt0) : 0.0;
            double sum1 = 0.0;
            int cnt1 = 0;
            for (int off = -13; off <= 13; ++off)
            {
                if (std::abs (off) < 4)
                    continue;
                const int nb = b + off;
                if (nb >= 2 && nb < numBins && (double) mag[(size_t) nb] <= mean0 * 1.35)
                {
                    sum1 += (double) mag[(size_t) nb];
                    ++cnt1;
                }
            }
            localFloor[(size_t) b] = (cnt1 > 0) ? (float) (sum1 / (double) cnt1) : (float) mean0;
        }

        // 3. Seleccion de picos con interpolacion log-parabolica y prominencia tonal
        struct PeakCand
        {
            int bin = 0;
            float hz = 0.0f;
            float powL = 0.0f;
            float powR = 0.0f;
            float amp = 0.0f;
            float prominence = 1.0f;
            float score = 0.0f;
            float cosDiffLR = 1.0f;
            float sinDiffLR = 0.0f;
            float diffRad = 0.0f;
        };

        auto collectCandidates = [&] (float minProm, float minRelAmp) -> std::vector<PeakCand>
        {
            std::vector<PeakCand> cands;
            cands.reserve (256);

            for (int b = 3; b <= maxBin; ++b)
            {
                const float mc = mag[(size_t) b];
                if (mc < maxMag * minRelAmp)
                    continue;
                if (mc < mag[(size_t) (b - 1)] || mc <= mag[(size_t) (b + 1)])
                    continue;

                const float fl = std::max (localFloor[(size_t) b], maxMag * 1.0e-5f);
                const float prom = mc / fl;
                if (prom < minProm)
                    continue;

                const float lA = std::log (mag[(size_t) (b - 1)] + 1.0e-9f);
                const float lB = std::log (mc + 1.0e-9f);
                const float lC = std::log (mag[(size_t) (b + 1)] + 1.0e-9f);
                const float den = lA - 2.0f * lB + lC;
                float delta = 0.0f;
                if (std::abs (den) > 1.0e-7f)
                    delta = std::clamp (0.5f * (lA - lC) / den, -0.5f, 0.5f);

                const float pkHz = ((float) b + delta) * binHz;
                if (pkHz < 28.0f || pkHz > 17500.0f)
                    continue;

                const float exactMag = std::exp (lB - 0.25f * (lA - lC) * delta);
                const float noiseFloorSub = fl * 0.85f;
                const float tonalPow = std::max (0.0f, exactMag * exactMag - noiseFloorSub * noiseFloorSub);
                if (tonalPow <= 1.0e-14f)
                    continue;

                const double pL = powL[(size_t) b];
                const double pR = powR[(size_t) b];
                const double totLR = std::max (1.0e-18, pL + pR);
                const double ratioPow = (double) tonalPow / std::max (1.0e-18, 0.5 * totLR);

                PeakCand pk;
                pk.bin = b;
                pk.hz = pkHz;
                pk.powL = (float) (pL * ratioPow);
                pk.powR = (float) (pR * ratioPow);
                pk.amp = std::sqrt (0.5f * (pk.powL + pk.powR));
                pk.prominence = prom;

                float freqW = 1.0f;
                if (pkHz < 75.0f)
                    freqW = 0.65f + 0.35f * (pkHz / 75.0f);
                else if (pkHz > 3800.0f)
                    freqW = 1.0f / (1.0f + std::pow ((pkHz - 3800.0f) / 6500.0f, 1.4f));

                const float promBonus = std::clamp (0.65f + 0.22f * std::min (prom, 8.0f), 0.70f, 2.40f);
                pk.score = pk.amp * freqW * promBonus;

                const double crossMag = std::hypot (crossRe[(size_t) b], crossIm[(size_t) b]);
                const double denomLR = std::sqrt (std::max (1.0e-18, pL * pR));
                const float coh = (float) std::clamp (crossMag / denomLR, 0.0, 1.0);
                float rawDiff = (crossMag > 1.0e-14) ? (float) std::atan2 (-crossIm[(size_t) b], crossRe[(size_t) b]) : 0.0f;
                if (! frag.isStereo)
                    rawDiff = 0.0f;
                const float diffScaled = rawDiff * std::clamp (0.35f + 0.65f * coh, 0.0f, 1.0f);
                pk.diffRad = diffScaled;
                pk.cosDiffLR = std::cos (diffScaled);
                pk.sinDiffLR = std::sin (diffScaled);

                cands.push_back (pk);
            }
            return cands;
        };

        auto cands = collectCandidates (1.42f, 0.0020f);
        if ((int) cands.size() < 6)
            cands = collectCandidates (1.12f, 0.0012f);
        if (cands.empty())
            cands = collectCandidates (1.00f, 0.0002f);

        if (cands.empty())
            return audio;

        std::sort (cands.begin(), cands.end(), [] (const PeakCand& a, const PeakCand& b)
        {
            return a.score > b.score;
        });

        // 4. Seleccion con separacion en banda critica (5.0% evita batidos de vibrato/sidebands conservando acordes e intervalos)
        const bool sparseTextural = (cands[0].prominence < 1.65f);
        std::vector<PeakCand> kept;
        kept.reserve (kMaxPartials);

        for (const auto& c : cands)
        {
            int mergeIdx = -1;
            float bestDist = 1.0e9f;
            for (int k = 0; k < (int) kept.size(); ++k)
            {
                const float fMin = std::min (c.hz, kept[(size_t) k].hz);
                const float minSep = sparseTextural
                    ? std::max (24.0f, fMin * 0.068f)
                    : std::max (16.5f, fMin * 0.050f);
                const float dist = std::abs (c.hz - kept[(size_t) k].hz);
                if (dist < minSep && dist < bestDist)
                {
                    bestDist = dist;
                    mergeIdx = k;
                }
            }

            if (mergeIdx >= 0)
            {
                auto& dst = kept[(size_t) mergeIdx];
                const float oldP = dst.powL + dst.powR;
                const float addP = (c.powL + c.powR) * 0.65f;
                const float totP = oldP + addP;
                if (totP > 1.0e-12f)
                    dst.hz = (dst.hz * oldP + c.hz * addP) / totP;
                dst.powL += c.powL * 0.65f;
                dst.powR += c.powR * 0.65f;
                dst.amp = std::sqrt (0.5f * (dst.powL + dst.powR));
                continue;
            }

            if ((int) kept.size() < kMaxPartials)
                kept.push_back (c);
        }

        if (kept.empty())
            return audio;

        // 5. Garantizar que kept[0] sea la fundamental musical para que DETAIL = 0% deje la nota fundamental pura
        float maxKeptAmp = 0.0f;
        for (const auto& k : kept)
            maxKeptAmp = std::max (maxKeptAmp, k.amp);

        int fundIdx = 0;
        float bestFundScore = -1.0f;
        for (int k = 0; k < (int) kept.size(); ++k)
        {
            const auto& pk = kept[(size_t) k];
            if (pk.amp < maxKeptAmp * 0.14f)
                continue;
            const float octDist = std::abs (std::log2 (pk.hz / audio->refFreqHz));
            const float lowBias = 1.0f / (1.0f + 0.55f * (pk.hz / std::max (40.0f, audio->refFreqHz)));
            const float fScore = pk.amp * lowBias * (1.0f + 0.45f * std::exp (-octDist * octDist * 2.5f));
            if (fScore > bestFundScore)
            {
                bestFundScore = fScore;
                fundIdx = k;
            }
        }
        if (fundIdx != 0)
            std::swap (kept[0], kept[(size_t) fundIdx]);

        if (kept.size() > 2)
        {
            std::sort (kept.begin() + 1, kept.end(), [] (const PeakCand& a, const PeakCand& b)
            {
                return a.hz < b.hz;
            });
        }

        const int count = (int) kept.size();

        // 6. Bases reales del acorde (restringidas a la zona fundamental <= 2.35 * fundHz o <= 680 Hz) para STRAIGHTEN
        std::vector<float> chordBases;
        chordBases.reserve (4);
        chordBases.push_back (kept[0].hz);
        {
            const float maxChordRootHz = std::min (680.0f, kept[0].hz * 2.35f);
            std::vector<int> order (kept.size());
            for (int i = 0; i < count; ++i) order[(size_t) i] = i;
            std::sort (order.begin(), order.end(), [&] (int a, int b)
            {
                return kept[(size_t) a].amp > kept[(size_t) b].amp;
            });

            for (int idx : order)
            {
                const float hz = kept[(size_t) idx].hz;
                if (hz > maxChordRootHz || kept[(size_t) idx].amp < kept[0].amp * 0.28f)
                    continue;

                bool isHarmOrDup = false;
                for (float bHz : chordBases)
                {
                    if (std::abs (12.0f * std::log2 (hz / std::max (20.0f, bHz))) < 1.6f)
                    {
                        isHarmOrDup = true;
                        break;
                    }
                    // Evitar tratar la 2a o 3a octava/quinta armonica de una raiz como raiz independiente
                    for (int h = 2; h <= 3; ++h)
                    {
                        if (std::abs (12.0f * std::log2 (hz / std::max (20.0f, bHz * (float) h))) < 0.7f)
                        {
                            isHarmOrDup = true;
                            break;
                        }
                    }
                    if (isHarmOrDup)
                        break;
                }
                if (! isHarmOrDup)
                {
                    chordBases.push_back (hz);
                    if ((int) chordBases.size() >= 4)
                        break;
                }
            }
        }

        struct RawPart
        {
            float hz = 0.0f;
            float ampL = 0.0f;
            float ampR = 0.0f;
            float cosDiffLR = 1.0f;
            float sinDiffLR = 0.0f;
            float diffRad = 0.0f;
        };
        std::vector<RawPart> work ((size_t) count);

        for (int p = 0; p < count; ++p)
        {
            const auto& k = kept[(size_t) p];
            float aL = std::sqrt (std::max (0.0f, k.powL));
            float aR = std::sqrt (std::max (0.0f, k.powR));

            // Domado natural muy suave > 4.2 kHz para quitar brillo metalico sintetico manteniendo aire natural
            if (k.hz > 4200.0f)
            {
                const float t = (k.hz - 4200.0f) / 11500.0f;
                const float warmRoll = 1.0f / (1.0f + 0.65f * t * t);
                aL *= warmRoll;
                aR *= warmRoll;
            }

            float targetHz = k.hz;
            if (straighten > 0.002f)
            {
                float bestSnapHz = k.hz;
                float bestCost = 1.0e9f;
                for (float baseHz : chordBases)
                {
                    const int hIdx = std::clamp ((int) std::round (k.hz / baseHz), 1, 18);
                    const float candHz = (float) hIdx * baseHz;
                    const float errOct = std::abs (std::log2 (k.hz / std::max (20.0f, candHz)));
                    const float cost = errOct * (1.0f + 0.025f * (float) hIdx);
                    if (cost < bestCost)
                    {
                        bestCost = cost;
                        bestSnapHz = candHz;
                    }
                }

                const float errSemis = 12.0f * std::abs (std::log2 (k.hz / std::max (20.0f, bestSnapHz)));
                const float snapT = std::pow (std::clamp (straighten, 0.0f, 1.0f), 0.85f);
                targetHz = k.hz + (bestSnapHz - k.hz) * snapT;

                if (p > 0 && errSemis > 0.25f)
                {
                    const float excess = errSemis - 0.25f;
                    const float inharmAtten = std::exp (-excess * excess * 3.2f);
                    const float gainMask = (1.0f - straighten) + straighten * (0.005f + 0.995f * inharmAtten);
                    aL *= gainMask;
                    aR *= gainMask;
                }
            }

            work[(size_t) p] = { targetHz, aL, aR, k.cosDiffLR, k.sinDiffLR, k.diffRad };
        }

        if (straighten > 0.002f && count >= 3)
        {
            std::vector<float> avgL ((size_t) count), avgR ((size_t) count);
            for (int p = 0; p < count; ++p)
            {
                const int lo = std::max (0, p - 1);
                const int hi = std::min (count - 1, p + 1);
                float sL = 0.0f, sR = 0.0f;
                for (int j = lo; j <= hi; ++j)
                {
                    sL += work[(size_t) j].ampL;
                    sR += work[(size_t) j].ampR;
                }
                avgL[(size_t) p] = sL / (float) (hi - lo + 1);
                avgR[(size_t) p] = sR / (float) (hi - lo + 1);
            }
            const float envBlend = straighten * 0.55f;
            for (int p = 1; p < count; ++p)
            {
                work[(size_t) p].ampL = work[(size_t) p].ampL * (1.0f - envBlend) + avgL[(size_t) p] * envBlend;
                work[(size_t) p].ampR = work[(size_t) p].ampR * (1.0f - envBlend) + avgR[(size_t) p] * envBlend;
            }

            if (straighten > 0.65f)
            {
                for (int p = 0; p < count; ++p)
                {
                    if (work[(size_t) p].ampL + work[(size_t) p].ampR <= 1.0e-7f)
                        continue;
                    for (int q = p + 1; q < count; ++q)
                    {
                        if (work[(size_t) q].ampL + work[(size_t) q].ampR <= 1.0e-7f)
                            continue;
                        if (std::abs (work[(size_t) q].hz - work[(size_t) p].hz) < std::max (2.5f, work[(size_t) p].hz * 0.008f))
                        {
                            work[(size_t) p].ampL = std::hypot (work[(size_t) p].ampL, work[(size_t) q].ampL);
                            work[(size_t) p].ampR = std::hypot (work[(size_t) p].ampR, work[(size_t) q].ampR);
                            work[(size_t) q].ampL = 0.0f;
                            work[(size_t) q].ampR = 0.0f;
                        }
                    }
                }
            }
        }

        // 7. Normalizacion RMS y aplicacion de DETAIL
        double fullPow = 0.0;
        for (int p = 0; p < count; ++p)
            fullPow += 0.25 * ((double) work[(size_t) p].ampL * (double) work[(size_t) p].ampL
                             + (double) work[(size_t) p].ampR * (double) work[(size_t) p].ampR);

        const float targetRms = 0.34f * (0.76f + 0.24f * frag.energy);
        const float normGain = (fullPow > 1.0e-12) ? (targetRms / (float) std::sqrt (fullPow)) : 0.0f;

        const float dClamped = std::clamp (detail, 0.0f, 1.0f);
        const float activeSpan = dClamped * (float) std::max (1, count - 1);

        double detPow = 0.0;
        for (int p = 0; p < count; ++p)
        {
            const float wDet = (p == 0) ? 1.0f : std::clamp (activeSpan - (float) (p - 1), 0.0f, 1.0f);
            const float aL = work[(size_t) p].ampL * normGain * wDet;
            const float aR = work[(size_t) p].ampR * normGain * wDet;
            detPow += 0.25 * ((double) aL * (double) aL + (double) aR * (double) aR);
        }

        float detMakeup = 1.0f;
        if (detPow > 1.0e-12)
            detMakeup = std::clamp (targetRms / (float) std::sqrt (detPow), 1.0f, 3.8f);

        audio->numPartials = count;
        audio->p0Boost = detMakeup;

        for (int p = 0; p < count; ++p)
        {
            const float wDet = (p == 0) ? 1.0f : std::clamp (activeSpan - (float) (p - 1), 0.0f, 1.0f);
            Partial& dst = audio->partials[(size_t) p];
            dst.freqRatio = work[(size_t) p].hz / audio->refFreqHz;
            dst.ampL = work[(size_t) p].ampL * normGain * wDet * detMakeup;
            dst.ampR = work[(size_t) p].ampR * normGain * wDet * detMakeup;
            dst.cosDiffLR = work[(size_t) p].cosDiffLR;
            dst.sinDiffLR = work[(size_t) p].sinDiffLR;
            dst.diffRad = work[(size_t) p].diffRad;
            dst.cohPhase01 = (p == 0) ? 0.0f
                : std::fmod ((float) p * 0.61803398875f + (float) (p * p) * 0.03125f, 1.0f);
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
                n.organic     = 0.0f;
                n.pan         = 0.0f;
                n.colour      = cloud[(size_t) idx].colour;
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
                n.organic     = rng.nextFloat() * 0.35f;
                n.pan         = (rng.nextFloat() - 0.5f) * 0.6f;
                n.colour      = cloud[(size_t) idx].colour;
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
            n.colour      = cloud[(size_t) ci].colour;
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

    // Oscilador en tiempo real de ultra-baja CPU con acumulador de fase de 32 bits, resintesis estereo limpia y chorus/ruido afinado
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
                grpDrift32[(size_t) g] = 0u;
                grpDriftInc32[(size_t) g] = 0u;
            }
            nodeGains.fill (0.0f);
            hasInitGains = false;
            hasInitControl = false;
            driftActive = false;
            lastSnapGen = 0;
            ctrlCounter = 0;
            activePartialCount = 0;
            effNoise = 0.0f;
            effOrganic = 0.0f;
            rngState = 0x9e3779b9u ^ (uint32_t) (phStart * 65535.0f + 1.0f);
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  float& outL, float& outR) noexcept
        {
            processStereoSample (snap, pos01, baseDt, voiceSeed, 0.45f, outL, outR);
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  float decaySec, float& outL, float& outR) noexcept
        {
            outL = 0.0f;
            outR = 0.0f;

            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0)
                return;

            if (snap->generation != lastSnapGen)
            {
                lastSnapGen = snap->generation;
                hasInitControl = false;
            }

            if (! hasInitControl || --ctrlCounter <= 0)
            {
                rebuildControlBlock (snap, pos01, baseDt, voiceSeed, decaySec);
                ctrlCounter = kCtrlInterval;
            }

            const int pCount = activePartialCount;
            if (pCount <= 0)
                return;

            const float* const cLut = cosLut;
            const float* const sLut = sinLut;
            const float noiseAmt = effNoise;
            const bool hasNoise = (noiseAmt > 0.002f);
            const bool hasDrift = driftActive;

            if (hasDrift)
            {
                for (int g = 0; g < kChorusGroups; ++g)
                    grpDrift32[(size_t) g] += grpDriftInc32[(size_t) g];
            }

            float accL = 0.0f;
            float accR = 0.0f;

            if (! hasNoise)
            {
                // Ruta ultrarrapida sin ramificaciones complejas ni tremolo AM (2 lecturas LUT por parcial)
                if (! hasDrift)
                {
                    for (int p = 0; p < pCount; ++p)
                    {
                        const uint32_t phL = partPhases32[(size_t) p];
                        partPhases32[(size_t) p] = phL + partInc32[(size_t) p];
                        const uint32_t phR = phL + partDiffLR32[(size_t) p];

                        const uint32_t iL = phL >> 20;
                        const float fL = (float) (phL & 0xFFFFFu) * (1.0f / 1048576.0f);
                        const float vL = cLut[iL] + (cLut[iL + 1u] - cLut[iL]) * fL;

                        const uint32_t iR = phR >> 20;
                        const float fR = (float) (phR & 0xFFFFFu) * (1.0f / 1048576.0f);
                        const float vR = cLut[iR] + (cLut[iR + 1u] - cLut[iR]) * fR;

                        accL += vL * partGainL[(size_t) p];
                        accR += vR * partGainR[(size_t) p];
                    }
                }
                else
                {
                    for (int p = 0; p < pCount; ++p)
                    {
                        const uint32_t ph = partPhases32[(size_t) p];
                        partPhases32[(size_t) p] = ph + partInc32[(size_t) p];

                        const int32_t rawD = (int32_t) grpDrift32[(size_t) (p & 7)];
                        const uint32_t d = (p == 0) ? (uint32_t) (rawD >> 2) : (uint32_t) rawD;
                        const uint32_t phL = ph + d;
                        const uint32_t phR = ph + partDiffLR32[(size_t) p] - d;

                        const uint32_t iL = phL >> 20;
                        const float fL = (float) (phL & 0xFFFFFu) * (1.0f / 1048576.0f);
                        const float vL = cLut[iL] + (cLut[iL + 1u] - cLut[iL]) * fL;

                        const uint32_t iR = phR >> 20;
                        const float fR = (float) (phR & 0xFFFFFu) * (1.0f / 1048576.0f);
                        const float vR = cLut[iR] + (cLut[iR + 1u] - cLut[iR]) * fR;

                        accL += vL * partGainL[(size_t) p];
                        accR += vR * partGainR[(size_t) p];
                    }
                }
            }
            else
            {
                const float tonalMix = std::cos (noiseAmt * 1.5707963f);
                const float noiseMix = std::sin (noiseAmt * 1.5707963f);

                for (int p = 0; p < pCount; ++p)
                {
                    const uint32_t inc = partInc32[(size_t) p];
                    const float gL = partGainL[(size_t) p];
                    const float gR = partGainR[(size_t) p];
                    if (inc == 0u || (gL <= 1.0e-5f && gR <= 1.0e-5f))
                        continue;

                    const uint32_t ph = partPhases32[(size_t) p];
                    partPhases32[(size_t) p] = ph + inc;

                    const int32_t rawD = hasDrift ? (int32_t) grpDrift32[(size_t) (p & 7)] : 0;
                    const uint32_t d = (p == 0) ? (uint32_t) (rawD >> 2) : (uint32_t) rawD;
                    const uint32_t phL = ph + d;
                    const uint32_t phR = ph + partDiffLR32[(size_t) p] - d;

                    const uint32_t iL = phL >> 20;
                    const float fL = (float) (phL & 0xFFFFFu) * (1.0f / 1048576.0f);
                    const float cosPhL = cLut[iL] + (cLut[iL + 1u] - cLut[iL]) * fL;
                    const float sinPhL = sLut[iL] + (sLut[iL + 1u] - sLut[iL]) * fL;

                    const uint32_t iR = phR >> 20;
                    const float fR = (float) (phR & 0xFFFFFu) * (1.0f / 1048576.0f);
                    const float cosPhR = cLut[iR] + (cLut[iR + 1u] - cLut[iR]) * fR;
                    const float sinPhR = sLut[iR] + (sLut[iR + 1u] - sLut[iR]) * fR;

                    rngState ^= rngState << 13;
                    rngState ^= rngState >> 17;
                    rngState ^= rngState << 5;
                    const float w1 = (float) (int32_t) rngState * (1.0f / 2147483648.0f);

                    rngState ^= rngState << 13;
                    rngState ^= rngState >> 17;
                    rngState ^= rngState << 5;
                    const float w2 = (float) (int32_t) rngState * (1.0f / 2147483648.0f);

                    const float a = nqAlpha[(size_t) p];
                    float u = nqU[(size_t) p];
                    float v = nqV[(size_t) p];
                    u += (w1 - u) * a;
                    v += (w2 - v) * a;
                    nqU[(size_t) p] = u;
                    nqV[(size_t) p] = v;

                    const float nrm = nqNorm[(size_t) p];
                    const float uN = u * nrm;
                    const float vN = v * nrm;

                    const float nL = (uN * cosPhL - vN * sinPhL) * 0.70710678f;
                    const float nR_same = (uN * cosPhR - vN * sinPhR) * 0.70710678f;
                    const float nR_orth = (vN * cosPhR + uN * sinPhR) * 0.70710678f;
                    const float nR = 0.62f * nR_same + 0.7846f * nR_orth;

                    const float sigL = cosPhL * tonalMix + nL * noiseMix;
                    const float sigR = cosPhR * tonalMix + nR * noiseMix;

                    accL += sigL * gL;
                    accR += sigR * gR;
                }
            }

            outL = accL;
            outR = accR;
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  double& outL, double& outR) noexcept
        {
            float fL = 0.0f, fR = 0.0f;
            processStereoSample (snap, pos01, baseDt, voiceSeed, 0.45f, fL, fR);
            outL = (double) fL;
            outR = (double) fR;
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  float decaySec, double& outL, double& outR) noexcept
        {
            float fL = 0.0f, fR = 0.0f;
            processStereoSample (snap, pos01, baseDt, voiceSeed, decaySec, fL, fR);
            outL = (double) fL;
            outR = (double) fR;
        }

        float processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                             float decaySec = 0.45f) noexcept
        {
            float fL = 0.0f, fR = 0.0f;
            processStereoSample (snap, pos01, baseDt, voiceSeed, decaySec, fL, fR);
            return 0.5f * (fL + fR);
        }

        void processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                            float decaySec, float& outL, float& outR) noexcept
        {
            processStereoSample (snap, pos01, baseDt, voiceSeed, decaySec, outL, outR);
        }

        void processChunk (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                           float decaySec, float* outL, float* outR, int numSamples) noexcept
        {
            for (int i = 0; i < numSamples; ++i)
            {
                float l = 0.0f, r = 0.0f;
                processStereoSample (snap, pos01, baseDt, voiceSeed, decaySec, l, r);
                if (outL != nullptr) outL[i] += l;
                if (outR != nullptr) outR[i] += r;
            }
        }

    private:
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
                const double clampedDec = std::max (0.008, (double) decaySec);
                const double tauIn  = std::clamp (clampedDec * 0.25, 0.008, 0.22);
                const double tauOut = clampedDec * 0.42;
                cachedCIn  = (float) (1.0 - std::exp (-dtCtrl / (tauIn  * sampleRate)));
                cachedCOut = (float) (1.0 - std::exp (-dtCtrl / (tauOut * sampleRate)));
                cachedGainAlpha = (float) (1.0 - std::exp (-dtCtrl / (0.008 * sampleRate)));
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

            int domIdx = idxA;
            float domGain = -1.0f;
            for (int i = 0; i < count; ++i)
            {
                const float g = nodeGains[(size_t) i] * gainNorm;
                if (g > domGain && nodes[(size_t) i].audio != nullptr)
                {
                    domGain = g;
                    domIdx = i;
                }
            }

            const auto& nA = nodes[(size_t) idxA];
            const auto& nB = nodes[(size_t) idxB];
            effNoise   = std::clamp (nA.noiseAmt + (nB.noiseAmt - nA.noiseAmt) * t, 0.0f, 1.0f);
            effOrganic = std::clamp (nA.organicAmt + (nB.organicAmt - nA.organicAmt) * t, 0.0f, 1.0f);

            const double dtSec = (double) kCtrlInterval / sampleRate;
            if (effOrganic > 0.004f)
            {
                static constexpr double kGrpRates[kChorusGroups] = { 0.17, 0.23, 0.31, 0.43, 0.53, 0.67, 0.79, 0.91 };
                static constexpr float  kBaseDisp[kChorusGroups] = { 0.38f, -0.44f, 0.32f, -0.40f, 0.46f, -0.34f, 0.42f, -0.36f };
                const float modAmp = (0.14f + 0.26f * effOrganic) * effOrganic;
                const float dispAmp = 0.38f * effOrganic;

                for (int g = 0; g < kChorusGroups; ++g)
                {
                    const double rate = kGrpRates[g] * (0.85 + 0.35 * voiceSeed) * (0.65 + 0.55 * (double) effOrganic);
                    chorusPhase[(size_t) g] += rate * dtSec;
                    if (chorusPhase[(size_t) g] >= 1.0)
                        chorusPhase[(size_t) g] -= std::floor (chorusPhase[(size_t) g]);
                    const uint32_t ph32 = phase01To32 (chorusPhase[(size_t) g]);
                    const uint32_t idx = ph32 >> 20;
                    const float fr = (float) (ph32 & 0xFFFFFu) * (1.0f / 1048576.0f);
                    const float sLfo = sinLut[idx] + (sinLut[idx + 1u] - sinLut[idx]) * fr;

                    const double targetCyc = (double) (kBaseDisp[g] * dispAmp + modAmp * sLfo);
                    const uint32_t target32 = (uint32_t) (int32_t) std::llround (targetCyc * kPhaseScale32);
                    if (! hasInitControl)
                    {
                        grpDrift32[(size_t) g] = target32;
                        grpDriftInc32[(size_t) g] = 0u;
                    }
                    else
                    {
                        const int32_t err = (int32_t) (target32 - grpDrift32[(size_t) g]);
                        grpDriftInc32[(size_t) g] = (uint32_t) (err / kCtrlInterval);
                    }
                }
                driftActive = true;
            }
            else if (driftActive)
            {
                bool anyLeft = false;
                for (int g = 0; g < kChorusGroups; ++g)
                {
                    const int32_t err = (int32_t) (0u - grpDrift32[(size_t) g]);
                    if (std::abs (err) < kCtrlInterval * 4)
                    {
                        grpDrift32[(size_t) g] = 0u;
                        grpDriftInc32[(size_t) g] = 0u;
                    }
                    else
                    {
                        grpDriftInc32[(size_t) g] = (uint32_t) (err / kCtrlInterval);
                        anyLeft = true;
                    }
                }
                driftActive = anyLeft;
            }

            std::array<float, kMaxPartials> targetGL {};
            std::array<float, kMaxPartials> targetGR {};
            std::array<double, kMaxPartials> targetInc {};
            std::array<float, kMaxPartials> targetDiffR {};

            int loopN = activePartialCount;
            float domWeightSum = 0.0f;
            const auto& domNode = nodes[(size_t) domIdx];
            if (domNode.audio != nullptr)
            {
                const auto& ba = *domNode.audio;
                const int pN = std::min (kMaxPartials, ba.numPartials);
                loopN = std::max (loopN, pN);

                for (int p = 0; p < pN; ++p)
                {
                    targetInc[(size_t) p]   = baseDt * (double) domNode.pitchRatio * (double) ba.partials[(size_t) p].freqRatio;
                    targetDiffR[(size_t) p] = ba.partials[(size_t) p].diffRad;
                }

                for (int i = 0; i < count; ++i)
                {
                    const float ng = nodeGains[(size_t) i] * gainNorm;
                    if (ng <= 0.0005f || nodes[(size_t) i].audio == nullptr)
                        continue;

                    const auto& bn = nodes[(size_t) i];
                    const auto& bba = *bn.audio;
                    const int bpN = std::min (kMaxPartials, bba.numPartials);
                    if (bpN <= 0)
                        continue;
                    loopN = std::max (loopN, bpN);

                    const float panClamped = std::clamp (bn.pan, -1.0f, 1.0f);
                    const float panAng = (panClamped + 1.0f) * 0.78539816f;
                    const float panL = std::cos (panAng) * 1.41421356f;
                    const float panR = std::sin (panAng) * 1.41421356f;

                    const float nodeScale = ng * bn.level;
                    domWeightSum += ng;

                    for (int p = 0; p < bpN; ++p)
                    {
                        const auto& pr = bba.partials[(size_t) p];
                        const double inc = baseDt * (double) bn.pitchRatio * (double) pr.freqRatio;
                        if (inc <= 0.0 || inc >= 0.47)
                            continue;

                        float aa = 1.0f;
                        if (inc > 0.39)
                            aa = std::clamp ((float) ((0.47 - inc) / 0.08), 0.0f, 1.0f);

                        if (i != domIdx && domWeightSum > 1.0e-5f)
                        {
                            const float relW = ng / std::max (1.0e-5f, domWeightSum);
                            if (p < pN)
                            {
                                targetInc[(size_t) p] += (inc - targetInc[(size_t) p]) * (double) relW;
                                float dRad = pr.diffRad - targetDiffR[(size_t) p];
                                if (dRad > 3.14159265f) dRad -= kTwoPi;
                                else if (dRad < -3.14159265f) dRad += kTwoPi;
                                targetDiffR[(size_t) p] += dRad * relW;
                            }
                            else
                            {
                                targetInc[(size_t) p] = inc;
                                targetDiffR[(size_t) p] = pr.diffRad;
                            }
                        }

                        targetGL[(size_t) p] += pr.ampL * nodeScale * panL * aa;
                        targetGR[(size_t) p] += pr.ampR * nodeScale * panR * aa;
                    }
                }
            }

            const float gainAlpha = cachedGainAlpha;
            const bool needNoise = (effNoise > 0.002f);
            int highestActive = 0;

            for (int p = 0; p < loopN; ++p)
            {
                if (! hasInitControl)
                {
                    partGainL[(size_t) p] = targetGL[(size_t) p];
                    partGainR[(size_t) p] = targetGR[(size_t) p];
                    partIncs[(size_t) p]  = targetInc[(size_t) p];
                    partDiffRad[(size_t) p] = targetDiffR[(size_t) p];
                }
                else
                {
                    if (targetGL[(size_t) p] <= 1.0e-6f && partGainL[(size_t) p] < 1.0e-4f)
                        partGainL[(size_t) p] = 0.0f;
                    else
                        partGainL[(size_t) p] += (targetGL[(size_t) p] - partGainL[(size_t) p]) * gainAlpha;

                    if (targetGR[(size_t) p] <= 1.0e-6f && partGainR[(size_t) p] < 1.0e-4f)
                        partGainR[(size_t) p] = 0.0f;
                    else
                        partGainR[(size_t) p] += (targetGR[(size_t) p] - partGainR[(size_t) p]) * gainAlpha;

                    if (targetInc[(size_t) p] > 0.0)
                    {
                        if (partIncs[(size_t) p] <= 0.0)
                            partIncs[(size_t) p] = targetInc[(size_t) p];
                        else
                            partIncs[(size_t) p] += (targetInc[(size_t) p] - partIncs[(size_t) p]) * (double) gainAlpha;
                    }

                    float dRad = targetDiffR[(size_t) p] - partDiffRad[(size_t) p];
                    if (dRad > 3.14159265f) dRad -= kTwoPi;
                    else if (dRad < -3.14159265f) dRad += kTwoPi;
                    partDiffRad[(size_t) p] += dRad * gainAlpha;
                }

                const double clampedInc = std::clamp (partIncs[(size_t) p], 0.0, 0.49);
                partInc32[(size_t) p] = (clampedInc > 0.0) ? (uint32_t) (clampedInc * kPhaseScale32) : 0u;
                static constexpr double kRadToPhase32 = kPhaseScale32 / kTwoPiD;
                partDiffLR32[(size_t) p] = (uint32_t) (int32_t) ((double) partDiffRad[(size_t) p] * kRadToPhase32);

                if (needNoise && clampedInc > 0.0)
                {
                    const double hz = clampedInc * sampleRate;
                    const double bwHz = std::clamp (0.068 * hz * (0.45 + 0.85 * (double) effNoise), 22.0, 260.0);
                    const double a = std::clamp (1.0 - std::exp (-kTwoPiD * bwHz / sampleRate), 0.002, 0.35);
                    nqAlpha[(size_t) p] = (float) a;
                    nqNorm[(size_t) p]  = (float) std::sqrt (3.0 * (2.0 - a) / a);
                }

                if (partInc32[(size_t) p] > 0u && (partGainL[(size_t) p] > 1.0e-5f || partGainR[(size_t) p] > 1.0e-5f))
                    highestActive = p + 1;
                else if (partInc32[(size_t) p] == 0u)
                {
                    partGainL[(size_t) p] = 0.0f;
                    partGainR[(size_t) p] = 0.0f;
                }
            }

            activePartialCount = highestActive;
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
        std::array<float, kMaxTimelineNodes>  nodeGains {};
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

    // Reproductor de escucha previa estereo al pulsar sobre los circulos de la nube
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
            temp.organic     = 0.0f;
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
                osc.processStereoSample (snapPtr, 0.5f, c4Dt, 0.35, 0.25f, sL, sR);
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
