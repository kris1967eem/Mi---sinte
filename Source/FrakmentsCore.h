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
    inline constexpr int kAnalysisFftSize  = 1 << kAnalysisFftOrder; // 4096 para color/brillo/ruido de nube
    inline constexpr int kPartFftOrder     = 13;
    inline constexpr int kPartFftSize      = 1 << kPartFftOrder;     // 8192 (~186 ms) para parciales de alta precision
    inline constexpr int kFragRawLen       = 16384;                  // ~371 ms de audio capturado por grano
    inline constexpr int kMaxPartials      = 64;                     // Hasta 64 parciales estereo por grano
    inline constexpr int kNumPartialFrames = 8;                      // 8 tramas temporales por fragmento
    inline constexpr int kSineLutOrder     = 12;
    inline constexpr int kSineLutSize      = 1 << kSineLutOrder;     // 4096 muestras para LUT senoidal rapida
    inline constexpr int kSineLutMask      = kSineLutSize - 1;
    inline constexpr int kChorusBufSize    = 1024;                   // Buffer para chorus dimensional estereo (ORGANIC)
    inline constexpr int kChorusMask       = kChorusBufSize - 1;
    inline constexpr int kMaxCloudFrags    = 36;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kNumNoiseBands    = 16;
    inline constexpr float kC4Hz           = 261.625565f;

    inline const float* getSineLut() noexcept
    {
        struct SineLut
        {
            std::array<float, kSineLutSize + 1> table {};
            SineLut()
            {
                for (int i = 0; i <= kSineLutSize; ++i)
                    table[static_cast<size_t> (i)] = static_cast<float> (
                        std::sin (6.2831853071795864769 * static_cast<double> (i) / static_cast<double> (kSineLutSize)));
            }
        };
        static const SineLut lut;
        return lut.table.data();
    }

    inline float lookupSine32 (const float* lut, uint32_t ph32) noexcept
    {
        const uint32_t idx = ph32 >> (32 - kSineLutOrder);
        const uint32_t fracBits = ph32 & ((1u << (32 - kSineLutOrder)) - 1u);
        constexpr float kInvFrac = 1.0f / static_cast<float> (1u << (32 - kSineLutOrder));
        const float frac = static_cast<float> (fracBits) * kInvFrac;
        const float y0 = lut[idx];
        const float y1 = lut[idx + 1u];
        return y0 + (y1 - y0) * frac;
    }

    inline void computeConstantPowerStereoPan (float pan, float& gLL, float& gLR, float& gRL, float& gRR) noexcept
    {
        const float p = std::clamp (pan, -1.0f, 1.0f);
        const float angle = (p + 1.0f) * 0.7853981634f; // (p + 1) * pi / 4
        constexpr float kSqrt2 = 1.4142135624f;
        constexpr float kInvSqrt2 = 0.7071067812f;
        const float cL = std::cos (angle) * kSqrt2;
        const float cR = std::sin (angle) * kSqrt2;

        if (p <= 0.0f)
        {
            gRR = cR;
            gRL = 0.0f;
            gLR = kInvSqrt2 * (1.0f - cR);
            gLL = cL - gLR;
        }
        else
        {
            gLL = cL;
            gLR = 0.0f;
            gRL = kInvSqrt2 * (1.0f - cL);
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
        bool isStereo = false;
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
        float straighten = 0.0f;   // 0..1 (0 = evolucion original, 1 = wavetable estable conservando acordes)
        float detail = 1.0f;       // 0..1 (1 = todos los parciales, 0 = senoidal pura)
        float noise = 0.0f;        // 0..1 (convierte cada parcial en ruido afinado)
        float organic = 0.0f;      // 0..1 (amplitud estereo y chorus dimensional)
        float pan = 0.0f;          // -1..+1 (-1 = L100, 0 = C, +1 = R100)
        juce::Colour colour { 0xff2ee6a6 };
    };

    struct PartialData
    {
        float baseRatio = 1.0f;    // Frecuencia relativa a refFreqHz
        float phase0 = 0.0f;       // Fase inicial normalizada 0..1
        std::array<float, kNumPartialFrames> ampL {};
        std::array<float, kNumPartialFrames> ampR {};
        std::array<float, kNumPartialFrames> freqScale {};
        float meanAmpL = 0.0f;
        float meanAmpR = 0.0f;
        float flatAmpL = 0.0f;
        float flatAmpR = 0.0f;
        float power = 0.0f;
    };

    struct BakedAudio
    {
        int cloudIndex = -1;
        uint64_t sampleRevision = 0;
        float refFreqHz = kC4Hz;
        float bakedSampleRate = 44100.0f;
        float noiseBright = 0.5f;
        float noiseWarmth = 0.5f;
        int numPartials = 0;
        int numFrames = 1;
        float normGain = 1.0f;
        std::array<PartialData, kMaxPartials> partials {};
    };

    struct BakedNode
    {
        float timelinePos = 0.0f;
        float level = 1.0f;
        float pitchSemis = 0.0f;
        float pitchRatio = 1.0f;
        float straighten = 0.0f;
        float detail = 1.0f;
        float noiseAmt = 0.0f;
        float organicAmt = 0.0f;
        float pan = 0.0f;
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
        const int minLag = std::max (4, static_cast<int> (std::floor (sr / 750.0)));
        const int maxLag = std::min (winN / 2 - 2, static_cast<int> (std::ceil (sr / 55.0)));
        if (maxLag <= minLag + 2)
            return;

        std::vector<double> diff (static_cast<size_t> (maxLag + 1), 0.0);
        std::vector<double> cmndf (static_cast<size_t> (maxLag + 1), 1.0);
        const int nCmp = winN - maxLag;

        double runningSum = 0.0;
        for (int tau = 1; tau <= maxLag; ++tau)
        {
            double dSum = 0.0;
            for (int n = 0; n < nCmp; n += 2)
            {
                const double dv = static_cast<double> (samples[n]) - static_cast<double> (samples[n + tau]);
                dSum += dv * dv;
            }
            diff[static_cast<size_t> (tau)] = dSum;
            runningSum += dSum;
            cmndf[static_cast<size_t> (tau)] = (runningSum > 1.0e-12) ? (dSum * static_cast<double> (tau) / runningSum) : 1.0;
        }

        int bestTau = -1;
        double minVal = 1.0;
        for (int tau = minLag + 1; tau < maxLag; ++tau)
        {
            const double cur = cmndf[static_cast<size_t> (tau)];
            if (cur < 0.16 && cur <= cmndf[static_cast<size_t> (tau - 1)] && cur <= cmndf[static_cast<size_t> (tau + 1)])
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
                if (cmndf[static_cast<size_t> (tau)] < minVal)
                {
                    minVal = cmndf[static_cast<size_t> (tau)];
                    bestTau = tau;
                }
            }
        }

        if (bestTau <= minLag || minVal >= 0.35)
            return;

        const double s0 = cmndf[static_cast<size_t> (bestTau - 1)];
        const double s1 = cmndf[static_cast<size_t> (bestTau)];
        const double s2 = cmndf[static_cast<size_t> (bestTau + 1)];
        const double denom = 2.0 * (2.0 * s1 - s2 - s0);
        double tauExact = static_cast<double> (bestTau);
        if (std::abs (denom) > 1.0e-9)
            tauExact += std::clamp ((s2 - s0) / denom, -0.5, 0.5);

        const float hz = static_cast<float> (sr / std::max (1.0, tauExact));
        if (hz >= 50.0f && hz <= 780.0f)
        {
            outHz = hz;
            outClarity = std::clamp (static_cast<float> (1.0 - minVal), 0.0f, 1.0f);
        }
    }

    inline void separateCloudOrbs (std::vector<Fragment>& cloud)
    {
        const int n = static_cast<int> (cloud.size());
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
                    float dx = (cloud[static_cast<size_t> (j)].cloudX - cloud[static_cast<size_t> (i)].cloudX) * kAspectX;
                    float dy = (cloud[static_cast<size_t> (j)].cloudY - cloud[static_cast<size_t> (i)].cloudY);
                    float d = std::hypot (dx, dy);

                    if (d < 1.0e-5f)
                    {
                        const float ang = static_cast<float> ((i * 7 + j * 13) % 16) * 0.392699f;
                        dx = std::cos (ang) * 0.02f;
                        dy = std::sin (ang) * 0.02f;
                        d = 0.02f;
                    }

                    if (d < kMinDist)
                    {
                        const float push = (kMinDist - d) * 0.42f / d;
                        const float px = (dx * push) / kAspectX;
                        const float py = dy * push;
                        cloud[static_cast<size_t> (i)].cloudX -= px;
                        cloud[static_cast<size_t> (i)].cloudY -= py;
                        cloud[static_cast<size_t> (j)].cloudX += px;
                        cloud[static_cast<size_t> (j)].cloudY += py;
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

        struct PresetSpec { float bright; float noise; float oddMix; float inharm; float hue; };
        static constexpr PresetSpec kSpecs[16] =
        {
            { 0.12f, 0.04f, 0.20f, 0.00f, 0.02f },
            { 0.22f, 0.08f, 0.55f, 0.02f, 0.08f },
            { 0.30f, 0.14f, 0.70f, 0.06f, 0.14f },
            { 0.38f, 0.06f, 0.35f, 0.01f, 0.20f },
            { 0.45f, 0.18f, 0.60f, 0.08f, 0.28f },
            { 0.52f, 0.10f, 0.85f, 0.03f, 0.36f },
            { 0.58f, 0.22f, 0.50f, 0.12f, 0.43f },
            { 0.65f, 0.10f, 0.40f, 0.05f, 0.49f },
            { 0.72f, 0.16f, 0.75f, 0.14f, 0.55f },
            { 0.78f, 0.25f, 0.65f, 0.10f, 0.61f },
            { 0.84f, 0.10f, 0.45f, 0.18f, 0.67f },
            { 0.88f, 0.18f, 0.80f, 0.12f, 0.73f },
            { 0.92f, 0.08f, 0.30f, 0.20f, 0.79f },
            { 0.95f, 0.30f, 0.90f, 0.16f, 0.85f },
            { 0.60f, 0.35f, 0.50f, 0.07f, 0.91f },
            { 0.42f, 0.12f, 0.95f, 0.22f, 0.97f }
        };

        for (int i = 0; i < 16; ++i)
        {
            const auto& sp = kSpecs[i];
            Fragment f;
            f.id = i;
            f.brightness = sp.bright;
            f.noisiness = sp.noise;
            f.energy = 0.76f;
            f.sourcePos01 = static_cast<float> (i) / 15.0f;
            f.cloudX = 0.07f + 0.86f * f.sourcePos01;
            f.cloudY = 0.15f + 0.70f * (1.0f - sp.bright);
            f.colour = juce::Colour::fromHSV (sp.hue, 0.80f, 0.92f, 1.0f);
            f.refFreqHz = kC4Hz;
            f.sampleRate = 44100.0f;
            f.isStereo = true;

            f.rawAudioL.assign (static_cast<size_t> (kFragRawLen), 0.0f);
            f.rawAudioR.assign (static_cast<size_t> (kFragRawLen), 0.0f);
            const float roll = 0.85f + (1.0f - sp.bright) * 1.85f;
            const double wBase = 6.28318530718 * static_cast<double> (kC4Hz) / 44100.0;

            for (int h = 1; h <= 24; ++h)
            {
                const bool isOdd = (h % 2) == 1;
                const float oddW = isOdd ? 1.0f : (1.0f - 0.60f * sp.oddMix);
                const float det = std::sin (static_cast<float> (h) * 2.13f + static_cast<float> (i) * 1.7f) * sp.inharm * 0.18f;
                const float ratio = std::max (1.0f, static_cast<float> (h) + det);
                const float mag = std::pow (static_cast<float> (h), -roll) * oddW
                                * (0.68f + 0.32f * std::cos (static_cast<float> (h) * (0.45f + sp.bright * 1.1f) + static_cast<float> (i)));
                const float ph0 = 3.14159265f * static_cast<float> (h) * static_cast<float> (h + 1) / 24.0f + static_cast<float> (i) * 0.41f;
                const double w1 = wBase * static_cast<double> (ratio);
                const double w2 = wBase * static_cast<double> (ratio) * (1.0 + 0.0020 * static_cast<double> ((h & 1) ? 1.0 : -1.0));
                const float panR = 0.5f + 0.22f * std::sin (static_cast<float> (h) * 1.37f + static_cast<float> (i));
                const float panL = 1.0f - panR;

                for (int s = 0; s < kFragRawLen; ++s)
                {
                    const double ds = static_cast<double> (s);
                    const float s1 = std::sin (static_cast<float> (w1 * ds) + ph0);
                    const float s2 = std::sin (static_cast<float> (w2 * ds) + ph0 + 0.7f);
                    f.rawAudioL[static_cast<size_t> (s)] += mag * (s1 * panL + s2 * 0.45f);
                    f.rawAudioR[static_cast<size_t> (s)] += mag * (s1 * panR + s2 * 0.45f);
                }
            }

            double eSum = 0.0;
            for (int s = 0; s < kFragRawLen; ++s)
            {
                const double sl = static_cast<double> (f.rawAudioL[static_cast<size_t> (s)]);
                const double sr = static_cast<double> (f.rawAudioR[static_cast<size_t> (s)]);
                eSum += 0.5 * (sl * sl + sr * sr);
            }
            const float invRms = 0.25f / static_cast<float> (std::sqrt (std::max (1.0e-8, eSum / static_cast<double> (kFragRawLen))));
            for (int s = 0; s < kFragRawLen; ++s)
            {
                f.rawAudioL[static_cast<size_t> (s)] *= invRms;
                f.rawAudioR[static_cast<size_t> (s)] *= invRms;
            }

            for (int b = 0; b < kNumNoiseBands; ++b)
            {
                const float bn = static_cast<float> (b) / static_cast<float> (kNumNoiseBands - 1);
                const float d = bn - sp.bright;
                f.noiseEnv[static_cast<size_t> (b)] = std::exp (-d * d * 4.5f) * (0.35f + 0.65f * sp.noise);
            }
            cloud.push_back (std::move (f));
        }

        separateCloudOrbs (cloud);
        return cloud;
    }

    inline std::vector<Fragment> analyzeSampleToCloud (const SamplerData& data)
    {
        if (data.numSamples < 256 || data.ch0.empty())
            return {};

        const int totalSamples = data.numSamples;
        const double sr = data.sampleRate > 0.0 ? data.sampleRate : 44100.0;
        const bool hasRight = (data.numChannels > 1 && static_cast<int> (data.ch1.size()) >= totalSamples);

        auto readMonoSum = [&] (int idx) noexcept -> float
        {
            const int ci = std::clamp (idx, 0, totalSamples - 1);
            const float s0 = data.ch0[static_cast<size_t> (ci)];
            if (hasRight)
                return 0.5f * (s0 + data.ch1[static_cast<size_t> (ci)]);
            return s0;
        };

        auto readStereoPair = [&] (int idx, float& outL, float& outR) noexcept
        {
            const int ci = std::clamp (idx, 0, totalSamples - 1);
            outL = data.ch0[static_cast<size_t> (ci)];
            outR = hasRight ? data.ch1[static_cast<size_t> (ci)] : outL;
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
                : static_cast<int> (std::round (static_cast<double> (c) / static_cast<double> (kScanSteps - 1) * static_cast<double> (totalSamples - 1)));
            const int st = std::clamp (center - rmsSpan / 2, 0, std::max (0, totalSamples - rmsSpan));
            double e = 0.0;
            int cnt = 0;
            for (int i = 0; i < rmsSpan; i += 4)
            {
                float sL = 0.0f, sR = 0.0f;
                readStereoPair (st + i, sL, sR);
                e += 0.5 * (static_cast<double> (sL) * static_cast<double> (sL) + static_cast<double> (sR) * static_cast<double> (sR));
                ++cnt;
            }
            const float rms = static_cast<float> (std::sqrt (e / static_cast<double> (std::max (1, cnt))));
            maxRms = std::max (maxRms, rms);
            wins.push_back ({ center, rms });
        }

        if (maxRms < 1.0e-6f)
            return {};

        const float thresh = maxRms * 0.012f;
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
        const int targetCount = std::min (kMaxCloudFrags, static_cast<int> (candidateCenters.size()));
        selectedCenters.reserve (static_cast<size_t> (targetCount));
        for (int i = 0; i < targetCount; ++i)
        {
            const int idx = (targetCount == 1) ? 0
                : static_cast<int> (std::round (static_cast<double> (i) / static_cast<double> (targetCount - 1) * static_cast<double> (candidateCenters.size() - 1)));
            selectedCenters.push_back (candidateCenters[static_cast<size_t> (idx)]);
        }

        juce::dsp::FFT fft (kAnalysisFftOrder);
        std::vector<float> fftBuf (static_cast<size_t> (kAnalysisFftSize * 2), 0.0f);
        const int numBins = kAnalysisFftSize / 2;
        const float binHz = static_cast<float> (sr / static_cast<double> (kAnalysisFftSize));

        struct PitchSample { float hz; float weight; };
        std::vector<PitchSample> pitchCandidates;
        pitchCandidates.reserve (selectedCenters.size());

        std::vector<Fragment> cloud;
        cloud.reserve (selectedCenters.size());

        for (int fi = 0; fi < static_cast<int> (selectedCenters.size()); ++fi)
        {
            const int center = selectedCenters[static_cast<size_t> (fi)];
            const int rawLen = std::min (kFragRawLen, totalSamples);
            const int sliceStart = std::clamp (center - rawLen / 2, 0, std::max (0, totalSamples - rawLen));

            bool useLeftOnlyForAna = false;
            if (hasRight)
            {
                double dotLR = 0.0, eL = 0.0, eR = 0.0;
                for (int i = 0; i < rawLen; i += 4)
                {
                    const int ci = sliceStart + i;
                    const double l = static_cast<double> (data.ch0[static_cast<size_t> (ci)]);
                    const double r = static_cast<double> (data.ch1[static_cast<size_t> (ci)]);
                    dotLR += l * r;
                    eL += l * l;
                    eR += r * r;
                }
                const double denom = std::sqrt (std::max (1.0e-12, eL * eR));
                if (dotLR < -0.35 * denom)
                    useLeftOnlyForAna = true;
            }

            Fragment frag;
            frag.id = fi;
            frag.sampleRate = static_cast<float> (sr);
            frag.sourcePos01 = static_cast<float> (center) / static_cast<float> (std::max (1, totalSamples - 1));
            frag.isStereo = hasRight;
            frag.rawAudioL.resize (static_cast<size_t> (rawLen));
            frag.rawAudioR.resize (static_cast<size_t> (rawLen));

            std::vector<float> anaMono (static_cast<size_t> (rawLen));
            double rmsAcc = 0.0;
            for (int i = 0; i < rawLen; ++i)
            {
                float sL = 0.0f, sR = 0.0f;
                readStereoPair (sliceStart + i, sL, sR);
                frag.rawAudioL[static_cast<size_t> (i)] = sL;
                frag.rawAudioR[static_cast<size_t> (i)] = sR;
                const float sAna = useLeftOnlyForAna ? sL : readMonoSum (sliceStart + i);
                anaMono[static_cast<size_t> (i)] = sAna;
                rmsAcc += 0.5 * (static_cast<double> (sL) * static_cast<double> (sL)
                               + static_cast<double> (sR) * static_cast<double> (sR));
            }
            const float fragRms = static_cast<float> (std::sqrt (rmsAcc / static_cast<double> (std::max (1, rawLen))));
            frag.energy = std::clamp (fragRms / std::max (1.0e-5f, maxRms), 0.12f, 1.0f);

            std::vector<float> avgMag (static_cast<size_t> (numBins), 0.0f);
            const int anaSubLen = std::min (kAnalysisFftSize, rawLen);
            const int anaFrames = (rawLen >= kAnalysisFftSize * 2) ? 3 : 1;

            for (int sub = 0; sub < anaFrames; ++sub)
            {
                const int subSt = (anaFrames > 1)
                    ? static_cast<int> (std::round (static_cast<double> (sub) / static_cast<double> (anaFrames - 1) * static_cast<double> (rawLen - anaSubLen)))
                    : std::max (0, (rawLen - anaSubLen) / 2);

                std::fill (fftBuf.begin(), fftBuf.end(), 0.0f);
                const int padOff = (kAnalysisFftSize - anaSubLen) / 2;
                for (int i = 0; i < anaSubLen; ++i)
                {
                    const float wAna = 0.5f * (1.0f - std::cos (6.28318530718f * static_cast<float> (i) / static_cast<float> (std::max (1, anaSubLen - 1))));
                    fftBuf[static_cast<size_t> (padOff + i)] = anaMono[static_cast<size_t> (subSt + i)] * wAna;
                }
                fft.performRealOnlyForwardTransform (fftBuf.data());

                for (int b = 1; b < numBins; ++b)
                {
                    const float re = fftBuf[static_cast<size_t> (2 * b)];
                    const float im = fftBuf[static_cast<size_t> (2 * b + 1)];
                    avgMag[static_cast<size_t> (b)] += std::hypot (re, im) / static_cast<float> (anaFrames);
                }
            }

            double sumMag = 0.0;
            double weightedLogFreq = 0.0;
            double logMagSum = 0.0;
            double linMagSum = 0.0;
            const double logSpan = std::log2 (16000.0 / 40.0);
            for (int b = 2; b < numBins; ++b)
            {
                const float hz = static_cast<float> (b) * binHz;
                if (hz >= 40.0f && hz <= 16000.0f)
                {
                    const float m = avgMag[static_cast<size_t> (b)];
                    const double logF = std::log2 (static_cast<double> (hz) / 40.0) / logSpan;
                    sumMag += static_cast<double> (m);
                    weightedLogFreq += logF * static_cast<double> (m);
                    linMagSum += static_cast<double> (m) + 1.0e-7;
                    logMagSum += std::log (static_cast<double> (m) + 1.0e-7);
                }
            }

            frag.brightness = (sumMag > 1.0e-8)
                ? std::clamp (static_cast<float> (weightedLogFreq / sumMag), 0.0f, 1.0f)
                : 0.5f;

            const int flatCount = std::max (1, numBins - 4);
            const float geoMean = static_cast<float> (std::exp (logMagSum / static_cast<double> (flatCount)));
            const float ariMean = static_cast<float> (linMagSum / static_cast<double> (flatCount));
            const float flatness = (ariMean > 1.0e-8f) ? std::clamp (geoMean / ariMean, 0.0f, 1.0f) : 0.2f;
            frag.noisiness = std::clamp (flatness * 1.75f, 0.04f, 0.92f);

            float maxBand = 1.0e-6f;
            for (int band = 0; band < kNumNoiseBands; ++band)
            {
                const float t0 = static_cast<float> (band) / static_cast<float> (kNumNoiseBands);
                const float t1 = static_cast<float> (band + 1) / static_cast<float> (kNumNoiseBands);
                const int b0 = std::clamp (static_cast<int> (std::floor (2.0f * std::pow (static_cast<float> (numBins / 2), t0))), 2, numBins - 1);
                const int b1 = std::clamp (static_cast<int> (std::ceil  (2.0f * std::pow (static_cast<float> (numBins / 2), t1))), b0 + 1, numBins);
                double sumB = 0.0;
                for (int b = b0; b < b1; ++b)
                    sumB += static_cast<double> (avgMag[static_cast<size_t> (b)]);
                frag.noiseEnv[static_cast<size_t> (band)] = static_cast<float> (sumB / static_cast<double> (std::max (1, b1 - b0)));
                maxBand = std::max (maxBand, frag.noiseEnv[static_cast<size_t> (band)]);
            }
            for (int band = 0; band < kNumNoiseBands; ++band)
                frag.noiseEnv[static_cast<size_t> (band)] /= maxBand;

            float estHz = kC4Hz, estClarity = 0.0f;
            const int pitchWin = std::min (4096, rawLen);
            const int pitchOff = std::max (0, (rawLen - pitchWin) / 2);
            estimatePitchCmndf (anaMono.data() + pitchOff, pitchWin, sr, estHz, estClarity);
            if (estClarity >= 0.78f && frag.energy >= 0.16f)
                pitchCandidates.push_back ({ estHz, estClarity * frag.energy });

            cloud.push_back (std::move (frag));
        }

        float globalRootHz = kC4Hz;
        if (static_cast<int> (pitchCandidates.size()) >= std::max (2, static_cast<int> (cloud.size()) / 4))
        {
            std::sort (pitchCandidates.begin(), pitchCandidates.end(),
                       [] (const PitchSample& a, const PitchSample& b) { return a.hz < b.hz; });

            double totalW = 0.0;
            for (const auto& p : pitchCandidates)
                totalW += static_cast<double> (p.weight);

            double accW = 0.0;
            float medHz = kC4Hz;
            for (const auto& p : pitchCandidates)
            {
                accW += static_cast<double> (p.weight);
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
                    clusterW += static_cast<double> (p.weight);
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

        for (int i = 0; i < static_cast<int> (cloud.size()); ++i)
        {
            auto& f = cloud[static_cast<size_t> (i)];
            f.refFreqHz = globalRootHz;

            const float normB = std::clamp ((f.brightness - minB) / bSpan, 0.0f, 1.0f);
            const float hue = std::fmod (0.02f + normB * 0.52f + f.sourcePos01 * 0.34f
                                         + std::fmod (static_cast<float> (i) * 0.6180339f, 1.0f) * 0.14f, 1.0f);
            const float sat = std::clamp (0.94f - f.noisiness * 0.24f, 0.68f, 0.98f);
            const float val = std::clamp (0.72f + f.energy * 0.28f, 0.68f, 1.0f);
            f.colour = juce::Colour::fromHSV (hue, sat, val, 1.0f);

            const float jitterY = 0.055f * std::sin (static_cast<float> (i) * 2.39996f);
            const float jitterX = 0.030f * std::cos (static_cast<float> (i) * 1.73205f);
            f.cloudX = std::clamp (0.07f + 0.86f * f.sourcePos01 + jitterX, 0.06f, 0.94f);
            f.cloudY = std::clamp (0.14f + 0.72f * (1.0f - normB) + jitterY, 0.12f, 0.88f);
        }

        separateCloudOrbs (cloud);
        return cloud;
    }

    // Extrae hasta 64 parciales estereo de alta resolucion (FFT 8192) sobre 8 tramas temporales
    inline std::shared_ptr<const BakedAudio> bakeAudio (const Fragment& frag, int cloudIdx, uint64_t sampleRevision)
    {
        auto audio = std::make_shared<BakedAudio>();
        audio->cloudIndex = cloudIdx;
        audio->sampleRevision = sampleRevision;
        audio->refFreqHz = std::max (20.0f, frag.refFreqHz);
        audio->bakedSampleRate = frag.sampleRate > 0.0f ? frag.sampleRate : 44100.0f;

        double lowN = 0.0, highN = 0.0;
        for (int b = 0; b < kNumNoiseBands; ++b)
        {
            if (b < kNumNoiseBands / 2) lowN  += static_cast<double> (frag.noiseEnv[static_cast<size_t> (b)]);
            else                        highN += static_cast<double> (frag.noiseEnv[static_cast<size_t> (b)]);
        }
        const double totN = std::max (1.0e-5, lowN + highN);
        audio->noiseBright = std::clamp (static_cast<float> (highN / totN), 0.05f, 0.98f);
        audio->noiseWarmth = std::clamp (static_cast<float> (lowN  / totN), 0.10f, 0.95f);

        const int rawLen = static_cast<int> (frag.rawAudioL.size());
        if (rawLen < 64)
            return audio;

        const bool hasStereo = frag.isStereo && (static_cast<int> (frag.rawAudioR.size()) == rawLen);

        juce::dsp::FFT fft (kPartFftOrder);
        const int numBins = kPartFftSize / 2;
        const float binHz = audio->bakedSampleRate / static_cast<float> (kPartFftSize);
        const int anaWinLen = std::min (kPartFftSize, rawLen);
        const int numFrames = (rawLen >= kPartFftSize + 512) ? kNumPartialFrames
                            : (rawLen >= 2048 ? 4 : 1);
        audio->numFrames = numFrames;

        std::vector<float> hann (static_cast<size_t> (anaWinLen), 0.0f);
        for (int n = 0; n < anaWinLen; ++n)
            hann[static_cast<size_t> (n)] = 0.5f * (1.0f - std::cos (6.28318530718f * static_cast<float> (n) / static_cast<float> (std::max (1, anaWinLen - 1))));

        // Para ventana Hann sobre 3 bins adyacentes, sum(|X[k]|^2) = (0.306186 * N * A)^2
        const float ampScale = 1.0f / (0.306186f * static_cast<float> (std::max (1, anaWinLen)));

        std::vector<std::vector<float>> reL (static_cast<size_t> (numFrames), std::vector<float> (static_cast<size_t> (numBins), 0.0f));
        std::vector<std::vector<float>> imL (static_cast<size_t> (numFrames), std::vector<float> (static_cast<size_t> (numBins), 0.0f));
        std::vector<std::vector<float>> reR (static_cast<size_t> (numFrames), std::vector<float> (static_cast<size_t> (numBins), 0.0f));
        std::vector<std::vector<float>> imR (static_cast<size_t> (numFrames), std::vector<float> (static_cast<size_t> (numBins), 0.0f));
        std::vector<float> avgPow (static_cast<size_t> (numBins), 0.0f);
        std::vector<float> fftWork (static_cast<size_t> (kPartFftSize * 2), 0.0f);

        for (int f = 0; f < numFrames; ++f)
        {
            const int st = (numFrames <= 1) ? 0
                : static_cast<int> (std::round (static_cast<double> (f) / static_cast<double> (numFrames - 1)
                                                * static_cast<double> (std::max (0, rawLen - anaWinLen))));
            const int padOff = (kPartFftSize - anaWinLen) / 2;

            std::fill (fftWork.begin(), fftWork.end(), 0.0f);
            for (int n = 0; n < anaWinLen; ++n)
                fftWork[static_cast<size_t> (padOff + n)] = frag.rawAudioL[static_cast<size_t> (st + n)] * hann[static_cast<size_t> (n)];
            fft.performRealOnlyForwardTransform (fftWork.data());

            for (int b = 1; b < numBins; ++b)
            {
                const float r = fftWork[static_cast<size_t> (2 * b)];
                const float m = fftWork[static_cast<size_t> (2 * b + 1)];
                reL[static_cast<size_t> (f)][static_cast<size_t> (b)] = r;
                imL[static_cast<size_t> (f)][static_cast<size_t> (b)] = m;
                avgPow[static_cast<size_t> (b)] += (r * r + m * m);
            }

            if (hasStereo)
            {
                std::fill (fftWork.begin(), fftWork.end(), 0.0f);
                for (int n = 0; n < anaWinLen; ++n)
                    fftWork[static_cast<size_t> (padOff + n)] = frag.rawAudioR[static_cast<size_t> (st + n)] * hann[static_cast<size_t> (n)];
                fft.performRealOnlyForwardTransform (fftWork.data());

                for (int b = 1; b < numBins; ++b)
                {
                    const float r = fftWork[static_cast<size_t> (2 * b)];
                    const float m = fftWork[static_cast<size_t> (2 * b + 1)];
                    reR[static_cast<size_t> (f)][static_cast<size_t> (b)] = r;
                    imR[static_cast<size_t> (f)][static_cast<size_t> (b)] = m;
                    avgPow[static_cast<size_t> (b)] += (r * r + m * m);
                }
            }
            else
            {
                reR[static_cast<size_t> (f)] = reL[static_cast<size_t> (f)];
                imR[static_cast<size_t> (f)] = imL[static_cast<size_t> (f)];
                for (int b = 1; b < numBins; ++b)
                    avgPow[static_cast<size_t> (b)] *= 2.0f;
            }
        }

        const float invFrame2 = 1.0f / static_cast<float> (2 * numFrames);
        for (int b = 1; b < numBins; ++b)
            avgPow[static_cast<size_t> (b)] *= invFrame2;

        struct PeakCand { int bin; float hz; float pow; };
        std::vector<PeakCand> cands;
        const int minBin = std::max (3, static_cast<int> (std::ceil (24.0f / binHz)));
        const int maxBin = std::min (numBins - 2, static_cast<int> (std::floor (18000.0f / binHz)));

        for (int b = minBin; b < maxBin; ++b)
        {
            const float p0 = avgPow[static_cast<size_t> (b - 1)];
            const float p1 = avgPow[static_cast<size_t> (b)];
            const float p2 = avgPow[static_cast<size_t> (b + 1)];
            if (p1 > p0 && p1 >= p2 && p1 > 1.0e-12f)
            {
                const double y0 = std::log (std::max (1.0e-18, static_cast<double> (p0)));
                const double y1 = std::log (std::max (1.0e-18, static_cast<double> (p1)));
                const double y2 = std::log (std::max (1.0e-18, static_cast<double> (p2)));
                const double denom = y0 - 2.0 * y1 + y2;
                double delta = 0.0;
                if (denom < -1.0e-12)
                    delta = std::clamp (0.5 * (y0 - y2) / denom, -0.5, 0.5);
                const float hz = static_cast<float> ((static_cast<double> (b) + delta) * static_cast<double> (binHz));
                cands.push_back ({ b, hz, p1 });
            }
        }

        if (cands.empty())
        {
            int bestB = minBin;
            float bestP = 0.0f;
            for (int b = minBin; b < maxBin; ++b)
            {
                if (avgPow[static_cast<size_t> (b)] > bestP)
                {
                    bestP = avgPow[static_cast<size_t> (b)];
                    bestB = b;
                }
            }
            cands.push_back ({ bestB, static_cast<float> (bestB) * binHz, std::max (1.0e-6f, bestP) });
        }

        std::sort (cands.begin(), cands.end(), [] (const PeakCand& a, const PeakCand& b)
        {
            return a.pow > b.pow;
        });

        std::vector<PeakCand> accepted;
        accepted.reserve (kMaxPartials);
        for (const auto& c : cands)
        {
            const float minSep = std::max (binHz * 1.65f, c.hz * 0.012f);
            bool tooClose = false;
            for (const auto& a : accepted)
            {
                if (std::abs (a.hz - c.hz) < minSep)
                {
                    tooClose = true;
                    break;
                }
            }
            if (! tooClose)
            {
                accepted.push_back (c);
                if (static_cast<int> (accepted.size()) >= kMaxPartials)
                    break;
            }
        }

        // Colocar el pico fundamental mas grave y fuerte en indice 0 para que DETAIL = 0% deje una senoidal pura
        const float maxPow = accepted[0].pow;
        int fundIdx = 0;
        float lowestFundHz = 1.0e9f;
        for (int i = 0; i < static_cast<int> (accepted.size()); ++i)
        {
            if (accepted[static_cast<size_t> (i)].hz <= 1400.0f
                && accepted[static_cast<size_t> (i)].pow >= maxPow * 0.14f
                && accepted[static_cast<size_t> (i)].hz < lowestFundHz)
            {
                lowestFundHz = accepted[static_cast<size_t> (i)].hz;
                fundIdx = i;
            }
        }
        if (fundIdx != 0)
            std::swap (accepted[0], accepted[static_cast<size_t> (fundIdx)]);
        if (accepted.size() > 2)
        {
            std::sort (accepted.begin() + 1, accepted.end(), [] (const PeakCand& a, const PeakCand& b)
            {
                return a.pow > b.pow;
            });
        }

        const int numP = std::min (kMaxPartials, static_cast<int> (accepted.size()));
        audio->numPartials = numP;

        double expectedPowerSum = 0.0;
        for (int p = 0; p < numP; ++p)
        {
            const auto& pk = accepted[static_cast<size_t> (p)];
            PartialData& pd = audio->partials[static_cast<size_t> (p)];
            pd.baseRatio = std::max (0.05f, pk.hz / audio->refFreqHz);
            pd.power = pk.pow;

            const int cb = std::clamp (pk.bin, 2, numBins - 3);
            const float phRad = std::atan2 (imL[0][static_cast<size_t> (cb)], reL[0][static_cast<size_t> (cb)]);
            float ph01 = phRad * (1.0f / 6.28318530718f);
            if (ph01 < 0.0f) ph01 += 1.0f;
            pd.phase0 = ph01;

            float peakFramePow = 0.0f;
            std::array<float, kNumPartialFrames> fPow {};
            for (int f = 0; f < numFrames; ++f)
            {
                float sPowL = 0.0f, sPowR = 0.0f;
                for (int k = cb - 1; k <= cb + 1; ++k)
                {
                    const float rl = reL[static_cast<size_t> (f)][static_cast<size_t> (k)];
                    const float ml = imL[static_cast<size_t> (f)][static_cast<size_t> (k)];
                    const float rr = reR[static_cast<size_t> (f)][static_cast<size_t> (k)];
                    const float mr = imR[static_cast<size_t> (f)][static_cast<size_t> (k)];
                    sPowL += rl * rl + ml * ml;
                    sPowR += rr * rr + mr * mr;
                }
                pd.ampL[static_cast<size_t> (f)] = std::sqrt (sPowL) * ampScale;
                pd.ampR[static_cast<size_t> (f)] = std::sqrt (sPowR) * ampScale;
                fPow[static_cast<size_t> (f)] = 0.5f * (sPowL + sPowR);
                peakFramePow = std::max (peakFramePow, fPow[static_cast<size_t> (f)]);
            }

            double sumL = 0.0, sumR = 0.0, sqL = 0.0, sqR = 0.0;
            for (int f = 0; f < numFrames; ++f)
            {
                const float al = pd.ampL[static_cast<size_t> (f)];
                const float ar = pd.ampR[static_cast<size_t> (f)];
                sumL += static_cast<double> (al);
                sumR += static_cast<double> (ar);
                sqL  += static_cast<double> (al) * static_cast<double> (al);
                sqR  += static_cast<double> (ar) * static_cast<double> (ar);

                float fScale = 1.0f;
                if (fPow[static_cast<size_t> (f)] > peakFramePow * 0.08f)
                {
                    auto binPow = [&] (int k) noexcept -> double
                    {
                        const float rl = reL[static_cast<size_t> (f)][static_cast<size_t> (k)];
                        const float ml = imL[static_cast<size_t> (f)][static_cast<size_t> (k)];
                        const float rr = reR[static_cast<size_t> (f)][static_cast<size_t> (k)];
                        const float mr = imR[static_cast<size_t> (f)][static_cast<size_t> (k)];
                        return static_cast<double> (rl * rl + ml * ml + rr * rr + mr * mr);
                    };
                    const double y0 = std::log (std::max (1.0e-18, binPow (cb - 1)));
                    const double y1 = std::log (std::max (1.0e-18, binPow (cb)));
                    const double y2 = std::log (std::max (1.0e-18, binPow (cb + 1)));
                    const double denom = y0 - 2.0 * y1 + y2;
                    double delta = 0.0;
                    if (denom < -1.0e-12)
                        delta = std::clamp (0.5 * (y0 - y2) / denom, -0.5, 0.5);
                    const float frameHz = static_cast<float> ((static_cast<double> (cb) + delta) * static_cast<double> (binHz));
                    fScale = std::clamp (frameHz / std::max (1.0f, pk.hz), 0.94f, 1.06f);
                }
                pd.freqScale[static_cast<size_t> (f)] = fScale;
            }

            const double invN = 1.0 / static_cast<double> (numFrames);
            pd.meanAmpL = static_cast<float> (sumL * invN);
            pd.meanAmpR = static_cast<float> (sumR * invN);
            pd.flatAmpL = static_cast<float> (std::sqrt (sqL * invN));
            pd.flatAmpR = static_cast<float> (std::sqrt (sqR * invN));

            for (int f = numFrames; f < kNumPartialFrames; ++f)
            {
                pd.ampL[static_cast<size_t> (f)] = pd.ampL[static_cast<size_t> (numFrames - 1)];
                pd.ampR[static_cast<size_t> (f)] = pd.ampR[static_cast<size_t> (numFrames - 1)];
                pd.freqScale[static_cast<size_t> (f)] = 1.0f;
            }

            expectedPowerSum += 0.25 * (static_cast<double> (pd.flatAmpL) * static_cast<double> (pd.flatAmpL)
                                      + static_cast<double> (pd.flatAmpR) * static_cast<double> (pd.flatAmpR));
        }

        const double curRms = std::sqrt (std::max (1.0e-10, expectedPowerSum));
        const float targetRms = 0.36f * (0.72f + 0.28f * frag.energy);
        audio->normGain = std::clamp (targetRms / static_cast<float> (curRms), 0.05f, 16.0f);

        return audio;
    }

    inline BakedNode bakeNode (const Fragment& frag, const TimelineNode& node, uint64_t sampleRevision)
    {
        BakedNode out;
        out.timelinePos = node.timelinePos;
        out.level       = node.level;
        out.pitchSemis  = node.pitchSemis;
        out.pitchRatio  = std::exp2 (node.pitchSemis / 12.0f);
        out.straighten  = node.straighten;
        out.detail      = node.detail;
        out.noiseAmt    = node.noise;
        out.organicAmt  = node.organic;
        out.pan         = node.pan;
        out.audio       = bakeAudio (frag, node.cloudIndex, sampleRevision);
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
            ++sampleRevision;
            snapshot.reset();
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

            ++sampleRevision;
            snapshot.reset();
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

            const int ci = juce::jlimit (0, static_cast<int> (cloud.size()) - 1, cloudIdx);
            onPreviewStart (cloud[static_cast<size_t> (ci)]);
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
                const int idx = (static_cast<int> (cloud.size()) == 1) ? 0
                    : static_cast<int> (std::round (static_cast<double> (i) / 3.0 * static_cast<double> (cloud.size() - 1)));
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
                n.colour      = cloud[static_cast<size_t> (idx)].colour;
                nodes.push_back (n);
            }
            selectedNode = 0;
            rebake();
        }

        void randomizeTimeline (uint32_t seed)
        {
            if (cloud.empty())
                return;

            juce::Random rng (static_cast<juce::int64> (seed));
            nodes.clear();
            const int count = 3 + rng.nextInt (4);
            for (int i = 0; i < count; ++i)
            {
                const int idx = rng.nextInt (static_cast<int> (cloud.size()));
                TimelineNode n;
                n.cloudIndex  = idx;
                n.timelinePos = (count == 1) ? 0.5f
                    : std::clamp (static_cast<float> (i) / static_cast<float> (count - 1) + (rng.nextFloat() - 0.5f) * 0.08f, 0.02f, 0.98f);
                n.level       = 0.85f + rng.nextFloat() * 0.22f;
                static constexpr float kMusicalPitches[5] = { -12.0f, 0.0f, 0.0f, 0.0f, 12.0f };
                n.pitchSemis  = kMusicalPitches[rng.nextInt (5)];
                n.straighten  = rng.nextFloat() * 0.30f;
                n.detail      = 0.70f + rng.nextFloat() * 0.30f;
                n.noise       = rng.nextFloat() * 0.12f;
                n.organic     = rng.nextFloat() * 0.35f;
                n.pan         = (rng.nextFloat() - 0.5f) * 0.70f;
                n.colour      = cloud[static_cast<size_t> (idx)].colour;
                nodes.push_back (n);
            }
            sortAndTrack (0);
            rebake();
        }

        int addNode (int cloudIdx, float pos01)
        {
            if (cloud.empty() || static_cast<int> (nodes.size()) >= kMaxTimelineNodes)
                return selectedNode;

            const int ci = juce::jlimit (0, static_cast<int> (cloud.size()) - 1, cloudIdx);
            TimelineNode n;
            n.cloudIndex  = ci;
            n.timelinePos = juce::jlimit (0.0f, 1.0f, pos01);
            n.colour      = cloud[static_cast<size_t> (ci)].colour;
            nodes.push_back (n);
            const int newIdx = static_cast<int> (nodes.size()) - 1;
            sortAndTrack (newIdx);
            rebake();
            return selectedNode;
        }

        void moveNode (int idx, float newPos01)
        {
            if (idx < 0 || idx >= static_cast<int> (nodes.size()))
                return;
            nodes[static_cast<size_t> (idx)].timelinePos = juce::jlimit (0.0f, 1.0f, newPos01);
            sortAndTrack (idx);
            rebake();
        }

        void removeNode (int idx)
        {
            if (idx < 0 || idx >= static_cast<int> (nodes.size()) || nodes.size() <= 1)
                return;
            nodes.erase (nodes.begin() + idx);
            selectedNode = juce::jlimit (0, static_cast<int> (nodes.size()) - 1, selectedNode);
            rebake();
        }

        void updateSelectedNode (float level, float pitchSemis, float straighten,
                                 float detail, float noise, float organic, float pan = 0.0f)
        {
            if (selectedNode < 0 || selectedNode >= static_cast<int> (nodes.size()))
                return;
            auto& n = nodes[static_cast<size_t> (selectedNode)];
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
            selectedNode = juce::jlimit (0, static_cast<int> (nodes.size()) - 1, idx);
            uiRev.fetch_add (1, std::memory_order_relaxed);
        }

        int getSelectedNodeIndex() const { return selectedNode; }
        const TimelineNode* getSelectedNode() const
        {
            if (selectedNode >= 0 && selectedNode < static_cast<int> (nodes.size()))
                return &nodes[static_cast<size_t> (selectedNode)];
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
                n.cloudIndex  = juce::jlimit (0, static_cast<int> (cloud.size()) - 1, cols[0].getIntValue());
                n.timelinePos = juce::jlimit (0.0f, 1.0f, cols[1].getFloatValue());
                n.level       = juce::jlimit (0.0f, 1.5f, cols[2].getFloatValue());
                n.pitchSemis  = juce::jlimit (-24.0f, 24.0f, cols[3].getFloatValue());
                n.straighten  = juce::jlimit (0.0f, 1.0f, cols[4].getFloatValue());
                n.detail      = juce::jlimit (0.0f, 1.0f, cols[5].getFloatValue());
                n.noise       = juce::jlimit (0.0f, 1.0f, cols[6].getFloatValue());
                n.organic     = juce::jlimit (0.0f, 1.0f, cols[7].getFloatValue());
                n.pan         = (cols.size() >= 9) ? juce::jlimit (-1.0f, 1.0f, cols[8].getFloatValue()) : 0.0f;
                n.colour      = cloud[static_cast<size_t> (n.cloudIndex)].colour;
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
                nodes[i].colour = cloud[static_cast<size_t> (juce::jlimit (0, static_cast<int> (cloud.size()) - 1, nodes[i].cloudIndex))].colour;

            const auto targetPos = nodes[static_cast<size_t> (juce::jlimit (0, static_cast<int> (nodes.size()) - 1, trackIdx))].timelinePos;
            const int targetCid  = nodes[static_cast<size_t> (juce::jlimit (0, static_cast<int> (nodes.size()) - 1, trackIdx))].cloudIndex;

            std::sort (nodes.begin(), nodes.end(), [] (const TimelineNode& a, const TimelineNode& b)
            {
                return a.timelinePos < b.timelinePos;
            });

            selectedNode = 0;
            for (int i = 0; i < static_cast<int> (nodes.size()); ++i)
            {
                if (std::abs (nodes[static_cast<size_t> (i)].timelinePos - targetPos) < 1.0e-5f
                    && nodes[static_cast<size_t> (i)].cloudIndex == targetCid)
                {
                    selectedNode = i;
                    break;
                }
            }
        }

        void rebake()
        {
            auto next = std::make_shared<Snapshot>();
            next->nodes.reserve (nodes.size());

            const auto prevSnap = snapshot;
            for (const auto& n : nodes)
            {
                if (cloud.empty()) break;
                const int ci = juce::jlimit (0, static_cast<int> (cloud.size()) - 1, n.cloudIndex);

                std::shared_ptr<const BakedAudio> reusedAudio;
                if (prevSnap != nullptr)
                {
                    for (const auto& prevNode : prevSnap->nodes)
                    {
                        if (prevNode.audio != nullptr
                            && prevNode.audio->sampleRevision == sampleRevision
                            && prevNode.audio->cloudIndex == ci)
                        {
                            reusedAudio = prevNode.audio;
                            break;
                        }
                    }
                }

                BakedNode bn;
                bn.timelinePos = n.timelinePos;
                bn.level       = n.level;
                bn.pitchSemis  = n.pitchSemis;
                bn.pitchRatio  = std::exp2 (n.pitchSemis / 12.0f);
                bn.straighten  = n.straighten;
                bn.detail      = n.detail;
                bn.noiseAmt    = n.noise;
                bn.organicAmt  = n.organic;
                bn.pan         = n.pan;
                bn.audio       = (reusedAudio != nullptr)
                                     ? reusedAudio
                                     : bakeAudio (cloud[static_cast<size_t> (ci)], ci, sampleRevision);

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
        uint64_t sampleRevision = 1;
        juce::String sampleName;
        juce::String samplePath;
        std::shared_ptr<const Snapshot> snapshot;
        std::atomic<uint32_t> uiRev { 1 };
    };

    // Motor estereo de resintesis por parciales con comportamiento fiel a Abyss y bajo consumo de CPU
    class FrakmentsOscillator
    {
    public:
        void prepare (double sr)
        {
            sampleRate = sr > 0.0 ? sr : 44100.0;
            reset (0.0f);
        }

        void reset (float startPhase01)
        {
            for (int n = 0; n < kMaxTimelineNodes; ++n)
            {
                for (int p = 0; p < kMaxPartials; ++p)
                {
                    const double ph = std::fmod (static_cast<double> (startPhase01)
                                                 + static_cast<double> (p) * 0.17320508
                                                 + static_cast<double> (n) * 0.0913, 1.0);
                    ph32[static_cast<size_t> (n)][static_cast<size_t> (p)] = static_cast<uint32_t> (ph * 4294967296.0);
                    noiseLp[static_cast<size_t> (n)][static_cast<size_t> (p)] = 0.0f;
                }
            }
            nodeGains.fill (0.0f);
            hasInitGains = false;
            framePhase = static_cast<double> (startPhase01);
            orgPhase = static_cast<double> (startPhase01);
            rngState = 0x9e3779b9u ^ static_cast<uint32_t> (startPhase01 * 65535.0f + 1.0f);
            chorusBufL.fill (0.0f);
            chorusBufR.fill (0.0f);
            chorusWrite = 0;
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  float decaySec, float& outL, float& outR) noexcept
        {
            outL = 0.0f;
            outR = 0.0f;
            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0)
                return;

            const auto& nodes = snap->nodes;
            const int count = std::min (kMaxTimelineNodes, static_cast<int> (nodes.size()));

            int idxA = 0, idxB = 0;
            float t = 0.0f;

            if (count == 1 || pos01 <= nodes[0].timelinePos)
            {
                idxA = idxB = 0;
                t = 0.0f;
            }
            else if (pos01 >= nodes[static_cast<size_t> (count - 1)].timelinePos)
            {
                idxA = idxB = count - 1;
                t = 0.0f;
            }
            else
            {
                for (int i = 0; i < count - 1; ++i)
                {
                    if (pos01 >= nodes[static_cast<size_t> (i)].timelinePos
                        && pos01 <= nodes[static_cast<size_t> (i + 1)].timelinePos)
                    {
                        idxA = i;
                        idxB = i + 1;
                        const float span = std::max (1.0e-5f, nodes[static_cast<size_t> (idxB)].timelinePos
                                                               - nodes[static_cast<size_t> (idxA)].timelinePos);
                        t = std::clamp ((pos01 - nodes[static_cast<size_t> (idxA)].timelinePos) / span, 0.0f, 1.0f);
                        break;
                    }
                }
            }

            const float wA = (idxA == idxB) ? 1.0f : std::cos (t * 1.5707963f);
            const float wB = (idxA == idxB) ? 0.0f : std::sin (t * 1.5707963f);

            std::array<float, kMaxTimelineNodes> targetW {};
            targetW[static_cast<size_t> (idxA)] = wA;
            if (idxB != idxA)
                targetW[static_cast<size_t> (idxB)] = wB;

            if (! hasInitGains)
            {
                for (int i = 0; i < count; ++i)
                    nodeGains[static_cast<size_t> (i)] = targetW[static_cast<size_t> (i)];
                for (int i = count; i < kMaxTimelineNodes; ++i)
                    nodeGains[static_cast<size_t> (i)] = 0.0f;
                hasInitGains = true;
            }
            else
            {
                const double clampedDec = std::max (0.008, static_cast<double> (decaySec));
                const double tauIn  = std::clamp (clampedDec * 0.25, 0.008, 0.22);
                const double tauOut = clampedDec * 0.42;
                const float cIn  = static_cast<float> (1.0 - std::exp (-1.0 / (tauIn  * sampleRate)));
                const float cOut = static_cast<float> (1.0 - std::exp (-1.0 / (tauOut * sampleRate)));

                for (int i = 0; i < count; ++i)
                {
                    const float tg = targetW[static_cast<size_t> (i)];
                    float& g = nodeGains[static_cast<size_t> (i)];
                    const float coef = (tg >= g) ? cIn : cOut;
                    g += (tg - g) * coef;
                }
                for (int i = count; i < kMaxTimelineNodes; ++i)
                    nodeGains[static_cast<size_t> (i)] *= (1.0f - cOut);
            }

            float sumSq = 0.0f;
            for (int i = 0; i < count; ++i)
                sumSq += nodeGains[static_cast<size_t> (i)] * nodeGains[static_cast<size_t> (i)];
            const float gainNorm = (sumSq > 1.0f) ? (1.0f / std::sqrt (sumSq)) : 1.0f;

            // Recorrido ping-pong suave a lo largo del grano (~2.2 Hz de ciclo completo)
            framePhase += (1.15 / sampleRate);
            if (framePhase >= 1.0)
                framePhase -= 1.0;
            const float triPos = 1.0f - std::abs (2.0f * static_cast<float> (framePhase) - 1.0f);

            // LFO cuadratura para ORGANIC (movimiento + chorus dimensional estereo)
            orgPhase += (0.48 + 0.19 * voiceSeed) / sampleRate;
            if (orgPhase >= 1.0)
                orgPhase -= 1.0;
            const float orgAng = 6.28318530718f * static_cast<float> (orgPhase);
            const float orgSin = std::sin (orgAng);
            const float orgCos = std::cos (orgAng);

            const float* lut = getSineLut();
            const float srF = static_cast<float> (sampleRate);
            const float nyqStart = srF * 0.41f;
            const float nyqEnd   = srF * 0.46f;
            const float invNyqSpan = 1.0f / std::max (1.0f, nyqEnd - nyqStart);
            const double invSr = 1.0 / sampleRate;
            const double noteBaseHz = baseDt * sampleRate;

            float mixL = 0.0f;
            float mixR = 0.0f;
            float avgOrg = 0.0f;

            for (int ni = 0; ni < count; ++ni)
            {
                const float g = nodeGains[static_cast<size_t> (ni)] * gainNorm;
                if (g <= 0.0008f)
                    continue;

                const BakedNode& bn = nodes[static_cast<size_t> (ni)];
                if (bn.audio == nullptr || bn.audio->numPartials <= 0)
                    continue;

                const BakedAudio& ba = *bn.audio;
                const int numP = std::min (kMaxPartials, ba.numPartials);

                // DETAIL: 1.0 = todos los parciales; al bajar hacia 0.0 los va perdiendo hasta quedar 1 senoidal pura
                const float detClamped = std::clamp (bn.detail, 0.0f, 1.0f);
                const float activeF = 1.0f + std::pow (detClamped, 1.35f) * static_cast<float> (std::max (0, numP - 1));
                const int activeCount = std::min (numP, static_cast<int> (std::ceil (activeF)));

                const float straight = std::clamp (bn.straighten, 0.0f, 1.0f);
                const float noiseAmt = std::clamp (bn.noiseAmt, 0.0f, 1.0f);
                const float noiseCos = (noiseAmt > 0.002f) ? std::cos (noiseAmt * 1.5707963f) : 1.0f;
                const float noiseSin = (noiseAmt > 0.002f) ? std::sin (noiseAmt * 1.5707963f) : 0.0f;
                const float orgAmt   = std::clamp (bn.organicAmt, 0.0f, 1.0f);

                const int numFr = std::max (1, ba.numFrames);
                const float fPos = triPos * static_cast<float> (numFr - 1);
                const int fA = std::clamp (static_cast<int> (std::floor (fPos)), 0, numFr - 1);
                const int fB = std::min (numFr - 1, fA + 1);
                const float fFrac = fPos - static_cast<float> (fA);
                const float invFrameBlend = 1.0f - straight;

                const double rootHz = noteBaseHz * static_cast<double> (bn.pitchRatio);
                auto& nodePh = ph32[static_cast<size_t> (ni)];
                auto& nodeLp = noiseLp[static_cast<size_t> (ni)];

                float nL = 0.0f;
                float nR = 0.0f;

                for (int p = 0; p < activeCount; ++p)
                {
                    const PartialData& pd = ba.partials[static_cast<size_t> (p)];

                    float partialGain = 1.0f;
                    if (p == activeCount - 1 && activeCount > 1)
                    {
                        const float rem = activeF - static_cast<float> (p);
                        partialGain = std::clamp (rem, 0.0f, 1.0f);
                    }

                    const float aL_t = pd.ampL[static_cast<size_t> (fA)] + (pd.ampL[static_cast<size_t> (fB)] - pd.ampL[static_cast<size_t> (fA)]) * fFrac;
                    const float aR_t = pd.ampR[static_cast<size_t> (fA)] + (pd.ampR[static_cast<size_t> (fB)] - pd.ampR[static_cast<size_t> (fA)]) * fFrac;

                    // STRAIGHTEN: aplana variaciones temporales hacia amplitud y frecuencia constantes estilo wavetable
                    float aL = aL_t * invFrameBlend + pd.flatAmpL * straight;
                    float aR = aR_t * invFrameBlend + pd.flatAmpR * straight;

                    // Con STRAIGHTEN alto suaviza levemente sobretonos extremos conservando la relacion de acordes
                    if (straight > 0.002f && p > 0)
                    {
                        const float ratioAtten = 1.0f / (1.0f + straight * 0.065f * std::max (0.0f, pd.baseRatio - 1.5f));
                        aL *= ratioAtten;
                        aR *= ratioAtten;
                    }

                    if (aL + aR <= 1.0e-5f)
                        continue;

                    const float fScaleT = pd.freqScale[static_cast<size_t> (fA)]
                                        + (pd.freqScale[static_cast<size_t> (fB)] - pd.freqScale[static_cast<size_t> (fA)]) * fFrac;
                    const float fScale = fScaleT * invFrameBlend + 1.0f * straight;

                    const float orgMod = (orgAmt > 0.002f)
                        ? (1.0f + ((p & 1) ? orgSin : orgCos) * 0.0045f * orgAmt)
                        : 1.0f;

                    const float hzEff = static_cast<float> (rootHz * static_cast<double> (pd.baseRatio * fScale * orgMod));
                    if (hzEff >= nyqEnd || hzEff < 8.0f)
                        continue;

                    float nyqGain = 1.0f;
                    if (hzEff > nyqStart)
                        nyqGain = (nyqEnd - hzEff) * invNyqSpan;

                    const float totalScale = partialGain * nyqGain;
                    aL *= totalScale;
                    aR *= totalScale;

                    const uint32_t step32 = static_cast<uint32_t> (static_cast<double> (hzEff) * invSr * 4294967296.0);
                    uint32_t& curPh = nodePh[static_cast<size_t> (p)];
                    curPh += step32;

                    float wave = lookupSine32 (lut, curPh);

                    // NOISE: convierte progresivamente cada parcial en ruido afinado de banda estrecha centrado en hzEff
                    if (noiseAmt > 0.002f)
                    {
                        rngState ^= rngState << 13;
                        rngState ^= rngState >> 17;
                        rngState ^= rngState << 5;
                        const float white = static_cast<float> (static_cast<int32_t> (rngState)) * (1.0f / 2147483648.0f);

                        const float bwHz = std::clamp (hzEff * (0.045f + 0.14f * noiseAmt), 18.0f, 950.0f);
                        const float alpha = std::clamp (6.2831853f * bwHz / srF, 0.0015f, 0.55f);

                        float& lp = nodeLp[static_cast<size_t> (p)];
                        lp += (white - lp) * alpha;

                        // Normaliza RMS de la banda estrecha para mantener ganancia constante en todo el teclado
                        const float rmsNorm = std::sqrt ((2.0f - alpha) / alpha) * 1.73205f;
                        const float tunedNoise = wave * (lp * rmsNorm);

                        // Crossfade de potencia constante entre el parcial puro y su ruido afinado
                        wave = wave * noiseCos + tunedNoise * noiseSin;
                    }

                    nL += wave * aL;
                    nR += wave * aR;
                }

                // Aplica ganancia normalizada del grano, LEVEL del nodo y PAN estereo constante
                const float nodeGain = ba.normGain * bn.level * g;
                nL *= nodeGain;
                nR *= nodeGain;

                float gLL = 1.0f, gLR = 0.0f, gRL = 0.0f, gRR = 1.0f;
                computeConstantPowerStereoPan (bn.pan, gLL, gLR, gRL, gRR);

                mixL += nL * gLL + nR * gLR;
                mixR += nL * gRL + nR * gRR;
                avgOrg += orgAmt * g;
            }

            // Chorus dimensional estereo para ORGANIC
            const float orgEff = std::clamp (avgOrg, 0.0f, 1.0f);
            if (orgEff > 0.002f)
            {
                chorusBufL[static_cast<size_t> (chorusWrite)] = mixL;
                chorusBufR[static_cast<size_t> (chorusWrite)] = mixR;

                auto readDelay = [&] (const std::array<float, kChorusBufSize>& buf, float delaySamps) noexcept -> float
                {
                    const float rPos = static_cast<float> (chorusWrite) - delaySamps;
                    const int i0 = static_cast<int> (std::floor (rPos)) & kChorusMask;
                    const int i1 = (i0 + 1) & kChorusMask;
                    const float fr = rPos - std::floor (rPos);
                    return buf[static_cast<size_t> (i0)] + (buf[static_cast<size_t> (i1)] - buf[static_cast<size_t> (i0)]) * fr;
                };

                const float msScale = srF * 0.001f;
                const float d1 = (5.8f + 3.1f * orgSin) * msScale;
                const float d2 = (11.2f + 3.4f * orgCos) * msScale;
                const float tapL = readDelay (chorusBufR, d1);
                const float tapR = readDelay (chorusBufL, d2);

                const float wet = 0.62f * orgEff;
                const float norm = 1.0f / std::sqrt (1.0f + wet * wet);
                mixL = (mixL + tapL * wet) * norm;
                mixR = (mixR + tapR * wet) * norm;

                chorusWrite = (chorusWrite + 1) & kChorusMask;
            }
            else
            {
                chorusBufL[static_cast<size_t> (chorusWrite)] = mixL;
                chorusBufR[static_cast<size_t> (chorusWrite)] = mixR;
                chorusWrite = (chorusWrite + 1) & kChorusMask;
            }

            outL = mixL;
            outR = mixR;
        }

        float processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                             float decaySec = 0.45f) noexcept
        {
            float l = 0.0f, r = 0.0f;
            processStereoSample (snap, pos01, baseDt, voiceSeed, decaySec, l, r);
            return 0.5f * (l + r);
        }

    private:
        double sampleRate = 44100.0;
        std::array<std::array<uint32_t, kMaxPartials>, kMaxTimelineNodes> ph32 {};
        std::array<std::array<float, kMaxPartials>, kMaxTimelineNodes>    noiseLp {};
        std::array<float, kMaxTimelineNodes> nodeGains {};
        bool hasInitGains = false;
        double framePhase = 0.0;
        double orgPhase = 0.0;
        uint32_t rngState = 0x12345678u;
        std::array<float, kChorusBufSize> chorusBufL {};
        std::array<float, kChorusBufSize> chorusBufR {};
        int chorusWrite = 0;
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
            temp.organic     = 0.0f;
            temp.pan         = 0.0f;
            temp.colour      = frag.colour;

            auto prevSnap = std::make_shared<Snapshot>();
            prevSnap->nodes.push_back (bakeNode (frag, temp, 1));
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

            const float attStep = static_cast<float> (1.0 / (0.012 * sampleRate));
            const float relStep = static_cast<float> (1.0 / (0.080 * sampleRate));
            const double c4Dt = static_cast<double> (kC4Hz) / sampleRate;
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
                const float gScale = gain * 0.42f;
                outL[i] += sL * gScale;
                if (outR != nullptr)
                    outR[i] += sR * gScale;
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
        FrakmentsOscillator osc;
    };
} 
