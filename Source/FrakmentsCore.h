#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "FrakmentsParams.h"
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
    inline constexpr int   kNumCloudOrbs   = 24;
    inline constexpr int   kNumSubFrames   = 16;
    inline constexpr int   kFftSize        = 4096; // Analysis FFT size
    inline constexpr int   kMaxPartials    = 64;
    inline constexpr int   kResBands       = 24;
    inline constexpr int   kNoiseBankSize  = 8;

    // Dynamic IFFT-per-block wavetable constants (Abyss / Serum spectral standard)
    inline constexpr int   kIfftBits       = 11;
    inline constexpr int   kTableSize      = 1 << kIfftBits; // 2048-sample single-cycle wavetable
    inline constexpr int   kMaxHarmonics   = 256;            // Up to 256 harmonics per cycle
    inline constexpr int   kCtrlInterval   = 64;             // IFFT synthesis block size (samples)
    inline constexpr float kTargetRms      = 0.30f;

    struct DisplayState
    {
        std::atomic<float> playhead01   { -1.0f };
        std::atomic<int>   activeVoices { 0 };
    };

    struct Partial
    {
        float freqRatio  = 1.0f;
        float phase0     = 0.0f; // radians [0..2pi)
        float stereoBias = 0.0f; // [-1..1] natural L/R asymmetry
        float meanAmp    = 0.0f;
        std::array<float, kNumSubFrames> amp {};
    };

    struct ResidualBand
    {
        float ratioLow    = 0.5f;
        float ratioHigh   = 1.0f;
        float ratioCenter = 0.707f;
        float meanL       = 0.0f;
        float meanR       = 0.0f;
        std::array<float, kNumSubFrames> ampL {};
        std::array<float, kNumSubFrames> ampR {};
    };

    struct Fragment
    {
        float cloudX      = 0.5f;
        float cloudY      = 0.5f;
        juce::Colour colour { 0xff2ee6a6 };
        juce::String name { "Grain" };
        float previewHz   = 261.6256f;
        float samplePos01 = 0.0f;
        float noisiness   = 0.0f;
        std::array<float, 10> features {};
        std::vector<Partial> partials;
        std::array<ResidualBand, kResBands> resBands {};
    };

    struct TimelineNode
    {
        float timelinePos = 0.5f;
        juce::Colour colour { 0xff2ee6a6 };
        juce::String name { "Grain" };
        float level       = 1.0f;
        float pitchSemis  = 0.0f; // behaves like conventional oscillator SEMI (-24..+24 st)
        float pan         = 0.0f; // stereo panorama per grain (-1..+1)
        int   cloudId     = 0;
        float previewHz   = 261.6256f;
        std::vector<Partial> partials;
        std::array<ResidualBand, kResBands> resBands {};
    };

    struct BakedNoiseBand
    {
        float freqRatio = 1.0f;
        float meanL     = 0.0f;
        float meanR     = 0.0f;
        std::array<float, kNumSubFrames> ampL {};
        std::array<float, kNumSubFrames> ampR {};
    };

    struct BakedNode
    {
        float timelinePos = 0.5f;
        float level       = 1.0f;
        float pitchSemis  = 0.0f;
        float pan         = 0.0f;
        int   numPartials = 0;
        std::array<Partial, kMaxPartials> partials {};
        std::array<BakedNoiseBand, kNoiseBankSize> noiseBands {};
    };

    struct Snapshot
    {
        std::vector<BakedNode> nodes;
    };

    namespace detail_dsp
    {
        struct Complex { float re = 0.0f, im = 0.0f; };

        inline const std::array<float, kTableSize + 1>& getSinLut() noexcept
        {
            static const std::array<float, kTableSize + 1> lut = []
            {
                std::array<float, kTableSize + 1> t {};
                for (int i = 0; i <= kTableSize; ++i)
                    t[static_cast<size_t> (i)] = std::sin (6.2831853071795864769f * static_cast<float> (i) / static_cast<float> (kTableSize));
                return t;
            }();
            return lut;
        }

        inline float lookupSinU32 (uint32_t phase, const float* lut) noexcept
        {
            const uint32_t idx = phase >> (32 - kIfftBits);
            const float frac = static_cast<float> ((phase >> (32 - kIfftBits - 12)) & 0xFFFu) * (1.0f / 4096.0f);
            const float a = lut[idx];
            const float b = lut[idx + 1u];
            return a + (b - a) * frac;
        }

        struct FastIfftPlan
        {
            std::array<uint16_t, kTableSize> bitRev {};
            std::array<float, kIfftBits> stageCos {};
            std::array<float, kIfftBits> stageSin {};

            FastIfftPlan() noexcept
            {
                for (int i = 0; i < kTableSize; ++i)
                {
                    int x = i;
                    int r = 0;
                    for (int b = 0; b < kIfftBits; ++b)
                    {
                        r = (r << 1) | (x & 1);
                        x >>= 1;
                    }
                    bitRev[static_cast<size_t> (i)] = static_cast<uint16_t> (r);
                }

                for (int s = 0; s < kIfftBits; ++s)
                {
                    const int len = 2 << s;
                    const double ang = 6.2831853071795864769 / static_cast<double> (len);
                    stageCos[static_cast<size_t> (s)] = static_cast<float> (std::cos (ang));
                    stageSin[static_cast<size_t> (s)] = static_cast<float> (std::sin (ang));
                }
            }
        };

        inline const FastIfftPlan& getIfftPlan() noexcept
        {
            static const FastIfftPlan plan;
            return plan;
        }

        // Zero-trig, zero-alloc 2048-point complex IFFT (computes Stereo L+i*R in one pass)
        inline void runStereoIfft2048 (std::array<Complex, kTableSize>& a) noexcept
        {
            const auto& plan = getIfftPlan();
            for (int i = 0; i < kTableSize; ++i)
            {
                const int j = static_cast<int> (plan.bitRev[static_cast<size_t> (i)]);
                if (i < j)
                    std::swap (a[static_cast<size_t> (i)], a[static_cast<size_t> (j)]);
            }

            for (int s = 0; s < kIfftBits; ++s)
            {
                const int len = 2 << s;
                const int half = len >> 1;
                const float wlenRe = plan.stageCos[static_cast<size_t> (s)];
                const float wlenIm = plan.stageSin[static_cast<size_t> (s)];

                for (int i = 0; i < kTableSize; i += len)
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

            constexpr float invN = 1.0f / static_cast<float> (kTableSize);
            for (auto& c : a)
            {
                c.re *= invN;
                c.im *= invN;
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

            const float eF0  = goertzelEnergy (mono, win, sr, f0);
            const float e2F0 = goertzelEnergy (mono, win, sr, f0 * 2.0f);
            if (e2F0 > eF0 * 16.0f && f0 * 2.0f <= 760.0f)
                f0 *= 2.0f;

            return { f0, clarity };
        }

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

        // SMS extraction of a Tone Color: deterministic partials (sorted by freqRatio) + stochastic residual bands
        inline Fragment analyseFragment (const SamplerData& data, int centerSample, float sampleRootHz,
                                         float pos01, int orbIndex, const juce::String& sampleBaseName,
                                         const std::vector<float>& hann)
        {
            Fragment frag;
            frag.samplePos01 = pos01;
            frag.previewHz   = sampleRootHz;
            frag.name        = sampleBaseName + " #" + juce::String (orbIndex + 1);

            const double sr = (data.sampleRate > 1000.0) ? data.sampleRate : 44100.0;
            const float binHz = static_cast<float> (sr / static_cast<double> (kFftSize));
            const int minBin = std::max (2, static_cast<int> (std::ceil (28.0f / binHz)));
            const int maxBin = std::min (kFftSize / 2 - 4, static_cast<int> (std::floor (std::min (16000.0, 0.45 * sr) / binHz)));

            const int numS = std::max (1, data.numSamples);
            const int spanSamples = std::max (kFftSize / 2, static_cast<int> (0.36 * sr));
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
                }
                frameRms[static_cast<size_t> (f)] = static_cast<float> (std::sqrt (std::max (1.0e-12, powSum)));
            }

            float meanRms = 0.0f;
            for (float r : frameRms)
                meanRms += r;
            meanRms /= static_cast<float> (kNumSubFrames);

            const float invFragRms = (meanRms > 1.0e-6f) ? (1.0f / meanRms) : 1.0f;
            const float invFragPow = invFragRms * invFragRms;
            for (int f = 0; f < kNumSubFrames; ++f)
            {
                for (int k = minBin; k <= maxBin; ++k)
                {
                    framePowL[static_cast<size_t> (f)][static_cast<size_t> (k)] *= invFragPow;
                    framePowR[static_cast<size_t> (f)][static_cast<size_t> (k)] *= invFragPow;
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
            }

            struct Cand { int bin; float power; };
            std::vector<Cand> cands;
            cands.reserve (512);
            const float noiseFloor = maxAvgPow * 2.0e-5f;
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

            double partialEnergySum = 0.0;
            for (const auto& c : cands)
            {
                if (static_cast<int> (frag.partials.size()) >= kMaxPartials)
                    break;

                const float rawHz = static_cast<float> (c.bin) * binHz;
                const float minGapHz = std::max (1.4f * binHz, 0.014f * rawHz);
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
                const float freqRatio = std::clamp (peakHz / std::max (30.0f, sampleRootHz), 0.5f, static_cast<float> (kMaxHarmonics));

                Partial pt;
                pt.freqRatio = freqRatio;
                const uint32_t hSeed = static_cast<uint32_t> (frag.partials.size()) * 747796405u + static_cast<uint32_t> (orbIndex) * 2654435761u + 17u;
                pt.phase0 = hashFloat01 (hSeed) * juce::MathConstants<float>::twoPi;

                double sumL = 0.0, sumR = 0.0, sumAmp = 0.0;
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
                    const float aL = std::sqrt (std::max (0.0f, eL) / 1.5f);
                    const float aR = std::sqrt (std::max (0.0f, eR) / 1.5f);
                    const float aM = 0.5f * (aL + aR);
                    pt.amp[fs] = aM;
                    sumL += static_cast<double> (aL);
                    sumR += static_cast<double> (aR);
                    sumAmp += static_cast<double> (aM);
                    partialEnergySum += static_cast<double> (aM) * static_cast<double> (aM);
                }

                pt.meanAmp = static_cast<float> (sumAmp / static_cast<double> (kNumSubFrames));
                const float lrDen = static_cast<float> (sumL + sumR);
                pt.stereoBias = (lrDen > 1.0e-7f) ? std::clamp (static_cast<float> (sumR - sumL) / lrDen, -1.0f, 1.0f) : 0.0f;

                for (int off = -2; off <= 2; ++off)
                    claimed[static_cast<size_t> (std::clamp (c.bin + off, 0, maxBin + 2))] = 1;

                frag.partials.push_back (pt);
            }

            if (frag.partials.empty())
            {
                Partial fallback;
                fallback.freqRatio = 1.0f;
                fallback.meanAmp = 0.35f;
                fallback.amp.fill (0.35f);
                frag.partials.push_back (fallback);
            }

            std::sort (frag.partials.begin(), frag.partials.end(), [] (const Partial& a, const Partial& b)
            {
                return a.freqRatio < b.freqRatio;
            });

            // Stochastic residual bands
            const float rMin = 0.5f;
            const float rMax = 24.0f;
            const float logSpan = std::log2 (rMax / rMin);
            double resEnergySum = 0.0;
            for (int b = 0; b < kResBands; ++b)
            {
                auto& rb = frag.resBands[static_cast<size_t> (b)];
                rb.ratioLow    = rMin * std::exp2 (logSpan * static_cast<float> (b) / static_cast<float> (kResBands));
                rb.ratioHigh   = rMin * std::exp2 (logSpan * static_cast<float> (b + 1) / static_cast<float> (kResBands));
                rb.ratioCenter = std::sqrt (rb.ratioLow * rb.ratioHigh);

                const int k0 = std::max (minBin, static_cast<int> (std::floor ((rb.ratioLow * sampleRootHz) / binHz)));
                const int k1 = std::min (maxBin, static_cast<int> (std::ceil  ((rb.ratioHigh * sampleRootHz) / binHz)));
                if (k1 < k0)
                    continue;

                double sL = 0.0, sR = 0.0;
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
                    const float aL = std::sqrt (std::max (0.0f, eL) / 1.5f);
                    const float aR = std::sqrt (std::max (0.0f, eR) / 1.5f);
                    rb.ampL[static_cast<size_t> (f)] = aL;
                    rb.ampR[static_cast<size_t> (f)] = aR;
                    sL += static_cast<double> (aL);
                    sR += static_cast<double> (aR);
                    resEnergySum += 0.5 * (static_cast<double> (aL) * aL + static_cast<double> (aR) * aR);
                }
                rb.meanL = static_cast<float> (sL / static_cast<double> (kNumSubFrames));
                rb.meanR = static_cast<float> (sR / static_cast<double> (kNumSubFrames));
            }

            frag.noisiness = static_cast<float> (std::clamp (resEnergySum / std::max (1.0e-9, resEnergySum + partialEnergySum), 0.0, 1.0));

            // 10-D perceptual signature for 2D timbral similarity projection
            std::array<float, 8> bandE {};
            double wSum = 0.0, logFSum = 0.0, flatNum = 0.0;
            for (const auto& pt : frag.partials)
            {
                const double e = static_cast<double> (pt.meanAmp) * static_cast<double> (pt.meanAmp);
                const float lr = static_cast<float> (std::log2 (static_cast<double> (std::max (0.25f, pt.freqRatio))));
                const int bIdx = std::clamp (static_cast<int> (std::floor ((lr + 1.0f) * (8.0f / 6.5f))), 0, 7);
                bandE[static_cast<size_t> (bIdx)] += static_cast<float> (e);
                wSum += e;
                logFSum += e * static_cast<double> (lr);
            }
            const float centroidLog = (wSum > 1.0e-12) ? static_cast<float> (logFSum / wSum) : 1.0f;
            for (const auto& pt : frag.partials)
            {
                const double e = static_cast<double> (pt.meanAmp) * static_cast<double> (pt.meanAmp);
                const float d = static_cast<float> (std::log2 (static_cast<double> (std::max (0.25f, pt.freqRatio)))) - centroidLog;
                flatNum += e * static_cast<double> (d * d);
            }
            const float spreadLog = (wSum > 1.0e-12) ? static_cast<float> (std::sqrt (flatNum / wSum)) : 0.8f;

            const float invTot = (wSum > 1.0e-12) ? (1.0f / static_cast<float> (wSum)) : 1.0f;
            for (int i = 0; i < 8; ++i)
                frag.features[static_cast<size_t> (i)] = std::sqrt (bandE[static_cast<size_t> (i)] * invTot);
            frag.features[8] = std::clamp (centroidLog / 4.0f, -0.5f, 1.5f);
            frag.features[9] = std::clamp (spreadLog / 2.2f, 0.0f, 1.5f);

            const float bright01 = std::clamp ((centroidLog - 0.1f) / 3.8f, 0.0f, 1.0f);
            frag.cloudX = std::clamp (0.12f + 0.76f * bright01, 0.08f, 0.92f);
            frag.cloudY = std::clamp (0.14f + 0.72f * (1.0f - std::clamp (spreadLog / 2.2f, 0.0f, 1.0f)), 0.08f, 0.92f);
            const float hue = std::fmod (0.52f + 0.42f * bright01 + 0.14f * pos01, 1.0f);
            const float sat = std::clamp (0.86f - 0.35f * frag.noisiness, 0.35f, 0.90f);
            frag.colour = juce::Colour::fromHSV (hue, sat, 0.95f, 1.0f);

            return frag;
        }

        // Unsupervised 2D PCA projection so timbrally similar Tone Colors cluster together
        inline void projectCloudTo2D (std::vector<Fragment>& cloud)
        {
            const int N = static_cast<int> (cloud.size());
            if (N < 3)
                return;

            static constexpr int D = 10;
            std::array<double, D> mean {};
            for (const auto& f : cloud)
                for (int d = 0; d < D; ++d)
                    mean[static_cast<size_t> (d)] += static_cast<double> (f.features[static_cast<size_t> (d)]);
            for (int d = 0; d < D; ++d)
                mean[static_cast<size_t> (d)] /= static_cast<double> (N);

            std::vector<std::array<double, D>> X (static_cast<size_t> (N));
            for (int i = 0; i < N; ++i)
                for (int d = 0; d < D; ++d)
                    X[static_cast<size_t> (i)][static_cast<size_t> (d)] =
                        static_cast<double> (cloud[static_cast<size_t> (i)].features[static_cast<size_t> (d)]) - mean[static_cast<size_t> (d)];

            std::array<std::array<double, D>, D> cov {};
            for (int i = 0; i < N; ++i)
                for (int a = 0; a < D; ++a)
                    for (int b = 0; b < D; ++b)
                        cov[static_cast<size_t> (a)][static_cast<size_t> (b)] += X[static_cast<size_t> (i)][static_cast<size_t> (a)] * X[static_cast<size_t> (i)][static_cast<size_t> (b)];

            auto powerIter = [] (const std::array<std::array<double, D>, D>& mat, std::array<double, D>& vec)
            {
                double norm = 0.0;
                for (double v : vec) norm += v * v;
                norm = std::sqrt (std::max (1.0e-12, norm));
                for (double& v : vec) v /= norm;

                for (int it = 0; it < 24; ++it)
                {
                    std::array<double, D> next {};
                    for (int r = 0; r < D; ++r)
                        for (int c = 0; c < D; ++c)
                            next[static_cast<size_t> (r)] += mat[static_cast<size_t> (r)][static_cast<size_t> (c)] * vec[static_cast<size_t> (c)];

                    double n2 = 0.0;
                    for (double v : next) n2 += v * v;
                    const double nrm = std::sqrt (std::max (1.0e-18, n2));
                    if (nrm < 1.0e-12)
                        break;
                    for (int r = 0; r < D; ++r)
                        vec[static_cast<size_t> (r)] = next[static_cast<size_t> (r)] / nrm;
                }
            };

            std::array<double, D> pc1 { 0.4, 0.3, 0.2, 0.1, -0.1, -0.2, -0.3, -0.4, 0.5, 0.2 };
            powerIter (cov, pc1);

            std::array<double, D> covPc1 {};
            double lambda1 = 0.0;
            for (int r = 0; r < D; ++r)
            {
                for (int c = 0; c < D; ++c)
                    covPc1[static_cast<size_t> (r)] += cov[static_cast<size_t> (r)][static_cast<size_t> (c)] * pc1[static_cast<size_t> (c)];
                lambda1 += pc1[static_cast<size_t> (r)] * covPc1[static_cast<size_t> (r)];
            }
            auto cov2 = cov;
            for (int r = 0; r < D; ++r)
                for (int c = 0; c < D; ++c)
                    cov2[static_cast<size_t> (r)][static_cast<size_t> (c)] -= lambda1 * pc1[static_cast<size_t> (r)] * pc1[static_cast<size_t> (c)];

            std::array<double, D> pc2 { -0.2, 0.4, 0.4, 0.1, -0.3, -0.4, 0.2, 0.3, 0.1, 0.6 };
            powerIter (cov2, pc2);

            std::vector<float> px (static_cast<size_t> (N)), py (static_cast<size_t> (N));
            float minX = 1.0e9f, maxX = -1.0e9f, minY = 1.0e9f, maxY = -1.0e9f;
            for (int i = 0; i < N; ++i)
            {
                double sx = 0.0, sy = 0.0;
                for (int d = 0; d < D; ++d)
                {
                    sx += X[static_cast<size_t> (i)][static_cast<size_t> (d)] * pc1[static_cast<size_t> (d)];
                    sy += X[static_cast<size_t> (i)][static_cast<size_t> (d)] * pc2[static_cast<size_t> (d)];
                }
                px[static_cast<size_t> (i)] = static_cast<float> (sx);
                py[static_cast<size_t> (i)] = static_cast<float> (sy);
                minX = std::min (minX, px[static_cast<size_t> (i)]);
                maxX = std::max (maxX, px[static_cast<size_t> (i)]);
                minY = std::min (minY, py[static_cast<size_t> (i)]);
                maxY = std::max (maxY, py[static_cast<size_t> (i)]);
            }

            const float spanX = maxX - minX;
            const float spanY = maxY - minY;
            for (int i = 0; i < N; ++i)
            {
                const float nx = (spanX > 1.0e-5f) ? ((px[static_cast<size_t> (i)] - minX) / spanX)
                                                   : (static_cast<float> (i) / static_cast<float> (std::max (1, N - 1)));
                const float ny = (spanY > 1.0e-5f) ? ((py[static_cast<size_t> (i)] - minY) / spanY)
                                                   : (0.5f + 0.35f * std::sin (static_cast<float> (i) * 1.7f));
                auto& f = cloud[static_cast<size_t> (i)];
                f.cloudX = std::clamp (0.09f + 0.82f * nx, 0.07f, 0.93f);
                f.cloudY = std::clamp (0.11f + 0.78f * ny, 0.09f, 0.91f);

                const float hue = std::fmod (0.50f + 0.55f * nx + 0.22f * ny, 1.0f);
                const float sat = std::clamp (0.86f - 0.35f * f.noisiness, 0.35f, 0.90f);
                f.colour = juce::Colour::fromHSV (hue, sat, 0.95f, 1.0f);
            }
        }

        inline BakedNode bakeNode (const TimelineNode& node)
        {
            BakedNode out;
            out.timelinePos = std::clamp (node.timelinePos, 0.0f, 1.0f);
            out.level       = std::clamp (node.level, 0.0f, 1.5f);
            out.pitchSemis  = std::clamp (node.pitchSemis, -24.0f, 24.0f);
            out.pan         = std::clamp (node.pan, -1.0f, 1.0f);

            const int count = std::min (kMaxPartials, static_cast<int> (node.partials.size()));
            out.numPartials = count;

            double meanPowerSum = 0.0;
            for (int i = 0; i < count; ++i)
            {
                Partial pt = node.partials[static_cast<size_t> (i)];
                float sumA = 0.0f;
                for (int f = 0; f < kNumSubFrames; ++f)
                    sumA += pt.amp[static_cast<size_t> (f)];
                pt.meanAmp = sumA / static_cast<float> (kNumSubFrames);
                meanPowerSum += 0.5 * static_cast<double> (pt.meanAmp) * static_cast<double> (pt.meanAmp);
                out.partials[static_cast<size_t> (i)] = pt;
            }

            std::sort (out.partials.begin(), out.partials.begin() + count,
                       [] (const Partial& a, const Partial& b) { return a.freqRatio < b.freqRatio; });

            const float tonalNorm = (meanPowerSum > 1.0e-10) ? (kTargetRms / static_cast<float> (std::sqrt (meanPowerSum))) : 1.0f;
            for (int i = 0; i < count; ++i)
            {
                auto& pt = out.partials[static_cast<size_t> (i)];
                pt.meanAmp *= tonalNorm;
                for (int f = 0; f < kNumSubFrames; ++f)
                    pt.amp[static_cast<size_t> (f)] *= tonalNorm;
            }

            static constexpr int kGroup = kResBands / kNoiseBankSize; // 3
            double resPowerSum = 0.0;
            for (int b = 0; b < kNoiseBankSize; ++b)
            {
                auto& dst = out.noiseBands[static_cast<size_t> (b)];
                const int b0 = b * kGroup;
                const int b1 = b0 + kGroup - 1;
                dst.freqRatio = std::sqrt (node.resBands[static_cast<size_t> (b0)].ratioLow
                                         * node.resBands[static_cast<size_t> (b1)].ratioHigh);

                double sL = 0.0, sR = 0.0;
                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    double eL = 0.0, eR = 0.0;
                    for (int g = b0; g <= b1; ++g)
                    {
                        const auto& src = node.resBands[static_cast<size_t> (g)];
                        eL += static_cast<double> (src.ampL[static_cast<size_t> (f)]) * src.ampL[static_cast<size_t> (f)];
                        eR += static_cast<double> (src.ampR[static_cast<size_t> (f)]) * src.ampR[static_cast<size_t> (f)];
                    }
                    const float aL = static_cast<float> (std::sqrt (eL));
                    const float aR = static_cast<float> (std::sqrt (eR));
                    dst.ampL[static_cast<size_t> (f)] = aL;
                    dst.ampR[static_cast<size_t> (f)] = aR;
                    sL += static_cast<double> (aL);
                    sR += static_cast<double> (aR);
                    resPowerSum += 0.5 * (static_cast<double> (aL) * aL + static_cast<double> (aR) * aR);
                }
                dst.meanL = static_cast<float> (sL / static_cast<double> (kNumSubFrames));
                dst.meanR = static_cast<float> (sR / static_cast<double> (kNumSubFrames));
            }

            if (resPowerSum <= 1.0e-10 && count > 0)
            {
                for (int b = 0; b < kNoiseBankSize; ++b)
                {
                    auto& dst = out.noiseBands[static_cast<size_t> (b)];
                    const float rLo = 0.5f * std::exp2 (std::log2 (48.0f) * static_cast<float> (b) / static_cast<float> (kNoiseBankSize));
                    const float rHi = 0.5f * std::exp2 (std::log2 (48.0f) * static_cast<float> (b + 1) / static_cast<float> (kNoiseBankSize));
                    dst.freqRatio = std::sqrt (rLo * rHi);
                    double eSum = 0.0;
                    for (int i = 0; i < count; ++i)
                    {
                        const float r = out.partials[static_cast<size_t> (i)].freqRatio;
                        if (r >= rLo * 0.75f && r <= rHi * 1.35f)
                            eSum += static_cast<double> (out.partials[static_cast<size_t> (i)].meanAmp) * out.partials[static_cast<size_t> (i)].meanAmp;
                    }
                    const float baseA = static_cast<float> (std::sqrt (eSum + 0.004));
                    dst.meanL = dst.meanR = baseA;
                    dst.ampL.fill (baseA);
                    dst.ampR.fill (baseA);
                    resPowerSum += static_cast<double> (baseA) * baseA;
                }
            }

            const float resNorm = (resPowerSum > 1.0e-10)
                                ? (kTargetRms / static_cast<float> (std::sqrt (resPowerSum / static_cast<double> (kNumSubFrames))))
                                : 1.0f;
            for (int b = 0; b < kNoiseBankSize; ++b)
            {
                auto& dst = out.noiseBands[static_cast<size_t> (b)];
                dst.meanL *= resNorm;
                dst.meanR *= resNorm;
                for (int f = 0; f < kNumSubFrames; ++f)
                {
                    dst.ampL[static_cast<size_t> (f)] *= resNorm;
                    dst.ampR[static_cast<size_t> (f)] *= resNorm;
                }
            }

            return out;
        }
    } // namespace detail_dsp

    // =========================================================================
    //  FrakmentsOscillator: Abyss / Serum Spectral IFFT-per-Block Architecture
    //   - Every 64-sample block: morphs Tone Color spectral models at POS,
    //     applies Straighten / Detail / Organic / Spread + Nyquist brickwall,
    //     and synthesizes a stereo 2048-sample single-cycle wavetable via 1 IFFT.
    //   - Sample loop: smooth crossfade between previous & current IFFT tables,
    //     integrated carrier PM/FM (bypassed when FM Amt == 0), and parallel
    //     filtered stochastic noise bank driven by residual spectral bands.
    // =========================================================================
    class FrakmentsOscillator
    {
    public:
        void prepare (double sr)
        {
            if (sr > 1000.0)
                sampleRate = sr;
            for (auto& svf : svfs)
                svf.reset();
            blockSamplePos = kCtrlInterval;
        }

        void reset (float initialPhase01 = 0.0f)
        {
            const double ph = static_cast<double> (initialPhase01) - std::floor (static_cast<double> (initialPhase01));
            carrierPhase = static_cast<uint32_t> (ph * 4294967296.0);
            carrierInc   = 0u;
            fmPhase      = 0u;
            fmInc        = 0u;
            curFmDepth   = 0.0f;

            framePhase       = 0.0;
            smoothedPos      = -1.0f;
            cachedPitchSemis = -9999.0f;
            cachedPitchMul   = 1.0;

            curTonalMix = 1.0f;
            curNoiseMix = 0.0f;
            curOutGainL = 1.0f;
            curOutGainR = 1.0f;
            prevOutGainL = 1.0f;
            prevOutGainR = 1.0f;

            activeBank = 0;
            firstBlock = true;
            blockSamplePos = kCtrlInterval;

            for (int k = 0; k < kMaxPartials; ++k)
                orgPh[static_cast<size_t> (k)] = detail_dsp::hashFloat01 (detail_dsp::hashU32 (static_cast<uint32_t> (k) * 747796405u + 98765u));

            for (auto& svf : svfs)
                svf.reset();
        }

        void processStereoSample (const Snapshot* snap, const Controls& ctl, double dt, double seed,
                                  float& outL, float& outR)
        {
            outL = 0.0f;
            outR = 0.0f;
            if (snap == nullptr || snap->nodes.empty() || dt <= 0.0)
                return;

            if (smoothedPos < 0.0f)
            {
                smoothedPos = std::clamp (ctl.pos, 0.0f, 1.0f);
                framePhase = seed - std::floor (seed);
                for (int k = 0; k < kMaxPartials; ++k)
                {
                    const uint32_t hs = static_cast<uint32_t> (k * 19793 + static_cast<int> (seed * 997.0) + 7);
                    orgPh[static_cast<size_t> (k)] = detail_dsp::hashFloat01 (hs);
                }
                firstBlock = true;
                blockSamplePos = kCtrlInterval;
            }

            if (blockSamplePos >= kCtrlInterval)
            {
                synthesizeIfftBlock (snap, ctl, dt);
                blockSamplePos = 0;
            }

            carrierPhase += carrierInc;
            uint32_t readPh = carrierPhase;

            if (curFmDepth > 1.0e-5f)
            {
                fmPhase += fmInc;
                const float fmMod = detail_dsp::lookupSinU32 (fmPhase, detail_dsp::getSinLut().data()) * curFmDepth;
                const int64_t pm = static_cast<int64_t> (static_cast<double> (fmMod) * 4294967296.0);
                readPh += static_cast<uint32_t> (pm);
            }

            const uint32_t idx  = readPh >> (32 - kIfftBits);
            const float    frac = static_cast<float> ((readPh >> (32 - kIfftBits - 12)) & 0xFFFu) * (1.0f / 4096.0f);

            const int prevBank = activeBank ^ 1;
            const auto& curL  = tablesL[static_cast<size_t> (activeBank)];
            const auto& curR  = tablesR[static_cast<size_t> (activeBank)];
            const auto& prevL = tablesL[static_cast<size_t> (prevBank)];
            const auto& prevR = tablesR[static_cast<size_t> (prevBank)];

            const float cL = curL[idx]  + (curL[idx + 1u]  - curL[idx])  * frac;
            const float cR = curR[idx]  + (curR[idx + 1u]  - curR[idx])  * frac;
            const float pL = prevL[idx] + (prevL[idx + 1u] - prevL[idx]) * frac;
            const float pR = prevR[idx] + (prevR[idx + 1u] - prevR[idx]) * frac;

            const float xf = static_cast<float> (blockSamplePos) * (1.0f / static_cast<float> (kCtrlInterval));
            ++blockSamplePos;

            const float sL = (pL * prevOutGainL) + ((cL * curOutGainL) - (pL * prevOutGainL)) * xf;
            const float sR = (pR * prevOutGainR) + ((cR * curOutGainR) - (pR * prevOutGainR)) * xf;

            if (curNoiseMix > 0.001f)
            {
                const float wL = nextUnitNoise();
                const float wR = nextUnitNoise();
                const float driveA = 0.85f * wL + 0.15f * wR;
                const float driveB = 0.85f * wR + 0.15f * wL;

                float nL = 0.0f, nR = 0.0f;
                for (int b = 0; b < kNoiseBankSize; ++b)
                    svfs[static_cast<size_t> (b)].process (((b & 1) == 0) ? driveA : driveB, nL, nR);

                outL = sL * curTonalMix + nL * curNoiseMix;
                outR = sR * curTonalMix + nR * curNoiseMix;
            }
            else
            {
                outL = sL;
                outR = sR;
            }
        }

    private:
        void synthesizeIfftBlock (const Snapshot* snap, const Controls& ctl, double dt)
        {
            const float targetPos = std::clamp (ctl.pos, 0.0f, 1.0f);
            const float posCoef = 1.0f - std::exp (-static_cast<float> (kCtrlInterval) / (0.003f * static_cast<float> (sampleRate)));
            smoothedPos += (targetPos - smoothedPos) * posCoef;

            const float straight = std::clamp (ctl.straight, 0.0f, 1.0f);
            const float detail   = std::clamp (ctl.detail,   0.0f, 1.0f);
            const float noiseAmt = std::clamp (ctl.noise,    0.0f, 1.0f);
            const float organic  = std::clamp (ctl.organic,  0.0f, 1.0f);
            const float spread   = std::clamp (ctl.spread,   0.0f, 1.0f);
            const float fmAmt    = std::clamp (ctl.fmAmt,    0.0f, 1.0f);
            const float fmRatio  = std::clamp (ctl.fmRatio,  0.25f, 12.0f);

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
            const float w1 = (i0 == i1) ? 0.0f : mix;
            const float w0 = 1.0f - w1;

            const float effPitchSemis = n0.pitchSemis * w0 + n1.pitchSemis * w1;
            const float effLevel      = n0.level      * w0 + n1.level      * w1;
            const float effPan        = std::clamp (n0.pan * w0 + n1.pan * w1, -1.0f, 1.0f);

            if (std::abs (effPitchSemis - cachedPitchSemis) > 1.0e-4f)
            {
                cachedPitchSemis = effPitchSemis;
                cachedPitchMul = (std::abs (effPitchSemis) < 1.0e-4f) ? 1.0 : std::exp2 (static_cast<double> (effPitchSemis) / 12.0);
            }
            const double dtEff = std::clamp (dt * cachedPitchMul, 1.0e-6, 0.48);
            carrierInc = static_cast<uint32_t> (dtEff * 4294967296.0);

            prevOutGainL = curOutGainL;
            prevOutGainR = curOutGainR;
            const float panAngle = (effPan + 1.0f) * 0.25f * juce::MathConstants<float>::pi;
            curOutGainL = std::cos (panAngle) * 1.4142135f * effLevel;
            curOutGainR = std::sin (panAngle) * 1.4142135f * effLevel;

            // Straighten: controls internal temporal evolution rate and flattens subframe variations
            const double blockSec = static_cast<double> (kCtrlInterval) / sampleRate;
            const double frameHz = 1.6 * (1.0 - static_cast<double> (straight));
            framePhase += frameHz * blockSec;
            if (framePhase >= 1.0)
                framePhase -= std::floor (framePhase);

            const double ping = (framePhase < 0.5) ? (2.0 * framePhase) : (2.0 * (1.0 - framePhase));
            const double fScaled = ping * static_cast<double> (kNumSubFrames - 1);
            const int f0 = std::clamp (static_cast<int> (fScaled), 0, kNumSubFrames - 1);
            const int f1 = std::min (kNumSubFrames - 1, f0 + 1);
            const float fFrac = static_cast<float> (fScaled - static_cast<double> (f0));

            // Detail: smooth roll-off relative to fundamental frequency ratio
            const bool fullDetail = (detail >= 0.995f);
            const float detailCutExcess = 0.08f * std::exp2 (detail * 10.5f);

            // Integrated FM/PM setup (completely bypassed when FM Amt == 0)
            if (fmAmt > 0.001f)
            {
                const double modDt = std::clamp (dtEff * static_cast<double> (fmRatio), 1.0e-6, 0.48);
                fmInc = static_cast<uint32_t> (modDt * 4294967296.0);
                curFmDepth = fmAmt * fmAmt * 0.35f;
            }
            else
            {
                fmInc = 0u;
                curFmDepth = 0.0f;
            }

            // Nyquist brickwall harmonic limit for zero-aliasing IFFT synthesis
            const int nyqMaxH = std::min (kMaxHarmonics, std::max (1, static_cast<int> (std::floor (0.46 / dtEff))));
            const float nyqSoft = static_cast<float> (0.46 / dtEff);

            std::array<float, kMaxHarmonics + 1> specReL {};
            std::array<float, kMaxHarmonics + 1> specImL {};
            std::array<float, kMaxHarmonics + 1> specReR {};
            std::array<float, kMaxHarmonics + 1> specImR {};

            const int pCount = std::min (kMaxPartials, std::max (n0.numPartials, (i0 != i1) ? n1.numPartials : 0));
            for (int k = 0; k < pCount; ++k)
            {
                const size_t ks = static_cast<size_t> (k);
                const bool has0 = (k < n0.numPartials);
                const bool has1 = (i0 != i1) && (k < n1.numPartials);

                float a0 = 0.0f, r0 = 1.0f, p0 = 0.0f, b0 = 0.0f;
                if (has0)
                {
                    const auto& pt0 = n0.partials[ks];
                    const float aSub = pt0.amp[static_cast<size_t> (f0)] + (pt0.amp[static_cast<size_t> (f1)] - pt0.amp[static_cast<size_t> (f0)]) * fFrac;
                    a0 = aSub + (pt0.meanAmp - aSub) * straight;
                    r0 = pt0.freqRatio;
                    p0 = pt0.phase0;
                    b0 = pt0.stereoBias;
                }

                float a1 = 0.0f, r1 = r0, p1 = p0, b1 = b0;
                if (has1)
                {
                    const auto& pt1 = n1.partials[ks];
                    const float aSub = pt1.amp[static_cast<size_t> (f0)] + (pt1.amp[static_cast<size_t> (f1)] - pt1.amp[static_cast<size_t> (f0)]) * fFrac;
                    a1 = aSub + (pt1.meanAmp - aSub) * straight;
                    r1 = pt1.freqRatio;
                    p1 = pt1.phase0;
                    b1 = pt1.stereoBias;
                }
                else if (i0 == i1)
                {
                    a1 = a0; r1 = r0; p1 = p0; b1 = b0;
                }

                if (! has0 && has1)
                {
                    r0 = r1; p0 = p1; b0 = b1;
                }
                else if (has0 && ! has1 && i0 != i1)
                {
                    r1 = r0; p1 = p0; b1 = b0;
                }

                const float s0 = std::sqrt (std::max (0.0f, a0));
                const float s1 = std::sqrt (std::max (0.0f, a1));
                const float sMix = s0 + (s1 - s0) * w1;
                float amp = sMix * sMix;

                const float ratio = (std::abs (r1 - r0) < 1.0e-4f)
                                  ? r0
                                  : (r0 * std::exp2 (std::log2 (std::max (0.1f, r1) / std::max (0.1f, r0)) * w1));

                if (! fullDetail)
                {
                    const float excess = std::max (0.0f, ratio - 1.0f);
                    const float x = excess / detailCutExcess;
                    amp /= (1.0f + x * x);
                }

                float ph = p0 + (p1 - p0) * w1;
                if (organic > 0.002f)
                {
                    const double rateHz = 0.14 + 0.043 * static_cast<double> ((k * 7) % 19);
                    orgPh[ks] += static_cast<float> (rateHz * blockSec);
                    if (orgPh[ks] >= 1.0f)
                        orgPh[ks] -= 1.0f;
                    const float tri = (orgPh[ks] < 0.5f) ? (4.0f * orgPh[ks] - 1.0f) : (3.0f - 4.0f * orgPh[ks]);
                    const float fundScale = (k == 0) ? 0.20f : 1.0f;
                    ph  += organic * tri * 1.65f * fundScale;
                    amp *= (1.0f + 0.16f * organic * tri * fundScale);
                }

                if (amp < 1.0e-5f || ratio > nyqSoft)
                    continue;

                const float bias = b0 + (b1 - b0) * w1;
                const float alt  = ((k & 1) == 0) ? -1.0f : 1.0f;
                const float kWgt = (k == 0) ? 0.18f : 1.0f;
                const float spPan = std::clamp (spread * kWgt * (0.68f * alt + 0.32f * bias), -0.92f, 0.92f);
                const float spAng = (spPan + 1.0f) * 0.25f * juce::MathConstants<float>::pi;
                const float aL = amp * std::cos (spAng) * 1.4142135f;
                const float aR = amp * std::sin (spAng) * 1.4142135f;
                const float phR = ph + spread * kWgt * alt * 1.35f;

                const float cL = std::cos (ph);
                const float sL = std::sin (ph);
                const float cR = std::cos (phR);
                const float sR = std::sin (phR);

                const float fH = std::clamp (ratio, 1.0f, static_cast<float> (nyqMaxH));
                const int hLo = std::clamp (static_cast<int> (std::floor (fH)), 1, nyqMaxH);
                const int hHi = std::min (nyqMaxH, hLo + 1);
                const float hFrac = (hLo == hHi) ? 0.0f : (fH - static_cast<float> (hLo));

                auto addToHarm = [&] (int h, float w)
                {
                    if (w <= 1.0e-5f || h < 1 || h > nyqMaxH)
                        return;
                    const size_t hs = static_cast<size_t> (h);
                    const float wA = w * ((h > nyqMaxH - 2) ? (static_cast<float> (nyqMaxH - h + 1) / 3.0f) : 1.0f);
                    const float gL = aL * wA;
                    const float gR = aR * wA;
                    specReL[hs] += gL * cL;
                    specImL[hs] += gL * sL;
                    specReR[hs] += gR * cR;
                    specImR[hs] += gR * sR;
                };

                addToHarm (hLo, 1.0f - hFrac);
                if (hHi != hLo)
                    addToHarm (hHi, hFrac);
            }

            // Build Hermitian-symmetric stereo spectrum Z[k] = X_L[k] + i * X_R[k]
            std::fill (fftBuf.begin(), fftBuf.end(), detail_dsp::Complex {});
            constexpr float halfN = 0.5f * static_cast<float> (kTableSize);

            for (int h = 1; h <= nyqMaxH; ++h)
            {
                const size_t hs = static_cast<size_t> (h);
                const float cL = specReL[hs] * halfN;
                const float sL = specImL[hs] * halfN;
                const float cR = specReR[hs] * halfN;
                const float sR = specImR[hs] * halfN;
                if (std::abs (cL) + std::abs (sL) + std::abs (cR) + std::abs (sR) <= 1.0e-6f)
                    continue;

                const size_t bp = static_cast<size_t> (h);
                const size_t bn = static_cast<size_t> (kTableSize - h);
                fftBuf[bp] = { cL - sR, sL + cR };
                fftBuf[bn] = { cL + sR, cR - sL };
            }

            detail_dsp::runStereoIfft2048 (fftBuf);

            activeBank ^= 1;
            auto& dstL = tablesL[static_cast<size_t> (activeBank)];
            auto& dstR = tablesR[static_cast<size_t> (activeBank)];
            for (int n = 0; n < kTableSize; ++n)
            {
                dstL[static_cast<size_t> (n)] = fftBuf[static_cast<size_t> (n)].re;
                dstR[static_cast<size_t> (n)] = fftBuf[static_cast<size_t> (n)].im;
            }
            dstL[kTableSize] = dstL[0];
            dstR[kTableSize] = dstR[0];

            if (firstBlock)
            {
                firstBlock = false;
                prevOutGainL = curOutGainL;
                prevOutGainR = curOutGainR;
                const int prevBank = activeBank ^ 1;
                tablesL[static_cast<size_t> (prevBank)] = dstL;
                tablesR[static_cast<size_t> (prevBank)] = dstR;
            }

            // Parallel stochastic noise generator shaped by interpolated residual spectral envelope
            if (noiseAmt > 0.002f)
            {
                curTonalMix = std::cos (noiseAmt * 0.42f * juce::MathConstants<float>::pi);
                curNoiseMix = std::sin (noiseAmt * 0.50f * juce::MathConstants<float>::pi) * 1.25f;

                const float baseHz = static_cast<float> (dtEff * sampleRate);
                const float qBand = 7.5f + 6.5f * (1.0f - noiseAmt);

                for (int b = 0; b < kNoiseBankSize; ++b)
                {
                    const auto& b0 = n0.noiseBands[static_cast<size_t> (b)];
                    const auto& b1 = n1.noiseBands[static_cast<size_t> (b)];

                    const float l0Sub = b0.ampL[static_cast<size_t> (f0)] + (b0.ampL[static_cast<size_t> (f1)] - b0.ampL[static_cast<size_t> (f0)]) * fFrac;
                    const float r0Sub = b0.ampR[static_cast<size_t> (f0)] + (b0.ampR[static_cast<size_t> (f1)] - b0.ampR[static_cast<size_t> (f0)]) * fFrac;
                    const float l0 = l0Sub + (b0.meanL - l0Sub) * straight;
                    const float r0 = r0Sub + (b0.meanR - r0Sub) * straight;

                    const float l1Sub = b1.ampL[static_cast<size_t> (f0)] + (b1.ampL[static_cast<size_t> (f1)] - b1.ampL[static_cast<size_t> (f0)]) * fFrac;
                    const float r1Sub = b1.ampR[static_cast<size_t> (f0)] + (b1.ampR[static_cast<size_t> (f1)] - b1.ampR[static_cast<size_t> (f0)]) * fFrac;
                    const float l1 = l1Sub + (b1.meanL - l1Sub) * straight;
                    const float r1 = r1Sub + (b1.meanR - r1Sub) * straight;

                    const float ratio = b0.freqRatio + (b1.freqRatio - b0.freqRatio) * w1;
                    float aL = l0 + (l1 - l0) * w1;
                    float aR = r0 + (r1 - r0) * w1;

                    if (! fullDetail)
                    {
                        const float excess = std::max (0.0f, ratio - 1.0f);
                        const float x = excess / detailCutExcess;
                        const float dAtt = 1.0f / (1.0f + x * x);
                        aL *= dAtt;
                        aR *= dAtt;
                    }

                    const float monoN = 0.5f * (aL + aR);
                    const float outBandL = (monoN + (aL - monoN) * spread) * curOutGainL;
                    const float outBandR = (monoN + (aR - monoN) * spread) * curOutGainR;
                    svfs[static_cast<size_t> (b)].update (baseHz * ratio, qBand, sampleRate, outBandL, outBandR);
                }
            }
            else
            {
                curTonalMix = 1.0f;
                curNoiseMix = 0.0f;
            }
        }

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
                normL = ampL * invRms * 0.42f;
                normR = ampR * invRms * 0.42f;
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
        };

        float nextUnitNoise() noexcept
        {
            rngState ^= rngState << 13;
            rngState ^= rngState >> 17;
            rngState ^= rngState << 5;
            return static_cast<float> (rngState) * (3.464101615f / 4294967296.0f) - 1.732050808f;
        }

        double sampleRate = 44100.0;
        std::array<std::array<float, kTableSize + 1>, 2> tablesL {};
        std::array<std::array<float, kTableSize + 1>, 2> tablesR {};
        std::array<detail_dsp::Complex, kTableSize> fftBuf {};
        std::array<float, kMaxPartials> orgPh {};

        uint32_t carrierPhase = 0u;
        uint32_t carrierInc   = 0u;
        uint32_t fmPhase      = 0u;
        uint32_t fmInc        = 0u;
        float    curFmDepth   = 0.0f;

        int    activeBank       = 0;
        bool   firstBlock       = true;
        int    blockSamplePos   = kCtrlInterval;
        double framePhase       = 0.0;
        float  smoothedPos      = -1.0f;
        float  cachedPitchSemis = -9999.0f;
        double cachedPitchMul   = 1.0;

        float  curOutGainL  = 1.0f, curOutGainR  = 1.0f;
        float  prevOutGainL = 1.0f, prevOutGainR = 1.0f;
        float  curTonalMix  = 1.0f;
        float  curNoiseMix  = 0.0f;

        uint32_t rngState = 2463534242u;
        std::array<SvfBand, kNoiseBankSize> svfs {};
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
            node.name        = frag.name;
            node.level       = 1.0f;
            node.pitchSemis  = 0.0f;
            node.pan         = 0.0f;
            node.previewHz   = frag.previewHz;
            node.partials    = frag.partials;
            node.resBands    = frag.resBands;

            auto snap = std::make_shared<Snapshot>();
            snap->nodes.push_back (detail_dsp::bakeNode (node));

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

            Controls previewCtl;
            previewCtl.pos      = 0.5f;
            previewCtl.straight = 0.0f;
            previewCtl.detail   = 1.0f;
            previewCtl.noise    = 0.0f;
            previewCtl.organic  = 0.45f;
            previewCtl.spread   = 0.35f;
            previewCtl.fmAmt    = 0.0f;
            previewCtl.fmRatio  = 1.0f;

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
                osc.processStereoSample (activeSnap.get(), previewCtl, dt, 0.25, sL, sR);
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

            auto makeSynthFrag = [] (int idx, float x, float y, juce::Colour col, const juce::String& label,
                                     std::initializer_list<std::pair<float, float>> harmonicAmps)
            {
                Fragment f;
                f.cloudX = x;
                f.cloudY = y;
                f.colour = col;
                f.name   = label;
                f.previewHz = 130.8128f;
                f.samplePos01 = static_cast<float> (idx) / 7.0f;
                int pi = 0;
                for (const auto& [ratio, amp] : harmonicAmps)
                {
                    Partial p;
                    p.freqRatio = ratio;
                    p.phase0 = detail_dsp::hashFloat01 (static_cast<uint32_t> (idx * 97 + pi * 31)) * juce::MathConstants<float>::twoPi;
                    p.stereoBias = ((pi & 1) == 0 ? 0.35f : -0.35f) * (ratio > 1.05f ? 1.0f : 0.0f);
                    double s = 0.0;
                    for (int sf = 0; sf < kNumSubFrames; ++sf)
                    {
                        const float mod = 1.0f + 0.16f * std::sin (juce::MathConstants<float>::twoPi * static_cast<float> (sf) / static_cast<float> (kNumSubFrames - 1) + static_cast<float> (pi) * 0.9f);
                        p.amp[static_cast<size_t> (sf)] = amp * mod;
                        s += static_cast<double> (p.amp[static_cast<size_t> (sf)]);
                    }
                    p.meanAmp = static_cast<float> (s / static_cast<double> (kNumSubFrames));
                    f.partials.push_back (p);
                    ++pi;
                }
                std::sort (f.partials.begin(), f.partials.end(), [] (const Partial& a, const Partial& b)
                {
                    return a.freqRatio < b.freqRatio;
                });
                return f;
            };

            cloud.push_back (makeSynthFrag (0, 0.18f, 0.68f, juce::Colour (0xff2ee6a6), "Warm Pad",
                                            { {1.0f, 1.0f}, {2.0f, 0.38f}, {3.0f, 0.18f}, {4.0f, 0.08f}, {5.0f, 0.04f} }));
            cloud.push_back (makeSynthFrag (1, 0.38f, 0.36f, juce::Colour (0xff36d8e6), "Glass Bell",
                                            { {1.0f, 0.90f}, {2.0f, 0.50f}, {2.76f, 0.36f}, {4.02f, 0.25f}, {5.41f, 0.18f}, {6.9f, 0.10f} }));
            cloud.push_back (makeSynthFrag (2, 0.62f, 0.54f, juce::Colour (0xffb48cff), "Fifth Choir",
                                            { {1.0f, 0.80f}, {1.5f, 0.55f}, {2.0f, 0.65f}, {3.0f, 0.42f}, {4.0f, 0.30f}, {5.0f, 0.22f}, {6.0f, 0.14f} }));
            cloud.push_back (makeSynthFrag (3, 0.82f, 0.32f, juce::Colour (0xfff2ba49), "Metallic Sheen",
                                            { {1.0f, 0.85f}, {1.26f, 0.55f}, {1.50f, 0.52f}, {2.0f, 0.45f}, {2.52f, 0.30f}, {3.0f, 0.25f}, {4.0f, 0.16f} }));
            cloud.push_back (makeSynthFrag (4, 0.28f, 0.22f, juce::Colour (0xffe85ca8), "Hollow Reed",
                                            { {1.0f, 0.92f}, {3.0f, 0.45f}, {5.0f, 0.28f}, {7.0f, 0.16f}, {9.0f, 0.09f} }));
            cloud.push_back (makeSynthFrag (5, 0.72f, 0.78f, juce::Colour (0xff8be04e), "Bright Saw",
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
            const juce::String baseName = juce::File (path).getFileNameWithoutExtension();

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
                newCloud.push_back (detail_dsp::analyseFragment (data, centers[static_cast<size_t> (i)], sampleRootHz, pos01, i, baseName, hann));
            }

            if (newCloud.empty())
                return false;

            detail_dsp::projectCloudTo2D (newCloud);

            const juce::ScopedLock sl (stateLock);
            samplePath = path;
            sampleName = baseName;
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

        void updateSelectedNode (float level, float pitchSemis, float pan)
        {
            const juce::ScopedLock sl (stateLock);
            if (selectedNode < 0 || selectedNode >= static_cast<int> (nodes.size()))
                return;

            auto& n = nodes[static_cast<size_t> (selectedNode)];
            n.level      = std::clamp (level, 0.0f, 1.5f);
            n.pitchSemis = std::clamp (std::round (pitchSemis), -24.0f, 24.0f);
            n.pan        = std::clamp (pan, -1.0f, 1.0f);

            if (bakedNodes.size() != nodes.size())
                bakeAllLocked();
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

        bool saveNodeToGrainFile (int idx, const juce::File& file) const
        {
            return saveNodeToFile (idx, file);
        }

        bool saveNodeToFile (int idx, const juce::File& file) const
        {
            const juce::ScopedLock sl (stateLock);
            if (idx < 0 || idx >= static_cast<int> (nodes.size()))
                return false;

            const auto& n = nodes[static_cast<size_t> (idx)];
            juce::DynamicObject::Ptr obj = new juce::DynamicObject();
            obj->setProperty ("format", "DIFFRAKT_GRAIN_V3");
            obj->setProperty ("name", n.name);
            obj->setProperty ("colour", static_cast<juce::int64> (n.colour.getARGB()));
            obj->setProperty ("level", n.level);
            obj->setProperty ("pitch", n.pitchSemis);
            obj->setProperty ("pan", n.pan);
            obj->setProperty ("previewHz", n.previewHz);

            juce::Array<juce::var> pArr;
            for (const auto& pt : n.partials)
            {
                juce::DynamicObject::Ptr po = new juce::DynamicObject();
                po->setProperty ("r", pt.freqRatio);
                po->setProperty ("ph", pt.phase0);
                po->setProperty ("sb", pt.stereoBias);
                juce::Array<juce::var> aArr;
                for (int f = 0; f < kNumSubFrames; ++f)
                    aArr.add (pt.amp[static_cast<size_t> (f)]);
                po->setProperty ("a", aArr);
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

        bool loadGrainFile (const juce::File& file, float pos01)
        {
            return importGrainFile (file, pos01);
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
            n.name        = obj->hasProperty ("name")      ? obj->getProperty ("name").toString() : file.getFileNameWithoutExtension();
            n.colour      = juce::Colour (static_cast<uint32_t> (static_cast<juce::int64> (obj->getProperty ("colour"))));
            n.level       = obj->hasProperty ("level")     ? static_cast<float> (obj->getProperty ("level"))     : 1.0f;
            n.pitchSemis  = obj->hasProperty ("pitch")     ? std::round (static_cast<float> (obj->getProperty ("pitch"))) : 0.0f;
            n.pan         = obj->hasProperty ("pan")       ? static_cast<float> (obj->getProperty ("pan"))       : 0.0f;
            n.previewHz   = obj->hasProperty ("previewHz") ? static_cast<float> (obj->getProperty ("previewHz")) : 261.6256f;

            if (auto* pArr = obj->getProperty ("partials").getArray())
            {
                for (const auto& pv : *pArr)
                {
                    if (auto* po = pv.getDynamicObject())
                    {
                        Partial pt;
                        pt.freqRatio  = static_cast<float> (po->getProperty ("r"));
                        pt.phase0     = static_cast<float> (po->getProperty ("ph"));
                        pt.stereoBias = po->hasProperty ("sb") ? static_cast<float> (po->getProperty ("sb")) : 0.0f;

                        auto* aArr = po->getProperty ("a").getArray();
                        auto* aL   = po->getProperty ("l").getArray();
                        auto* aR   = po->getProperty ("rA").getArray();

                        double sum = 0.0;
                        for (int f = 0; f < kNumSubFrames; ++f)
                        {
                            float ampVal = 0.0f;
                            if (aArr != nullptr && ! aArr->isEmpty())
                            {
                                const int idx = std::min (f, aArr->size() - 1);
                                ampVal = static_cast<float> ((*aArr)[idx]);
                            }
                            else if (aL != nullptr && ! aL->isEmpty())
                            {
                                const int idx = std::min (f, aL->size() - 1);
                                const float l = static_cast<float> ((*aL)[idx]);
                                const float r = (aR != nullptr && idx < aR->size()) ? static_cast<float> ((*aR)[idx]) : l;
                                ampVal = 0.5f * (l + r);
                            }
                            pt.amp[static_cast<size_t> (f)] = ampVal;
                            sum += static_cast<double> (ampVal);
                        }
                        pt.meanAmp = static_cast<float> (sum / static_cast<double> (kNumSubFrames));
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
                        rb.ratioLow    = static_cast<float> (ro->getProperty ("lo"));
                        rb.ratioHigh   = static_cast<float> (ro->getProperty ("hi"));
                        rb.ratioCenter = std::sqrt (std::max (0.01f, rb.ratioLow * rb.ratioHigh));
                        auto* aL = ro->getProperty ("l").getArray();
                        auto* aR = ro->getProperty ("rA").getArray();
                        double sL = 0.0, sR = 0.0;
                        for (int f = 0; f < kNumSubFrames; ++f)
                        {
                            const int idxL = (aL != nullptr && ! aL->isEmpty()) ? std::min (f, aL->size() - 1) : -1;
                            const int idxR = (aR != nullptr && ! aR->isEmpty()) ? std::min (f, aR->size() - 1) : -1;
                            rb.ampL[static_cast<size_t> (f)] = (idxL >= 0) ? static_cast<float> ((*aL)[idxL]) : 0.0f;
                            rb.ampR[static_cast<size_t> (f)] = (idxR >= 0) ? static_cast<float> ((*aR)[idxR]) : rb.ampL[static_cast<size_t> (f)];
                            sL += static_cast<double> (rb.ampL[static_cast<size_t> (f)]);
                            sR += static_cast<double> (rb.ampR[static_cast<size_t> (f)]);
                        }
                        rb.meanL = static_cast<float> (sL / static_cast<double> (kNumSubFrames));
                        rb.meanR = static_cast<float> (sR / static_cast<double> (kNumSubFrames));
                    }
                }
            }

            if (n.partials.empty())
                return false;

            std::sort (n.partials.begin(), n.partials.end(), [] (const Partial& a, const Partial& b)
            {
                return a.freqRatio < b.freqRatio;
            });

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
                obj->setProperty ("name", n.name);
                obj->setProperty ("col", static_cast<juce::int64> (n.colour.getARGB()));
                obj->setProperty ("lvl", n.level);
                obj->setProperty ("pit", n.pitchSemis);
                obj->setProperty ("pan", n.pan);
                if (n.cloudId < 0)
                {
                    juce::Array<juce::var> pArr;
                    for (const auto& pt : n.partials)
                    {
                        juce::DynamicObject::Ptr po = new juce::DynamicObject();
                        po->setProperty ("r", pt.freqRatio);
                        po->setProperty ("ph", pt.phase0);
                        po->setProperty ("sb", pt.stereoBias);
                        juce::Array<juce::var> aArr;
                        for (int f = 0; f < kNumSubFrames; ++f)
                            aArr.add (pt.amp[static_cast<size_t> (f)]);
                        po->setProperty ("a", aArr);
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
                n.name        = obj->hasProperty ("name") ? obj->getProperty ("name").toString() : "Grain";
                n.colour      = juce::Colour (static_cast<uint32_t> (static_cast<juce::int64> (obj->getProperty ("col"))));
                n.level       = obj->hasProperty ("lvl") ? static_cast<float> (obj->getProperty ("lvl")) : 1.0f;
                n.pitchSemis  = obj->hasProperty ("pit") ? std::round (static_cast<float> (obj->getProperty ("pit"))) : 0.0f;
                n.pan         = obj->hasProperty ("pan") ? static_cast<float> (obj->getProperty ("pan")) : 0.0f;

                if (n.cloudId >= 0 && n.cloudId < static_cast<int> (cloud.size()))
                {
                    const auto& frag = cloud[static_cast<size_t> (n.cloudId)];
                    n.colour    = frag.colour;
                    n.name      = frag.name;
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
                            pt.freqRatio  = static_cast<float> (po->getProperty ("r"));
                            pt.phase0     = static_cast<float> (po->getProperty ("ph"));
                            pt.stereoBias = po->hasProperty ("sb") ? static_cast<float> (po->getProperty ("sb")) : 0.0f;
                            auto* aArr = po->getProperty ("a").getArray();
                            auto* aL   = po->getProperty ("l").getArray();
                            auto* aR   = po->getProperty ("rA").getArray();
                            double sum = 0.0;
                            for (int f = 0; f < kNumSubFrames; ++f)
                            {
                                float ampVal = 0.0f;
                                if (aArr != nullptr && ! aArr->isEmpty())
                                    ampVal = static_cast<float> ((*aArr)[std::min (f, aArr->size() - 1)]);
                                else if (aL != nullptr && ! aL->isEmpty())
                                {
                                    const int idx = std::min (f, aL->size() - 1);
                                    const float l = static_cast<float> ((*aL)[idx]);
                                    const float r = (aR != nullptr && idx < aR->size()) ? static_cast<float> ((*aR)[idx]) : l;
                                    ampVal = 0.5f * (l + r);
                                }
                                pt.amp[static_cast<size_t> (f)] = ampVal;
                                sum += static_cast<double> (ampVal);
                            }
                            pt.meanAmp = static_cast<float> (sum / static_cast<double> (kNumSubFrames));
                            n.partials.push_back (pt);
                        }
                    }
                    if (! n.partials.empty())
                    {
                        std::sort (n.partials.begin(), n.partials.end(), [] (const Partial& a, const Partial& b)
                        {
                            return a.freqRatio < b.freqRatio;
                        });
                        restored.push_back (std::move (n));
                    }
                }
                else if (! cloud.empty())
                {
                    const auto& frag = cloud.front();
                    n.cloudId   = 0;
                    n.colour    = frag.colour;
                    n.name      = frag.name;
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
            n.name        = frag.name;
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
                bakedNodes.push_back (detail_dsp::bakeNode (nodes[static_cast<size_t> (i)]));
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
