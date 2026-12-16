#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "NoiseSamplerEngine.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace frakments
{
    inline constexpr int   kNumCloudGrains   = 24;
    inline constexpr int   kNumSubFrames     = 6;
    inline constexpr int   kMaxPartials      = 80;
    inline constexpr int   kBakeFrames       = 12;
    inline constexpr int   kMipLevels        = 6;
    inline constexpr int   kBaseCycles       = 64;
    inline constexpr int   kTopTableSize     = 16384;
    inline constexpr int   kMaxNoiseBands    = 12;
    inline constexpr float kPiF              = 3.14159265358979323846f;
    inline constexpr float kTwoPiF           = 6.28318530717958647692f;

    struct DisplayState
    {
        std::atomic<float> playhead01   { -1.0f };
        std::atomic<int>   activeVoices { 0 };
    };

    struct PartialData
    {
        float freqRatio = 1.0f;
        std::array<float, kNumSubFrames> ampL {};
        std::array<float, kNumSubFrames> ampR {};
    };

    struct Fragment
    {
        int id = 0;
        juce::String name;
        float cloudX = 0.5f;
        float cloudY = 0.5f;
        juce::Colour colour { 0xff2ee6a6 };
        float rootHz = 261.6256f;
        int numPartials = 0;
        std::array<PartialData, kMaxPartials> partials {};
    };

    struct TimelineNode
    {
        int cloudId = -1;
        juce::String name;
        float timelinePos = 0.5f;
        juce::Colour colour { 0xff2ee6a6 };

        float level      = 1.0f;
        float pitchSemis = 0.0f;
        float pan        = 0.0f;
        float straighten = 0.0f;
        float detail     = 1.0f;
        float noise      = 0.0f;
        float organic    = 1.0f;

        Fragment sourceFrag;
    };

    struct NoiseBandSpec
    {
        float ratio   = 1.0f;
        float weightL = 0.0f;
        float weightR = 0.0f;
    };

    struct BakedMip
    {
        int size = 0;
        std::vector<float> left;
        std::vector<float> right;
    };

    struct BakedNode
    {
        float timelinePos = 0.5f;
        float level       = 1.0f;
        float pitchSemis  = 0.0f;
        float panL        = 0.70710678f;
        float panR        = 0.70710678f;
        float noiseAmt    = 0.0f;
        float organicAmt  = 1.0f;
        float straighten  = 0.0f;

        std::array<BakedMip, kMipLevels> mips {};
        int numNoiseBands = 0;
        std::array<NoiseBandSpec, kMaxNoiseBands> noiseBands {};

        const float* framePtrL (int mip, int frame) const noexcept
        {
            const auto& m = mips[(size_t) mip];
            return m.left.data() + (size_t) frame * (size_t) m.size;
        }

        const float* framePtrR (int mip, int frame) const noexcept
        {
            const auto& m = mips[(size_t) mip];
            return m.right.data() + (size_t) frame * (size_t) m.size;
        }
    };

    struct Snapshot
    {
        std::vector<std::shared_ptr<const BakedNode>> nodes;
    };

    namespace detail_dsp
    {
        inline void fftInPlace (float* real, float* imag, int n, bool inverse) noexcept
        {
            int j = 0;
            for (int i = 1; i < n; ++i)
            {
                int bit = n >> 1;
                while ((j & bit) != 0)
                {
                    j ^= bit;
                    bit >>= 1;
                }
                j ^= bit;
                if (i < j)
                {
                    std::swap (real[i], real[j]);
                    std::swap (imag[i], imag[j]);
                }
            }

            const float sign = inverse ? 1.0f : -1.0f;
            for (int len = 2; len <= n; len <<= 1)
            {
                const int half = len >> 1;
                const float angle = sign * kTwoPiF / static_cast<float> (len);
                const float wCos = std::cos (angle);
                const float wSin = std::sin (angle);

                for (int i = 0; i < n; i += len)
                {
                    float uR = 1.0f;
                    float uI = 0.0f;
                    for (int k = 0; k < half; ++k)
                    {
                        const int evenIdx = i + k;
                        const int oddIdx  = evenIdx + half;
                        const float tR = real[oddIdx] * uR - imag[oddIdx] * uI;
                        const float tI = real[oddIdx] * uI + imag[oddIdx] * uR;

                        real[oddIdx] = real[evenIdx] - tR;
                        imag[oddIdx] = imag[evenIdx] - tI;
                        real[evenIdx] += tR;
                        imag[evenIdx] += tI;

                        const float nextUR = uR * wCos - uI * wSin;
                        uI = uR * wSin + uI * wCos;
                        uR = nextUR;
                    }
                }
            }

            if (inverse)
            {
                const float invN = 1.0f / static_cast<float> (n);
                for (int i = 0; i < n; ++i)
                {
                    real[i] *= invN;
                    imag[i] *= invN;
                }
            }
        }

        inline uint32_t hashU32 (uint32_t x) noexcept
        {
            x ^= x >> 16;
            x *= 0x7feb352du;
            x ^= x >> 15;
            x *= 0x846ca68bu;
            x ^= x >> 16;
            return x;
        }

        inline float hashFloat01 (uint32_t seed) noexcept
        {
            return static_cast<float> (hashU32 (seed) & 0x00ffffffu) / 16777216.0f;
        }

        inline float snapMusicalRatio (float r) noexcept
        {
            if (r <= 0.1f)
                return 1.0f;
            if (r < 3.5f)
            {
                const float semis = std::round (12.0f * std::log2 (r));
                return std::exp2 (semis / 12.0f);
            }
            return std::max (1.0f, std::round (r));
        }

        inline float detectPitchYin (const float* mono, int numSamples, double sampleRate, float& outConfidence) noexcept
        {
            outConfidence = 0.0f;
            const int W = std::min (2048, numSamples);
            const int halfW = W / 2;
            const int minLag = std::max (16, static_cast<int> (sampleRate / 1200.0));
            const int maxLag = std::min (halfW - 2, static_cast<int> (sampleRate / 48.0));
            if (maxLag <= minLag + 4)
                return 261.6256f;

            std::vector<float> diff ((size_t) (maxLag + 2), 0.0f);
            std::vector<float> cmndf ((size_t) (maxLag + 2), 1.0f);

            float runningSum = 0.0f;
            for (int tau = 1; tau <= maxLag + 1; ++tau)
            {
                float sum = 0.0f;
                for (int j = 0; j < halfW; ++j)
                {
                    const float d = mono[j] - mono[j + tau];
                    sum += d * d;
                }
                diff[(size_t) tau] = sum;
                runningSum += sum;
                cmndf[(size_t) tau] = (runningSum > 1.0e-12f) ? (sum * static_cast<float> (tau) / runningSum) : 1.0f;
            }

            int bestTau = -1;
            for (int tau = minLag; tau <= maxLag; ++tau)
            {
                if (cmndf[(size_t) tau] < 0.18f)
                {
                    while (tau + 1 <= maxLag && cmndf[(size_t) (tau + 1)] < cmndf[(size_t) tau])
                        ++tau;
                    bestTau = tau;
                    break;
                }
            }

            if (bestTau < 0)
            {
                float minVal = 1.0f;
                for (int tau = minLag; tau <= maxLag; ++tau)
                {
                    if (cmndf[(size_t) tau] < minVal)
                    {
                        minVal = cmndf[(size_t) tau];
                        bestTau = tau;
                    }
                }
                if (bestTau < 0 || minVal > 0.45f)
                    return 261.6256f;
            }

            outConfidence = std::clamp (1.0f - cmndf[(size_t) bestTau], 0.0f, 1.0f);
            float exactTau = static_cast<float> (bestTau);
            if (bestTau > minLag && bestTau < maxLag)
            {
                const float s0 = cmndf[(size_t) (bestTau - 1)];
                const float s1 = cmndf[(size_t) bestTau];
                const float s2 = cmndf[(size_t) (bestTau + 1)];
                const float denom = 2.0f * (s0 - 2.0f * s1 + s2);
                if (std::abs (denom) > 1.0e-9f)
                    exactTau += std::clamp ((s0 - s2) / denom, -0.5f, 0.5f);
            }

            return static_cast<float> (sampleRate) / std::max (8.0f, exactTau);
        }

        inline Fragment analyseFragment (const float* ch0, const float* ch1, int totalSamples,
                                         double sampleRate, int centerSample, int grainId,
                                         float cloudX, const juce::String& grainName)
        {
            Fragment frag;
            frag.id = grainId;
            frag.name = grainName;
            frag.cloudX = std::clamp (cloudX, 0.04f, 0.96f);

            constexpr int kFftN = 4096;
            constexpr int kHalf = kFftN / 2;
            // Ventana coherente (~115 ms total) para capturar movimiento vivo sin producir wha-wha
            const int spanSamples = std::max (kFftN, static_cast<int> (sampleRate * 0.115));
            const int startBase = std::clamp (centerSample - spanSamples / 2, 0, std::max (0, totalSamples - kFftN));
            const int maxStart  = std::max (startBase, totalSamples - kFftN);

            std::vector<float> hann (kFftN);
            for (int i = 0; i < kFftN; ++i)
                hann[(size_t) i] = 0.5f * (1.0f - std::cos (kTwoPiF * static_cast<float> (i) / static_cast<float> (kFftN)));

            std::vector<float> avgPow ((size_t) kHalf, 0.0f);
            std::vector<std::vector<float>> magL ((size_t) kNumSubFrames, std::vector<float> ((size_t) kHalf, 0.0f));
            std::vector<std::vector<float>> magR ((size_t) kNumSubFrames, std::vector<float> ((size_t) kHalf, 0.0f));

            std::vector<float> reL ((size_t) kFftN), imL ((size_t) kFftN);
            std::vector<float> reR ((size_t) kFftN), imR ((size_t) kFftN);
            std::vector<float> yinMono ((size_t) std::min (2048, totalSamples), 0.0f);

            const int yinStart = std::clamp (centerSample - (int) yinMono.size() / 2, 0, std::max (0, totalSamples - (int) yinMono.size()));
            for (int i = 0; i < (int) yinMono.size(); ++i)
            {
                const float sL = ch0[yinStart + i];
                const float sR = (ch1 != nullptr) ? ch1[yinStart + i] : sL;
                yinMono[(size_t) i] = 0.5f * (sL + sR);
            }

            const float normFft = 2.0f / (static_cast<float> (kFftN) * 0.5f);

            for (int f = 0; f < kNumSubFrames; ++f)
            {
                const float frac = (kNumSubFrames > 1) ? static_cast<float> (f) / static_cast<float> (kNumSubFrames - 1) : 0.0f;
                const int fStart = std::clamp (startBase + static_cast<int> (frac * static_cast<float> (maxStart - startBase)),
                                               0, std::max (0, totalSamples - kFftN));

                for (int i = 0; i < kFftN; ++i)
                {
                    const int idx = fStart + i;
                    const float sL = (idx < totalSamples) ? ch0[idx] : 0.0f;
                    const float sR = (idx < totalSamples) ? (ch1 != nullptr ? ch1[idx] : sL) : 0.0f;
                    const float w  = hann[(size_t) i];
                    reL[(size_t) i] = sL * w;
                    imL[(size_t) i] = 0.0f;
                    reR[(size_t) i] = sR * w;
                    imR[(size_t) i] = 0.0f;
                }

                fftInPlace (reL.data(), imL.data(), kFftN, false);
                fftInPlace (reR.data(), imR.data(), kFftN, false);

                for (int b = 1; b < kHalf; ++b)
                {
                    const float mL = std::hypot (reL[(size_t) b], imL[(size_t) b]) * normFft;
                    const float mR = std::hypot (reR[(size_t) b], imR[(size_t) b]) * normFft;
                    magL[(size_t) f][(size_t) b] = mL;
                    magR[(size_t) f][(size_t) b] = mR;
                    avgPow[(size_t) b] += 0.5f * (mL * mL + mR * mR);
                }
            }

            const float invFrames = 1.0f / static_cast<float> (kNumSubFrames);
            for (int b = 1; b < kHalf; ++b)
                avgPow[(size_t) b] *= invFrames;

            const float hzPerBin = static_cast<float> (sampleRate) / static_cast<float> (kFftN);
            const int minPeakBin = std::max (2, static_cast<int> (std::ceil (42.0f / hzPerBin)));
            const int maxPeakBin = std::min (kHalf - 3, static_cast<int> (std::floor (15500.0f / hzPerBin)));

            struct RawPeak
            {
                int bin = 0;
                float exactBin = 0.0f;
                float hz = 0.0f;
                float power = 0.0f;
            };
            std::vector<RawPeak> peaks;
            peaks.reserve (256);

            for (int b = minPeakBin; b <= maxPeakBin; ++b)
            {
                const float p0 = avgPow[(size_t) (b - 1)];
                const float p1 = avgPow[(size_t) b];
                const float p2 = avgPow[(size_t) (b + 1)];
                if (p1 > p0 && p1 >= p2 && p1 > 1.0e-12f)
                {
                    const float l0 = std::log (std::max (p0, 1.0e-14f));
                    const float l1 = std::log (std::max (p1, 1.0e-14f));
                    const float l2 = std::log (std::max (p2, 1.0e-14f));
                    const float denom = l0 - 2.0f * l1 + l2;
                    float delta = (std::abs (denom) > 1.0e-9f) ? 0.5f * (l0 - l2) / denom : 0.0f;
                    delta = std::clamp (delta, -0.5f, 0.5f);
                    const float exactB = static_cast<float> (b) + delta;
                    peaks.push_back ({ b, exactB, exactB * hzPerBin, p1 });
                }
            }

            std::sort (peaks.begin(), peaks.end(), [] (const RawPeak& a, const RawPeak& b)
            {
                return a.power > b.power;
            });

            // Separacion minima en Hz/porcentaje para conservar fidelidad pero evitar batidos cercanos (wobble)
            std::vector<RawPeak> cleanPeaks;
            cleanPeaks.reserve (kMaxPartials);
            for (const auto& pk : peaks)
            {
                bool tooClose = false;
                for (const auto& kept : cleanPeaks)
                {
                    const float minGapHz = std::min (115.0f, std::max (26.0f, 0.045f * std::min (pk.hz, kept.hz)));
                    if (std::abs (pk.hz - kept.hz) < minGapHz)
                    {
                        tooClose = true;
                        break;
                    }
                }
                if (! tooClose)
                {
                    cleanPeaks.push_back (pk);
                    if ((int) cleanPeaks.size() >= kMaxPartials)
                        break;
                }
            }

            if (cleanPeaks.empty())
            {
                frag.rootHz = 261.6256f;
                frag.numPartials = 1;
                frag.partials[0].freqRatio = 1.0f;
                frag.partials[0].ampL.fill (0.6f);
                frag.partials[0].ampR.fill (0.6f);
                frag.cloudY = 0.5f;
                frag.colour = juce::Colour::fromHSV (0.5f, 0.72f, 0.92f, 1.0f);
                return frag;
            }

            // Deteccion de fundamental robusta: YIN + validacion espectral sin falsos subarmonicos
            float yinConf = 0.0f;
            const float yinHz = detectPitchYin (yinMono.data(), (int) yinMono.size(), sampleRate, yinConf);

            float maxPeakPower = cleanPeaks[0].power;
            auto hasEnergyNear = [&] (float hz) -> float
            {
                float bestP = 0.0f;
                for (const auto& pk : cleanPeaks)
                    if (std::abs (pk.hz - hz) < std::max (22.0f, 0.06f * hz))
                        bestP = std::max (bestP, pk.power);
                return bestP;
            };

            float bestF0 = cleanPeaks[0].hz;
            if (yinConf > 0.55f && hasEnergyNear (yinHz) > maxPeakPower * 0.06f)
            {
                bestF0 = yinHz;
                // Afinamos al pico espectral exacto mas cercano si coincide dentro de 5%
                for (const auto& pk : cleanPeaks)
                {
                    if (std::abs (pk.hz - yinHz) < 0.05f * yinHz)
                    {
                        bestF0 = pk.hz;
                        break;
                    }
                }
            }
            else
            {
                float bestScore = -1.0f;
                const int numEval = std::min (12, (int) cleanPeaks.size());
                for (int c = 0; c < numEval; ++c)
                {
                    for (int div = 1; div <= 3; ++div)
                    {
                        const float fCand = cleanPeaks[(size_t) c].hz / static_cast<float> (div);
                        if (fCand < 55.0f || fCand > 1100.0f)
                            continue;
                        // Exige presencia real de energia en la fundamental candidata para no inventar subarmonicos
                        if (div > 1 && hasEnergyNear (fCand) < cleanPeaks[(size_t) c].power * 0.16f)
                            continue;

                        float score = 0.0f;
                        for (const auto& pk : cleanPeaks)
                        {
                            const float ratio = pk.hz / fCand;
                            const float nearestH = std::round (ratio);
                            if (nearestH >= 1.0f && nearestH <= 16.0f)
                            {
                                const float err = std::abs (ratio - nearestH) / nearestH;
                                if (err < 0.035f)
                                    score += std::sqrt (pk.power) * (1.0f / (0.65f + 0.28f * nearestH));
                            }
                        }
                        if (score > bestScore)
                        {
                            bestScore = score;
                            bestF0 = fCand;
                        }
                    }
                }
            }

            while (bestF0 < 50.0f)   bestF0 *= 2.0f;
            while (bestF0 > 1200.0f) bestF0 *= 0.5f;
            frag.rootHz = bestF0;

            // Descartamos sub-ruido muy por debajo de la tónica para mantener limpio el rango de ratios
            cleanPeaks.erase (std::remove_if (cleanPeaks.begin(), cleanPeaks.end(),
                                              [bestF0] (const RawPeak& pk) { return pk.hz < bestF0 * 0.48f; }),
                              cleanPeaks.end());
            if (cleanPeaks.empty())
                cleanPeaks.push_back (peaks[0]);

            // Parcial #0: la fundamental mas fuerte cercana a bestF0 (para que DETAIL=0 quede una senoidal pura afinada)
            int fundIdx = 0;
            float bestFundSalience = -1.0f;
            for (int i = 0; i < (int) cleanPeaks.size(); ++i)
            {
                const float r = cleanPeaks[(size_t) i].hz / bestF0;
                const float near1 = std::exp (-12.0f * (r - 1.0f) * (r - 1.0f));
                const float sal = std::sqrt (cleanPeaks[(size_t) i].power) * (0.15f + 2.0f * near1);
                if (sal > bestFundSalience)
                {
                    bestFundSalience = sal;
                    fundIdx = i;
                }
            }
            if (fundIdx != 0)
                std::swap (cleanPeaks[0], cleanPeaks[(size_t) fundIdx]);

            // Orden del resto por relevancia perceptual
            if (cleanPeaks.size() > 2)
            {
                std::sort (cleanPeaks.begin() + 1, cleanPeaks.end(), [] (const RawPeak& a, const RawPeak& b)
                {
                    const float sA = std::sqrt (a.power) / (1.0f + 0.00012f * a.hz);
                    const float sB = std::sqrt (b.power) / (1.0f + 0.00012f * b.hz);
                    return sA > sB;
                });
            }

            frag.numPartials = std::min (kMaxPartials, (int) cleanPeaks.size());

            std::array<float, kNumSubFrames> frameEnergy {};
            for (int p = 0; p < frag.numPartials; ++p)
            {
                const auto& pk = cleanPeaks[(size_t) p];
                frag.partials[(size_t) p].freqRatio = (p == 0 && std::abs (pk.hz / bestF0 - 1.0f) < 0.08f)
                                                    ? 1.0f
                                                    : std::clamp (pk.hz / bestF0, 0.5f, 90.0f);

                const int b0 = std::max (1, pk.bin - 1);
                const int b1 = std::min (kHalf - 1, pk.bin + 1);
                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    float eL = 0.0f, eR = 0.0f;
                    for (int b = b0; b <= b1; ++b)
                    {
                        const float vL = magL[(size_t) f][(size_t) b];
                        const float vR = magR[(size_t) f][(size_t) b];
                        eL += vL * vL;
                        eR += vR * vR;
                    }
                    const float aL = std::sqrt (eL);
                    const float aR = std::sqrt (eR);
                    frag.partials[(size_t) p].ampL[(size_t) f] = aL;
                    frag.partials[(size_t) p].ampR[(size_t) f] = aR;
                    frameEnergy[(size_t) f] += 0.5f * (aL * aL + aR * aR);
                }
            }

            // Suavizado temporal suave y nivelacion RMS para evitar tremolo / wha-wha
            for (int p = 0; p < frag.numPartials; ++p)
            {
                auto origL = frag.partials[(size_t) p].ampL;
                auto origR = frag.partials[(size_t) p].ampR;
                float meanL = 0.0f, meanR = 0.0f;
                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    meanL += origL[(size_t) f];
                    meanR += origR[(size_t) f];
                }
                meanL *= invFrames;
                meanR *= invFrames;

                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    const int fPrev = std::max (0, f - 1);
                    const int fNext = std::min (kNumSubFrames - 1, f + 1);
                    const float smL = 0.25f * origL[(size_t) fPrev] + 0.5f * origL[(size_t) f] + 0.25f * origL[(size_t) fNext];
                    const float smR = 0.25f * origR[(size_t) fPrev] + 0.5f * origR[(size_t) f] + 0.25f * origR[(size_t) fNext];
                    // Mezcla 60% nucleo estable + 40% micro-evolucion organica (vida sin wha-wha)
                    frag.partials[(size_t) p].ampL[(size_t) f] = 0.60f * meanL + 0.40f * smL;
                    frag.partials[(size_t) p].ampR[(size_t) f] = 0.60f * meanR + 0.40f * smR;
                }
            }

            float meanE = 0.0f;
            for (float e : frameEnergy)
                meanE += e;
            meanE = std::max (1.0e-12f, meanE * invFrames);
            const float globalNorm = 0.35f / std::sqrt (meanE);

            for (int f = 0; f < kNumSubFrames; ++f)
            {
                const float fRms = std::sqrt (std::max (1.0e-12f, frameEnergy[(size_t) f]));
                const float ratioE = std::sqrt (meanE) / fRms;
                const float frameGain = globalNorm * std::clamp (ratioE, 0.7f, 1.4f);
                for (int p = 0; p < frag.numPartials; ++p)
                {
                    frag.partials[(size_t) p].ampL[(size_t) f] *= frameGain;
                    frag.partials[(size_t) p].ampR[(size_t) f] *= frameGain;
                }
            }

            float weightedLogFreq = 0.0f;
            float totalAmp = 1.0e-9f;
            for (int p = 0; p < frag.numPartials; ++p)
            {
                const float a = 0.5f * (frag.partials[(size_t) p].ampL[0] + frag.partials[(size_t) p].ampR[0]);
                weightedLogFreq += a * std::log2 (std::max (0.25f, frag.partials[(size_t) p].freqRatio));
                totalAmp += a;
            }
            const float centroidNorm = std::clamp ((weightedLogFreq / totalAmp) / 4.2f, 0.0f, 1.0f);
            frag.cloudY = std::clamp (0.12f + 0.76f * (1.0f - centroidNorm), 0.06f, 0.94f);

            const float hue = std::fmod (0.55f + 0.42f * centroidNorm + 0.25f * frag.cloudX, 1.0f);
            frag.colour = juce::Colour::fromHSV (hue, 0.78f, 0.94f, 1.0f);

            return frag;
        }

        inline std::shared_ptr<const BakedNode> bakeNode (const TimelineNode& node)
        {
            auto baked = std::make_shared<BakedNode>();
            baked->timelinePos = node.timelinePos;
            baked->level       = std::clamp (node.level, 0.0f, 1.5f);
            baked->pitchSemis  = std::clamp (node.pitchSemis, -24.0f, 24.0f);
            baked->noiseAmt    = std::clamp (node.noise, 0.0f, 1.0f);
            baked->organicAmt  = std::clamp (node.organic, 0.0f, 1.0f);
            baked->straighten  = std::clamp (node.straighten, 0.0f, 1.0f);

            const float panAngle = (std::clamp (node.pan, -1.0f, 1.0f) + 1.0f) * 0.25f * kPiF;
            baked->panL = std::cos (panAngle) * 1.41421356f;
            baked->panR = std::sin (panAngle) * 1.41421356f;

            const auto& frag = node.sourceFrag;
            const int M = std::max (1, frag.numPartials);

            const float detailCurve = std::pow (std::clamp (node.detail, 0.0f, 1.0f), 1.35f);
            const float activeCount = 1.0f + detailCurve * static_cast<float> (M - 1);

            const float straight     = baked->straighten;
            const float straightSnap = straight * std::sqrt (straight);
            const float org          = baked->organicAmt;
            const float noiseMix     = baked->noiseAmt;

            struct PrepPartial
            {
                float ratio  = 1.0f;
                float avgL   = 0.0f;
                float avgR   = 0.0f;
                float phaseL = 0.0f;
                float phaseR = 0.0f;
                std::array<float, kBakeFrames> frameL {};
                std::array<float, kBakeFrames> frameR {};
            };
            std::vector<PrepPartial> prepped ((size_t) M);

            float fundMean = 0.0f;
            for (int s = 0; s < kNumSubFrames; ++s)
                fundMean += 0.5f * (frag.partials[0].ampL[(size_t) s] + frag.partials[0].ampR[(size_t) s]);
            fundMean = std::max (1.0e-5f, fundMean / static_cast<float> (kNumSubFrames));
            const float boostPureSine = 1.0f + (1.0f - detailCurve) * std::max (0.0f, (0.35f / fundMean) - 1.0f) * 0.65f;

            for (int p = 0; p < M; ++p)
            {
                const float weight = (p == 0) ? 1.0f : std::clamp (activeCount - static_cast<float> (p), 0.0f, 1.0f);
                if (weight <= 1.0e-5f)
                    continue;

                const auto& src = frag.partials[(size_t) p];
                auto& dst = prepped[(size_t) p];

                const float snapped = snapMusicalRatio (src.freqRatio);
                dst.ratio = src.freqRatio + (snapped - src.freqRatio) * straightSnap;

                float sumL = 0.0f, sumR = 0.0f;
                for (int s = 0; s < kNumSubFrames; ++s)
                {
                    sumL += src.ampL[(size_t) s];
                    sumR += src.ampR[(size_t) s];
                }
                dst.avgL = sumL / static_cast<float> (kNumSubFrames);
                dst.avgR = sumR / static_cast<float> (kNumSubFrames);

                const uint32_t seedBase = static_cast<uint32_t> ((frag.id * 977 + p * 131) & 0x7fffffff);
                const float randL = (hashFloat01 (seedBase + 11u) * 2.0f - 1.0f) * kPiF;
                const float randR = (hashFloat01 (seedBase + 53u) * 2.0f - 1.0f) * kPiF;
                const float phaseSpread = (p == 0) ? (0.12f * org) : org;
                dst.phaseL = randL * phaseSpread;
                dst.phaseR = randR * phaseSpread;

                for (int bf = 0; bf < kBakeFrames; ++bf)
                {
                    const float u = 0.5f * (1.0f - std::cos (kTwoPiF * static_cast<float> (bf) / static_cast<float> (kBakeFrames)))
                                    * static_cast<float> (kNumSubFrames - 1);
                    const int s0 = std::clamp (static_cast<int> (std::floor (u)), 0, kNumSubFrames - 1);
                    const int s1 = std::min (kNumSubFrames - 1, s0 + 1);
                    const float sf = u - static_cast<float> (s0);

                    float aL = src.ampL[(size_t) s0] + (src.ampL[(size_t) s1] - src.ampL[(size_t) s0]) * sf;
                    float aR = src.ampR[(size_t) s0] + (src.ampR[(size_t) s1] - src.ampR[(size_t) s0]) * sf;

                    aL = aL + (dst.avgL - aL) * straight;
                    aR = aR + (dst.avgR - aR) * straight;

                    if (straight > 0.001f && p > 0)
                    {
                        const float flatL = std::pow (std::max (1.0e-6f, aL), 1.0f - 0.52f * straight) * std::pow (fundMean, 0.52f * straight);
                        const float flatR = std::pow (std::max (1.0e-6f, aR), 1.0f - 0.52f * straight) * std::pow (fundMean, 0.52f * straight);
                        aL = aL + (flatL - aL) * straight;
                        aR = aR + (flatR - aR) * straight;
                    }

                    const float gainMult = weight * (p == 0 ? boostPureSine : 1.0f);
                    dst.frameL[(size_t) bf] = aL * gainMult;
                    dst.frameR[(size_t) bf] = aR * gainMult;
                }
            }

            // Bandas para ruido afinado (NOISE): normalizadas exactamente en energia L/R
            struct BandCand { float ratio; float wL; float wR; float e; };
            std::vector<BandCand> bandCands;
            bandCands.reserve ((size_t) M);
            for (int p = 0; p < M; ++p)
            {
                const float w = (p == 0) ? 1.0f : std::clamp (activeCount - static_cast<float> (p), 0.0f, 1.0f);
                if (w <= 1.0e-4f)
                    continue;
                const float wL = prepped[(size_t) p].frameL[0];
                const float wR = prepped[(size_t) p].frameR[0];
                bandCands.push_back ({ prepped[(size_t) p].ratio, wL, wR, 0.5f * (wL * wL + wR * wR) });
            }
            std::sort (bandCands.begin(), bandCands.end(), [] (const BandCand& a, const BandCand& b) { return a.e > b.e; });
            baked->numNoiseBands = std::min (kMaxNoiseBands, (int) bandCands.size());
            float bandEnergy = 0.0f;
            for (int i = 0; i < baked->numNoiseBands; ++i)
                bandEnergy += bandCands[(size_t) i].e;
            const float bandNorm = (bandEnergy > 1.0e-9f) ? (1.0f / std::sqrt (bandEnergy)) : 1.0f;
            for (int i = 0; i < baked->numNoiseBands; ++i)
            {
                baked->noiseBands[(size_t) i].ratio   = bandCands[(size_t) i].ratio;
                baked->noiseBands[(size_t) i].weightL = bandCands[(size_t) i].wL * bandNorm;
                baked->noiseBands[(size_t) i].weightR = bandCands[(size_t) i].wR * bandNorm;
            }

            // Horneado de los 6 niveles Mip via IFFT real-compleja
            static constexpr int   kMipSizes[kMipLevels]  = { 16384, 8192, 4096, 2048, 1024, 512 };
            static constexpr float kRatioCaps[kMipLevels] = { 96.0f, 48.0f, 24.0f, 12.0f, 6.0f, 3.0f };

            std::vector<float> specReL (kTopTableSize), specImL (kTopTableSize);
            std::vector<float> specReR (kTopTableSize), specImR (kTopTableSize);

            // Dispersion espectral dentro de la propia tabla cuando NOISE > 0 para transformar el grano desde dentro
            const int   spreadRadius = (noiseMix > 0.02f) ? std::clamp (static_cast<int> (1.0f + noiseMix * 7.0f), 1, 8) : 0;
            const float centerKeep   = 1.0f - 0.85f * noiseMix;
            const float sideKeep     = noiseMix * 0.85f;

            for (int mip = 0; mip < kMipLevels; ++mip)
            {
                const int N = kMipSizes[mip];
                const float ratioCap = kRatioCaps[mip];
                const int maxBin = (N / 2) - 2;

                auto& dstMip = baked->mips[(size_t) mip];
                dstMip.size = N;
                dstMip.left.assign  ((size_t) kBakeFrames * (size_t) N, 0.0f);
                dstMip.right.assign ((size_t) kBakeFrames * (size_t) N, 0.0f);

                const float scaleN = 0.5f * static_cast<float> (N);

                for (int bf = 0; bf < kBakeFrames; ++bf)
                {
                    std::fill (specReL.begin(), specReL.begin() + N, 0.0f);
                    std::fill (specImL.begin(), specImL.begin() + N, 0.0f);
                    std::fill (specReR.begin(), specReR.begin() + N, 0.0f);
                    std::fill (specImR.begin(), specImR.begin() + N, 0.0f);

                    const float frameAng = kTwoPiF * static_cast<float> (bf) / static_cast<float> (kBakeFrames);

                    auto addBin = [&] (int binIdx, float ampL, float ampR, float phL, float phR)
                    {
                        if (binIdx < 1 || binIdx > maxBin)
                            return;
                        const float cL = scaleN * ampL * std::cos (phL);
                        const float sL = scaleN * ampL * std::sin (phL);
                        const float cR = scaleN * ampR * std::cos (phR);
                        const float sR = scaleN * ampR * std::sin (phR);

                        specReL[(size_t) binIdx]     += cL;
                        specImL[(size_t) binIdx]     += sL;
                        specReL[(size_t) (N - binIdx)] += cL;
                        specImL[(size_t) (N - binIdx)] -= sL;

                        specReR[(size_t) binIdx]     += cR;
                        specImR[(size_t) binIdx]     += sR;
                        specReR[(size_t) (N - binIdx)] += cR;
                        specImR[(size_t) (N - binIdx)] -= sR;
                    };

                    for (int p = 0; p < M; ++p)
                    {
                        const auto& pr = prepped[(size_t) p];
                        if (pr.ratio > ratioCap)
                            continue;

                        const float aL = pr.frameL[(size_t) bf];
                        const float aR = pr.frameR[(size_t) bf];
                        if (aL <= 1.0e-6f && aR <= 1.0e-6f)
                            continue;

                        const int bin = std::clamp (static_cast<int> (std::lround (pr.ratio * static_cast<float> (kBaseCycles))),
                                                    1, maxBin);

                        const float rot = (p > 0 && org > 0.005f) ? org * 0.25f * std::sin (frameAng + static_cast<float> (p) * 1.1f) : 0.0f;
                        const float phL = pr.phaseL + rot;
                        const float phR = pr.phaseR - rot;

                        addBin (bin, aL * centerKeep, aR * centerKeep, phL, phR);

                        if (spreadRadius > 0)
                        {
                            const float sideAmpScale = sideKeep / std::sqrt (static_cast<float> (spreadRadius * 2));
                            for (int d = -spreadRadius; d <= spreadRadius; ++d)
                            {
                                if (d == 0)
                                    continue;
                                const int sb = bin + d;
                                if (sb < 1 || sb > maxBin)
                                    continue;
                                const float envW = std::exp (-1.6f * static_cast<float> (d * d) / static_cast<float> (spreadRadius * spreadRadius));
                                const uint32_t sSeed = static_cast<uint32_t> (mip * 997 + bf * 193 + p * 37 + (d + 16) * 7);
                                const float nPhL = (hashFloat01 (sSeed + 1u) * 2.0f - 1.0f) * kPiF;
                                const float nPhR = (hashFloat01 (sSeed + 9u) * 2.0f - 1.0f) * kPiF;
                                addBin (sb, aL * sideAmpScale * envW, aR * sideAmpScale * envW, nPhL, nPhR);
                            }
                        }
                    }

                    fftInPlace (specReL.data(), specImL.data(), N, true);
                    fftInPlace (specReR.data(), specImR.data(), N, true);

                    std::copy (specReL.begin(), specReL.begin() + N, dstMip.left.begin()  + (size_t) bf * (size_t) N);
                    std::copy (specReR.begin(), specReR.begin() + N, dstMip.right.begin() + (size_t) bf * (size_t) N);
                }
            }

            double energySum = 0.0;
            const auto& m0 = baked->mips[0];
            const size_t totalFloats = m0.left.size();
            for (size_t i = 0; i < totalFloats; ++i)
            {
                const double l = static_cast<double> (m0.left[i]);
                const double r = static_cast<double> (m0.right[i]);
                energySum += 0.5 * (l * l + r * r);
            }
            const double rms = std::sqrt (energySum / static_cast<double> (std::max<size_t> (1, totalFloats)));
            if (rms > 1.0e-6)
            {
                const float normGain = static_cast<float> (0.32 / rms);
                for (auto& mip : baked->mips)
                {
                    for (float& v : mip.left)  v *= normGain;
                    for (float& v : mip.right) v *= normGain;
                }
            }

            return baked;
        }
    } // namespace detail_dsp

    // =========================================================================
    //  Oscilador por voz (MipTables + Chorus Dimensional + Ruido Afinado RMS-Matched)
    // =========================================================================
    class FrakmentsOscillator
    {
    public:
        void prepare (double sr) noexcept
        {
            sampleRate = (sr > 1000.0) ? sr : 44100.0;
            reset (0.0f);
        }

        void reset (float startPhase01) noexcept
        {
            wavePhase   = static_cast<double> (startPhase01) * static_cast<double> (kBaseCycles);
            chorusPhase = wavePhase + 1.37;
            framePhase  = 0.0;
            chorusLfo   = 0.0;
            smoothPos   = 0.5f;
            posInit     = false;
            ctlCounter  = 0;
            rngL = 0x12345678u;
            rngR = 0x9abcdef1u;
            for (auto& r : resonatorsL) r.reset();
            for (auto& r : resonatorsR) r.reset();
        }

        void processStereoSample (const Snapshot* snap, float pos01, double dt, double seed,
                                  float decaySec, float& outL, float& outR) noexcept
        {
            outL = 0.0f;
            outR = 0.0f;

            if (snap == nullptr || snap->nodes.empty() || dt <= 0.0)
                return;

            const auto& nodes = snap->nodes;
            const int numNodes = static_cast<int> (nodes.size());

            if (! posInit)
            {
                smoothPos = pos01;
                posInit = true;
            }
            else
            {
                const float tau = std::max (0.004f, decaySec * 0.25f);
                const float coef = 1.0f - std::exp (-1.0f / (tau * static_cast<float> (sampleRate)));
                smoothPos += (pos01 - smoothPos) * coef;
            }

            int idxA = 0;
            int idxB = 0;
            float morph = 0.0f;

            if (numNodes > 1)
            {
                if (smoothPos <= nodes[0]->timelinePos)
                {
                    idxA = idxB = 0;
                }
                else if (smoothPos >= nodes[(size_t) (numNodes - 1)]->timelinePos)
                {
                    idxA = idxB = numNodes - 1;
                }
                else
                {
                    for (int i = 0; i < numNodes - 1; ++i)
                    {
                        const float pA = nodes[(size_t) i]->timelinePos;
                        const float pB = nodes[(size_t) (i + 1)]->timelinePos;
                        if (smoothPos >= pA && smoothPos <= pB)
                        {
                            idxA = i;
                            idxB = i + 1;
                            const float span = std::max (1.0e-5f, pB - pA);
                            morph = (smoothPos - pA) / span;
                            break;
                        }
                    }
                }
            }

            const BakedNode* nA = nodes[(size_t) idxA].get();
            const BakedNode* nB = nodes[(size_t) idxB].get();

            const float pitchSemis = nA->pitchSemis + (nB->pitchSemis - nA->pitchSemis) * morph;
            const double dtEff = std::min (0.48, dt * std::exp2 (static_cast<double> (pitchSemis) / 12.0));

            const float straightEff = nA->straighten + (nB->straighten - nA->straighten) * morph;
            const float orgEff      = nA->organicAmt + (nB->organicAmt - nA->organicAmt) * morph;
            const float noiseEff    = nA->noiseAmt   + (nB->noiseAmt   - nA->noiseAmt)   * morph;

            const float mipFloat = std::clamp (static_cast<float> (std::log2 (std::max (1.0e-5, dtEff) / 0.0046)),
                                               0.0f, static_cast<float> (kMipLevels - 1));
            const int mip0 = std::clamp (static_cast<int> (mipFloat), 0, kMipLevels - 1);
            const int mip1 = std::min (kMipLevels - 1, mip0 + 1);
            const float mipFrac = mipFloat - static_cast<float> (mip0);

            // Evolucion suave natural del grano sin efecto wha-wha
            const double frameHz = (0.58 + 0.18 * seed) * (1.0 - 0.65 * static_cast<double> (straightEff));
            framePhase += frameHz / sampleRate;
            if (framePhase >= 1.0)
                framePhase -= std::floor (framePhase);

            const float fPos = static_cast<float> (framePhase) * static_cast<float> (kBakeFrames);
            const int f0 = static_cast<int> (fPos) % kBakeFrames;
            const int f1 = (f0 + 1) % kBakeFrames;
            const float fFrac = fPos - std::floor (fPos);

            const float phaseNorm = static_cast<float> (wavePhase / static_cast<double> (kBaseCycles));

            float aL = 0.0f, aR = 0.0f;
            readNodeStereo (*nA, mip0, mip1, mipFrac, f0, f1, fFrac, phaseNorm, aL, aR);

            float bL = aL, bR = aR;
            if (idxB != idxA && morph > 1.0e-4f)
                readNodeStereo (*nB, mip0, mip1, mipFrac, f0, f1, fFrac, phaseNorm, bL, bR);

            float dryL = aL + (bL - aL) * morph;
            float dryR = aR + (bR - aR) * morph;

            if (orgEff > 0.005f)
            {
                chorusLfo += 0.32 / sampleRate;
                if (chorusLfo >= 1.0) chorusLfo -= 1.0;

                const double detuneRatio = std::exp2 ((static_cast<double> (orgEff) * 0.045) / 12.0);
                const float lfoMod = static_cast<float> (std::sin (chorusLfo * static_cast<double> (kTwoPiF))) * 0.012f * orgEff;
                const float chNormL = wrap01 (static_cast<float> (chorusPhase / static_cast<double> (kBaseCycles)) + lfoMod);
                const float chNormR = wrap01 (static_cast<float> (chorusPhase / static_cast<double> (kBaseCycles)) - lfoMod + 0.27f * orgEff);

                float cAL = 0.0f, cAR = 0.0f;
                readNodeStereoSeparate (*nA, mip0, mip1, mipFrac, f0, f1, fFrac, chNormL, chNormR, cAL, cAR);
                float cBL = cAL, cBR = cAR;
                if (idxB != idxA && morph > 1.0e-4f)
                    readNodeStereoSeparate (*nB, mip0, mip1, mipFrac, f0, f1, fFrac, chNormL, chNormR, cBL, cBR);

                const float chL = cAL + (cBL - cAL) * morph;
                const float chR = cAR + (cBR - cAR) * morph;

                const float mix = orgEff * 0.48f;
                dryL = dryL * (1.0f - 0.22f * orgEff) + (chL * 0.85f + chR * 0.15f) * mix;
                dryR = dryR * (1.0f - 0.22f * orgEff) + (chR * 0.85f + chL * 0.15f) * mix;

                chorusPhase += dtEff * detuneRatio;
                if (chorusPhase >= static_cast<double> (kBaseCycles))
                    chorusPhase -= static_cast<double> (kBaseCycles);
            }

            if (noiseEff > 0.002f)
            {
                const float tableGain = std::cos (noiseEff * 0.5f * kPiF);
                const float resGain   = std::sin (noiseEff * 0.5f * kPiF);

                float nL = 0.0f, nR = 0.0f;
                processTunedNoise (*nA, *nB, morph, static_cast<float> (dtEff * sampleRate), noiseEff, nL, nR);

                dryL = dryL * tableGain + nL * resGain;
                dryR = dryR * tableGain + nR * resGain;
            }

            const float lvl = nA->level + (nB->level - nA->level) * morph;
            const float pL  = nA->panL  + (nB->panL  - nA->panL)  * morph;
            const float pR  = nA->panR  + (nB->panR  - nA->panR)  * morph;

            outL = dryL * lvl * pL;
            outR = dryR * lvl * pR;

            wavePhase += dtEff;
            if (wavePhase >= static_cast<double> (kBaseCycles))
                wavePhase -= static_cast<double> (kBaseCycles);
        }

    private:
        struct SvfBand
        {
            float ic1 = 0.0f, ic2 = 0.0f;
            float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f, normGain = 0.0f;

            void reset() noexcept { ic1 = ic2 = a1 = a2 = a3 = normGain = 0.0f; }

            void update (float fc, float q, float sr) noexcept
            {
                const float fClamp = std::clamp (fc / sr, 0.0004f, 0.44f);
                const float g = std::tan (kPiF * fClamp);
                const float k = 1.0f / std::max (1.0f, q);
                a1 = 1.0f / (1.0f + g * (g + k));
                a2 = g * a1;
                a3 = g * a2;

                // Compensacion exacta de RMS para ruido blanco (0.57735) igualando el nivel tonal (0.32 RMS)
                const float bwRatio = std::max (1.0e-5f, kPiF * (fClamp * sr) / (q * sr));
                const float outRmsUnity = 0.57735f * std::sqrt (bwRatio);
                normGain = k * (0.32f / std::max (1.0e-4f, outRmsUnity));
            }

            float process (float x) noexcept
            {
                const float v3 = x - ic2;
                const float v1 = a1 * ic1 + a2 * v3;
                const float v2 = ic2 + a2 * ic1 + a3 * v3;
                ic1 = 2.0f * v1 - ic1;
                ic2 = 2.0f * v2 - ic2;
                return v1 * normGain;
            }
        };

        static float wrap01 (float x) noexcept
        {
            x -= std::floor (x);
            return (x < 0.0f) ? (x + 1.0f) : x;
        }

        static float readTableLinear (const float* ptr, int size, float phase01) noexcept
        {
            const float pos = phase01 * static_cast<float> (size);
            const int i0 = static_cast<int> (pos) & (size - 1);
            const int i1 = (i0 + 1) & (size - 1);
            const float frac = pos - std::floor (pos);
            return ptr[i0] + (ptr[i1] - ptr[i0]) * frac;
        }

        static void readNodeStereo (const BakedNode& n, int mip0, int mip1, float mipFrac,
                                    int f0, int f1, float fFrac, float phaseNorm,
                                    float& outL, float& outR) noexcept
        {
            const int s0 = n.mips[(size_t) mip0].size;
            const float l0 = readTableLinear (n.framePtrL (mip0, f0), s0, phaseNorm)
                           + (readTableLinear (n.framePtrL (mip0, f1), s0, phaseNorm) - readTableLinear (n.framePtrL (mip0, f0), s0, phaseNorm)) * fFrac;
            const float r0 = readTableLinear (n.framePtrR (mip0, f0), s0, phaseNorm)
                           + (readTableLinear (n.framePtrR (mip0, f1), s0, phaseNorm) - readTableLinear (n.framePtrR (mip0, f0), s0, phaseNorm)) * fFrac;

            if (mip1 == mip0 || mipFrac <= 1.0e-4f)
            {
                outL = l0;
                outR = r0;
                return;
            }

            const int s1 = n.mips[(size_t) mip1].size;
            const float l1 = readTableLinear (n.framePtrL (mip1, f0), s1, phaseNorm)
                           + (readTableLinear (n.framePtrL (mip1, f1), s1, phaseNorm) - readTableLinear (n.framePtrL (mip1, f0), s1, phaseNorm)) * fFrac;
            const float r1 = readTableLinear (n.framePtrR (mip1, f0), s1, phaseNorm)
                           + (readTableLinear (n.framePtrR (mip1, f1), s1, phaseNorm) - readTableLinear (n.framePtrR (mip1, f0), s1, phaseNorm)) * fFrac;

            outL = l0 + (l1 - l0) * mipFrac;
            outR = r0 + (r1 - r0) * mipFrac;
        }

        static void readNodeStereoSeparate (const BakedNode& n, int mip0, int mip1, float mipFrac,
                                            int f0, int f1, float fFrac, float phL, float phR,
                                            float& outL, float& outR) noexcept
        {
            const int s0 = n.mips[(size_t) mip0].size;
            const float l0 = readTableLinear (n.framePtrL (mip0, f0), s0, phL)
                           + (readTableLinear (n.framePtrL (mip0, f1), s0, phL) - readTableLinear (n.framePtrL (mip0, f0), s0, phL)) * fFrac;
            const float r0 = readTableLinear (n.framePtrR (mip0, f0), s0, phR)
                           + (readTableLinear (n.framePtrR (mip0, f1), s0, phR) - readTableLinear (n.framePtrR (mip0, f0), s0, phR)) * fFrac;

            if (mip1 == mip0 || mipFrac <= 1.0e-4f)
            {
                outL = l0;
                outR = r0;
                return;
            }

            const int s1 = n.mips[(size_t) mip1].size;
            const float l1 = readTableLinear (n.framePtrL (mip1, f0), s1, phL)
                           + (readTableLinear (n.framePtrL (mip1, f1), s1, phL) - readTableLinear (n.framePtrL (mip1, f0), s1, phL)) * fFrac;
            const float r1 = readTableLinear (n.framePtrR (mip1, f0), s1, phR)
                           + (readTableLinear (n.framePtrR (mip1, f1), s1, phR) - readTableLinear (n.framePtrR (mip1, f0), s1, phR)) * fFrac;

            outL = l0 + (l1 - l0) * mipFrac;
            outR = r0 + (r1 - r0) * mipFrac;
        }

        static float nextWhite (uint32_t& state) noexcept
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return static_cast<float> (static_cast<int32_t> (state)) * 4.65661287e-10f;
        }

        void processTunedNoise (const BakedNode& nA, const BakedNode& nB, float morph,
                                float fundHz, float noiseEff, float& outL, float& outR) noexcept
        {
            const int count = std::max (nA.numNoiseBands, nB.numNoiseBands);
            if (count <= 0)
                return;

            const float sr = static_cast<float> (sampleRate);
            const float q  = 42.0f - 18.0f * noiseEff;

            if (ctlCounter-- <= 0)
            {
                ctlCounter = 15;
                for (int i = 0; i < count; ++i)
                {
                    const float rA = (i < nA.numNoiseBands) ? nA.noiseBands[(size_t) i].ratio : nB.noiseBands[(size_t) i].ratio;
                    const float rB = (i < nB.numNoiseBands) ? nB.noiseBands[(size_t) i].ratio : nA.noiseBands[(size_t) i].ratio;
                    const float r  = rA + (rB - rA) * morph;
                    const float fc = std::clamp (fundHz * r, 35.0f, 0.43f * sr);
                    resonatorsL[(size_t) i].update (fc, q, sr);
                    resonatorsR[(size_t) i].update (fc, q, sr);
                }
            }

            const float wL = nextWhite (rngL);
            const float wR = nextWhite (rngR);

            float sumL = 0.0f, sumR = 0.0f;
            for (int i = 0; i < count; ++i)
            {
                const float gLA = (i < nA.numNoiseBands) ? nA.noiseBands[(size_t) i].weightL : 0.0f;
                const float gLB = (i < nB.numNoiseBands) ? nB.noiseBands[(size_t) i].weightL : 0.0f;
                const float gRA = (i < nA.numNoiseBands) ? nA.noiseBands[(size_t) i].weightR : 0.0f;
                const float gRB = (i < nB.numNoiseBands) ? nB.noiseBands[(size_t) i].weightR : 0.0f;

                const float wBandL = gLA + (gLB - gLA) * morph;
                const float wBandR = gRA + (gRB - gRA) * morph;

                sumL += resonatorsL[(size_t) i].process (wL) * wBandL;
                sumR += resonatorsR[(size_t) i].process (wR) * wBandR;
            }

            outL = sumL;
            outR = sumR;
        }

        double sampleRate = 44100.0;
        double wavePhase = 0.0;
        double chorusPhase = 0.0;
        double framePhase = 0.0;
        double chorusLfo = 0.0;
        float smoothPos = 0.5f;
        bool posInit = false;
        int ctlCounter = 0;
        uint32_t rngL = 0x12345678u;
        uint32_t rngR = 0x9abcdef1u;
        std::array<SvfBand, kMaxNoiseBands> resonatorsL {};
        std::array<SvfBand, kMaxNoiseBands> resonatorsR {};
    };

    // =========================================================================
    //  Reproductor de preescucha (preview al hacer clic en los orbes de la nube)
    // =========================================================================
    class FrakmentsPreviewPlayer
    {
    public:
        void prepare (double sr)
        {
            sampleRate = (sr > 1000.0) ? sr : 44100.0;
            osc.prepare (sampleRate);
        }

        void trigger (const Fragment& frag)
        {
            TimelineNode tmp;
            tmp.timelinePos = 0.5f;
            tmp.level       = 1.0f;
            tmp.pitchSemis  = 0.0f;
            tmp.pan         = 0.0f;
            tmp.straighten  = 0.0f;
            tmp.detail      = 1.0f;
            tmp.noise       = 0.0f;
            tmp.organic     = 1.0f;
            tmp.sourceFrag  = frag;

            auto snap = std::make_shared<Snapshot>();
            snap->nodes.push_back (detail_dsp::bakeNode (tmp));

            const juce::SpinLock::ScopedLockType sl (lock);
            activeSnapshot = std::move (snap);
            triggerDt = 261.6256 / sampleRate;
            held = true;
            env = std::max (env, 0.001f);
            osc.reset (0.0f);
        }

        void release()
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            held = false;
        }

        void process (juce::AudioBuffer<float>& buffer)
        {
            std::shared_ptr<const Snapshot> snap;
            bool isHeld = false;
            double dt = 0.0;
            {
                const juce::SpinLock::ScopedLockType sl (lock);
                snap = activeSnapshot;
                isHeld = held;
                dt = triggerDt;
            }

            if (snap == nullptr || (! isHeld && env <= 1.0e-5f))
                return;

            const int numSamples = buffer.getNumSamples();
            float* outL = buffer.getWritePointer (0);
            float* outR = (buffer.getNumChannels() > 1) ? buffer.getWritePointer (1) : nullptr;

            const float atkStep = 1.0f / static_cast<float> (std::max (1.0, sampleRate * 0.015));
            const float relCoef = std::exp (-1.0f / static_cast<float> (std::max (1.0, sampleRate * 0.06)));

            for (int i = 0; i < numSamples; ++i)
            {
                if (isHeld)
                    env = std::min (1.0f, env + atkStep);
                else
                    env *= relCoef;

                if (env <= 1.0e-5f)
                {
                    env = 0.0f;
                    break;
                }

                float sL = 0.0f, sR = 0.0f;
                osc.processStereoSample (snap.get(), 0.5f, dt, 0.35, 0.1f, sL, sR);
                const float g = env * 0.35f;
                outL[i] += sL * g;
                if (outR != nullptr)
                    outR[i] += sR * g;
            }
        }

    private:
        juce::SpinLock lock;
        std::shared_ptr<const Snapshot> activeSnapshot;
        FrakmentsOscillator osc;
        double sampleRate = 44100.0;
        double triggerDt = 261.6256 / 44100.0;
        float env = 0.0f;
        bool held = false;
    };

    // =========================================================================
    //  Almacen de nube y linea temporal + guardado/carga de granos (.frkgrain)
    // =========================================================================
    class FrakmentsStore
    {
    public:
        DisplayState display;

        std::function<void (std::shared_ptr<const Snapshot>)> onSnapshotReady;
        std::function<void (const Fragment&)>                 onPreviewStart;
        std::function<void()>                                 onPreviewStop;

        static juce::File getGrainsDirectory()
        {
            auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                           .getChildFile ("DIFFRAKT")
                           .getChildFile ("Grains");
            if (! dir.exists())
                dir.createDirectory();
            return dir;
        }

        std::shared_ptr<const Snapshot> getSnapshot() const
        {
            const juce::ScopedLock sl (stateLock);
            return currentSnapshot;
        }

        juce::String getSamplePath() const
        {
            const juce::ScopedLock sl (stateLock);
            return samplePath;
        }

        juce::String getSampleName() const
        {
            const juce::ScopedLock sl (stateLock);
            return sampleName;
        }

        const std::vector<Fragment>& getCloud() const        { return cloud; }
        const std::vector<TimelineNode>& getNodes() const    { return nodes; }
        int getSelectedNodeIndex() const                     { return selectedIdx; }
        uint32_t getUiRevision() const                       { return uiRevision.load (std::memory_order_relaxed); }

        const TimelineNode* getSelectedNode() const
        {
            if (selectedIdx >= 0 && selectedIdx < (int) nodes.size())
                return &nodes[(size_t) selectedIdx];
            return nullptr;
        }

        void resetToDefault()
        {
            {
                const juce::ScopedLock sl (stateLock);
                samplePath.clear();
                sampleName.clear();
                cloud.clear();
                nodes.clear();
                bakedCache.clear();
                selectedIdx = -1;
            }
            publishSnapshot();
        }

        bool loadFromSamplerData (const SamplerData& data, const juce::String& path)
        {
            if (data.numSamples < 64 || data.ch0.empty())
                return false;

            const float* ch0 = data.ch0.data();
            const float* ch1 = (data.numChannels > 1 && (int) data.ch1.size() >= data.numSamples) ? data.ch1.data() : nullptr;

            float peak = 0.0f;
            for (int i = 0; i < data.numSamples; ++i)
            {
                peak = std::max (peak, std::abs (ch0[i]));
                if (ch1 != nullptr)
                    peak = std::max (peak, std::abs (ch1[i]));
            }
            if (peak < 1.0e-5f)
                return false;

            const float thresh = peak * 0.025f;
            int firstActive = 0;
            int lastActive  = data.numSamples - 1;
            while (firstActive < lastActive && std::abs (ch0[firstActive]) < thresh && (ch1 == nullptr || std::abs (ch1[firstActive]) < thresh))
                ++firstActive;
            while (lastActive > firstActive && std::abs (ch0[lastActive]) < thresh && (ch1 == nullptr || std::abs (ch1[lastActive]) < thresh))
                --lastActive;

            const int activeSpan = std::max (1024, lastActive - firstActive);

            std::vector<Fragment> newCloud;
            newCloud.reserve (kNumCloudGrains);
            const juce::String baseName = juce::File (path).getFileNameWithoutExtension();

            for (int g = 0; g < kNumCloudGrains; ++g)
            {
                const float xPos = (kNumCloudGrains > 1) ? (0.04f + 0.92f * static_cast<float> (g) / static_cast<float> (kNumCloudGrains - 1)) : 0.5f;
                const int center = firstActive + static_cast<int> ((static_cast<float> (g) + 0.5f) / static_cast<float> (kNumCloudGrains) * static_cast<float> (activeSpan));
                newCloud.push_back (detail_dsp::analyseFragment (ch0, ch1, data.numSamples, data.sampleRate,
                                                                 center, g, xPos, baseName + " #" + juce::String (g + 1)));
            }

            {
                const juce::ScopedLock sl (stateLock);
                samplePath = path;
                sampleName = baseName;
                cloud = std::move (newCloud);

                if (nodes.empty())
                {
                    nodes.clear();
                    bakedCache.clear();
                    populateFourLocked();
                }
                else
                {
                    for (auto& n : nodes)
                    {
                        if (n.cloudId >= 0 && ! cloud.empty())
                        {
                            const int mapped = std::clamp (n.cloudId, 0, (int) cloud.size() - 1);
                            n.sourceFrag = cloud[(size_t) mapped];
                            n.colour     = n.sourceFrag.colour;
                            n.name       = n.sourceFrag.name;
                        }
                    }
                    rebuildAllBakedLocked();
                }
            }

            publishSnapshot();
            return true;
        }

        void selectNode (int idx)
        {
            if (idx >= 0 && idx < (int) nodes.size())
            {
                selectedIdx = idx;
                uiRevision.fetch_add (1, std::memory_order_relaxed);
            }
        }

        void addNode (int cloudIdx, float timelinePos)
        {
            if (cloudIdx < 0 || cloudIdx >= (int) cloud.size())
                return;

            TimelineNode n;
            const auto& frag = cloud[(size_t) cloudIdx];
            n.cloudId     = frag.id;
            n.name        = frag.name;
            n.timelinePos = std::clamp (timelinePos, 0.0f, 1.0f);
            n.colour      = frag.colour;
            n.level       = 1.0f;
            n.pitchSemis  = 0.0f;
            n.pan         = 0.0f;
            n.straighten  = 0.0f;
            n.detail      = 1.0f;
            n.noise       = 0.0f;
            n.organic     = 1.0f;
            n.sourceFrag  = frag;

            insertNodeAndBake (std::move (n));
        }

        void moveNode (int nodeIdx, float newPos)
        {
            if (nodeIdx < 0 || nodeIdx >= (int) nodes.size())
                return;

            {
                const juce::ScopedLock sl (stateLock);
                nodes[(size_t) nodeIdx].timelinePos = std::clamp (newPos, 0.0f, 1.0f);
                auto movedCopy = nodes[(size_t) nodeIdx];
                auto movedBaked = detail_dsp::bakeNode (movedCopy);
                bakedCache[(size_t) nodeIdx] = std::move (movedBaked);

                sortNodesKeepSelectionLocked (nodeIdx);
            }
            publishSnapshot();
        }

        void removeNode (int nodeIdx)
        {
            if (nodeIdx < 0 || nodeIdx >= (int) nodes.size())
                return;

            {
                const juce::ScopedLock sl (stateLock);
                nodes.erase (nodes.begin() + nodeIdx);
                bakedCache.erase (bakedCache.begin() + nodeIdx);
                if (nodes.empty())
                    selectedIdx = -1;
                else
                    selectedIdx = std::clamp (selectedIdx, 0, (int) nodes.size() - 1);
            }
            publishSnapshot();
        }

        void updateSelectedNode (float level, float pitchSemis, float straighten,
                                 float detail, float noise, float organic, float pan)
        {
            if (selectedIdx < 0 || selectedIdx >= (int) nodes.size())
                return;

            TimelineNode copyNode;
            int idx = selectedIdx;
            {
                const juce::ScopedLock sl (stateLock);
                auto& n = nodes[(size_t) idx];
                n.level      = std::clamp (level, 0.0f, 1.5f);
                n.pitchSemis = std::clamp (pitchSemis, -24.0f, 24.0f);
                n.straighten = std::clamp (straighten, 0.0f, 1.0f);
                n.detail     = std::clamp (detail, 0.0f, 1.0f);
                n.noise      = std::clamp (noise, 0.0f, 1.0f);
                n.organic    = std::clamp (organic, 0.0f, 1.0f);
                n.pan        = std::clamp (pan, -1.0f, 1.0f);
                copyNode = n;
            }

            auto baked = detail_dsp::bakeNode (copyNode);
            {
                const juce::ScopedLock sl (stateLock);
                if (idx >= 0 && idx < (int) bakedCache.size())
                    bakedCache[(size_t) idx] = std::move (baked);
            }
            publishSnapshot();
        }

        void autoPopulateFour()
        {
            if (cloud.empty())
                return;

            {
                const juce::ScopedLock sl (stateLock);
                nodes.clear();
                bakedCache.clear();
                populateFourLocked();
            }
            publishSnapshot();
        }

        void randomizeTimeline (uint32_t seed)
        {
            if (cloud.empty())
                return;

            {
                const juce::ScopedLock sl (stateLock);
                nodes.clear();
                bakedCache.clear();

                const int count = 3 + static_cast<int> (detail_dsp::hashU32 (seed) % 3u);
                for (int i = 0; i < count; ++i)
                {
                    const int cIdx = static_cast<int> (detail_dsp::hashU32 (seed + static_cast<uint32_t> (i * 19 + 3)) % static_cast<uint32_t> (cloud.size()));
                    const auto& frag = cloud[(size_t) cIdx];

                    TimelineNode n;
                    n.cloudId     = frag.id;
                    n.name        = frag.name;
                    n.timelinePos = (count > 1) ? (0.06f + 0.88f * static_cast<float> (i) / static_cast<float> (count - 1)) : 0.5f;
                    n.colour      = frag.colour;
                    n.level       = 1.0f;
                    n.pitchSemis  = 0.0f;
                    n.pan         = (detail_dsp::hashFloat01 (seed + static_cast<uint32_t> (i * 41)) - 0.5f) * 0.7f;
                    n.straighten  = 0.0f;
                    n.detail      = 1.0f;
                    n.noise       = 0.0f;
                    n.organic     = 1.0f;
                    n.sourceFrag  = frag;
                    nodes.push_back (std::move (n));
                }
                std::sort (nodes.begin(), nodes.end(), [] (const TimelineNode& a, const TimelineNode& b) { return a.timelinePos < b.timelinePos; });
                selectedIdx = nodes.empty() ? -1 : 0;
                rebuildAllBakedLocked();
            }
            publishSnapshot();
        }

        void startOrbPreview (int cloudIdx)
        {
            if (cloudIdx >= 0 && cloudIdx < (int) cloud.size() && onPreviewStart)
                onPreviewStart (cloud[(size_t) cloudIdx]);
        }

        void stopOrbPreview()
        {
            if (onPreviewStop)
                onPreviewStop();
        }

        bool saveNodeToGrainFile (int nodeIdx, const juce::File& file) const
        {
            if (nodeIdx < 0 || nodeIdx >= (int) nodes.size())
                return false;

            const auto& n = nodes[(size_t) nodeIdx];
            auto obj = std::make_unique<juce::DynamicObject>();
            obj->setProperty ("version", 1);
            obj->setProperty ("name", file.getFileNameWithoutExtension());
            obj->setProperty ("colour", n.colour.toString());
            obj->setProperty ("level", n.level);
            obj->setProperty ("pitchSemis", n.pitchSemis);
            obj->setProperty ("pan", n.pan);
            obj->setProperty ("straighten", n.straighten);
            obj->setProperty ("detail", n.detail);
            obj->setProperty ("noise", n.noise);
            obj->setProperty ("organic", n.organic);
            obj->setProperty ("rootHz", n.sourceFrag.rootHz);
            obj->setProperty ("cloudX", n.sourceFrag.cloudX);
            obj->setProperty ("cloudY", n.sourceFrag.cloudY);

            juce::Array<juce::var> partialsArr;
            for (int p = 0; p < n.sourceFrag.numPartials; ++p)
            {
                const auto& pd = n.sourceFrag.partials[(size_t) p];
                auto pObj = std::make_unique<juce::DynamicObject>();
                pObj->setProperty ("r", pd.freqRatio);
                juce::Array<juce::var> aL, aR;
                for (int s = 0; s < kNumSubFrames; ++s)
                {
                    aL.add (pd.ampL[(size_t) s]);
                    aR.add (pd.ampR[(size_t) s]);
                }
                pObj->setProperty ("l", aL);
                pObj->setProperty ("rA", aR);
                partialsArr.add (juce::var (pObj.release()));
            }
            obj->setProperty ("partials", partialsArr);

            if (auto parent = file.getParentDirectory(); ! parent.exists())
                parent.createDirectory();

            const juce::String json = juce::JSON::toString (juce::var (obj.release()), true);
            return file.replaceWithText (json);
        }

        bool loadGrainFile (const juce::File& file, float timelinePos)
        {
            if (! file.existsAsFile())
                return false;

            const auto parsed = juce::JSON::parse (file);
            auto* obj = parsed.getDynamicObject();
            if (obj == nullptr)
                return false;

            TimelineNode n;
            n.cloudId     = -1;
            n.name        = obj->getProperty ("name").toString();
            if (n.name.isEmpty()) n.name = file.getFileNameWithoutExtension();
            n.timelinePos = std::clamp (timelinePos, 0.0f, 1.0f);
            n.colour      = juce::Colour::fromString (obj->getProperty ("colour").toString());
            if (n.colour.isTransparent()) n.colour = juce::Colour (0xff2ee6a6);

            n.level       = static_cast<float> ((double) obj->getProperty ("level"));
            n.pitchSemis  = static_cast<float> ((double) obj->getProperty ("pitchSemis"));
            n.pan         = static_cast<float> ((double) obj->getProperty ("pan"));
            n.straighten  = static_cast<float> ((double) obj->getProperty ("straighten"));
            n.detail      = static_cast<float> ((double) obj->getProperty ("detail"));
            n.noise       = static_cast<float> ((double) obj->getProperty ("noise"));
            n.organic     = static_cast<float> ((double) obj->getProperty ("organic"));

            n.sourceFrag.id     = -1;
            n.sourceFrag.name   = n.name;
            n.sourceFrag.colour = n.colour;
            n.sourceFrag.rootHz = static_cast<float> ((double) obj->getProperty ("rootHz"));
            if (n.sourceFrag.rootHz < 20.0f) n.sourceFrag.rootHz = 261.6256f;
            n.sourceFrag.cloudX = static_cast<float> ((double) obj->getProperty ("cloudX"));
            n.sourceFrag.cloudY = static_cast<float> ((double) obj->getProperty ("cloudY"));

            if (auto* arr = obj->getProperty ("partials").getArray())
            {
                n.sourceFrag.numPartials = std::min (kMaxPartials, arr->size());
                for (int p = 0; p < n.sourceFrag.numPartials; ++p)
                {
                    if (auto* pObj = (*arr)[p].getDynamicObject())
                    {
                        auto& pd = n.sourceFrag.partials[(size_t) p];
                        pd.freqRatio = static_cast<float> ((double) pObj->getProperty ("r"));
                        auto* aL = pObj->getProperty ("l").getArray();
                        auto* aR = pObj->getProperty ("rA").getArray();
                        for (int s = 0; s < kNumSubFrames; ++s)
                        {
                            pd.ampL[(size_t) s] = (aL != nullptr && s < aL->size()) ? static_cast<float> ((double) (*aL)[s]) : 0.0f;
                            pd.ampR[(size_t) s] = (aR != nullptr && s < aR->size()) ? static_cast<float> ((double) (*aR)[s]) : pd.ampL[(size_t) s];
                        }
                    }
                }
            }

            if (n.sourceFrag.numPartials <= 0)
                return false;

            insertNodeAndBake (std::move (n));
            return true;
        }

        juce::String serialiseNodes() const
        {
            const juce::ScopedLock sl (stateLock);
            auto root = std::make_unique<juce::DynamicObject>();
            root->setProperty ("sel", selectedIdx);

            juce::Array<juce::var> arr;
            for (const auto& n : nodes)
            {
                auto o = std::make_unique<juce::DynamicObject>();
                o->setProperty ("cid", n.cloudId);
                o->setProperty ("pos", n.timelinePos);
                o->setProperty ("lvl", n.level);
                o->setProperty ("ptc", n.pitchSemis);
                o->setProperty ("pan", n.pan);
                o->setProperty ("str", n.straighten);
                o->setProperty ("det", n.detail);
                o->setProperty ("noi", n.noise);
                o->setProperty ("org", n.organic);

                if (n.cloudId < 0 && n.sourceFrag.numPartials > 0)
                {
                    o->setProperty ("name", n.name);
                    o->setProperty ("col",  n.colour.toString());
                    o->setProperty ("rhz",  n.sourceFrag.rootHz);
                    juce::Array<juce::var> pArr;
                    for (int p = 0; p < n.sourceFrag.numPartials; ++p)
                    {
                        const auto& pd = n.sourceFrag.partials[(size_t) p];
                        auto po = std::make_unique<juce::DynamicObject>();
                        po->setProperty ("r", pd.freqRatio);
                        juce::Array<juce::var> aL, aR;
                        for (int s = 0; s < kNumSubFrames; ++s)
                        {
                            aL.add (pd.ampL[(size_t) s]);
                            aR.add (pd.ampR[(size_t) s]);
                        }
                        po->setProperty ("l", aL);
                        po->setProperty ("rA", aR);
                        pArr.add (juce::var (po.release()));
                    }
                    o->setProperty ("pts", pArr);
                }

                arr.add (juce::var (o.release()));
            }
            root->setProperty ("nodes", arr);
            return juce::JSON::toString (juce::var (root.release()), false);
        }

        void deserialiseNodes (const juce::String& data)
        {
            const auto parsed = juce::JSON::parse (data);
            auto* root = parsed.getDynamicObject();
            if (root == nullptr)
                return;

            auto* arr = root->getProperty ("nodes").getArray();
            if (arr == nullptr)
                return;

            {
                const juce::ScopedLock sl (stateLock);
                nodes.clear();
                bakedCache.clear();

                for (int i = 0; i < arr->size(); ++i)
                {
                    auto* o = (*arr)[i].getDynamicObject();
                    if (o == nullptr)
                        continue;

                    TimelineNode n;
                    n.cloudId     = static_cast<int> (o->getProperty ("cid"));
                    n.timelinePos = std::clamp (static_cast<float> ((double) o->getProperty ("pos")), 0.0f, 1.0f);
                    n.level       = std::clamp (static_cast<float> ((double) o->getProperty ("lvl")), 0.0f, 1.5f);
                    n.pitchSemis  = std::clamp (static_cast<float> ((double) o->getProperty ("ptc")), -24.0f, 24.0f);
                    n.pan         = std::clamp (static_cast<float> ((double) o->getProperty ("pan")), -1.0f, 1.0f);
                    n.straighten  = std::clamp (static_cast<float> ((double) o->getProperty ("str")), 0.0f, 1.0f);
                    n.detail      = std::clamp (static_cast<float> ((double) o->getProperty ("det")), 0.0f, 1.0f);
                    n.noise       = std::clamp (static_cast<float> ((double) o->getProperty ("noi")), 0.0f, 1.0f);
                    n.organic     = std::clamp (static_cast<float> ((double) o->getProperty ("org")), 0.0f, 1.0f);

                    if (n.cloudId >= 0 && ! cloud.empty())
                    {
                        const int cIdx = std::clamp (n.cloudId, 0, (int) cloud.size() - 1);
                        n.sourceFrag = cloud[(size_t) cIdx];
                        n.colour     = n.sourceFrag.colour;
                        n.name       = n.sourceFrag.name;
                    }
                    else if (auto* pArr = o->getProperty ("pts").getArray())
                    {
                        n.name   = o->getProperty ("name").toString();
                        n.colour = juce::Colour::fromString (o->getProperty ("col").toString());
                        n.sourceFrag.id     = -1;
                        n.sourceFrag.name   = n.name;
                        n.sourceFrag.colour = n.colour;
                        n.sourceFrag.rootHz = static_cast<float> ((double) o->getProperty ("rhz"));
                        n.sourceFrag.numPartials = std::min (kMaxPartials, pArr->size());
                        for (int p = 0; p < n.sourceFrag.numPartials; ++p)
                        {
                            if (auto* po = (*pArr)[p].getDynamicObject())
                            {
                                auto& pd = n.sourceFrag.partials[(size_t) p];
                                pd.freqRatio = static_cast<float> ((double) po->getProperty ("r"));
                                auto* aL = po->getProperty ("l").getArray();
                                auto* aR = po->getProperty ("rA").getArray();
                                for (int s = 0; s < kNumSubFrames; ++s)
                                {
                                    pd.ampL[(size_t) s] = (aL != nullptr && s < aL->size()) ? static_cast<float> ((double) (*aL)[s]) : 0.0f;
                                    pd.ampR[(size_t) s] = (aR != nullptr && s < aR->size()) ? static_cast<float> ((double) (*aR)[s]) : pd.ampL[(size_t) s];
                                }
                            }
                        }
                    }

                    if (n.sourceFrag.numPartials > 0)
                        nodes.push_back (std::move (n));
                }

                std::sort (nodes.begin(), nodes.end(), [] (const TimelineNode& a, const TimelineNode& b) { return a.timelinePos < b.timelinePos; });
                const int sel = static_cast<int> (root->getProperty ("sel"));
                selectedIdx = nodes.empty() ? -1 : std::clamp (sel, 0, (int) nodes.size() - 1);
                rebuildAllBakedLocked();
            }

            publishSnapshot();
        }

    private:
        void insertNodeAndBake (TimelineNode n)
        {
            auto baked = detail_dsp::bakeNode (n);
            {
                const juce::ScopedLock sl (stateLock);
                nodes.push_back (std::move (n));
                bakedCache.push_back (std::move (baked));
                sortNodesKeepSelectionLocked ((int) nodes.size() - 1);
            }
            publishSnapshot();
        }

        void populateFourLocked()
        {
            if (cloud.empty())
                return;

            static constexpr float kPositions[4] = { 0.08f, 0.36f, 0.64f, 0.92f };
            const int cloudCount = static_cast<int> (cloud.size());
            const int numToAdd = std::min (4, cloudCount);

            for (int i = 0; i < numToAdd; ++i)
            {
                const int cIdx = std::clamp ((i * cloudCount) / numToAdd + (cloudCount / (numToAdd * 2)), 0, cloudCount - 1);
                const auto& frag = cloud[(size_t) cIdx];

                TimelineNode n;
                n.cloudId     = frag.id;
                n.name        = frag.name;
                n.timelinePos = kPositions[i];
                n.colour      = frag.colour;
                n.level       = 1.0f;
                n.pitchSemis  = 0.0f;
                n.pan         = 0.0f;
                n.straighten  = 0.0f;
                n.detail      = 1.0f;
                n.noise       = 0.0f;
                n.organic     = 1.0f;
                n.sourceFrag  = frag;
                nodes.push_back (std::move (n));
            }
            selectedIdx = nodes.empty() ? -1 : 0;
            rebuildAllBakedLocked();
        }

        void rebuildAllBakedLocked()
        {
            bakedCache.clear();
            bakedCache.reserve (nodes.size());
            for (const auto& n : nodes)
                bakedCache.push_back (detail_dsp::bakeNode (n));
        }

        void sortNodesKeepSelectionLocked (int trackedIndex)
        {
            std::vector<std::pair<TimelineNode, std::shared_ptr<const BakedNode>>> combined;
            combined.reserve (nodes.size());
            for (size_t i = 0; i < nodes.size(); ++i)
                combined.emplace_back (std::move (nodes[i]), std::move (bakedCache[i]));

            const auto* trackedPtr = (trackedIndex >= 0 && trackedIndex < (int) combined.size())
                                   ? &combined[(size_t) trackedIndex].second
                                   : nullptr;
            const auto trackedPtrVal = (trackedPtr != nullptr) ? trackedPtr->get() : nullptr;

            std::stable_sort (combined.begin(), combined.end(), [] (const auto& a, const auto& b)
            {
                return a.first.timelinePos < b.first.timelinePos;
            });

            nodes.clear();
            bakedCache.clear();
            selectedIdx = combined.empty() ? -1 : 0;

            for (size_t i = 0; i < combined.size(); ++i)
            {
                if (trackedPtrVal != nullptr && combined[i].second.get() == trackedPtrVal)
                    selectedIdx = static_cast<int> (i);
                nodes.push_back (std::move (combined[i].first));
                bakedCache.push_back (std::move (combined[i].second));
            }
        }

        void publishSnapshot()
        {
            auto snap = std::make_shared<Snapshot>();
            {
                const juce::ScopedLock sl (stateLock);
                snap->nodes = bakedCache;
                currentSnapshot = snap;
            }
            uiRevision.fetch_add (1, std::memory_order_relaxed);
            if (onSnapshotReady)
                onSnapshotReady (snap);
        }

        mutable juce::CriticalSection stateLock;
        juce::String samplePath;
        juce::String sampleName;
        std::vector<Fragment> cloud;
        std::vector<TimelineNode> nodes;
        std::vector<std::shared_ptr<const BakedNode>> bakedCache;
        std::shared_ptr<const Snapshot> currentSnapshot;
        int selectedIdx = -1;
        std::atomic<uint32_t> uiRevision { 1 };
    };
} // namespace frakments
