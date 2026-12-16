#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "NoiseSamplerEngine.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace frakments
{
    inline constexpr int   kNumCloudOrbs     = 24;
    inline constexpr int   kNumSubFrames     = 12;
    inline constexpr int   kFftSize          = 4096;
    inline constexpr int   kMaxPartials      = 160;
    inline constexpr int   kResBands         = 24;
    inline constexpr int   kMaxNoiseBands    = 18;
    inline constexpr int   kBakeFrames       = 12;
    inline constexpr int   kMipLevels        = 6;
    inline constexpr int   kBaseCycles       = 96;
    inline constexpr int   kTableSize        = 32768; // 32768 / 2 / 96 = 170.6 -> supports up to 160x cleanly
    inline constexpr float kTargetRms        = 0.32f;

    struct DisplayState
    {
        std::atomic<float> playhead01   { -1.0f };
        std::atomic<int>   activeVoices { 0 };
    };

    struct Partial
    {
        float freqRatio = 1.0f;
        float phase0    = 0.0f;
        float dPhaseLR  = 0.0f;
        int   rotCycles = 0;
        std::array<float, kNumSubFrames> ampL {};
        std::array<float, kNumSubFrames> ampR {};
    };

    struct ResidualBand
    {
        float ratioLow  = 0.5f;
        float ratioHigh = 1.0f;
        std::array<float, kNumSubFrames> ampL {};
        std::array<float, kNumSubFrames> ampR {};
    };

    struct Fragment
    {
        float cloudX      = 0.5f;
        float cloudY      = 0.5f;
        juce::Colour colour { 0xff2ee6a6 };
        float previewHz   = 261.6256f;
        float samplePos01 = 0.0f;
        std::vector<Partial> partials;
        std::array<ResidualBand, kResBands> resBands {};
    };

    struct TimelineNode
    {
        float timelinePos = 0.5f;
        juce::Colour colour { 0xff2ee6a6 };
        float level       = 1.0f;
        float pitchSemis  = 0.0f;
        float pan         = 0.0f;
        float straighten  = 0.0f;
        float detail      = 1.0f;
        float noise       = 0.0f;
        float organic     = 1.0f;
        int   cloudId     = 0;
        float previewHz   = 261.6256f;
        std::vector<Partial> partials;
        std::array<ResidualBand, kResBands> resBands {};
    };

    struct NoiseBand
    {
        float freqRatio = 1.0f;
        float ampL      = 0.0f;
        float ampR      = 0.0f;
    };

    struct BakedNode
    {
        float timelinePos = 0.5f;
        float level       = 1.0f;
        float pitchSemis  = 0.0f;
        float pan         = 0.0f;
        float straighten  = 0.0f;
        float detail      = 1.0f;
        float noise       = 0.0f;
        float organic     = 1.0f;

        std::array<std::array<std::vector<float>, kMipLevels>, kBakeFrames> framesL;
        std::array<std::array<std::vector<float>, kMipLevels>, kBakeFrames> framesR;

        std::array<NoiseBand, kMaxNoiseBands> noiseBands {};
        int   numNoiseBands      = 0;
        float noiseCentroidRatio = 2.0f;
        float noiseNormGain      = 1.0f;
    };

    struct Snapshot
    {
        std::vector<BakedNode> nodes;
    };

    namespace detail_dsp
    {
        struct Complex { float re = 0.0f, im = 0.0f; };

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
            return static_cast<float> (hashU32 (seed) & 0x00ffffffu) / static_cast<float> (0x01000000u);
        }

        inline float smoothstep (float e0, float e1, float x) noexcept
        {
            const float t = std::clamp ((x - e0) / std::max (1.0e-6f, e1 - e0), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }

        inline void fftInPlace (std::vector<Complex>& a, bool inverse)
        {
            const int n = static_cast<int> (a.size());
            if (n <= 1)
                return;

            for (int i = 1, j = 0; i < n; ++i)
            {
                int bit = n >> 1;
                for (; (j & bit) != 0; bit >>= 1)
                    j ^= bit;
                j ^= bit;
                if (i < j)
                    std::swap (a[static_cast<size_t> (i)], a[static_cast<size_t> (j)]);
            }

            const float sign = inverse ? 1.0f : -1.0f;
            for (int len = 2; len <= n; len <<= 1)
            {
                const double ang = static_cast<double> (sign) * 6.2831853071795864769 / static_cast<double> (len);
                const float wlenRe = static_cast<float> (std::cos (ang));
                const float wlenIm = static_cast<float> (std::sin (ang));
                const int half = len >> 1;

                for (int i = 0; i < n; i += len)
                {
                    float wRe = 1.0f;
                    float wIm = 0.0f;
                    for (int j = 0; j < half; ++j)
                    {
                        const size_t i0 = static_cast<size_t> (i + j);
                        const size_t i1 = static_cast<size_t> (i + j + half);
                        const Complex u = a[i0];
                        const Complex v { a[i1].re * wRe - a[i1].im * wIm,
                                          a[i1].re * wIm + a[i1].im * wRe };
                        a[i0] = { u.re + v.re, u.im + v.im };
                        a[i1] = { u.re - v.re, u.im - v.im };

                        const float nextRe = wRe * wlenRe - wIm * wlenIm;
                        wIm = wRe * wlenIm + wIm * wlenRe;
                        wRe = nextRe;
                    }
                }
            }

            if (inverse)
            {
                const float invN = 1.0f / static_cast<float> (n);
                for (auto& c : a)
                {
                    c.re *= invN;
                    c.im *= invN;
                }
            }
        }

        struct PitchEst
        {
            float hz = 0.0f;
            float clarity = 0.0f;
        };

        // Measure narrowband Goertzel spectral energy around a target frequency to avoid phantom subharmonics
        inline float goertzelEnergy (const float* buf, int win, double sr, float hz)
        {
            if (hz < 30.0f || hz > static_cast<float> (0.4 * sr) || win <= 0)
                return 0.0f;
            const double w = 6.283185307179586 * static_cast<double> (hz) / sr;
            const double coeff = 2.0 * std::cos (w);
            double q1 = 0.0, q2 = 0.0;
            for (int i = 0; i < win; ++i)
            {
                const double winVal = 0.5 * (1.0 - std::cos (6.283185307179586 * static_cast<double> (i) / static_cast<double> (win - 1)));
                const double q0 = coeff * q1 - q2 + static_cast<double> (buf[i]) * winVal;
                q2 = q1;
                q1 = q0;
            }
            const double mag2 = q1 * q1 + q2 * q2 - coeff * q1 * q2;
            return static_cast<float> (std::max (0.0, mag2));
        }

        inline PitchEst detectPitchYin (const float* mono, int numSamples, double sr)
        {
            const int win = std::min (numSamples, 3072);
            if (win < 512 || sr <= 1000.0)
                return { 0.0f, 0.0f };

            const int minLag = std::max (8, static_cast<int> (sr / 760.0));
            const int maxLag = std::min (win / 2 - 2, static_cast<int> (sr / 45.0));
            if (maxLag <= minLag + 4)
                return { 0.0f, 0.0f };

            std::vector<float> diff (static_cast<size_t> (maxLag + 1), 0.0f);
            double energy = 0.0;
            for (int i = 0; i < win; ++i)
                energy += static_cast<double> (mono[i]) * static_cast<double> (mono[i]);
            if (energy < 1.0e-7 * static_cast<double> (win))
                return { 0.0f, 0.0f };

            const int N = win - maxLag;
            for (int tau = minLag; tau <= maxLag; ++tau)
            {
                double s = 0.0;
                for (int i = 0; i < N; ++i)
                {
                    const double d = static_cast<double> (mono[i]) - static_cast<double> (mono[i + tau]);
                    s += d * d;
                }
                diff[static_cast<size_t> (tau)] = static_cast<float> (s);
            }

            std::vector<float> cmndf (static_cast<size_t> (maxLag + 1), 1.0f);
            double runningSum = 0.0;
            for (int tau = 1; tau <= maxLag; ++tau)
            {
                runningSum += static_cast<double> (diff[static_cast<size_t> (tau)]);
                if (tau >= minLag && runningSum > 1.0e-12)
                    cmndf[static_cast<size_t> (tau)] = static_cast<float> (static_cast<double> (diff[static_cast<size_t> (tau)]) * static_cast<double> (tau) / runningSum);
            }

            // Use strict YIN first-dip threshold (0.14) to lock onto true lowest fundamental, not 2*f0 or ghost f0/2
            int bestTau = -1;
            const float thresh = 0.14f;
            for (int tau = minLag + 1; tau < maxLag; ++tau)
            {
                const float v = cmndf[static_cast<size_t> (tau)];
                if (v < thresh)
                {
                    while (tau + 1 < maxLag && cmndf[static_cast<size_t> (tau + 1)] < cmndf[static_cast<size_t> (tau)])
                        ++tau;
                    bestTau = tau;
                    break;
                }
            }

            if (bestTau < 0)
            {
                float minVal = 1.0f;
                for (int tau = minLag + 1; tau < maxLag; ++tau)
                {
                    if (cmndf[static_cast<size_t> (tau)] < minVal)
                    {
                        minVal = cmndf[static_cast<size_t> (tau)];
                        bestTau = tau;
                    }
                }
            }

            if (bestTau <= minLag || bestTau >= maxLag)
                return { 0.0f, 0.0f };

            const float y0 = cmndf[static_cast<size_t> (bestTau - 1)];
            const float y1 = cmndf[static_cast<size_t> (bestTau)];
            const float y2 = cmndf[static_cast<size_t> (bestTau + 1)];
            const float denom = y0 - 2.0f * y1 + y2;
            const float shift = (std::abs (denom) > 1.0e-9f) ? std::clamp (0.5f * (y0 - y2) / denom, -0.5f, 0.5f) : 0.0f;

            const float refinedTau = static_cast<float> (bestTau) + shift;
            float f0 = static_cast<float> (sr) / std::max (1.0f, refinedTau);
            const float clarity = std::clamp (1.0f - y1, 0.0f, 1.0f);

            // Reject phantom subharmonic (e.g. chord difference tone at f0/2):
            // If f0 has almost zero direct spectral energy while 2*f0 is strong, promote to 2*f0
            const float eF0  = goertzelEnergy (mono, win, sr, f0);
            const float e2F0 = goertzelEnergy (mono, win, sr, f0 * 2.0f);
            if (e2F0 > eF0 * 16.0f && f0 * 2.0f <= 760.0f)
                f0 *= 2.0f;

            return { f0, clarity };
        }

        // Global coherent sample root frequency estimation across energetic frames
        inline float estimateSampleRootHz (const SamplerData& data, int activeStart, int activeEnd)
        {
            const double sr = (data.sampleRate > 1000.0) ? data.sampleRate : 44100.0;
            const int len = std::max (1, activeEnd - activeStart);
            const int win = 3072;
            if (len < 512)
                return 261.6256f;

            constexpr int kProbeCount = 12;
            constexpr int kMidiBins = 96;
            std::array<double, kMidiBins> histWeight {};
            std::array<double, kMidiBins> histFreqSum {};
            std::vector<float> buf (static_cast<size_t> (win), 0.0f);

            auto readMono = [&] (int idx) -> float
            {
                const int s = std::clamp (idx, 0, std::max (0, data.numSamples - 1));
                const float l = data.ch0[static_cast<size_t> (s)];
                const float r = (data.numChannels > 1 && ! data.ch1.empty()) ? data.ch1[static_cast<size_t> (s)] : l;
                return 0.5f * (l + r);
            };

            double totalVoiced = 0.0;
            for (int p = 0; p < kProbeCount; ++p)
            {
                const float fracPos = (static_cast<float> (p) + 0.5f) / static_cast<float> (kProbeCount);
                const int center = activeStart + static_cast<int> (fracPos * static_cast<float> (len));
                const int start = center - win / 2;

                float prevX = 0.0f, prevY = 0.0f;
                double sq = 0.0;
                for (int i = 0; i < win; ++i)
                {
                    const float x = readMono (start + i);
                    const float y = x - prevX + 0.992f * prevY;
                    prevX = x;
                    prevY = y;
                    buf[static_cast<size_t> (i)] = y;
                    sq += static_cast<double> (y) * static_cast<double> (y);
                }
                const float rms = static_cast<float> (std::sqrt (sq / static_cast<double> (win)));
                if (rms < 0.008f)
                    continue;

                const auto est = detectPitchYin (buf.data(), win, sr);
                if (est.hz < 45.0f || est.hz > 760.0f || est.clarity < 0.55f)
                    continue;

                const double midi = 69.0 + 12.0 * std::log2 (static_cast<double> (est.hz) / 440.0);
                const int mBin = std::clamp (static_cast<int> (std::lround (midi)), 24, kMidiBins - 2);
                const double w = static_cast<double> (rms) * static_cast<double> (est.clarity) * static_cast<double> (est.clarity);
                histWeight[static_cast<size_t> (mBin)] += w;
                histFreqSum[static_cast<size_t> (mBin)] += w * std::log2 (static_cast<double> (est.hz));
                totalVoiced += w;
            }

            if (totalVoiced <= 1.0e-5)
                return 261.6256f;

            int bestBin = -1;
            double bestScore = 0.0;
            for (int b = 25; b < kMidiBins - 1; ++b)
            {
                const double s = histWeight[static_cast<size_t> (b - 1)] * 0.5
                               + histWeight[static_cast<size_t> (b)]
                               + histWeight[static_cast<size_t> (b + 1)] * 0.5;
                if (s > bestScore)
                {
                    bestScore = s;
                    bestBin = b;
                }
            }

            if (bestBin < 0 || bestScore <= 1.0e-6)
                return 261.6256f;

            double wSum = 0.0, logSum = 0.0;
            for (int b = bestBin - 1; b <= bestBin + 1; ++b)
            {
                wSum += histWeight[static_cast<size_t> (b)];
                logSum += histFreqSum[static_cast<size_t> (b)];
            }
            if (wSum <= 1.0e-9)
                return 261.6256f;

            const float rootHz = static_cast<float> (std::exp2 (logSum / wSum));
            return std::clamp (rootHz, 45.0f, 760.0f);
        }

        inline Fragment analyseFragment (const SamplerData& data, int centerSample, float sampleRootHz,
                                         float pos01, int orbIndex, const std::vector<float>& hann)
        {
            Fragment frag;
            frag.samplePos01 = pos01;
            frag.previewHz   = sampleRootHz;

            const double sr = (data.sampleRate > 1000.0) ? data.sampleRate : 44100.0;
            const float binHz = static_cast<float> (sr / static_cast<double> (kFftSize));
            const int minBin = std::max (2, static_cast<int> (std::ceil (28.0f / binHz)));
            const int maxBin = std::min (kFftSize / 2 - 4, static_cast<int> (std::floor (std::min (15000.0, 0.45 * sr) / binHz)));

            const int numS = std::max (1, data.numSamples);
            const int spanSamples = std::max (kFftSize / 2, static_cast<int> (0.34 * sr));
            const int halfSpan = spanSamples / 2;

            auto sampleAt = [&] (int idx, float& outL, float& outR)
            {
                if (numS <= 1)
                {
                    outL = data.ch0.empty() ? 0.0f : data.ch0[0];
                    outR = (data.numChannels > 1 && ! data.ch1.empty()) ? data.ch1[0] : outL;
                    return;
                }
                const int period = 2 * (numS - 1);
                int m = idx % period;
                if (m < 0)
                    m += period;
                if (m >= numS)
                    m = period - m;
                const size_t si = static_cast<size_t> (std::clamp (m, 0, numS - 1));
                outL = data.ch0[si];
                outR = (data.numChannels > 1 && ! data.ch1.empty()) ? data.ch1[si] : outL;
            };

            std::vector<Complex> specL (static_cast<size_t> (kFftSize));
            std::vector<Complex> specR (static_cast<size_t> (kFftSize));

            std::vector<std::vector<float>> framePowL (static_cast<size_t> (kNumSubFrames), std::vector<float> (static_cast<size_t> (maxBin + 2), 0.0f));
            std::vector<std::vector<float>> framePowR (static_cast<size_t> (kNumSubFrames), std::vector<float> (static_cast<size_t> (maxBin + 2), 0.0f));
            std::vector<float> framePhaseDiff (static_cast<size_t> (maxBin + 2), 0.0f);
            std::vector<double> framePhaseSinSum (static_cast<size_t> (maxBin + 2), 0.0);
            std::vector<double> framePhaseCosSum (static_cast<size_t> (maxBin + 2), 0.0);
            std::array<float, kNumSubFrames> frameRms {};

            const float normScale = 2.0f / static_cast<float> (kFftSize);

            for (int f = 0; f < kNumSubFrames; ++f)
            {
                const float fFrac = (static_cast<float> (f) + 0.5f) / static_cast<float> (kNumSubFrames);
                const int fCenter = centerSample - halfSpan + static_cast<int> (fFrac * static_cast<float> (spanSamples));
                const int fStart  = fCenter - kFftSize / 2;

                for (int n = 0; n < kFftSize; ++n)
                {
                    float l = 0.0f, r = 0.0f;
                    sampleAt (fStart + n, l, r);
                    const float w = hann[static_cast<size_t> (n)];
                    specL[static_cast<size_t> (n)] = { l * w, 0.0f };
                    specR[static_cast<size_t> (n)] = { r * w, 0.0f };
                }

                fftInPlace (specL, false);
                fftInPlace (specR, false);

                double powSum = 0.0;
                for (int k = minBin; k <= maxBin; ++k)
                {
                    const auto& cL = specL[static_cast<size_t> (k)];
                    const auto& cR = specR[static_cast<size_t> (k)];
                    const float pL = (cL.re * cL.re + cL.im * cL.im) * normScale * normScale;
                    const float pR = (cR.re * cR.re + cR.im * cR.im) * normScale * normScale;
                    framePowL[static_cast<size_t> (f)][static_cast<size_t> (k)] = pL;
                    framePowR[static_cast<size_t> (f)][static_cast<size_t> (k)] = pR;
                    powSum += 0.5 * static_cast<double> (pL + pR);

                    framePhaseCosSum[static_cast<size_t> (k)] += static_cast<double> (cL.re * cR.re + cL.im * cR.im);
                    framePhaseSinSum[static_cast<size_t> (k)] += static_cast<double> (cL.re * cR.im - cL.im * cR.re);
                }
                frameRms[static_cast<size_t> (f)] = static_cast<float> (std::sqrt (std::max (1.0e-12, powSum)));
            }

            // RMS stabilization across subframes -> prevents wah-wah volume dips
            float meanRms = 0.0f;
            for (float r : frameRms)
                meanRms += r;
            meanRms /= static_cast<float> (kNumSubFrames);

            for (int f = 0; f < kNumSubFrames; ++f)
            {
                const float ratio = meanRms / std::max (1.0e-6f, frameRms[static_cast<size_t> (f)]);
                const float gainPow = std::pow (std::clamp (ratio, 0.25f, 4.0f), 1.75f);
                for (int k = minBin; k <= maxBin; ++k)
                {
                    framePowL[static_cast<size_t> (f)][static_cast<size_t> (k)] *= gainPow;
                    framePowR[static_cast<size_t> (f)][static_cast<size_t> (k)] *= gainPow;
                }
            }

            // Seamless circular loop polish across subframes
            auto origL = framePowL;
            auto origR = framePowR;
            for (int f = 0; f < kNumSubFrames; ++f)
            {
                const int fPrev = (f + kNumSubFrames - 1) % kNumSubFrames;
                const int fNext = (f + 1) % kNumSubFrames;
                float wBoundary = 0.0f;
                if (f == 0 || f == kNumSubFrames - 1) wBoundary = 0.38f;
                else if (f == 1 || f == kNumSubFrames - 2) wBoundary = 0.16f;
                const int fOpp = (kNumSubFrames - 1 - f);
                for (int k = minBin; k <= maxBin; ++k)
                {
                    const size_t ks = static_cast<size_t> (k);
                    float sL = 0.20f * origL[static_cast<size_t> (fPrev)][ks]
                             + 0.60f * origL[static_cast<size_t> (f)][ks]
                             + 0.20f * origL[static_cast<size_t> (fNext)][ks];
                    float sR = 0.20f * origR[static_cast<size_t> (fPrev)][ks]
                             + 0.60f * origR[static_cast<size_t> (f)][ks]
                             + 0.20f * origR[static_cast<size_t> (fNext)][ks];
                    if (wBoundary > 0.0f)
                    {
                        sL = sL * (1.0f - wBoundary) + origL[static_cast<size_t> (fOpp)][ks] * wBoundary;
                        sR = sR * (1.0f - wBoundary) + origR[static_cast<size_t> (fOpp)][ks] * wBoundary;
                    }
                    framePowL[static_cast<size_t> (f)][ks] = sL;
                    framePowR[static_cast<size_t> (f)][ks] = sR;
                }
            }

            std::vector<float> avgPow (static_cast<size_t> (maxBin + 2), 0.0f);
            float maxAvgPow = 1.0e-12f;
            for (int k = minBin; k <= maxBin; ++k)
            {
                const size_t ks = static_cast<size_t> (k);
                float sumP = 0.0f;
                for (int f = 0; f < kNumSubFrames; ++f)
                    sumP += 0.5f * (framePowL[static_cast<size_t> (f)][ks] + framePowR[static_cast<size_t> (f)][ks]);
                avgPow[ks] = sumP / static_cast<float> (kNumSubFrames);
                maxAvgPow = std::max (maxAvgPow, avgPow[ks]);

                const double re = framePhaseCosSum[ks];
                const double im = framePhaseSinSum[ks];
                framePhaseDiff[ks] = (re * re + im * im > 1.0e-18) ? static_cast<float> (std::atan2 (im, re)) : 0.0f;
            }

            struct Cand { int bin; float power; };
            std::vector<Cand> cands;
            cands.reserve (512);
            const float noiseFloor = maxAvgPow * 1.5e-5f;
            for (int k = minBin + 1; k < maxBin; ++k)
            {
                const float p = avgPow[static_cast<size_t> (k)];
                if (p > noiseFloor && p >= avgPow[static_cast<size_t> (k - 1)] && p >= avgPow[static_cast<size_t> (k + 1)])
                    cands.push_back ({ k, p });
            }

            std::sort (cands.begin(), cands.end(), [] (const Cand& a, const Cand& b) { return a.power > b.power; });

            std::vector<uint8_t> claimed (static_cast<size_t> (maxBin + 3), 0);
            std::vector<int> keptBins;
            keptBins.reserve (kMaxPartials);

            for (const auto& c : cands)
            {
                if (static_cast<int> (frag.partials.size()) >= kMaxPartials)
                    break;

                const float rawHz = static_cast<float> (c.bin) * binHz;
                const float minGapHz = std::max (1.4f * binHz, 0.011f * rawHz);
                const int minGapBins = std::max (1, static_cast<int> (std::floor (minGapHz / binHz)));

                bool tooClose = false;
                for (int kb : keptBins)
                {
                    if (std::abs (kb - c.bin) <= minGapBins)
                    {
                        tooClose = true;
                        break;
                    }
                }
                if (tooClose)
                    continue;

                keptBins.push_back (c.bin);

                const float lp0 = std::log (std::max (1.0e-12f, avgPow[static_cast<size_t> (c.bin - 1)]));
                const float lp1 = std::log (std::max (1.0e-12f, avgPow[static_cast<size_t> (c.bin)]));
                const float lp2 = std::log (std::max (1.0e-12f, avgPow[static_cast<size_t> (c.bin + 1)]));
                const float den = lp0 - 2.0f * lp1 + lp2;
                const float delta = (std::abs (den) > 1.0e-7f) ? std::clamp (0.5f * (lp0 - lp2) / den, -0.5f, 0.5f) : 0.0f;

                const float peakHz = (static_cast<float> (c.bin) + delta) * binHz;
                const float freqRatio = std::clamp (peakHz / std::max (30.0f, sampleRootHz), 0.25f, 155.0f);

                Partial pt;
                pt.freqRatio = freqRatio;
                const uint32_t hSeed = static_cast<uint32_t> (frag.partials.size()) * 747796405u + static_cast<uint32_t> (orbIndex) * 2654435761u + 17u;
                pt.phase0 = hashFloat01 (hSeed) * juce::MathConstants<float>::twoPi;
                pt.dPhaseLR = framePhaseDiff[static_cast<size_t> (c.bin)];

                if (freqRatio <= 1.08f)
                    pt.rotCycles = 0;
                else
                    pt.rotCycles = ((hashU32 (hSeed ^ 0x9e3779b9u) & 1u) != 0u) ? 1 : -1;

                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    const size_t fs = static_cast<size_t> (f);
                    float eL = 0.0f, eR = 0.0f;
                    for (int off = -1; off <= 1; ++off)
                    {
                        const size_t bk = static_cast<size_t> (std::clamp (c.bin + off, minBin, maxBin));
                        eL += framePowL[fs][bk];
                        eR += framePowR[fs][bk];
                    }
                    pt.ampL[fs] = std::sqrt (std::max (0.0f, eL) / 1.5f);
                    pt.ampR[fs] = std::sqrt (std::max (0.0f, eR) / 1.5f);
                }

                for (int off = -2; off <= 2; ++off)
                    claimed[static_cast<size_t> (std::clamp (c.bin + off, 0, maxBin + 2))] = 1;

                frag.partials.push_back (pt);
            }

            if (frag.partials.empty())
            {
                Partial fallback;
                fallback.freqRatio = 1.0f;
                fallback.ampL.fill (0.25f);
                fallback.ampR.fill (0.25f);
                frag.partials.push_back (fallback);
            }

            auto meanEnergyOf = [] (const Partial& pt) -> float
            {
                float s = 0.0f;
                for (int f = 0; f < kNumSubFrames; ++f)
                    s += pt.ampL[static_cast<size_t> (f)] * pt.ampL[static_cast<size_t> (f)]
                       + pt.ampR[static_cast<size_t> (f)] * pt.ampR[static_cast<size_t> (f)];
                return s;
            };
            const float topEnergy = meanEnergyOf (frag.partials[0]);
            int bestFundIdx = 0;
            float bestFundScore = -1.0f;
            for (int i = 0; i < static_cast<int> (frag.partials.size()); ++i)
            {
                const float r = frag.partials[static_cast<size_t> (i)].freqRatio;
                if (r >= 0.48f && r <= 1.25f)
                {
                    const float e = meanEnergyOf (frag.partials[static_cast<size_t> (i)]);
                    if (e >= topEnergy * 0.25f)
                    {
                        const float score = e / (1.0f + 2.5f * std::abs (r - 1.0f));
                        if (score > bestFundScore)
                        {
                            bestFundScore = score;
                            bestFundIdx = i;
                        }
                    }
                }
            }
            if (bestFundIdx > 0)
            {
                std::swap (frag.partials[0], frag.partials[static_cast<size_t> (bestFundIdx)]);
                frag.partials[0].rotCycles = 0;
            }

            // 24 log-spaced non-peak stereo residual bands
            const float rMin = 0.5f;
            const float rMax = 24.0f;
            const float logSpan = std::log2 (rMax / rMin);
            for (int b = 0; b < kResBands; ++b)
            {
                auto& rb = frag.resBands[static_cast<size_t> (b)];
                rb.ratioLow  = rMin * std::exp2 (logSpan * static_cast<float> (b) / static_cast<float> (kResBands));
                rb.ratioHigh = rMin * std::exp2 (logSpan * static_cast<float> (b + 1) / static_cast<float> (kResBands));

                const int k0 = std::max (minBin, static_cast<int> (std::floor ((rb.ratioLow * sampleRootHz) / binHz)));
                const int k1 = std::min (maxBin, static_cast<int> (std::ceil  ((rb.ratioHigh * sampleRootHz) / binHz)));
                if (k1 < k0)
                    continue;

                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    float eL = 0.0f, eR = 0.0f;
                    for (int k = k0; k <= k1; ++k)
                    {
                        if (claimed[static_cast<size_t> (k)] == 0)
                        {
                            eL += framePowL[static_cast<size_t> (f)][static_cast<size_t> (k)];
                            eR += framePowR[static_cast<size_t> (f)][static_cast<size_t> (k)];
                        }
                    }
                    rb.ampL[static_cast<size_t> (f)] = std::sqrt (std::max (0.0f, eL) / 1.5f);
                    rb.ampR[static_cast<size_t> (f)] = std::sqrt (std::max (0.0f, eR) / 1.5f);
                }
            }

            double wSum = 0.0, logFSum = 0.0, flatNum = 0.0;
            for (const auto& pt : frag.partials)
            {
                const float e = meanEnergyOf (pt);
                wSum += static_cast<double> (e);
                logFSum += static_cast<double> (e) * std::log2 (static_cast<double> (std::max (0.25f, pt.freqRatio)));
            }
            const float centroidLog = (wSum > 1.0e-12) ? static_cast<float> (logFSum / wSum) : 1.0f;
            for (const auto& pt : frag.partials)
            {
                const float e = meanEnergyOf (pt);
                const float d = static_cast<float> (std::log2 (static_cast<double> (std::max (0.25f, pt.freqRatio)))) - centroidLog;
                flatNum += static_cast<double> (e) * static_cast<double> (d * d);
            }
            const float spread = (wSum > 1.0e-12) ? static_cast<float> (std::sqrt (flatNum / wSum)) : 0.8f;

            const float bright01 = std::clamp ((centroidLog - 0.1f) / 3.8f, 0.0f, 1.0f);
            const float rich01   = std::clamp (spread / 2.2f, 0.0f, 1.0f);
            frag.cloudX = std::clamp (0.10f + 0.80f * (0.65f * bright01 + 0.35f * pos01), 0.06f, 0.94f);
            frag.cloudY = std::clamp (0.12f + 0.76f * (0.60f * (1.0f - rich01) + 0.40f * hashFloat01 (static_cast<uint32_t> (orbIndex * 911 + 37))), 0.08f, 0.92f);

            const float hue = std::fmod (0.52f + 0.42f * bright01 + 0.14f * pos01, 1.0f);
            frag.colour = juce::Colour::fromHSV (hue, 0.78f, 0.95f, 1.0f);

            return frag;
        }

        // Ultra-fast bakeNode: builds Mip 0 spectrum once per frame, copies low bins into Mip 1..5
        inline BakedNode bakeNode (const TimelineNode& node, uint32_t bakeSeed = 1337u)
        {
            BakedNode out;
            out.timelinePos = node.timelinePos;
            out.level       = node.level;
            out.pitchSemis  = node.pitchSemis;
            out.pan         = node.pan;
            out.straighten  = std::clamp (node.straighten, 0.0f, 1.0f);
            out.detail      = std::clamp (node.detail,     0.0f, 1.0f);
            out.noise       = std::clamp (node.noise,      0.0f, 1.0f);
            out.organic     = std::clamp (node.organic,    0.0f, 1.0f);

            static constexpr std::array<float, kMipLevels> kRatioCaps = { 160.0f, 80.0f, 40.0f, 20.0f, 10.0f, 5.0f };

            const int nPartials = static_cast<int> (node.partials.size());
            if (nPartials <= 0)
                return out;

            struct PrepPartial
            {
                int   bin = 1;
                float ratio = 1.0f;
                float cosPh0 = 1.0f, sinPh0 = 0.0f;
                float cosLR  = 1.0f, sinLR  = 0.0f;
                int   rotCycles = 0;
                std::array<float, kNumSubFrames> ampL {};
                std::array<float, kNumSubFrames> ampR {};
                float meanE = 0.0f;
                float meanL = 0.0f;
                float meanR = 0.0f;
            };

            std::vector<PrepPartial> preps;
            preps.reserve (static_cast<size_t> (nPartials));

            const float exactKeep = 1.0f + std::pow (out.detail, 1.55f) * static_cast<float> (std::max (0, nPartials - 1));

            float maxPartialAmp = 1.0e-6f;
            for (int i = 0; i < nPartials; ++i)
            {
                const auto& src = node.partials[static_cast<size_t> (i)];
                float mL = 0.0f, mR = 0.0f;
                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    mL += src.ampL[static_cast<size_t> (f)];
                    mR += src.ampR[static_cast<size_t> (f)];
                }
                const float avg = 0.5f * (mL + mR) / static_cast<float> (kNumSubFrames);
                maxPartialAmp = std::max (maxPartialAmp, avg);
            }

            const float straight = out.straighten;
            const float noiseAmt = out.noise;
            const bool pureSineMode = (out.detail < 0.02f);

            for (int i = 0; i < nPartials; ++i)
            {
                const float pGain = std::clamp (exactKeep - static_cast<float> (i), 0.0f, 1.0f);
                if (pGain <= 1.0e-4f)
                    continue;

                const auto& src = node.partials[static_cast<size_t> (i)];
                PrepPartial pp;

                float r = src.freqRatio;
                if (straight > 0.001f && r >= 0.90f)
                {
                    const float nearestInt = std::max (1.0f, std::round (r));
                    const float centsFromInt = std::abs (12.0f * std::log2 (std::max (0.05f, r) / nearestInt));
                    if (centsFromInt <= 0.45f)
                        r = r + (nearestInt - r) * straight;
                }
                pp.ratio = r;
                pp.bin = std::clamp (static_cast<int> (std::lround (r * static_cast<float> (kBaseCycles))), 1, kTableSize / 2 - 2);

                const float ph0 = src.phase0 * (1.0f - 0.72f * straight);
                const float dLR = (pureSineMode && i == 0) ? 0.0f : (src.dPhaseLR * (1.0f - 0.55f * straight));
                pp.cosPh0 = std::cos (ph0);
                pp.sinPh0 = std::sin (ph0);
                pp.cosLR  = std::cos (dLR);
                pp.sinLR  = std::sin (dLR);

                const float pHash = hashFloat01 (static_cast<uint32_t> (i * 48611 + 97));
                const bool allowRot = (i > 0) && (pHash >= straight) && (out.organic > 0.05f || straight < 0.7f);
                pp.rotCycles = allowRot ? src.rotCycles : 0;

                float sumL = 0.0f, sumR = 0.0f;
                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    sumL += src.ampL[static_cast<size_t> (f)];
                    sumR += src.ampR[static_cast<size_t> (f)];
                }
                const float meanL = sumL / static_cast<float> (kNumSubFrames);
                const float meanR = sumR / static_cast<float> (kNumSubFrames);
                const float meanCenter = 0.5f * (meanL + meanR);

                const float detailSteady = (i == 0) ? (1.0f - smoothstep (0.0f, 0.20f, out.detail)) : 0.0f;
                const float temporalFlat = std::max (straight, detailSteady);

                const float relAmp = meanCenter / maxPartialAmp;
                float flatMult = 1.0f;
                if (straight > 0.001f && relAmp > 0.025f)
                {
                    const float comp = std::pow (relAmp, 1.0f - 0.36f * straight);
                    const float gentleWarmRolloff = 1.0f / (1.0f + straight * 0.045f * std::max (0.0f, r - 6.0f));
                    const float targetMult = (comp / relAmp) * gentleWarmRolloff;
                    flatMult = 1.0f + (targetMult - 1.0f) * straight;
                }

                if (noiseAmt > 0.01f && relAmp > 0.04f)
                {
                    const float breathy = std::pow (relAmp, 1.0f - 0.25f * noiseAmt) / relAmp;
                    flatMult *= (1.0f + (breathy - 1.0f) * noiseAmt);
                }

                const float scale = pGain * flatMult;
                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    const float rawL = src.ampL[static_cast<size_t> (f)];
                    const float rawR = src.ampR[static_cast<size_t> (f)];
                    float aL = (rawL + (meanL - rawL) * temporalFlat) * scale;
                    float aR = (rawR + (meanR - rawR) * temporalFlat) * scale;
                    if (pureSineMode && i == 0)
                        aL = aR = meanCenter * scale;
                    pp.ampL[static_cast<size_t> (f)] = aL;
                    pp.ampR[static_cast<size_t> (f)] = aR;
                }
                pp.meanL = (pureSineMode && i == 0) ? (meanCenter * scale) : (meanL * scale);
                pp.meanR = (pureSineMode && i == 0) ? (meanCenter * scale) : (meanR * scale);
                pp.meanE = pp.meanL * pp.meanL + pp.meanR * pp.meanR;

                preps.push_back (pp);
            }

            {
                std::vector<const PrepPartial*> sorted;
                sorted.reserve (preps.size());
                for (const auto& pp : preps)
                    sorted.push_back (&pp);
                std::sort (sorted.begin(), sorted.end(), [] (const PrepPartial* a, const PrepPartial* b) { return a->meanE > b->meanE; });

                const int nbCount = std::min (kMaxNoiseBands, static_cast<int> (sorted.size()));
                out.numNoiseBands = nbCount;
                double sqTotal = 0.0;
                double wCentroid = 0.0, wSum = 0.0;
                for (int b = 0; b < nbCount; ++b)
                {
                    const auto* sp = sorted[static_cast<size_t> (b)];
                    auto& nb = out.noiseBands[static_cast<size_t> (b)];
                    nb.freqRatio = sp->ratio;
                    nb.ampL = sp->meanL;
                    nb.ampR = sp->meanR;
                    sqTotal += 0.5 * (static_cast<double> (nb.ampL) * nb.ampL + static_cast<double> (nb.ampR) * nb.ampR);
                    const double e = static_cast<double> (sp->meanE);
                    wCentroid += e * static_cast<double> (sp->ratio);
                    wSum += e;
                }
                out.noiseCentroidRatio = (wSum > 1.0e-12) ? static_cast<float> (std::clamp (wCentroid / wSum, 0.8, 12.0)) : 2.0f;
                out.noiseNormGain = (sqTotal > 1.0e-12) ? (kTargetRms / static_cast<float> (std::sqrt (sqTotal))) : 1.0f;
            }

            const float detailBody = smoothstep (0.28f, 1.0f, out.detail) * (1.0f - 0.82f * straight);

            // Precompute residual base phasors once across all residual bins
            struct ResBin { int bin; int bandIdx; int rot; float cosL, sinL, cosR, sinR, gainNorm; };
            std::vector<ResBin> resBins;
            if (detailBody > 1.0e-4f)
            {
                resBins.reserve (2400);
                for (int b = 0; b < kResBands; ++b)
                {
                    const auto& rb = node.resBands[static_cast<size_t> (b)];
                    if (rb.ratioLow >= kRatioCaps[0])
                        continue;
                    const int b0 = std::max (1, static_cast<int> (std::floor (rb.ratioLow * static_cast<float> (kBaseCycles))));
                    const int b1 = std::min (kTableSize / 2 - 2, static_cast<int> (std::ceil (std::min (rb.ratioHigh, kRatioCaps[0]) * static_cast<float> (kBaseCycles))));
                    if (b1 < b0)
                        continue;
                    const float gainNorm = 0.72f / std::sqrt (static_cast<float> (b1 - b0 + 1));
                    for (int bin = b0; bin <= b1; ++bin)
                    {
                        const uint32_t sL = static_cast<uint32_t> (bin * 19793 + b * 1013 + 7) ^ bakeSeed;
                        const uint32_t sR = sL ^ 0x6a09e667u;
                        const float p0L = hashFloat01 (sL) * juce::MathConstants<float>::twoPi;
                        const float p0R = hashFloat01 (sR) * juce::MathConstants<float>::twoPi;
                        const int rot = ((bin & 1) == 0) ? 1 : -1;
                        resBins.push_back ({ bin, b, rot, std::cos (p0L), std::sin (p0L), std::cos (p0R), std::sin (p0R), gainNorm });
                    }
                }
            }

            std::array<float, kBakeFrames> frameCosPlus {};
            std::array<float, kBakeFrames> frameSinPlus {};
            for (int f = 0; f < kBakeFrames; ++f)
            {
                const float ang = juce::MathConstants<float>::twoPi * static_cast<float> (f) / static_cast<float> (kBakeFrames);
                frameCosPlus[static_cast<size_t> (f)] = std::cos (ang);
                frameSinPlus[static_cast<size_t> (f)] = std::sin (ang);
            }

            std::vector<Complex> spec0L (static_cast<size_t> (kTableSize));
            std::vector<Complex> spec0R (static_cast<size_t> (kTableSize));
            std::vector<Complex> bufL, bufR;

            for (int f = 0; f < kBakeFrames; ++f)
            {
                const int subIdx = f % kNumSubFrames;
                const float cF = frameCosPlus[static_cast<size_t> (f)];
                const float sF = frameSinPlus[static_cast<size_t> (f)];

                std::fill (spec0L.begin(), spec0L.end(), Complex {});
                std::fill (spec0R.begin(), spec0R.end(), Complex {});

                constexpr float scaleHalf0 = 0.5f * static_cast<float> (kTableSize);

                for (const auto& pp : preps)
                {
                    if (pp.ratio >= kRatioCaps[0])
                        continue;

                    float cRot = 1.0f, sRot = 0.0f;
                    if (pp.rotCycles != 0)
                    {
                        cRot = cF;
                        sRot = (pp.rotCycles > 0) ? sF : -sF;
                    }
                    // phL = ph0 + rot*ang
                    const float cL = pp.cosPh0 * cRot - pp.sinPh0 * sRot;
                    const float sL = pp.sinPh0 * cRot + pp.cosPh0 * sRot;
                    // phR = phL + dLR
                    const float cR = cL * pp.cosLR - sL * pp.sinLR;
                    const float sR = sL * pp.cosLR + cL * pp.sinLR;

                    const float aL = pp.ampL[static_cast<size_t> (subIdx)] * scaleHalf0;
                    const float aR = pp.ampR[static_cast<size_t> (subIdx)] * scaleHalf0;

                    const float reL = aL * cL, imL = aL * sL;
                    const float reR = aR * cR, imR = aR * sR;

                    const size_t bPos = static_cast<size_t> (pp.bin);
                    const size_t bNeg = static_cast<size_t> (kTableSize - pp.bin);
                    spec0L[bPos].re += reL; spec0L[bPos].im += imL;
                    spec0L[bNeg].re += reL; spec0L[bNeg].im -= imL;
                    spec0R[bPos].re += reR; spec0R[bPos].im += imR;
                    spec0R[bNeg].re += reR; spec0R[bNeg].im -= imR;
                }

                if (! resBins.empty())
                {
                    for (const auto& rb : resBins)
                    {
                        const auto& band = node.resBands[static_cast<size_t> (rb.bandIdx)];
                        const float rawL = band.ampL[static_cast<size_t> (subIdx)] * detailBody;
                        const float rawR = band.ampR[static_cast<size_t> (subIdx)] * detailBody;
                        if (rawL + rawR < 1.0e-5f)
                            continue;

                        const float aL = rawL * rb.gainNorm * scaleHalf0;
                        const float aR = rawR * rb.gainNorm * scaleHalf0;
                        const float sRotL = (rb.rot > 0) ? sF : -sF;
                        const float cL = rb.cosL * cF - rb.sinL * sRotL;
                        const float sL = rb.sinL * cF + rb.cosL * sRotL;
                        const float cR = rb.cosR * cF + rb.sinR * sRotL; // opposite rot for stereo decorrelation
                        const float sR = rb.sinR * cF - rb.cosR * sRotL;

                        const float reL = aL * cL, imL = aL * sL;
                        const float reR = aR * cR, imR = aR * sR;

                        const size_t bPos = static_cast<size_t> (rb.bin);
                        const size_t bNeg = static_cast<size_t> (kTableSize - rb.bin);
                        spec0L[bPos].re += reL; spec0L[bPos].im += imL;
                        spec0L[bNeg].re += reL; spec0L[bNeg].im -= imL;
                        spec0R[bPos].re += reR; spec0R[bPos].im += imR;
                        spec0R[bNeg].re += reR; spec0R[bNeg].im -= imR;
                    }
                }

                float frameRmsScale = 1.0f;

                for (int m = 0; m < kMipLevels; ++m)
                {
                    const int T = kTableSize >> m;
                    const int maxKeepBin = std::min (T / 2 - 2, static_cast<int> (std::floor (kRatioCaps[static_cast<size_t> (m)] * static_cast<float> (kBaseCycles))));
                    const float mipGain = 1.0f / static_cast<float> (1 << m); // preserves exact amplitude when T_m = T_0 / 2^m

                    if (m == 0)
                    {
                        bufL = spec0L;
                        bufR = spec0R;
                    }
                    else
                    {
                        bufL.assign (static_cast<size_t> (T), Complex {});
                        bufR.assign (static_cast<size_t> (T), Complex {});
                        for (int b = 1; b <= maxKeepBin; ++b)
                        {
                            const size_t bp = static_cast<size_t> (b);
                            const size_t bn = static_cast<size_t> (T - b);
                            bufL[bp] = { spec0L[bp].re * mipGain, spec0L[bp].im * mipGain };
                            bufL[bn] = { spec0L[bp].re * mipGain, -spec0L[bp].im * mipGain };
                            bufR[bp] = { spec0R[bp].re * mipGain, spec0R[bp].im * mipGain };
                            bufR[bn] = { spec0R[bp].re * mipGain, -spec0R[bp].im * mipGain };
                        }
                    }

                    fftInPlace (bufL, true);
                    fftInPlace (bufR, true);

                    auto& dstL = out.framesL[static_cast<size_t> (f)][static_cast<size_t> (m)];
                    auto& dstR = out.framesR[static_cast<size_t> (f)][static_cast<size_t> (m)];
                    dstL.resize (static_cast<size_t> (T));
                    dstR.resize (static_cast<size_t> (T));

                    if (m == 0)
                    {
                        double sumSq = 0.0;
                        for (int n = 0; n < T; ++n)
                        {
                            const float l = bufL[static_cast<size_t> (n)].re;
                            const float r = bufR[static_cast<size_t> (n)].re;
                            dstL[static_cast<size_t> (n)] = l;
                            dstR[static_cast<size_t> (n)] = r;
                            sumSq += 0.5 * (static_cast<double> (l) * l + static_cast<double> (r) * r);
                        }
                        const float rms = static_cast<float> (std::sqrt (sumSq / static_cast<double> (T)));
                        frameRmsScale = (rms > 1.0e-6f) ? (kTargetRms / rms) : 0.0f;
                    }
                    else
                    {
                        for (int n = 0; n < T; ++n)
                        {
                            dstL[static_cast<size_t> (n)] = bufL[static_cast<size_t> (n)].re;
                            dstR[static_cast<size_t> (n)] = bufR[static_cast<size_t> (n)].re;
                        }
                    }

                    for (int n = 0; n < T; ++n)
                    {
                        dstL[static_cast<size_t> (n)] *= frameRmsScale;
                        dstR[static_cast<size_t> (n)] *= frameRmsScale;
                    }
                }
            }

            return out;
        }
    } // namespace detail_dsp

    // Low-CPU stereo wavetable + chorus + tuned SVF noise oscillator
    class FrakmentsOscillator
    {
    public:
        void prepare (double sr)
        {
            if (sr > 1000.0)
                sampleRate = sr;
            for (auto& svf : svfs)
                svf.reset();
            airSvfL.reset();
            airSvfR.reset();
            ctrlStep = 0;
        }

        void reset (float initialPhase01 = 0.0f)
        {
            const double ph = static_cast<double> (initialPhase01) - std::floor (static_cast<double> (initialPhase01));
            tablePhase = ph;
            orgPhaseL  = ph + 0.19;
            orgPhaseL -= std::floor (orgPhaseL);
            orgPhaseR  = ph + 0.61;
            orgPhaseR -= std::floor (orgPhaseR);
            framePhase = 0.0;
            orgModPhase = ph;
            smoothedPos = -1.0f;
            cachedPitchSemis = -9999.0f;
            cachedPitchMul = 1.0;
            cachedPan = -99.0f;
            cachedPanL = 1.0f;
            cachedPanR = 1.0f;
            cachedNoise = -99.0f;
            cachedTonalG = 1.0f;
            cachedNoiseG = 0.0f;
            cachedDtM = -1.0;
            cachedM0 = 0;
            cachedM1 = 0;
            cachedMFrac = 0.0f;
            for (auto& svf : svfs)
                svf.reset();
            airSvfL.reset();
            airSvfR.reset();
            ctrlStep = 0;
        }

        void processStereoSample (const Snapshot* snap, float pos01, double dt, double seed,
                                  float decaySec, float& outL, float& outR)
        {
            outL = 0.0f;
            outR = 0.0f;
            if (snap == nullptr || snap->nodes.empty() || dt <= 0.0)
                return;

            const float clampedTargetPos = std::clamp (pos01, 0.0f, 1.0f);
            if (smoothedPos < 0.0f)
            {
                smoothedPos = clampedTargetPos;
                framePhase = seed - std::floor (seed);
            }
            else
            {
                const float tau = std::max (0.008f, decaySec * 0.25f);
                const float coef = 1.0f - std::exp (-1.0f / (tau * static_cast<float> (sampleRate)));
                smoothedPos += (clampedTargetPos - smoothedPos) * coef;
            }

            const auto& nodes = snap->nodes;
            const int count = static_cast<int> (nodes.size());

            int i0 = 0, i1 = 0;
            float mix = 0.0f;

            if (count == 1 || smoothedPos <= nodes.front().timelinePos)
            {
                i0 = i1 = 0;
            }
            else if (smoothedPos >= nodes.back().timelinePos)
            {
                i0 = i1 = count - 1;
            }
            else
            {
                for (int k = 0; k < count - 1; ++k)
                {
                    if (smoothedPos >= nodes[static_cast<size_t> (k)].timelinePos
                        && smoothedPos <= nodes[static_cast<size_t> (k + 1)].timelinePos)
                    {
                        i0 = k;
                        i1 = k + 1;
                        const float span = nodes[static_cast<size_t> (i1)].timelinePos - nodes[static_cast<size_t> (i0)].timelinePos;
                        mix = (span > 1.0e-5f) ? std::clamp ((smoothedPos - nodes[static_cast<size_t> (i0)].timelinePos) / span, 0.0f, 1.0f) : 0.0f;
                        break;
                    }
                }
            }

            const auto& n0 = nodes[static_cast<size_t> (i0)];
            const auto& n1 = nodes[static_cast<size_t> (i1)];
            if (n0.framesL[0][0].empty())
                return;

            const float w1 = (i0 == i1) ? 0.0f : mix;
            const float w0 = 1.0f - w1;
            // Fast balanced crossfade (~equal power without pow/trig)
            const float gain0 = (i0 == i1) ? 1.0f : (w0 * (1.40f - 0.40f * w0));
            const float gain1 = (i0 == i1) ? 0.0f : (w1 * (1.40f - 0.40f * w1));

            const float effPitchSemis = n0.pitchSemis * w0 + n1.pitchSemis * w1;
            const float effLevel      = n0.level      * w0 + n1.level      * w1;
            const float effPan        = n0.pan        * w0 + n1.pan        * w1;
            const float effNoise      = n0.noise      * w0 + n1.noise      * w1;
            const float effOrganic    = n0.organic    * w0 + n1.organic    * w1;

            if (std::abs (effPitchSemis - cachedPitchSemis) > 1.0e-4f)
            {
                cachedPitchSemis = effPitchSemis;
                cachedPitchMul = (std::abs (effPitchSemis) < 1.0e-4f) ? 1.0 : std::exp2 (static_cast<double> (effPitchSemis) / 12.0);
            }
            const double dtEff = std::clamp (dt * cachedPitchMul, 1.0e-6, 0.48);

            const double cycleInc = dtEff / static_cast<double> (kBaseCycles);
            tablePhase += cycleInc;
            if (tablePhase >= 1.0)
                tablePhase -= 1.0;

            framePhase += 0.85 / sampleRate;
            if (framePhase >= 1.0)
                framePhase -= 1.0;

            if (std::abs (dtEff - cachedDtM) > cachedDtM * 0.005)
            {
                cachedDtM = dtEff;
                const float nyqRatio = std::max (1.0f, 0.45f / static_cast<float> (dtEff));
                const float mipPos = std::clamp (std::log2 (160.0f / nyqRatio), 0.0f, static_cast<float> (kMipLevels - 1));
                cachedM0 = std::clamp (static_cast<int> (mipPos), 0, kMipLevels - 1);
                cachedM1 = std::min (kMipLevels - 1, cachedM0 + 1);
                cachedMFrac = mipPos - static_cast<float> (cachedM0);
            }

            const int m0 = cachedM0;
            const int m1 = cachedM1;
            const float mFrac = cachedMFrac;
            const bool dualMip = (m1 != m0 && mFrac > 0.03f);

            const float fScaled = static_cast<float> (framePhase) * static_cast<float> (kBakeFrames);
            const int f0 = static_cast<int> (fScaled) % kBakeFrames;
            const int f1 = (f0 + 1) % kBakeFrames;
            const float fFrac = fScaled - std::floor (fScaled);

            auto sampleFast = [&] (const BakedNode& bn, double tPh, float& lOut, float& rOut)
            {
                const int T0 = kTableSize >> m0;
                const double pos0 = tPh * static_cast<double> (T0);
                const int i0a = static_cast<int> (pos0) & (T0 - 1);
                const int i0b = (i0a + 1) & (T0 - 1);
                const float fr0 = static_cast<float> (pos0 - static_cast<double> (static_cast<int> (pos0)));

                const float* p0L = bn.framesL[static_cast<size_t> (f0)][static_cast<size_t> (m0)].data();
                const float* p0R = bn.framesR[static_cast<size_t> (f0)][static_cast<size_t> (m0)].data();
                const float* p1L = bn.framesL[static_cast<size_t> (f1)][static_cast<size_t> (m0)].data();
                const float* p1R = bn.framesR[static_cast<size_t> (f1)][static_cast<size_t> (m0)].data();

                const float l0 = p0L[i0a] + (p0L[i0b] - p0L[i0a]) * fr0;
                const float r0 = p0R[i0a] + (p0R[i0b] - p0R[i0a]) * fr0;
                const float l1 = p1L[i0a] + (p1L[i0b] - p1L[i0a]) * fr0;
                const float r1 = p1R[i0a] + (p1R[i0b] - p1R[i0a]) * fr0;
                lOut = l0 + (l1 - l0) * fFrac;
                rOut = r0 + (r1 - r0) * fFrac;

                if (dualMip)
                {
                    const int T1 = kTableSize >> m1;
                    const double pos1 = tPh * static_cast<double> (T1);
                    const int i1a = static_cast<int> (pos1) & (T1 - 1);
                    const int i1b = (i1a + 1) & (T1 - 1);
                    const float fr1 = static_cast<float> (pos1 - static_cast<double> (static_cast<int> (pos1)));

                    const float* q0L = bn.framesL[static_cast<size_t> (f0)][static_cast<size_t> (m1)].data();
                    const float* q0R = bn.framesR[static_cast<size_t> (f0)][static_cast<size_t> (m1)].data();
                    const float* q1L = bn.framesL[static_cast<size_t> (f1)][static_cast<size_t> (m1)].data();
                    const float* q1R = bn.framesR[static_cast<size_t> (f1)][static_cast<size_t> (m1)].data();

                    const float ml0 = q0L[i1a] + (q0L[i1b] - q0L[i1a]) * fr1;
                    const float mr0 = q0R[i1a] + (q0R[i1b] - q0R[i1a]) * fr1;
                    const float ml1 = q1L[i1a] + (q1L[i1b] - q1L[i1a]) * fr1;
                    const float mr1 = q1R[i1a] + (q1R[i1b] - q1R[i1a]) * fr1;
                    lOut += (ml0 + (ml1 - ml0) * fFrac - lOut) * mFrac;
                    rOut += (mr0 + (mr1 - mr0) * fFrac - rOut) * mFrac;
                }
            };

            auto sampleSingleMip = [&] (const BakedNode& bn, double tPh, int mip, float& lOut, float& rOut)
            {
                const int T = kTableSize >> mip;
                const double pos = tPh * static_cast<double> (T);
                const int ia = static_cast<int> (pos) & (T - 1);
                const int ib = (ia + 1) & (T - 1);
                const float fr = static_cast<float> (pos - static_cast<double> (static_cast<int> (pos)));

                const float* p0L = bn.framesL[static_cast<size_t> (f0)][static_cast<size_t> (mip)].data();
                const float* p0R = bn.framesR[static_cast<size_t> (f0)][static_cast<size_t> (mip)].data();
                const float* p1L = bn.framesL[static_cast<size_t> (f1)][static_cast<size_t> (mip)].data();
                const float* p1R = bn.framesR[static_cast<size_t> (f1)][static_cast<size_t> (mip)].data();

                const float l0 = p0L[ia] + (p0L[ib] - p0L[ia]) * fr;
                const float r0 = p0R[ia] + (p0R[ib] - p0R[ia]) * fr;
                const float l1 = p1L[ia] + (p1L[ib] - p1L[ia]) * fr;
                const float r1 = p1R[ia] + (p1R[ib] - p1R[ia]) * fr;
                lOut = l0 + (l1 - l0) * fFrac;
                rOut = r0 + (r1 - r0) * fFrac;
            };

            float mainL = 0.0f, mainR = 0.0f;
            sampleFast (n0, tablePhase, mainL, mainR);
            if (i0 != i1)
            {
                float bL = 0.0f, bR = 0.0f;
                sampleFast (n1, tablePhase, bL, bR);
                mainL = mainL * gain0 + bL * gain1;
                mainR = mainR * gain0 + bR * gain1;
            }

            // ORGANIC: Stereo dimensional chorus using symmetric +-detuned phase taps (zero trig calls)
            if (effOrganic > 0.005f)
            {
                orgModPhase += 0.23 / sampleRate;
                if (orgModPhase >= 1.0)
                    orgModPhase -= 1.0;
                const double tri = (orgModPhase < 0.5) ? (4.0 * orgModPhase - 1.0) : (3.0 - 4.0 * orgModPhase);
                const double detRatio = 0.0036 * static_cast<double> (effOrganic) * (1.0 + 0.22 * tri);

                orgPhaseL += cycleInc * (1.0 - detRatio);
                if (orgPhaseL >= 1.0) orgPhaseL -= 1.0;
                orgPhaseR += cycleInc * (1.0 + detRatio);
                if (orgPhaseR >= 1.0) orgPhaseR -= 1.0;

                const int orgMip = (mFrac > 0.5f) ? m1 : m0;
                float cL_l = 0.0f, cL_r = 0.0f, cR_l = 0.0f, cR_r = 0.0f;
                sampleSingleMip (n0, orgPhaseL, orgMip, cL_l, cL_r);
                sampleSingleMip (n0, orgPhaseR, orgMip, cR_l, cR_r);
                if (i0 != i1)
                {
                    float bLl = 0.0f, bLr = 0.0f, bRl = 0.0f, bRr = 0.0f;
                    sampleSingleMip (n1, orgPhaseL, orgMip, bLl, bLr);
                    sampleSingleMip (n1, orgPhaseR, orgMip, bRl, bRr);
                    cL_l = cL_l * gain0 + bLl * gain1;
                    cL_r = cL_r * gain0 + bLr * gain1;
                    cR_l = cR_l * gain0 + bRl * gain1;
                    cR_r = cR_r * gain0 + bRr * gain1;
                }

                const float wetL = 0.78f * cL_l + 0.22f * cR_r;
                const float wetR = 0.78f * cR_r + 0.22f * cL_l;
                const float wetG = effOrganic * 0.66f;
                const float dryG = 1.0f - 0.34f * effOrganic;
                mainL = mainL * dryG + wetL * wetG;
                mainR = mainR * dryG + wetR * wetG;
            }

            // NOISE: Convert grain progressively into keyboard-tracked tuned stereo noise
            if (effNoise > 0.002f)
            {
                if (std::abs (effNoise - cachedNoise) > 1.0e-4f)
                {
                    cachedNoise = effNoise;
                    const float noiseBlend = detail_dsp::smoothstep (0.0f, 1.0f, effNoise);
                    cachedTonalG = std::cos (noiseBlend * juce::MathConstants<float>::halfPi);
                    cachedNoiseG = std::sin (noiseBlend * juce::MathConstants<float>::halfPi);
                }

                const float baseHz = static_cast<float> (dtEff * sampleRate);

                if ((ctrlStep++ & 7) == 0)
                {
                    const float qBand = 20.0f + 10.0f * cachedNoise;
                    const float normRef = (w0 * n0.noiseNormGain + w1 * n1.noiseNormGain);
                    const int nb0 = n0.numNoiseBands;
                    const int nb1 = (i0 != i1) ? n1.numNoiseBands : 0;

                    for (int b = 0; b < kMaxNoiseBands; ++b)
                    {
                        float r = 1.0f, aL = 0.0f, aR = 0.0f;
                        if (b < nb0 && b < nb1)
                        {
                            r  = n0.noiseBands[static_cast<size_t> (b)].freqRatio * w0 + n1.noiseBands[static_cast<size_t> (b)].freqRatio * w1;
                            aL = n0.noiseBands[static_cast<size_t> (b)].ampL * gain0 + n1.noiseBands[static_cast<size_t> (b)].ampL * gain1;
                            aR = n0.noiseBands[static_cast<size_t> (b)].ampR * gain0 + n1.noiseBands[static_cast<size_t> (b)].ampR * gain1;
                        }
                        else if (b < nb0)
                        {
                            r  = n0.noiseBands[static_cast<size_t> (b)].freqRatio;
                            aL = n0.noiseBands[static_cast<size_t> (b)].ampL * gain0;
                            aR = n0.noiseBands[static_cast<size_t> (b)].ampR * gain0;
                        }
                        else if (b < nb1)
                        {
                            r  = n1.noiseBands[static_cast<size_t> (b)].freqRatio;
                            aL = n1.noiseBands[static_cast<size_t> (b)].ampL * gain1;
                            aR = n1.noiseBands[static_cast<size_t> (b)].ampR * gain1;
                        }

                        svfs[static_cast<size_t> (b)].update (baseHz * r, qBand, sampleRate, aL * normRef, aR * normRef);
                    }

                    const float cRatio = n0.noiseCentroidRatio * w0 + n1.noiseCentroidRatio * w1;
                    const float fcAir = std::clamp (baseHz * cRatio, 80.0f, static_cast<float> (0.40 * sampleRate));
                    airSvfL.update (fcAir, 2.8f, sampleRate, 0.14f * kTargetRms, 0.0f);
                    airSvfR.update (fcAir, 2.8f, sampleRate, 0.0f, 0.14f * kTargetRms);
                }

                const float wNoiseL = nextUnitNoise();
                const float wNoiseR = nextUnitNoise();
                const float driveA = 0.84f * wNoiseL + 0.16f * wNoiseR;
                const float driveB = 0.84f * wNoiseR + 0.16f * wNoiseL;

                float nOutL = 0.0f, nOutR = 0.0f;
                const int activeBands = std::max (n0.numNoiseBands, (i0 != i1) ? n1.numNoiseBands : 0);
                for (int b = 0; b < activeBands; ++b)
                    svfs[static_cast<size_t> (b)].process (((b & 1) == 0) ? driveA : driveB, nOutL, nOutR);

                nOutL += airSvfL.processMono (wNoiseL);
                nOutR += airSvfR.processMono (wNoiseR);

                mainL = mainL * cachedTonalG + nOutL * cachedNoiseG;
                mainR = mainR * cachedTonalG + nOutR * cachedNoiseG;
            }

            if (std::abs (effPan - cachedPan) > 1.0e-4f)
            {
                cachedPan = effPan;
                const float panClamped = std::clamp (effPan, -1.0f, 1.0f);
                const float panAngle = (panClamped + 1.0f) * 0.25f * juce::MathConstants<float>::pi;
                cachedPanL = std::cos (panAngle) * 1.4142135f;
                cachedPanR = std::sin (panAngle) * 1.4142135f;
            }

            outL = mainL * effLevel * cachedPanL;
            outR = mainR * effLevel * cachedPanR;
        }

    private:
        struct SvfBand
        {
            float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
            float normL = 0.0f, normR = 0.0f;
            float ic1 = 0.0f, ic2 = 0.0f;
            bool active = false;

            void reset() noexcept { ic1 = 0.0f; ic2 = 0.0f; active = false; }

            void update (float fc, float q, double sr, float ampL, float ampR) noexcept
            {
                if (fc < 22.0f || fc > static_cast<float> (0.43 * sr) || (std::abs (ampL) + std::abs (ampR)) < 1.0e-5f)
                {
                    active = false;
                    normL = 0.0f;
                    normR = 0.0f;
                    return;
                }
                active = true;
                const float g = std::tan (juce::MathConstants<float>::pi * fc / static_cast<float> (sr));
                const float k = 1.0f / std::max (0.5f, q);
                a1 = 1.0f / (1.0f + g * (g + k));
                a2 = g * a1;
                a3 = g * a2;

                const float invRms = 1.0f / std::sqrt (std::max (1.0e-6f, q * juce::MathConstants<float>::pi * fc / static_cast<float> (sr)));
                normL = ampL * invRms;
                normR = ampR * invRms;
            }

            void process (float x, float& sumL, float& sumR) noexcept
            {
                if (! active)
                    return;
                const float v3 = x - ic2;
                const float v1 = a1 * ic1 + a2 * v3;
                const float v2 = ic2 + a2 * ic1 + a3 * v3;
                ic1 = 2.0f * v1 - ic1;
                ic2 = 2.0f * v2 - ic2;
                sumL += v1 * normL;
                sumR += v1 * normR;
            }

            float processMono (float x) noexcept
            {
                if (! active)
                    return 0.0f;
                const float v3 = x - ic2;
                const float v1 = a1 * ic1 + a2 * v3;
                const float v2 = ic2 + a2 * ic1 + a3 * v3;
                ic1 = 2.0f * v1 - ic1;
                ic2 = 2.0f * v2 - ic2;
                return v1 * (normL + normR);
            }
        };

        float nextUnitNoise() noexcept
        {
            rngState ^= rngState << 13;
            rngState ^= rngState >> 17;
            rngState ^= rngState << 5;
            return static_cast<float> (rngState) * (3.464101615f / 4294967296.0f) - 1.732050808f;
        }

        double sampleRate = 44100.0;
        double tablePhase = 0.0;
        double orgPhaseL  = 0.19;
        double orgPhaseR  = 0.61;
        double framePhase = 0.0;
        double orgModPhase = 0.0;
        float smoothedPos = -1.0f;

        float  cachedPitchSemis = -9999.0f;
        double cachedPitchMul   = 1.0;
        float  cachedPan        = -99.0f;
        float  cachedPanL       = 1.0f;
        float  cachedPanR       = 1.0f;
        float  cachedNoise      = -99.0f;
        float  cachedTonalG     = 1.0f;
        float  cachedNoiseG     = 0.0f;
        double cachedDtM        = -1.0;
        int    cachedM0         = 0;
        int    cachedM1         = 0;
        float  cachedMFrac      = 0.0f;

        uint32_t rngState = 2463534242u;
        uint32_t ctrlStep = 0;

        std::array<SvfBand, kMaxNoiseBands> svfs {};
        SvfBand airSvfL, airSvfR;
    };

    class FrakmentsPreviewPlayer
    {
    public:
        void prepare (double sr)
        {
            if (sr > 1000.0)
                sampleRate = sr;
            osc.prepare (sampleRate);
            osc.reset (0.0f);
            env = 0.0f;
            gate = false;
        }

        void trigger (const Fragment& frag)
        {
            TimelineNode node;
            node.timelinePos = 0.5f;
            node.colour      = frag.colour;
            node.level       = 1.0f;
            node.pitchSemis  = 0.0f;
            node.pan         = 0.0f;
            node.straighten  = 0.0f;
            node.detail      = 1.0f;
            node.noise       = 0.0f;
            node.organic     = 1.0f;
            node.previewHz   = frag.previewHz;
            node.partials    = frag.partials;
            node.resBands    = frag.resBands;

            auto snap = std::make_shared<Snapshot>();
            snap->nodes.push_back (detail_dsp::bakeNode (node, 777u));

            const juce::SpinLock::ScopedLockType sl (lock);
            pendingSnap = std::move (snap);
            pendingHz = std::clamp (frag.previewHz, 40.0f, 1500.0f);
            hasPending = true;
            shouldGate = true;
        }

        void release()
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            shouldGate = false;
        }

        void process (juce::AudioBuffer<float>& buffer)
        {
            {
                const juce::SpinLock::ScopedTryLockType sl (lock);
                if (sl.isLocked())
                {
                    if (hasPending)
                    {
                        activeSnap = std::move (pendingSnap);
                        activeHz   = pendingHz;
                        hasPending = false;
                        osc.reset (0.0f);
                    }
                    gate = shouldGate;
                }
            }

            if (activeSnap == nullptr || (! gate && env <= 1.0e-4f))
                return;

            const int numSamples = buffer.getNumSamples();
            float* outL = buffer.getWritePointer (0);
            float* outR = (buffer.getNumChannels() > 1) ? buffer.getWritePointer (1) : nullptr;

            const double dt = static_cast<double> (activeHz) / sampleRate;
            const float attInc = 1.0f / std::max (1.0f, 0.008f * static_cast<float> (sampleRate));
            const float relCoef = std::exp (-1.0f / (0.08f * static_cast<float> (sampleRate)));

            for (int i = 0; i < numSamples; ++i)
            {
                if (gate)
                    env = std::min (1.0f, env + attInc);
                else
                {
                    env *= relCoef;
                    if (env <= 1.0e-4f)
                    {
                        env = 0.0f;
                        break;
                    }
                }

                float sL = 0.0f, sR = 0.0f;
                osc.processStereoSample (activeSnap.get(), 0.5f, dt, 0.25, 0.20f, sL, sR);
                const float g = env * 0.42f;
                outL[i] += sL * g;
                if (outR != nullptr)
                    outR[i] += sR * g;
            }
        }

    private:
        juce::SpinLock lock;
        std::shared_ptr<const Snapshot> activeSnap;
        std::shared_ptr<const Snapshot> pendingSnap;
        double sampleRate = 44100.0;
        float activeHz = 261.6256f;
        float pendingHz = 261.6256f;
        bool hasPending = false;
        bool shouldGate = false;
        bool gate = false;
        float env = 0.0f;
        FrakmentsOscillator osc;
    };

    class FrakmentsStore
    {
    public:
        FrakmentsStore()
        {
            resetToDefault();
        }

        DisplayState display;
        std::function<void (std::shared_ptr<const Snapshot>)> onSnapshotReady;
        std::function<void (const Fragment&)> onPreviewStart;
        std::function<void()> onPreviewStop;

        static juce::File getGrainsDirectory()
        {
            const auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                 .getChildFile ("DIFFRAKT")
                                 .getChildFile ("Grains");
            dir.createDirectory();
            return dir;
        }

        void resetToDefault()
        {
            const juce::ScopedLock sl (stateLock);
            samplePath.clear();
            sampleName = "FACTORY TIMBRES";
            cloud.clear();
            nodes.clear();
            selectedNode = 0;

            auto makeSynthFrag = [] (int idx, float x, float y, juce::Colour col,
                                     std::initializer_list<std::pair<float, float>> harmonicAmps)
            {
                Fragment f;
                f.cloudX = x;
                f.cloudY = y;
                f.colour = col;
                f.previewHz = 130.8128f;
                f.samplePos01 = static_cast<float> (idx) / 7.0f;
                int pi = 0;
                for (const auto& [ratio, amp] : harmonicAmps)
                {
                    Partial p;
                    p.freqRatio = ratio;
                    p.phase0 = detail_dsp::hashFloat01 (static_cast<uint32_t> (idx * 97 + pi * 31)) * juce::MathConstants<float>::twoPi;
                    p.dPhaseLR = ((pi & 1) == 0 ? 0.35f : -0.35f) * (ratio > 1.05f ? 1.0f : 0.0f);
                    p.rotCycles = (ratio > 1.05f) ? (((pi & 1) == 0) ? 1 : -1) : 0;
                    for (int sf = 0; sf < kNumSubFrames; ++sf)
                    {
                        const float mod = 1.0f + 0.14f * std::sin (juce::MathConstants<float>::twoPi * static_cast<float> (sf) / static_cast<float> (kNumSubFrames) + static_cast<float> (pi));
                        p.ampL[static_cast<size_t> (sf)] = amp * mod;
                        p.ampR[static_cast<size_t> (sf)] = amp * (2.0f - mod);
                    }
                    f.partials.push_back (p);
                    ++pi;
                }
                return f;
            };

            cloud.push_back (makeSynthFrag (0, 0.18f, 0.68f, juce::Colour (0xff2ee6a6),
                                            { {1.0f, 1.0f}, {2.0f, 0.38f}, {3.0f, 0.18f}, {4.0f, 0.08f}, {5.0f, 0.04f} }));
            cloud.push_back (makeSynthFrag (1, 0.38f, 0.36f, juce::Colour (0xff36d8e6),
                                            { {1.0f, 0.90f}, {2.0f, 0.50f}, {2.76f, 0.36f}, {4.02f, 0.25f}, {5.41f, 0.18f}, {6.9f, 0.10f} }));
            cloud.push_back (makeSynthFrag (2, 0.62f, 0.54f, juce::Colour (0xffb48cff),
                                            { {1.0f, 0.80f}, {1.5f, 0.55f}, {2.0f, 0.65f}, {3.0f, 0.42f}, {4.0f, 0.30f}, {5.0f, 0.22f}, {6.0f, 0.14f} }));
            cloud.push_back (makeSynthFrag (3, 0.82f, 0.32f, juce::Colour (0xfff2ba49),
                                            { {1.0f, 0.85f}, {1.26f, 0.55f}, {1.50f, 0.52f}, {2.0f, 0.45f}, {2.52f, 0.30f}, {3.0f, 0.25f}, {4.0f, 0.16f} }));
            cloud.push_back (makeSynthFrag (4, 0.28f, 0.22f, juce::Colour (0xffe85ca8),
                                            { {1.0f, 0.92f}, {3.0f, 0.45f}, {5.0f, 0.28f}, {7.0f, 0.16f}, {9.0f, 0.09f} }));
            cloud.push_back (makeSynthFrag (5, 0.72f, 0.78f, juce::Colour (0xff8be04e),
                                            { {1.0f, 0.85f}, {2.0f, 0.70f}, {3.0f, 0.52f}, {4.0f, 0.38f}, {5.0f, 0.26f}, {6.0f, 0.18f}, {7.0f, 0.12f}, {8.0f, 0.08f} }));

            static constexpr int defIdx[4] = { 0, 1, 2, 3 };
            static constexpr float defPos[4] = { 0.05f, 0.35f, 0.68f, 0.95f };
            for (int i = 0; i < 4; ++i)
                nodes.push_back (makeNodeFromFragment (cloud[static_cast<size_t> (defIdx[i])], defIdx[i], defPos[i]));

            bakeAllLocked();
            ++uiRevision;
            publishLocked();
        }

        bool loadFromSamplerData (const SamplerData& data, const juce::String& path)
        {
            if (data.numSamples < 64 || data.ch0.empty())
                return false;

            if (onPreviewStop)
                onPreviewStop();

            float globalPeak = 0.0f;
            for (int i = 0; i < data.numSamples; ++i)
            {
                const float l = std::abs (data.ch0[static_cast<size_t> (i)]);
                const float r = (data.numChannels > 1 && ! data.ch1.empty()) ? std::abs (data.ch1[static_cast<size_t> (i)]) : 0.0f;
                globalPeak = std::max (globalPeak, std::max (l, r));
            }
            if (globalPeak < 1.0e-5f)
                return false;

            const float thresh = globalPeak * 0.02f;
            int activeStart = 0;
            int activeEnd = data.numSamples - 1;
            while (activeStart < data.numSamples - 1)
            {
                const float l = std::abs (data.ch0[static_cast<size_t> (activeStart)]);
                const float r = (data.numChannels > 1 && ! data.ch1.empty()) ? std::abs (data.ch1[static_cast<size_t> (activeStart)]) : 0.0f;
                if (std::max (l, r) >= thresh)
                    break;
                ++activeStart;
            }
            while (activeEnd > activeStart)
            {
                const float l = std::abs (data.ch0[static_cast<size_t> (activeEnd)]);
                const float r = (data.numChannels > 1 && ! data.ch1.empty()) ? std::abs (data.ch1[static_cast<size_t> (activeEnd)]) : 0.0f;
                if (std::max (l, r) >= thresh)
                    break;
                --activeEnd;
            }
            if (activeEnd - activeStart < 256)
            {
                activeStart = 0;
                activeEnd = data.numSamples - 1;
            }

            const float sampleRootHz = detail_dsp::estimateSampleRootHz (data, activeStart, activeEnd);

            std::vector<float> hann (static_cast<size_t> (kFftSize));
            for (int i = 0; i < kFftSize; ++i)
                hann[static_cast<size_t> (i)] = 0.5f * (1.0f - std::cos (juce::MathConstants<float>::twoPi * static_cast<float> (i) / static_cast<float> (kFftSize - 1)));

            std::vector<Fragment> newCloud;
            newCloud.reserve (kNumCloudOrbs);

            const int activeLen = std::max (1, activeEnd - activeStart);
            const int probeCandidates = kNumCloudOrbs * 2;
            std::vector<int> centers;
            centers.reserve (kNumCloudOrbs);

            for (int c = 0; c < probeCandidates && static_cast<int> (centers.size()) < kNumCloudOrbs; ++c)
            {
                const float frac = (static_cast<float> (c) + 0.5f) / static_cast<float> (probeCandidates);
                const int candCenter = activeStart + static_cast<int> (frac * static_cast<float> (activeLen));
                double eSum = 0.0;
                const int checkHalf = std::min (512, activeLen / 4 + 1);
                for (int k = -checkHalf; k <= checkHalf; ++k)
                {
                    const size_t s = static_cast<size_t> (std::clamp (candCenter + k, 0, data.numSamples - 1));
                    const float v = data.ch0[s];
                    eSum += static_cast<double> (v) * v;
                }
                const float localRms = static_cast<float> (std::sqrt (eSum / static_cast<double> (2 * checkHalf + 1)));
                if (localRms >= globalPeak * 0.018f)
                    centers.push_back (candCenter);
            }

            if (centers.empty())
            {
                for (int i = 0; i < kNumCloudOrbs; ++i)
                {
                    const float frac = (static_cast<float> (i) + 0.5f) / static_cast<float> (kNumCloudOrbs);
                    centers.push_back (activeStart + static_cast<int> (frac * static_cast<float> (activeLen)));
                }
            }

            for (int i = 0; i < static_cast<int> (centers.size()); ++i)
            {
                const float pos01 = static_cast<float> (centers[static_cast<size_t> (i)] - activeStart) / static_cast<float> (activeLen);
                newCloud.push_back (detail_dsp::analyseFragment (data, centers[static_cast<size_t> (i)], sampleRootHz, pos01, i, hann));
            }

            if (newCloud.empty())
                return false;

            const juce::ScopedLock sl (stateLock);
            samplePath = path;
            sampleName = juce::File (path).getFileNameWithoutExtension();
            cloud = std::move (newCloud);

            std::vector<TimelineNode> keptImported;
            for (const auto& existing : nodes)
            {
                if (existing.cloudId < 0)
                    keptImported.push_back (existing);
            }

            nodes = std::move (keptImported);
            if (nodes.empty())
            {
                const int cN = static_cast<int> (cloud.size());
                static constexpr float defPos[4] = { 0.05f, 0.35f, 0.68f, 0.95f };
                for (int i = 0; i < 4; ++i)
                {
                    const int cid = std::clamp ((i * (cN - 1)) / 3, 0, cN - 1);
                    nodes.push_back (makeNodeFromFragment (cloud[static_cast<size_t> (cid)], cid, defPos[i]));
                }
            }

            sortNodesLocked();
            selectedNode = 0;
            bakeAllLocked();
            ++uiRevision;
            publishLocked();
            return true;
        }

        std::shared_ptr<const Snapshot> getSnapshot() const
        {
            const juce::SpinLock::ScopedLockType sl (snapLock);
            return published;
        }

        juce::String getSamplePath() const { const juce::ScopedLock sl (stateLock); return samplePath; }
        juce::String getSampleName() const { const juce::ScopedLock sl (stateLock); return sampleName; }
        const std::vector<Fragment>& getCloud() const { return cloud; }
        const std::vector<TimelineNode>& getNodes() const { return nodes; }
        int getSelectedNodeIndex() const { return selectedNode; }

        const TimelineNode* getSelectedNode() const
        {
            if (selectedNode >= 0 && selectedNode < static_cast<int> (nodes.size()))
                return &nodes[static_cast<size_t> (selectedNode)];
            return nullptr;
        }

        void selectNode (int idx)
        {
            const juce::ScopedLock sl (stateLock);
            if (idx >= 0 && idx < static_cast<int> (nodes.size()))
            {
                selectedNode = idx;
                ++uiRevision;
            }
        }

        void addNode (int cloudIdx, float pos01)
        {
            const juce::ScopedLock sl (stateLock);
            if (cloudIdx < 0 || cloudIdx >= static_cast<int> (cloud.size()) || nodes.size() >= 12)
                return;

            auto n = makeNodeFromFragment (cloud[static_cast<size_t> (cloudIdx)], cloudIdx, std::clamp (pos01, 0.0f, 1.0f));
            nodes.push_back (n);
            const int addedIdx = sortAndTrackIndex (static_cast<int> (nodes.size()) - 1);
            selectedNode = addedIdx;
            bakeAllLocked();
            ++uiRevision;
            publishLocked();
        }

        void removeNode (int idx)
        {
            const juce::ScopedLock sl (stateLock);
            if (nodes.size() <= 1 || idx < 0 || idx >= static_cast<int> (nodes.size()))
                return;
            nodes.erase (nodes.begin() + idx);
            selectedNode = std::clamp (selectedNode, 0, static_cast<int> (nodes.size()) - 1);
            bakeAllLocked();
            ++uiRevision;
            publishLocked();
        }

        void moveNode (int idx, float newPos01)
        {
            const juce::ScopedLock sl (stateLock);
            if (idx < 0 || idx >= static_cast<int> (nodes.size()))
                return;
            nodes[static_cast<size_t> (idx)].timelinePos = std::clamp (newPos01, 0.0f, 1.0f);
            selectedNode = sortAndTrackIndex (idx);
            bakeAllLocked();
            ++uiRevision;
            publishLocked();
        }

        void updateSelectedNode (float level, float pitchSemis, float straighten, float detail,
                                 float noise, float organic, float pan)
        {
            const juce::ScopedLock sl (stateLock);
            if (selectedNode < 0 || selectedNode >= static_cast<int> (nodes.size()))
                return;

            auto& n = nodes[static_cast<size_t> (selectedNode)];
            const bool needRebake = (std::abs (n.straighten - straighten) > 1.0e-4f)
                                 || (std::abs (n.detail     - detail)     > 1.0e-4f)
                                 || (std::abs (n.noise      - noise)      > 1.0e-4f)
                                 || (std::abs (n.organic    - organic)    > 1.0e-4f);

            n.level      = std::clamp (level, 0.0f, 1.5f);
            n.pitchSemis = std::clamp (pitchSemis, -24.0f, 24.0f);
            n.pan        = std::clamp (pan, -1.0f, 1.0f);
            n.straighten = std::clamp (straighten, 0.0f, 1.0f);
            n.detail     = std::clamp (detail, 0.0f, 1.0f);
            n.noise      = std::clamp (noise, 0.0f, 1.0f);
            n.organic    = std::clamp (organic, 0.0f, 1.0f);

            if (needRebake || bakedNodes.size() != nodes.size())
            {
                if (bakedNodes.size() != nodes.size())
                    bakeAllLocked();
                else
                    bakedNodes[static_cast<size_t> (selectedNode)] = detail_dsp::bakeNode (n, static_cast<uint32_t> (selectedNode * 7919 + 42));
            }
            else
            {
                auto& bn = bakedNodes[static_cast<size_t> (selectedNode)];
                bn.level      = n.level;
                bn.pitchSemis = n.pitchSemis;
                bn.pan        = n.pan;
            }
            ++uiRevision;
            publishLocked();
        }

        void autoPopulateFour()
        {
            const juce::ScopedLock sl (stateLock);
            if (cloud.empty())
                return;
            nodes.clear();
            const int cN = static_cast<int> (cloud.size());
            static constexpr float pos[4] = { 0.05f, 0.35f, 0.68f, 0.95f };
            for (int i = 0; i < 4; ++i)
            {
                const int cid = std::clamp ((i * (cN - 1)) / 3, 0, cN - 1);
                nodes.push_back (makeNodeFromFragment (cloud[static_cast<size_t> (cid)], cid, pos[i]));
            }
            selectedNode = 0;
            bakeAllLocked();
            ++uiRevision;
            publishLocked();
        }

        void randomizeTimeline (uint32_t seed)
        {
            const juce::ScopedLock sl (stateLock);
            if (cloud.empty())
                return;
            juce::Random rng (static_cast<juce::int64> (seed));
            const int num = 3 + rng.nextInt (4);
            nodes.clear();
            for (int i = 0; i < num; ++i)
            {
                const int cid = rng.nextInt (static_cast<int> (cloud.size()));
                const float p = (num > 1) ? (0.04f + 0.92f * static_cast<float> (i) / static_cast<float> (num - 1)) : 0.5f;
                nodes.push_back (makeNodeFromFragment (cloud[static_cast<size_t> (cid)], cid, p));
            }
            selectedNode = 0;
            bakeAllLocked();
            ++uiRevision;
            publishLocked();
        }

        void startOrbPreview (int cloudIdx)
        {
            const juce::ScopedLock sl (stateLock);
            if (cloudIdx >= 0 && cloudIdx < static_cast<int> (cloud.size()) && onPreviewStart)
                onPreviewStart (cloud[static_cast<size_t> (cloudIdx)]);
        }

        void stopOrbPreview()
        {
            if (onPreviewStop)
                onPreviewStop();
        }

        uint32_t getUiRevision() const noexcept { return uiRevision.load (std::memory_order_relaxed); }

        bool saveNodeToFile (int idx, const juce::File& file) const
        {
            const juce::ScopedLock sl (stateLock);
            if (idx < 0 || idx >= static_cast<int> (nodes.size()))
                return false;

            const auto& n = nodes[static_cast<size_t> (idx)];
            juce::DynamicObject::Ptr obj = new juce::DynamicObject();
            obj->setProperty ("format", "DIFFRAKT_GRAIN_V2");
            obj->setProperty ("colour", static_cast<juce::int64> (n.colour.getARGB()));
            obj->setProperty ("level", n.level);
            obj->setProperty ("pitch", n.pitchSemis);
            obj->setProperty ("pan", n.pan);
            obj->setProperty ("straighten", n.straighten);
            obj->setProperty ("detail", n.detail);
            obj->setProperty ("noise", n.noise);
            obj->setProperty ("organic", n.organic);
            obj->setProperty ("previewHz", n.previewHz);

            juce::Array<juce::var> pArr;
            for (const auto& pt : n.partials)
            {
                juce::DynamicObject::Ptr po = new juce::DynamicObject();
                po->setProperty ("r", pt.freqRatio);
                po->setProperty ("ph", pt.phase0);
                po->setProperty ("dp", pt.dPhaseLR);
                po->setProperty ("rc", pt.rotCycles);
                juce::Array<juce::var> aL, aR;
                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    aL.add (pt.ampL[static_cast<size_t> (f)]);
                    aR.add (pt.ampR[static_cast<size_t> (f)]);
                }
                po->setProperty ("l", aL);
                po->setProperty ("rA", aR);
                pArr.add (juce::var (po.get()));
            }
            obj->setProperty ("partials", pArr);

            juce::Array<juce::var> rbArr;
            for (const auto& rb : n.resBands)
            {
                juce::DynamicObject::Ptr ro = new juce::DynamicObject();
                ro->setProperty ("lo", rb.ratioLow);
                ro->setProperty ("hi", rb.ratioHigh);
                juce::Array<juce::var> aL, aR;
                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    aL.add (rb.ampL[static_cast<size_t> (f)]);
                    aR.add (rb.ampR[static_cast<size_t> (f)]);
                }
                ro->setProperty ("l", aL);
                ro->setProperty ("rA", aR);
                rbArr.add (juce::var (ro.get()));
            }
            obj->setProperty ("resBands", rbArr);

            return file.replaceWithText (juce::JSON::toString (juce::var (obj.get()), false));
        }

        bool importGrainFile (const juce::File& file, float pos01)
        {
            const auto text = file.loadFileAsString();
            const auto parsed = juce::JSON::parse (text);
            auto* obj = parsed.getDynamicObject();
            if (obj == nullptr)
                return false;

            TimelineNode n;
            n.timelinePos = std::clamp (pos01, 0.0f, 1.0f);
            n.cloudId     = -1;
            n.colour      = juce::Colour (static_cast<uint32_t> (static_cast<juce::int64> (obj->getProperty ("colour"))));
            n.level       = obj->hasProperty ("level")      ? static_cast<float> (obj->getProperty ("level"))      : 1.0f;
            n.pitchSemis  = obj->hasProperty ("pitch")      ? static_cast<float> (obj->getProperty ("pitch"))      : 0.0f;
            n.pan         = obj->hasProperty ("pan")        ? static_cast<float> (obj->getProperty ("pan"))        : 0.0f;
            n.straighten  = obj->hasProperty ("straighten") ? static_cast<float> (obj->getProperty ("straighten")) : 0.0f;
            n.detail      = obj->hasProperty ("detail")     ? static_cast<float> (obj->getProperty ("detail"))     : 1.0f;
            n.noise       = obj->hasProperty ("noise")      ? static_cast<float> (obj->getProperty ("noise"))      : 0.0f;
            n.organic     = obj->hasProperty ("organic")    ? static_cast<float> (obj->getProperty ("organic"))    : 1.0f;
            n.previewHz   = obj->hasProperty ("previewHz")  ? static_cast<float> (obj->getProperty ("previewHz"))  : 261.6256f;

            if (auto* pArr = obj->getProperty ("partials").getArray())
            {
                for (const auto& pv : *pArr)
                {
                    if (auto* po = pv.getDynamicObject())
                    {
                        Partial pt;
                        pt.freqRatio = static_cast<float> (po->getProperty ("r"));
                        pt.phase0    = static_cast<float> (po->getProperty ("ph"));
                        pt.dPhaseLR  = po->hasProperty ("dp") ? static_cast<float> (po->getProperty ("dp")) : 0.0f;
                        pt.rotCycles = po->hasProperty ("rc") ? static_cast<int>   (po->getProperty ("rc")) : 0;
                        auto* aL = po->getProperty ("l").getArray();
                        auto* aR = po->getProperty ("rA").getArray();
                        for (int f = 0; f < kNumSubFrames; ++f)
                        {
                            pt.ampL[static_cast<size_t> (f)] = (aL != nullptr && f < aL->size()) ? static_cast<float> ((*aL)[f]) : 0.0f;
                            pt.ampR[static_cast<size_t> (f)] = (aR != nullptr && f < aR->size()) ? static_cast<float> ((*aR)[f]) : pt.ampL[static_cast<size_t> (f)];
                        }
                        n.partials.push_back (pt);
                    }
                }
            }
            if (auto* rbArr = obj->getProperty ("resBands").getArray())
            {
                const int cnt = std::min (kResBands, rbArr->size());
                for (int b = 0; b < cnt; ++b)
                {
                    if (auto* ro = (*rbArr)[b].getDynamicObject())
                    {
                        auto& rb = n.resBands[static_cast<size_t> (b)];
                        rb.ratioLow  = static_cast<float> (ro->getProperty ("lo"));
                        rb.ratioHigh = static_cast<float> (ro->getProperty ("hi"));
                        auto* aL = ro->getProperty ("l").getArray();
                        auto* aR = ro->getProperty ("rA").getArray();
                        for (int f = 0; f < kNumSubFrames; ++f)
                        {
                            rb.ampL[static_cast<size_t> (f)] = (aL != nullptr && f < aL->size()) ? static_cast<float> ((*aL)[f]) : 0.0f;
                            rb.ampR[static_cast<size_t> (f)] = (aR != nullptr && f < aR->size()) ? static_cast<float> ((*aR)[f]) : 0.0f;
                        }
                    }
                }
            }

            if (n.partials.empty())
                return false;

            const juce::ScopedLock sl (stateLock);
            if (nodes.size() >= 12)
                nodes.pop_back();
            nodes.push_back (std::move (n));
            selectedNode = sortAndTrackIndex (static_cast<int> (nodes.size()) - 1);
            bakeAllLocked();
            ++uiRevision;
            publishLocked();
            return true;
        }

        juce::String serialiseNodes() const
        {
            const juce::ScopedLock sl (stateLock);
            juce::Array<juce::var> arr;
            for (const auto& n : nodes)
            {
                juce::DynamicObject::Ptr obj = new juce::DynamicObject();
                obj->setProperty ("pos", n.timelinePos);
                obj->setProperty ("cid", n.cloudId);
                obj->setProperty ("col", static_cast<juce::int64> (n.colour.getARGB()));
                obj->setProperty ("lvl", n.level);
                obj->setProperty ("pit", n.pitchSemis);
                obj->setProperty ("pan", n.pan);
                obj->setProperty ("str", n.straighten);
                obj->setProperty ("det", n.detail);
                obj->setProperty ("noi", n.noise);
                obj->setProperty ("org", n.organic);
                if (n.cloudId < 0)
                {
                    juce::Array<juce::var> pArr;
                    for (const auto& pt : n.partials)
                    {
                        juce::DynamicObject::Ptr po = new juce::DynamicObject();
                        po->setProperty ("r", pt.freqRatio);
                        po->setProperty ("ph", pt.phase0);
                        po->setProperty ("dp", pt.dPhaseLR);
                        po->setProperty ("rc", pt.rotCycles);
                        juce::Array<juce::var> aL, aR;
                        for (int f = 0; f < kNumSubFrames; ++f)
                        {
                            aL.add (pt.ampL[static_cast<size_t> (f)]);
                            aR.add (pt.ampR[static_cast<size_t> (f)]);
                        }
                        po->setProperty ("l", aL);
                        po->setProperty ("rA", aR);
                        pArr.add (juce::var (po.get()));
                    }
                    obj->setProperty ("partials", pArr);
                }
                arr.add (juce::var (obj.get()));
            }
            return juce::JSON::toString (juce::var (arr), true);
        }

        void deserialiseNodes (const juce::String& text)
        {
            const auto parsed = juce::JSON::parse (text);
            auto* arr = parsed.getArray();
            if (arr == nullptr || arr->isEmpty())
                return;

            const juce::ScopedLock sl (stateLock);
            std::vector<TimelineNode> restored;
            for (const auto& item : *arr)
            {
                auto* obj = item.getDynamicObject();
                if (obj == nullptr)
                    continue;
                TimelineNode n;
                n.timelinePos = std::clamp (static_cast<float> (obj->getProperty ("pos")), 0.0f, 1.0f);
                n.cloudId     = static_cast<int> (obj->getProperty ("cid"));
                n.colour      = juce::Colour (static_cast<uint32_t> (static_cast<juce::int64> (obj->getProperty ("col"))));
                n.level       = obj->hasProperty ("lvl") ? static_cast<float> (obj->getProperty ("lvl")) : 1.0f;
                n.pitchSemis  = obj->hasProperty ("pit") ? static_cast<float> (obj->getProperty ("pit")) : 0.0f;
                n.pan         = obj->hasProperty ("pan") ? static_cast<float> (obj->getProperty ("pan")) : 0.0f;
                n.straighten  = obj->hasProperty ("str") ? static_cast<float> (obj->getProperty ("str")) : 0.0f;
                n.detail      = obj->hasProperty ("det") ? static_cast<float> (obj->getProperty ("det")) : 1.0f;
                n.noise       = obj->hasProperty ("noi") ? static_cast<float> (obj->getProperty ("noi")) : 0.0f;
                n.organic     = obj->hasProperty ("org") ? static_cast<float> (obj->getProperty ("org")) : 1.0f;

                if (n.cloudId >= 0 && n.cloudId < static_cast<int> (cloud.size()))
                {
                    const auto& frag = cloud[static_cast<size_t> (n.cloudId)];
                    n.colour    = frag.colour;
                    n.previewHz = frag.previewHz;
                    n.partials  = frag.partials;
                    n.resBands  = frag.resBands;
                    restored.push_back (std::move (n));
                }
                else if (auto* pArr = obj->getProperty ("partials").getArray())
                {
                    for (const auto& pv : *pArr)
                    {
                        if (auto* po = pv.getDynamicObject())
                        {
                            Partial pt;
                            pt.freqRatio = static_cast<float> (po->getProperty ("r"));
                            pt.phase0    = static_cast<float> (po->getProperty ("ph"));
                            pt.dPhaseLR  = po->hasProperty ("dp") ? static_cast<float> (po->getProperty ("dp")) : 0.0f;
                            pt.rotCycles = po->hasProperty ("rc") ? static_cast<int>   (po->getProperty ("rc")) : 0;
                            auto* aL = po->getProperty ("l").getArray();
                            auto* aR = po->getProperty ("rA").getArray();
                            for (int f = 0; f < kNumSubFrames; ++f)
                            {
                                pt.ampL[static_cast<size_t> (f)] = (aL != nullptr && f < aL->size()) ? static_cast<float> ((*aL)[f]) : 0.0f;
                                pt.ampR[static_cast<size_t> (f)] = (aR != nullptr && f < aR->size()) ? static_cast<float> ((*aR)[f]) : pt.ampL[static_cast<size_t> (f)];
                            }
                            n.partials.push_back (pt);
                        }
                    }
                    if (! n.partials.empty())
                        restored.push_back (std::move (n));
                }
                else if (! cloud.empty())
                {
                    const auto& frag = cloud.front();
                    n.cloudId   = 0;
                    n.colour    = frag.colour;
                    n.previewHz = frag.previewHz;
                    n.partials  = frag.partials;
                    n.resBands  = frag.resBands;
                    restored.push_back (std::move (n));
                }
            }

            if (! restored.empty())
            {
                nodes = std::move (restored);
                sortNodesLocked();
                selectedNode = 0;
                bakeAllLocked();
                ++uiRevision;
                publishLocked();
            }
        }

    private:
        static TimelineNode makeNodeFromFragment (const Fragment& frag, int cid, float pos01)
        {
            TimelineNode n;
            n.timelinePos = pos01;
            n.colour      = frag.colour;
            n.cloudId     = cid;
            n.previewHz   = frag.previewHz;
            n.partials    = frag.partials;
            n.resBands    = frag.resBands;
            return n;
        }

        void sortNodesLocked()
        {
            std::sort (nodes.begin(), nodes.end(), [] (const TimelineNode& a, const TimelineNode& b)
            {
                return a.timelinePos < b.timelinePos;
            });
        }

        int sortAndTrackIndex (int trackedIdx)
        {
            const int N = static_cast<int> (nodes.size());
            std::vector<int> order (static_cast<size_t> (N));
            for (int i = 0; i < N; ++i)
                order[static_cast<size_t> (i)] = i;
            std::sort (order.begin(), order.end(), [&] (int a, int b)
            {
                return nodes[static_cast<size_t> (a)].timelinePos < nodes[static_cast<size_t> (b)].timelinePos;
            });
            std::vector<TimelineNode> sortedNodes;
            sortedNodes.reserve (static_cast<size_t> (N));
            int newPosIdx = 0;
            for (int i = 0; i < N; ++i)
            {
                if (order[static_cast<size_t> (i)] == trackedIdx)
                    newPosIdx = i;
                sortedNodes.push_back (std::move (nodes[static_cast<size_t> (order[static_cast<size_t> (i)])]));
            }
            nodes = std::move (sortedNodes);
            return newPosIdx;
        }

        void bakeAllLocked()
        {
            bakedNodes.clear();
            bakedNodes.reserve (nodes.size());
            for (int i = 0; i < static_cast<int> (nodes.size()); ++i)
                bakedNodes.push_back (detail_dsp::bakeNode (nodes[static_cast<size_t> (i)], static_cast<uint32_t> (i * 7919 + 42)));
        }

        void publishLocked()
        {
            auto snap = std::make_shared<Snapshot>();
            snap->nodes = bakedNodes;
            {
                const juce::SpinLock::ScopedLockType sl (snapLock);
                published = snap;
            }
            if (onSnapshotReady)
                onSnapshotReady (snap);
        }

        mutable juce::CriticalSection stateLock;
        mutable juce::SpinLock snapLock;
        std::shared_ptr<const Snapshot> published;

        juce::String samplePath;
        juce::String sampleName { "FACTORY TIMBRES" };
        std::vector<Fragment> cloud;
        std::vector<TimelineNode> nodes;
        std::vector<BakedNode> bakedNodes;
        int selectedNode = 0;
        std::atomic<uint32_t> uiRevision { 1 };
    };
} // namespace frakments
