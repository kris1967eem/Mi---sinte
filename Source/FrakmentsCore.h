#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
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
    inline constexpr int kAnalysisFftSize  = 1 << kAnalysisFftOrder;
    inline constexpr int kPartFftOrder     = 13;
    inline constexpr int kPartFftSize      = 1 << kPartFftOrder;
    inline constexpr int kFragRawLen       = 32768;
    inline constexpr int kMaxPartials      = 64;
    inline constexpr int kEnvFrames        = 16;
    inline constexpr int kMaxSlices        = 24;
    inline constexpr int kMaxCloudFrags    = 36;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kSinLutBits       = 12;
    inline constexpr int kSinLutSize       = 1 << kSinLutBits;
    inline constexpr int kSinLutMask       = kSinLutSize - 1;
    inline constexpr float kC3Hz           = 261.625565f;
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

    struct SliceRegion
    {
        int id = 0;
        juce::String name;
        juce::Colour colour { 0xff2ee6a6 };
        float start01 = 0.0f;
        float end01   = 0.1f;
        float brightness = 0.5f;
        float energy     = 0.5f;
    };

    struct Fragment
    {
        int id = 0;
        juce::Colour colour { 0xff2ee6a6 };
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
    };
    struct TimelineNode
    {
        int sliceIndex      = 0;
        float timelinePos   = 0.0f;
        float regionStart01 = 0.0f;
        float regionEnd01   = 0.14f;
        float level         = 1.0f;
        float pitchSemis    = 0.0f;
        float straighten    = 0.0f;
        float detail        = 1.0f;
        float noise         = 0.0f;
        float organic       = 0.25f;
        float spread        = 0.45f;
        float fmAmt         = 0.0f;
        float fmRatio       = 1.0f;
        float pan           = 0.0f;
        float sizeMs        = 550.0f;
        float envAttackMs   = 25.0f;
        float envDecayMs    = 180.0f;
        float envSustain    = 0.90f;
        float envReleaseMs  = 220.0f;
        juce::Colour colour { 0xff2ee6a6 };
        juce::String name;
        std::shared_ptr<Fragment> customFragment;
        juce::String customGrainPath;
    };

    struct Partial
    {
        float naturalRatio = 1.0f;
        float harmonicIdx  = 1.0f;
        float straightGain = 1.0f;
        float ampL = 0.0f;
        float ampR = 0.0f;
        float diffRad = 0.0f;
        std::array<float, kEnvFrames> timeEnv {};
    };

    struct BakedAudio
    {
        uint64_t cloudGeneration = 0;
        int sliceIndex = -1;
        float refFreqHz = kC3Hz;
        float detectedFreqHz = kC3Hz;
        float bakedSampleRate = 44100.0f;
        float noisiness = 0.2f;
        int numPartials = 0;
        std::array<Partial, kMaxPartials> partials {};
    };
    struct BakedNode
    {
        float timelinePos   = 0.0f;
        float regionStart01 = 0.0f;
        float regionEnd01   = 0.14f;
        float level         = 1.0f;
        float pitchSemis    = 0.0f;
        float pitchRatio    = 1.0f;
        float straightenAmt = 0.0f;
        float detailAmt     = 1.0f;
        float noiseAmt      = 0.0f;
        float organicAmt    = 0.25f;
        float spreadAmt     = 0.45f;
        float fmAmt         = 0.0f;
        float fmRatio       = 1.0f;
        float pan           = 0.0f;
        float envAttackMs   = 25.0f;
        float envDecayMs    = 180.0f;
        float envSustain    = 0.90f;
        float envReleaseMs  = 220.0f;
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
        std::atomic<int> activeVoices { 0 };
        std::atomic<int> previewSlice { -1 };
    };
    inline std::shared_ptr<SamplerData> makeDefaultSampleData()
    {
        auto sd = std::make_shared<SamplerData>();
        sd->name = "ABYSSAL DEFAULT";
        sd->sampleRate = 44100.0;
        sd->numChannels = 2;
        constexpr int len = 44100 * 3;
        sd->numSamples = len;
        sd->lengthSec = 3.0;
        sd->ch0.assign ((size_t) len, 0.0f);
        sd->ch1.assign ((size_t) len, 0.0f);

        static constexpr float kNotes[6] = { 130.8128f, 196.00f, 261.6256f, 329.6276f, 392.00f, 523.2511f };
        for (int n = 0; n < 6; ++n)
        {
            const int st = n * (len / 6);
            const int dur = len / 4;
            const double w = kTwoPiD * (double) kNotes[n] / 44100.0;
            for (int i = 0; i < dur && (st + i) < len; ++i)
            {
                const float env = std::sin (3.14159265f * (float) i / (float) dur);
                const float sig = env * env * 0.28f * ((float) std::sin (w * i) + 0.35f * (float) std::sin (2.0 * w * i));
                sd->ch0[(size_t) (st + i)] += sig * (n % 2 == 0 ? 0.9f : 0.6f);
                sd->ch1[(size_t) (st + i)] += sig * (n % 2 == 0 ? 0.6f : 0.9f);
            }
        }
        return sd;
    }

    inline std::vector<SliceRegion> sliceSampleData (const SamplerData& data, int numSlices, float hueOffset = 0.0f)
    {
        const int count = juce::jlimit (2, kMaxSlices, numSlices);
        std::vector<SliceRegion> slices;
        slices.reserve ((size_t) count);
        const int total = std::max (1, data.numSamples);
        const bool hasStereo = (data.numChannels > 1 && (int) data.ch1.size() >= total);

        for (int i = 0; i < count; ++i)
        {
            SliceRegion s;
            s.id = i;
            s.start01 = (float) i / (float) count;
            s.end01   = (float) (i + 1) / (float) count;
            s.name    = "Slice " + juce::String (i + 1);
            const int i0 = juce::jlimit (0, total - 1, (int) (s.start01 * (float) total));
            const int i1 = juce::jlimit (i0 + 1, total, (int) (s.end01 * (float) total));
            double sumSq = 0.0, diffSq = 0.0;
            float prev = 0.0f;
            int cnt = 0;
            for (int idx = i0; idx < i1; idx += 2)
            {
                float v = data.ch0[(size_t) idx];
                if (hasStereo) v = 0.5f * (v + data.ch1[(size_t) idx]);
                sumSq += (double) v * (double) v;
                const double d = (double) (v - prev);
                diffSq += d * d;
                prev = v;
                ++cnt;
            }
            const float rms = (float) std::sqrt (sumSq / (double) std::max (1, cnt));
            const float zcr = (sumSq > 1.0e-9) ? std::clamp ((float) std::sqrt (diffSq / sumSq) * 0.65f, 0.0f, 1.0f) : 0.3f;
            s.energy = std::clamp (rms * 2.5f, 0.2f, 1.0f);
            s.brightness = zcr;

            const float hue = std::fmod (0.52f + hueOffset + (float) i / (float) count * 0.44f + s.brightness * 0.12f, 1.0f);
            s.colour = juce::Colour::fromHSV (hue < 0.0f ? hue + 1.0f : hue, 0.82f, std::clamp (0.76f + s.energy * 0.24f, 0.72f, 1.0f), 1.0f);
            slices.push_back (std::move (s));
        }
        return slices;
    }

    inline Fragment extractSliceFragment (const SamplerData& data, const SliceRegion& sl)
    {
        Fragment frag;
        frag.id = sl.id;
        frag.colour = sl.colour;
        frag.brightness = sl.brightness;
        frag.energy = sl.energy;
        frag.refFreqHz = kC3Hz;
        frag.sampleRate = data.sampleRate > 0.0 ? (float) data.sampleRate : 44100.0f;
        frag.isStereo = (data.numChannels > 1 && (int) data.ch1.size() >= data.numSamples);
        frag.sourcePos01 = 0.5f * (sl.start01 + sl.end01);

        const int total = std::max (1, data.numSamples);
        const int i0 = juce::jlimit (0, total - 1, (int) (sl.start01 * (float) total));
        const int i1 = juce::jlimit (i0 + 1, total, (int) (sl.end01 * (float) total));
        const int center = (i0 + i1) / 2;
        const int rawLen = std::min (kFragRawLen, total);
        const int st = std::clamp (center - rawLen / 2, 0, std::max (0, total - rawLen));
        frag.rawAudio.resize ((size_t) rawLen);
        frag.rawAudioL.resize ((size_t) rawLen);
        frag.rawAudioR.resize ((size_t) rawLen);
        for (int i = 0; i < rawLen; ++i)
        {
            const float l = data.ch0[(size_t) (st + i)];
            const float r = frag.isStereo ? data.ch1[(size_t) (st + i)] : l;
            frag.rawAudioL[(size_t) i] = l;
            frag.rawAudioR[(size_t) i] = r;
            frag.rawAudio[(size_t) i]  = 0.5f * (l + r);
        }
        return frag;
    }

    inline std::shared_ptr<const BakedAudio> bakeAudio (const Fragment& frag, int sliceIdx, uint64_t cloudGeneration = 0,
                                                        float customSizeMs = -1.0f, bool autoPitch = false)
    {
        auto audio = std::make_shared<BakedAudio>();
        audio->cloudGeneration = cloudGeneration; audio->sliceIndex = sliceIdx;
        audio->refFreqHz = frag.refFreqHz > 20.0f ? frag.refFreqHz : kC3Hz;
        audio->bakedSampleRate = frag.sampleRate > 0.0f ? frag.sampleRate : 44100.0f;
        audio->noisiness = frag.noisiness;

        const std::vector<float>& fullL = ! frag.rawAudioL.empty() ? frag.rawAudioL : frag.rawAudio;
        const std::vector<float>& fullR = ! frag.rawAudioR.empty() ? frag.rawAudioR : fullL;
        const int fullLen = (int) fullL.size();
        if (fullLen < 16) return audio;

        int subStart = 0, rawLen = fullLen;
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

        float detectedHz = rootHz;
        {
            float maxPeakScore = 0.0f;
            for (const auto& k : kept) maxPeakScore = std::max (maxPeakScore, k.score);
            std::vector<PeakCand> strong;
            double totalScore = 0.0;
            for (const auto& k : kept)
                if (k.score >= maxPeakScore * 0.08f && k.hz >= 35.0f && k.hz <= 4200.0f) { strong.push_back (k); totalScore += (double) k.score; }

            if (strong.size() == 1) detectedHz = std::clamp (strong[0].hz, 27.5f, 4186.0f);
            else if (strong.size() > 1 && totalScore > 1.0e-9)
            {
                auto top = strong;
                std::sort (top.begin(), top.end(), [] (const PeakCand& a, const PeakCand& b) { return a.score > b.score; });
                if (top.size() > 12) top.resize (12);
                std::vector<float> f0Cands;
                for (const auto& t : top)
                    for (int div = 1; div <= 3; ++div)
                        if (t.hz / (float) div >= 35.0f && t.hz / (float) div <= 2000.0f) f0Cands.push_back (t.hz / (float) div);

                float bestF0 = top[0].hz; double bestVal = -1.0;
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
                            const double w = (double) p.score * (1.0 - (double) (err / 0.035f) * 0.5);
                            matchedEnergy += w;
                            if (h == 1) hasFund += (double) p.score;
                            if ((h & 1) == 1) oddEnergy += w; else evenEnergy += w;
                        }
                    }
                    const double val = (matchedEnergy / totalScore)
                                     * ((evenEnergy > 0.0 && oddEnergy < evenEnergy * 0.12) ? 0.58 : 1.0)
                                     * (1.0 + 0.18 * (hasFund / (double) std::max (maxPeakScore, 1.0e-7f)));
                    if (val > bestVal + 1.0e-6 || (std::abs (val - bestVal) <= 1.0e-6 && f0 > bestF0)) { bestVal = val; bestF0 = f0; }
                }
                double num = 0.0, den = 0.0;
                for (const auto& p : strong)
                {
                    const int h = std::max (1, (int) std::round (p.hz / bestF0));
                    if (h >= 1 && h <= 16 && std::abs (p.hz - (float) h * bestF0) / std::max (p.hz, 1.0f) <= 0.035f)
                    { const double w = (double) p.score / std::sqrt ((double) h); num += ((double) p.hz / (double) h) * w; den += w; }
                }
                if (den > 0.0) bestF0 = (float) (num / den);
                detectedHz = std::clamp (bestF0, 27.5f, 4186.0f);
            }
            else if (! kept.empty()) detectedHz = std::clamp (kept[0].hz, 27.5f, 4186.0f);
        }

        audio->detectedFreqHz = detectedHz;
        const int count = (int) kept.size();

        for (int p = 0; p < count; ++p)
        {
            const auto& k = kept[(size_t) p];
            Partial& dst = audio->partials[(size_t) p];
            dst.naturalRatio = k.hz / rootHz;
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

    class FrakmentsStore
    {
    public:
        std::function<void (std::shared_ptr<const Snapshot>)> onSnapshotReady;

        FrakmentsStore() { resetToDefault(); }

        static juce::File getGrainsDirectory()
        {
            auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                           .getChildFile ("DIFFRAKT").getChildFile ("Frakments").getChildFile ("Grains");
            if (! dir.exists()) dir.createDirectory();
            return dir;
        }

        void resetToDefault()
        {
            ++cloudGeneration;
            sampleData = makeDefaultSampleData();
            sampleName = "ABYSSAL DEFAULT";
            samplePath.clear();
            desiredSliceCount = 12;
            paletteHueOffset = 0.0f;
            reslice (12);
        }

        void clearAll()
        {
            ++cloudGeneration;
            sampleData.reset();
            sampleName.clear();
            samplePath.clear();
            slices.clear();
            nodes.clear();
            selectedNode = -1;
            display.previewSlice.store (-1, std::memory_order_relaxed);
            rebake();
        }

        bool loadFromSamplerData (const SamplerData& data, const juce::String& fullPath)
        {
            if (data.numSamples < 32 || data.ch0.empty()) return false;
            return loadFromSamplerData (std::make_shared<SamplerData> (data), fullPath);
        }

        bool loadFromSamplerData (std::shared_ptr<const SamplerData> data, const juce::String& fullPath)
        {
            if (data == nullptr || data->numSamples < 32 || data->ch0.empty()) return false;
            ++cloudGeneration;
            sampleData = std::move (data);
            sampleName = sampleData->name.isNotEmpty() ? sampleData->name : juce::File (fullPath).getFileNameWithoutExtension();
            samplePath = fullPath;
            paletteHueOffset = std::fmod ((float) cloudGeneration * 0.371f + (float) (juce::Time::getMillisecondCounter() & 255) / 256.0f, 1.0f);
            reslice (desiredSliceCount);
            return true;
        }
        void reslice (int newCount)
        {
            desiredSliceCount = juce::jlimit (2, kMaxSlices, newCount);
            if (sampleData == nullptr) return;
            slices = sliceSampleData (*sampleData, desiredSliceCount, paletteHueOffset);
            autoPopulateTwelve();
        }

        void updateSliceBounds (int sliceIdx, float newStart01, float newEnd01)
        {
            if (sliceIdx < 0 || sliceIdx >= (int) slices.size()) return;
            float s0 = juce::jlimit (0.0f, 0.99f, std::min (newStart01, newEnd01));
            float s1 = juce::jlimit (s0 + 0.005f, 1.0f, std::max (newStart01, newEnd01));
            slices[(size_t) sliceIdx].start01 = s0;
            slices[(size_t) sliceIdx].end01   = s1;
            ++cloudGeneration;
            rebake();
        }

        void autoPopulateTwelve()
        {
            nodes.clear();
            if (slices.empty()) { selectedNode = -1; rebake(); return; }
            const int n = std::min (kMaxTimelineNodes, (int) slices.size());
            const float halfSpan = juce::jlimit (0.03f, 0.22f, 0.72f / (float) std::max (1, n));
            for (int i = 0; i < n; ++i)
            {
                TimelineNode node;
                node.sliceIndex    = i;
                node.timelinePos   = (n == 1) ? 0.5f : (0.04f + 0.92f * ((float) i / (float) (n - 1)));
                node.regionStart01 = (i == 0) ? 0.0f : juce::jlimit (0.0f, node.timelinePos - 0.005f, node.timelinePos - halfSpan);
                node.regionEnd01   = (i == n - 1) ? 1.0f : juce::jlimit (node.timelinePos + 0.005f, 1.0f, node.timelinePos + halfSpan);
                node.colour        = slices[(size_t) i].colour;
                node.name          = slices[(size_t) i].name;
                nodes.push_back (std::move (node));
            }
            selectedNode = 0;
            rebake();
        }
        void autoPopulateFour() { autoPopulateTwelve(); }
        void randomizeTimeline (uint32_t seed)
        {
            if (slices.empty()) return;
            juce::Random rng ((juce::int64) seed);
            nodes.clear();
            const int count = std::min ((int) slices.size(), 6 + rng.nextInt (7));
            const float halfSpan = juce::jlimit (0.04f, 0.22f, 0.75f / (float) std::max (1, count));
            for (int i = 0; i < count; ++i)
            {
                const int idx = rng.nextInt ((int) slices.size());
                TimelineNode n; n.sliceIndex = idx;
                n.timelinePos = (count == 1) ? 0.5f : std::clamp ((float) i / (float) (count - 1) + (rng.nextFloat() - 0.5f) * 0.05f, 0.03f, 0.97f);
                n.regionStart01 = juce::jlimit (0.0f, std::max (0.0f, n.timelinePos - 0.005f), n.timelinePos - halfSpan);
                n.regionEnd01   = juce::jlimit (std::min (1.0f, n.timelinePos + 0.005f), 1.0f, n.timelinePos + halfSpan);
                n.level = 0.85f + rng.nextFloat() * 0.25f;
                static constexpr float kMusicalPitches[5] = { -12.0f, 0.0f, 0.0f, 0.0f, 12.0f };
                n.pitchSemis = kMusicalPitches[rng.nextInt (5)];
                n.straighten = rng.nextFloat() * 0.25f; n.detail = 0.75f + rng.nextFloat() * 0.25f;
                n.noise = rng.nextFloat() * 0.12f; n.organic = 0.15f + rng.nextFloat() * 0.35f;
                n.spread = 0.25f + rng.nextFloat() * 0.45f; n.pan = (rng.nextFloat() - 0.5f) * 0.5f;
                n.colour = slices[(size_t) idx].colour; n.name = slices[(size_t) idx].name;
                nodes.push_back (n);
            }
            sortAndTrack (0); rebake();
        }

        int addNode (int sliceIdx, float pos01)
        {
            if (slices.empty() || (int) nodes.size() >= kMaxTimelineNodes) return selectedNode;
            const int si = juce::jlimit (0, (int) slices.size() - 1, sliceIdx);
            const float p = juce::jlimit (0.0f, 1.0f, pos01);
            TimelineNode n; n.sliceIndex = si; n.timelinePos = p;
            n.regionStart01 = juce::jlimit (0.0f, std::max (0.0f, p - 0.005f), p - 0.08f);
            n.regionEnd01   = juce::jlimit (std::min (1.0f, p + 0.005f), 1.0f, p + 0.08f);
            n.colour = slices[(size_t) si].colour; n.name = slices[(size_t) si].name;
            nodes.push_back (std::move (n)); sortAndTrack ((int) nodes.size() - 1); rebake(); return selectedNode;
        }
        void moveNode (int idx, float newPos01)
        {
            if (idx < 0 || idx >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) idx];
            const float leftW  = std::max (0.005f, n.timelinePos - n.regionStart01);
            const float rightW = std::max (0.005f, n.regionEnd01 - n.timelinePos);
            const float p = juce::jlimit (0.0f, 1.0f, newPos01);
            n.timelinePos   = p;
            n.regionStart01 = juce::jlimit (0.0f, std::max (0.0f, p - 0.005f), p - leftW);
            n.regionEnd01   = juce::jlimit (std::min (1.0f, p + 0.005f), 1.0f, p + rightW);
            sortAndTrack (idx); rebake();
        }

        void setNodeRegionBounds (int idx, float newStart01, float newEnd01)
        {
            if (idx < 0 || idx >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) idx];
            n.regionStart01 = juce::jlimit (0.0f, std::max (0.0f, n.timelinePos - 0.005f), newStart01);
            n.regionEnd01   = juce::jlimit (std::min (1.0f, n.timelinePos + 0.005f), 1.0f, newEnd01);
            rebake();
        }

        void setNodeAdsr (int idx, float attackMs, float decayMs, float sustain01, float releaseMs)
        {
            if (idx < 0 || idx >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) idx];
            n.envAttackMs  = juce::jlimit (5.0f, 2000.0f, attackMs);
            n.envDecayMs   = juce::jlimit (10.0f, 2000.0f, decayMs);
            n.envSustain   = juce::jlimit (0.0f, 1.0f, sustain01);
            n.envReleaseMs = juce::jlimit (10.0f, 3000.0f, releaseMs);
            rebake();
        }

        void removeNode (int idx)
        {
            if (idx < 0 || idx >= (int) nodes.size()) return;
            nodes.erase (nodes.begin() + idx);
            selectedNode = nodes.empty() ? -1 : juce::jlimit (0, (int) nodes.size() - 1, selectedNode);
            rebake();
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

        bool saveNodeToGrainFile (int nodeIdx, const juce::File& targetFile) const
        {
            if (nodeIdx < 0 || nodeIdx >= (int) nodes.size()) return false;
            const auto& n = nodes[(size_t) nodeIdx];
            Fragment frag;
            if (n.customFragment != nullptr) frag = *n.customFragment;
            else if (sampleData != nullptr && ! slices.empty())
                frag = extractSliceFragment (*sampleData, slices[(size_t) juce::jlimit (0, (int) slices.size() - 1, n.sliceIndex)]);
            else return false;

            auto obj = std::make_unique<juce::DynamicObject>();
            obj->setProperty ("version", 3);
            obj->setProperty ("name", n.name.isNotEmpty() ? n.name : ("Grain_" + juce::String (nodeIdx + 1)));
            obj->setProperty ("leftSpan", std::max (0.005f, n.timelinePos - n.regionStart01));
            obj->setProperty ("rightSpan", std::max (0.005f, n.regionEnd01 - n.timelinePos));
            obj->setProperty ("sizeMs", n.sizeMs); obj->setProperty ("level", n.level); obj->setProperty ("pitchSemis", n.pitchSemis);
            obj->setProperty ("straighten", n.straighten); obj->setProperty ("detail", n.detail); obj->setProperty ("noise", n.noise);
            obj->setProperty ("organic", n.organic); obj->setProperty ("spread", n.spread); obj->setProperty ("fmAmt", n.fmAmt);
            obj->setProperty ("fmRatio", n.fmRatio); obj->setProperty ("pan", n.pan);
            obj->setProperty ("envAttackMs", n.envAttackMs); obj->setProperty ("envDecayMs", n.envDecayMs);
            obj->setProperty ("envSustain", n.envSustain); obj->setProperty ("envReleaseMs", n.envReleaseMs);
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
            if (! file.existsAsFile() || (int) nodes.size() >= kMaxTimelineNodes) return false;
            const auto parsed = juce::JSON::parse (file.loadFileAsString());
            auto* obj = parsed.getDynamicObject();
            if (obj == nullptr) return false;

            auto frag = std::make_shared<Fragment>();
            frag->refFreqHz = (float) obj->getProperty ("refFreqHz"); if (frag->refFreqHz <= 20.0f) frag->refFreqHz = kC3Hz;
            frag->sampleRate = (float) obj->getProperty ("sampleRate"); if (frag->sampleRate <= 1000.0f) frag->sampleRate = 44100.0f;
            frag->brightness = (float) obj->getProperty ("brightness"); frag->noisiness = (float) obj->getProperty ("noisiness");
            frag->energy = std::max (0.2f, (float) obj->getProperty ("energy")); frag->isStereo = (bool) obj->getProperty ("isStereo");
            const juce::String colStr = obj->getProperty ("colour").toString();
            frag->colour = colStr.isNotEmpty() ? juce::Colour::fromString (colStr) : juce::Colour (0xff2ee6a6);

            juce::MemoryBlock mbL, mbR;
            if (mbL.fromBase64Encoding (obj->getProperty ("audioL_b64").toString()) && mbL.getSize() >= sizeof (float))
            { const size_t cnt = mbL.getSize() / sizeof (float); frag->rawAudioL.resize (cnt); std::memcpy (frag->rawAudioL.data(), mbL.getData(), cnt * sizeof (float)); }
            if (mbR.fromBase64Encoding (obj->getProperty ("audioR_b64").toString()) && mbR.getSize() >= sizeof (float))
            { const size_t cnt = mbR.getSize() / sizeof (float); frag->rawAudioR.resize (cnt); std::memcpy (frag->rawAudioR.data(), mbR.getData(), cnt * sizeof (float)); }
            if (frag->rawAudioL.empty()) return false;
            if (frag->rawAudioR.empty()) frag->rawAudioR = frag->rawAudioL;
            frag->rawAudio.resize (frag->rawAudioL.size());
            for (size_t i = 0; i < frag->rawAudioL.size(); ++i) frag->rawAudio[i] = 0.5f * (frag->rawAudioL[i] + frag->rawAudioR[i]);

            const float p = juce::jlimit (0.0f, 1.0f, dropPos01);
            const float leftW  = obj->hasProperty ("leftSpan")  ? juce::jlimit (0.005f, 0.95f, (float) obj->getProperty ("leftSpan"))  : 0.08f;
            const float rightW = obj->hasProperty ("rightSpan") ? juce::jlimit (0.005f, 0.95f, (float) obj->getProperty ("rightSpan")) : 0.08f;

            TimelineNode n; n.sliceIndex = -1; n.timelinePos = p;
            n.regionStart01 = juce::jlimit (0.0f, std::max (0.0f, p - 0.005f), p - leftW);
            n.regionEnd01   = juce::jlimit (std::min (1.0f, p + 0.005f), 1.0f, p + rightW);
            n.sizeMs     = obj->hasProperty ("sizeMs")     ? (float) obj->getProperty ("sizeMs")     : 550.0f;
            n.level      = obj->hasProperty ("level")      ? (float) obj->getProperty ("level")      : 1.0f;
            n.pitchSemis = obj->hasProperty ("pitchSemis") ? (float) obj->getProperty ("pitchSemis") : 0.0f;
            n.straighten = obj->hasProperty ("straighten") ? (float) obj->getProperty ("straighten") : 0.0f;
            n.detail     = obj->hasProperty ("detail")     ? (float) obj->getProperty ("detail")     : 1.0f;
            n.noise      = obj->hasProperty ("noise")      ? (float) obj->getProperty ("noise")      : 0.0f;
            n.organic    = obj->hasProperty ("organic")    ? (float) obj->getProperty ("organic")    : 0.25f;
            n.spread     = obj->hasProperty ("spread")     ? (float) obj->getProperty ("spread")     : 0.45f;
            n.fmAmt      = obj->hasProperty ("fmAmt")      ? (float) obj->getProperty ("fmAmt")      : 0.0f;
            n.fmRatio    = obj->hasProperty ("fmRatio")    ? (float) obj->getProperty ("fmRatio")    : 1.0f;
            n.pan        = obj->hasProperty ("pan")        ? (float) obj->getProperty ("pan")        : 0.0f;
            n.envAttackMs  = obj->hasProperty ("envAttackMs")  ? (float) obj->getProperty ("envAttackMs")  : 25.0f;
            n.envDecayMs   = obj->hasProperty ("envDecayMs")   ? (float) obj->getProperty ("envDecayMs")   : 180.0f;
            n.envSustain   = obj->hasProperty ("envSustain")   ? (float) obj->getProperty ("envSustain")   : 0.90f;
            n.envReleaseMs = obj->hasProperty ("envReleaseMs") ? (float) obj->getProperty ("envReleaseMs") : 220.0f;
            n.colour = frag->colour;
            n.name = obj->hasProperty ("name") ? obj->getProperty ("name").toString() : file.getFileNameWithoutExtension();
            n.customFragment = std::move (frag);
            n.customGrainPath = file.getFullPathName();
            nodes.push_back (std::move (n)); sortAndTrack ((int) nodes.size() - 1); rebake(); return true;
        }

        void selectNode (int idx) { if (nodes.empty()) { selectedNode = -1; return; } selectedNode = juce::jlimit (0, (int) nodes.size() - 1, idx); uiRev.fetch_add (1, std::memory_order_relaxed); }
        int getSelectedNodeIndex() const { return selectedNode; }
        const TimelineNode* getSelectedNode() const { return (selectedNode >= 0 && selectedNode < (int) nodes.size()) ? &nodes[(size_t) selectedNode] : nullptr; }
        std::shared_ptr<const SamplerData> getSampleData() const { return sampleData; }
        const std::vector<SliceRegion>& getSlices() const { return slices; }
        int getSliceCount() const { return (int) slices.size(); }
        const std::vector<TimelineNode>& getNodes() const { return nodes; }
        const juce::String& getSampleName() const { return sampleName; }
        const juce::String& getSamplePath() const { return samplePath; }
        std::shared_ptr<const Snapshot> getSnapshot() const { return snapshot; }
        uint32_t getUiRevision() const { return uiRev.load (std::memory_order_relaxed); }

        juce::String serialiseNodes() const
        {
            juce::String out = "S:";
            for (int i = 0; i < (int) slices.size(); ++i)
            {
                if (i > 0) out << ",";
                out << juce::String (slices[(size_t) i].start01, 5) << ":" << juce::String (slices[(size_t) i].end01, 5);
            }
            out << "|N:";
            for (size_t i = 0; i < nodes.size(); ++i)
            {
                const auto& n = nodes[i];
                if (i > 0) out << ";";
                out << n.sliceIndex << "," << n.timelinePos << "," << n.level << "," << n.pitchSemis << ","
                    << n.straighten << "," << n.detail << "," << n.noise << "," << n.organic << ","
                    << n.pan << "," << n.spread << "," << n.fmAmt << "," << n.fmRatio << ","
                    << n.sizeMs << "," << n.regionStart01 << "," << n.regionEnd01 << ","
                    << n.envAttackMs << "," << n.envDecayMs << "," << n.envSustain << "," << n.envReleaseMs << ","
                    << (n.customGrainPath.isNotEmpty() ? juce::Base64::toBase64 (n.customGrainPath.toRawUTF8(), n.customGrainPath.getNumBytesAsUTF8()) : juce::String());
            }
            return out;
        }

        void deserialiseNodes (const juce::String& text)
        {
            if (text.isEmpty()) return;
            juce::String nPart = text;
            const int nPos = text.indexOf ("|N:");
            if (text.startsWith ("S:") && nPos >= 0)
            {
                const auto sPart = text.substring (2, nPos);
                nPart = text.substring (nPos + 3);
                if (sampleData != nullptr && sPart.isNotEmpty())
                {
                    const auto sToks = juce::StringArray::fromTokens (sPart, ",", "");
                    if (sToks.size() >= 2)
                    {
                        desiredSliceCount = juce::jlimit (2, kMaxSlices, sToks.size());
                        slices = sliceSampleData (*sampleData, desiredSliceCount, paletteHueOffset);
                        for (int i = 0; i < (int) slices.size() && i < sToks.size(); ++i)
                        {
                            const auto b = juce::StringArray::fromTokens (sToks[i], ":", "");
                            if (b.size() == 2) { slices[(size_t) i].start01 = juce::jlimit (0.0f, 0.99f, b[0].getFloatValue()); slices[(size_t) i].end01 = juce::jlimit (slices[(size_t) i].start01 + 0.005f, 1.0f, b[1].getFloatValue()); }
                        }
                    }
                }
            }
            std::vector<TimelineNode> parsed;
            for (const auto& row : juce::StringArray::fromTokens (nPart, ";", ""))
            {
                const auto cols = juce::StringArray::fromTokens (row, ",", "");
                if (cols.size() < 8) continue;
                const int rawIdx = cols[0].getIntValue();
                const float pos = juce::jlimit (0.0f, 1.0f, cols[1].getFloatValue());
                if (rawIdx < 0 && cols.size() >= 20 && cols[19].isNotEmpty())
                {
                    juce::MemoryOutputStream dec;
                    if (juce::Base64::convertFromBase64 (dec, cols[19]) && juce::File (dec.toString()).existsAsFile())
                    {
                        nodes = parsed;
                        if (loadGrainFile (juce::File (dec.toString()), pos) && ! nodes.empty())
                        {
                            auto& ld = nodes.back();
                            ld.level = cols[2].getFloatValue(); ld.pitchSemis = cols[3].getFloatValue();
                            ld.straighten = cols[4].getFloatValue(); ld.detail = cols[5].getFloatValue();
                            ld.noise = cols[6].getFloatValue(); ld.organic = cols[7].getFloatValue();
                            if (cols.size() >= 19) { ld.pan = cols[8].getFloatValue(); ld.spread = cols[9].getFloatValue(); ld.fmAmt = cols[10].getFloatValue(); ld.fmRatio = cols[11].getFloatValue(); ld.sizeMs = cols[12].getFloatValue(); ld.regionStart01 = cols[13].getFloatValue(); ld.regionEnd01 = cols[14].getFloatValue(); ld.envAttackMs = cols[15].getFloatValue(); ld.envDecayMs = cols[16].getFloatValue(); ld.envSustain = cols[17].getFloatValue(); ld.envReleaseMs = cols[18].getFloatValue(); }
                            parsed = nodes;
                        }
                        continue;
                    }
                }
                if (slices.empty()) continue;
                TimelineNode n;
                n.sliceIndex = juce::jlimit (0, (int) slices.size() - 1, rawIdx); n.timelinePos = pos;
                n.level = cols[2].getFloatValue(); n.pitchSemis = cols[3].getFloatValue();
                n.straighten = cols[4].getFloatValue(); n.detail = cols[5].getFloatValue();
                n.noise = cols[6].getFloatValue(); n.organic = cols[7].getFloatValue();
                n.pan = (cols.size() >= 9) ? cols[8].getFloatValue() : 0.0f;
                n.spread = (cols.size() >= 10) ? cols[9].getFloatValue() : 0.45f;
                n.fmAmt = (cols.size() >= 11) ? cols[10].getFloatValue() : 0.0f;
                n.fmRatio = (cols.size() >= 12) ? cols[11].getFloatValue() : 1.0f;
                n.sizeMs = (cols.size() >= 13) ? cols[12].getFloatValue() : 550.0f;
                n.regionStart01 = (cols.size() >= 14) ? cols[13].getFloatValue() : std::max (0.0f, pos - 0.08f);
                n.regionEnd01   = (cols.size() >= 15) ? cols[14].getFloatValue() : std::min (1.0f, pos + 0.08f);
                n.envAttackMs   = (cols.size() >= 16) ? cols[15].getFloatValue() : 25.0f;
                n.envDecayMs    = (cols.size() >= 17) ? cols[16].getFloatValue() : 180.0f;
                n.envSustain    = (cols.size() >= 18) ? cols[17].getFloatValue() : 0.90f;
                n.envReleaseMs  = (cols.size() >= 19) ? cols[18].getFloatValue() : 220.0f;
                n.colour = slices[(size_t) n.sliceIndex].colour; n.name = slices[(size_t) n.sliceIndex].name;
                parsed.push_back (std::move (n));
            }
            nodes = std::move (parsed);
            if (! nodes.empty()) sortAndTrack (0); else selectedNode = -1;
            rebake();
        }

        DisplayState display;

    private:
        void sortAndTrack (int trackIdx)
        {
            if (nodes.empty()) { selectedNode = -1; return; }
            const float targetPos = nodes[(size_t) juce::jlimit (0, (int) nodes.size() - 1, trackIdx)].timelinePos;
            const juce::String targetName = nodes[(size_t) juce::jlimit (0, (int) nodes.size() - 1, trackIdx)].name;
            std::sort (nodes.begin(), nodes.end(), [] (const TimelineNode& a, const TimelineNode& b) { return a.timelinePos < b.timelinePos; });
            selectedNode = 0;
            for (int i = 0; i < (int) nodes.size(); ++i)
                if (std::abs (nodes[(size_t) i].timelinePos - targetPos) < 1.0e-5f && nodes[(size_t) i].name == targetName) { selectedNode = i; break; }
        }

        void rebake (int forceNodeIdx = -1)
        {
            auto next = std::make_shared<Snapshot>();
            next->generation = ++snapshotSeq; next->nodes.reserve (nodes.size());
            const auto prevSnap = snapshot;
            for (int idx = 0; idx < (int) nodes.size(); ++idx)
            {
                const auto& n = nodes[(size_t) idx];
                const int si = slices.empty() ? -1 : juce::jlimit (0, (int) slices.size() - 1, n.sliceIndex);
                std::shared_ptr<const BakedAudio> reused;
                if (idx != forceNodeIdx && prevSnap != nullptr && idx < (int) prevSnap->nodes.size())
                {
                    const auto& pa = prevSnap->nodes[(size_t) idx].audio;
                    if (pa != nullptr && pa->cloudGeneration == cloudGeneration && pa->sliceIndex == (n.customFragment != nullptr ? -1 : si))
                        reused = pa;
                }
                if (reused == nullptr)
                {
                    if (n.customFragment != nullptr)
                        reused = bakeAudio (*n.customFragment, -1, cloudGeneration, n.sizeMs, autoPitch);
                    else if (sampleData != nullptr && si >= 0)
                        reused = bakeAudio (extractSliceFragment (*sampleData, slices[(size_t) si]), si, cloudGeneration, n.sizeMs, autoPitch);
                }
                BakedNode bn;
                bn.timelinePos = n.timelinePos; bn.regionStart01 = n.regionStart01; bn.regionEnd01 = n.regionEnd01;
                bn.level = n.level; bn.pitchSemis = n.pitchSemis; bn.pitchRatio = std::exp2 (n.pitchSemis / 12.0f);
                bn.straightenAmt = n.straighten; bn.detailAmt = n.detail; bn.noiseAmt = n.noise;
                bn.organicAmt = n.organic; bn.spreadAmt = n.spread; bn.fmAmt = n.fmAmt; bn.fmRatio = n.fmRatio; bn.pan = n.pan;
                bn.envAttackMs = n.envAttackMs; bn.envDecayMs = n.envDecayMs; bn.envSustain = n.envSustain; bn.envReleaseMs = n.envReleaseMs;
                bn.audio = reused;
                next->nodes.push_back (std::move (bn));
            }
            snapshot = next; uiRev.fetch_add (1, std::memory_order_relaxed);
            if (onSnapshotReady) onSnapshotReady (next);
        }

        std::shared_ptr<const SamplerData> sampleData;
        std::vector<SliceRegion> slices;
        std::vector<TimelineNode> nodes;
        int desiredSliceCount = 12, selectedNode = 0;
        bool autoPitch = false;
        float paletteHueOffset = 0.0f;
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
            reset (0.0f);
        }

        void reset (float startPhase01)
        {
            const float phStart = startPhase01 - std::floor (startPhase01);
            for (int g = 0; g < kChorusGroups; ++g)
            {
                chorusPhase[(size_t) g] = std::fmod ((double) phStart + (double) g * 0.125, 1.0);
                driftWalk[(size_t) g] = 0.0f; driftVel[(size_t) g] = 0.0f;
            }
            nodeState = {}; nodeGains.fill (0.0f);
            for (auto& ne : nodeEnvs) { ne.stage = 0; ne.level = 0.0f; }
            hasInitControl = false; lastNodeCount = 0; ctrlCounter = 0;
            envTimeCursor = 0.0f; envDirection = 1.0f; fmPhase = 0u;
            globalCtrl = {}; hasGlobalCtrl = false;
            driftRng = 0x9e3779b9u ^ (uint32_t) (phStart * 65535.0f);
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
        struct NodeVoiceState
        {
            std::array<uint32_t, kMaxPartials> phase {}, inc {}, diff {};
            std::array<float, kMaxPartials> gainL {}, gainR {}, gainStepL {}, gainStepR {};
            std::array<float, kMaxPartials> noiseU {}, noiseV {}, noiseAlpha {}, noiseNorm {};
            std::array<uint32_t, kMaxPartials> rng {};
            float panL = 1.0f, panR = 1.0f, panStepL = 0.0f, panStepR = 0.0f;
            float spread = 0.45f, spreadStep = 0.0f, organic = 0.25f, organicStep = 0.0f, noise = 0.0f, noiseStep = 0.0f;
            bool init = false;
        };
        struct NodeEnvState { int stage = 0; float level = 0.0f; };

        static uint32_t xorshift (uint32_t& x) noexcept { if (x == 0u) x = 0x6d2b79f5u; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }

        void processStereoSampleInternal (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float& outL, float& outR) noexcept
        {
            outL = 0.0f; outR = 0.0f;
            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0) return;
            const int curCount = std::min (kMaxTimelineNodes, (int) snap->nodes.size());
            if (curCount != lastNodeCount) { lastNodeCount = curCount; hasInitControl = false; nodeGains.fill (0.0f); nodeState = {}; for (auto& ne : nodeEnvs) { ne.stage = 0; ne.level = 0.0f; } }
            if (! hasInitControl || --ctrlCounter <= 0) { rebuildControlBlock (snap, pos01, baseDt, voiceSeed); ctrlCounter = kCtrlInterval; }

            const float* const cLut = cosLut; const float* const sLut = sinLut;
            float accL = 0.0f, accR = 0.0f;
            for (int ni = 0; ni < curCount; ++ni)
            {
                const float ng = nodeGains[(size_t) ni];
                const auto& node = snap->nodes[(size_t) ni];
                if (ng <= 1.0e-4f || node.audio == nullptr) continue;
                auto& st = nodeState[(size_t) ni];
                const int pn = std::min (kMaxPartials, node.audio->numPartials);
                st.panL += st.panStepL; st.panR += st.panStepR; st.spread += st.spreadStep; st.organic += st.organicStep; st.noise += st.noiseStep;
                const float noise = std::clamp (st.noise, 0.0f, 1.0f), organic = std::clamp (st.organic, 0.0f, 1.0f), spread = std::clamp (st.spread, 0.0f, 1.0f);
                const float fmAmt = std::clamp (node.fmAmt + (hasGlobalCtrl ? globalCtrl.fmAmt : 0.0f), 0.0f, 1.0f);
                const float fmRatio = (hasGlobalCtrl && globalCtrl.fmAmt > 0.005f) ? globalCtrl.fmRatio : node.fmRatio;
                const float tonalMix = std::cos (noise * 1.5707963f), noiseMix = std::sin (noise * 1.5707963f);
                uint32_t fmModOffset = 0u;
                if (fmAmt > 0.002f) { fmPhase += (uint32_t) (std::clamp (baseDt * (double) node.pitchRatio * (double) fmRatio, 0.0, 0.45) * kPhaseScale32); fmModOffset = (uint32_t) (int32_t) ((double) sLut[fmPhase >> 20] * (double) fmAmt * 0.24 * kPhaseScale32); }
                const float stereoPanSpan = spread * 0.92f;
                const uint32_t spread32 = (uint32_t) ((double) (spread * 1.45f) * (kPhaseScale32 / kTwoPiD));
                float nodeL = 0.0f, nodeR = 0.0f;
                for (int p = 0; p < pn; ++p)
                {
                    st.gainL[(size_t) p] += st.gainStepL[(size_t) p]; st.gainR[(size_t) p] += st.gainStepR[(size_t) p];
                    const float gL = st.gainL[(size_t) p], gR = st.gainR[(size_t) p]; const uint32_t inc = st.inc[(size_t) p];
                    if (inc == 0u || (gL + gR) <= 1.0e-5f) { st.phase[(size_t) p] += inc; continue; }
                    const uint32_t ph = st.phase[(size_t) p]; st.phase[(size_t) p] = ph + inc;
                    const uint32_t localFm = (p < 4) ? (fmModOffset >> p) : 0u;
                    const uint32_t spreadOff = (p > 0) ? ((p & 1) ? spread32 : (uint32_t) (-(int32_t) spread32)) : 0u;
                    const uint32_t phL = ph + localFm + spreadOff, phR = ph + st.diff[(size_t) p] + localFm - spreadOff;
                    const uint32_t iL = phL >> 20, iR = phR >> 20;
                    const float cL = cLut[iL] + (cLut[iL + 1u] - cLut[iL]) * ((float) (phL & 0xFFFFFu) * (1.0f / 1048576.0f));
                    const float cR = cLut[iR] + (cLut[iR + 1u] - cLut[iR]) * ((float) (phR & 0xFFFFFu) * (1.0f / 1048576.0f));
                    float sigL = cL, sigR = cR;
                    if (noise > 0.005f) { const float w1 = (float) (int32_t) xorshift (st.rng[(size_t) p]) * (1.0f / 2147483648.0f), w2 = (float) (int32_t) xorshift (st.rng[(size_t) p]) * (1.0f / 2147483648.0f), a = st.noiseAlpha[(size_t) p]; st.noiseU[(size_t) p] += (w1 - st.noiseU[(size_t) p]) * a; st.noiseV[(size_t) p] += (w2 - st.noiseV[(size_t) p]) * a; const float norm = st.noiseNorm[(size_t) p] * 1.45f; sigL = cL * tonalMix + ((st.noiseU[(size_t) p] * norm * cL - st.noiseV[(size_t) p] * norm * sLut[iL]) * 0.70710678f) * noiseMix; sigR = cR * tonalMix + ((st.noiseU[(size_t) p] * norm * cR - st.noiseV[(size_t) p] * norm * sLut[iR]) * 0.70710678f) * noiseMix; }
                    const float pPan = (p == 0) ? 0.0f : (((p & 1) ? 1.0f : -1.0f) * stereoPanSpan);
                    nodeL += sigL * gL * (1.0f - pPan * 0.45f); nodeR += sigR * gR * (1.0f + pPan * 0.45f);
                }
                const float mid = 0.5f * (nodeL + nodeR), side = 0.5f * (nodeL - nodeR) * (1.0f + 0.55f * organic);
                accL += (mid + side) * ng * st.panL; accR += (mid - side) * ng * st.panR;
            }
            outL = accL; outR = accR;
        }
        void rebuildControlBlock (const Snapshot* snap, float pos01, double baseDt, double voiceSeed) noexcept
        {
            const auto& nodes = snap->nodes;
            const int count = std::min (kMaxTimelineNodes, (int) nodes.size());
            const float dtSec = (float) ((double) kCtrlInterval / std::max (8000.0, sampleRate));
            envTimeCursor += envDirection * dtSec * 14.0f;
            if (envTimeCursor >= (float) (kEnvFrames - 1)) { envTimeCursor = (float) (kEnvFrames - 1); envDirection = -1.0f; }
            else if (envTimeCursor <= 0.0f) { envTimeCursor = 0.0f; envDirection = 1.0f; }
            const int f0 = std::clamp ((int) envTimeCursor, 0, kEnvFrames - 2), f1 = f0 + 1;
            const float fAlpha = envTimeCursor - (float) f0;

            float activeSum = 0.0f;
            for (int i = 0; i < count; ++i)
            {
                const auto& nd = nodes[(size_t) i];
                const bool inside = (pos01 >= nd.regionStart01 && pos01 <= nd.regionEnd01);
                auto& ne = nodeEnvs[(size_t) i];
                if (inside)
                {
                    if (ne.stage == 0 || ne.stage == 4) ne.stage = 1;
                    if (ne.stage == 1) { ne.level += dtSec / std::max (0.005f, nd.envAttackMs * 0.001f); if (ne.level >= 1.0f) { ne.level = 1.0f; ne.stage = 2; } }
                    else if (ne.stage == 2) { const float sus = std::clamp (nd.envSustain, 0.0f, 1.0f); ne.level -= (dtSec / std::max (0.010f, nd.envDecayMs * 0.001f)) * (1.0f - sus); if (ne.level <= sus) { ne.level = sus; ne.stage = 3; } }
                    else if (ne.stage == 3) ne.level = std::clamp (nd.envSustain, 0.0f, 1.0f);
                }
                else if (ne.stage != 0)
                {
                    ne.stage = 4; ne.level -= dtSec / std::max (0.010f, nd.envReleaseMs * 0.001f);
                    if (ne.level <= 0.0f) { ne.level = 0.0f; ne.stage = 0; }
                }
                float edgeFade = 1.0f;
                if (inside)
                {
                    const float lSpan = std::max (0.002f, nd.timelinePos - nd.regionStart01);
                    const float rSpan = std::max (0.002f, nd.regionEnd01 - nd.timelinePos);
                    edgeFade = (pos01 < nd.timelinePos) ? std::clamp ((pos01 - nd.regionStart01) / lSpan, 0.15f, 1.0f)
                                                        : std::clamp ((nd.regionEnd01 - pos01) / rSpan, 0.15f, 1.0f);
                }
                nodeGains[(size_t) i] = ne.level * edgeFade;
                activeSum += nodeGains[(size_t) i];
            }
            const float mixNorm = (activeSum > 1.25f) ? (1.25f / std::sqrt (activeSum)) : 1.0f;
            for (int g = 0; g < kChorusGroups; ++g)
            { const float rnd = (float) (int32_t) xorshift (driftRng) * (1.0f / 2147483648.0f); driftVel[(size_t) g] = driftVel[(size_t) g] * 0.955f + rnd * 0.085f; driftWalk[(size_t) g] = std::clamp (driftWalk[(size_t) g] * 0.988f + driftVel[(size_t) g] * 0.65f, -1.0f, 1.0f); }

            constexpr float invCtrl = 1.0f / (float) kCtrlInterval;
            for (int i = 0; i < count; ++i)
            {
                nodeGains[(size_t) i] *= mixNorm;
                const auto& bn = nodes[(size_t) i]; auto& st = nodeState[(size_t) i];
                if (nodeGains[(size_t) i] <= 1.0e-4f || bn.audio == nullptr) { st.init = false; continue; }
                const auto& ba = *bn.audio; const int pn = std::min (kMaxPartials, ba.numPartials);
                const float effDetail = std::clamp (bn.detailAmt * (hasGlobalCtrl ? globalCtrl.detail : 1.0f), 0.0f, 1.0f);
                const float effStraight = std::clamp (bn.straightenAmt + (hasGlobalCtrl ? globalCtrl.straight : 0.0f), 0.0f, 1.0f);
                const float effNoise = std::clamp (bn.noiseAmt + (hasGlobalCtrl ? globalCtrl.noise : 0.0f), 0.0f, 1.0f);
                const float effOrganic = std::clamp (bn.organicAmt + (hasGlobalCtrl ? (globalCtrl.organic - 0.5f) : 0.0f), 0.0f, 1.0f);
                const float effSpread = std::clamp (bn.spreadAmt + (hasGlobalCtrl ? (globalCtrl.spread - 0.35f) : 0.0f), 0.0f, 1.0f);
                const float activeDetail = std::clamp ((effDetail - 0.02f) / 0.98f, 0.0f, 1.0f);
                const float maxActiveHarm = std::pow (activeDetail, 1.75f) * (float) std::max (1, pn - 1);
                const float pureSineBoost = std::clamp (1.0f - effDetail * 3.5f, 0.0f, 1.0f);
                const float panAngle = (std::clamp (bn.pan, -1.0f, 1.0f) + 1.0f) * 0.78539816f;
                const float tPanL = std::cos (panAngle) * 1.41421356f * bn.level, tPanR = std::sin (panAngle) * 1.41421356f * bn.level;
                if (! st.init) { st.panL = tPanL; st.panR = tPanR; st.panStepL = st.panStepR = 0.0f; st.spread = effSpread; st.spreadStep = 0.0f; st.organic = effOrganic; st.organicStep = 0.0f; st.noise = effNoise; st.noiseStep = 0.0f; }
                else { st.panStepL = (tPanL - st.panL) * invCtrl; st.panStepR = (tPanR - st.panR) * invCtrl; st.spreadStep = (effSpread - st.spread) * invCtrl; st.organicStep = (effOrganic - st.organic) * invCtrl; st.noiseStep = (effNoise - st.noise) * invCtrl; }
                for (int p = 0; p < pn; ++p)
                {
                    const auto& pr = ba.partials[(size_t) p];
                    const float wDet = (p == 0) ? 1.0f : (activeDetail <= 0.0f ? 0.0f : std::clamp (maxActiveHarm - (float) (p - 1), 0.0f, 1.0f));
                    const float ratioNow = (p == 0) ? pr.naturalRatio : (pr.naturalRatio + (pr.harmonicIdx - pr.naturalRatio) * effStraight);
                    const float driftVal = driftWalk[(size_t) ((p + (int) (voiceSeed * 7.0)) & 7)];
                    const float orgScale = effOrganic * (1.0f - effStraight * 0.85f);
                    const double inc = baseDt * (double) bn.pitchRatio * (double) ratioNow * (1.0 + (double) driftVal * ((p == 0) ? 0.0012 : 0.0085) * (double) orgScale);
                    const float aa = inc > 0.39 ? std::clamp ((float) ((0.47 - inc) / 0.08), 0.0f, 1.0f) : 1.0f;
                    const double safeInc = (inc > 0.0 && inc < 0.49) ? inc : 0.0;
                    const float rawEnv = pr.timeEnv[(size_t) f0] * (1.0f - fAlpha) + pr.timeEnv[(size_t) f1] * fAlpha;
                    const float dynEnv = rawEnv * (1.0f - effStraight) + 1.0f * effStraight;
                    const float envScale = aa * wDet * dynEnv * ((p == 0) ? 1.0f : std::clamp (1.0f + driftVal * 0.78f * orgScale, 0.15f, 1.85f));
                    float targetL = pr.ampL * envScale, targetR = pr.ampR * envScale;
                    if (p == 0 && pureSineBoost > 0.0f) { targetL = targetL * (1.0f - pureSineBoost) + 0.32f * pureSineBoost; targetR = targetR * (1.0f - pureSineBoost) + 0.32f * pureSineBoost; }
                    if (! st.init) { st.gainL[(size_t) p] = targetL; st.gainR[(size_t) p] = targetR; st.gainStepL[(size_t) p] = st.gainStepR[(size_t) p] = 0.0f; }
                    else { st.gainStepL[(size_t) p] = (targetL - st.gainL[(size_t) p]) * invCtrl; st.gainStepR[(size_t) p] = (targetR - st.gainR[(size_t) p]) * invCtrl; }
                    st.inc[(size_t) p] = safeInc > 0.0 ? (uint32_t) (safeInc * kPhaseScale32) : 0u;
                    st.diff[(size_t) p] = (uint32_t) (int32_t) ((double) pr.diffRad * (kPhaseScale32 / kTwoPiD));
                    if (effNoise > 0.005f) { if (st.rng[(size_t) p] == 0u) st.rng[(size_t) p] = 0x9e3779b9u ^ (uint32_t) ((i + 1) * 7919 + (p + 1) * 104729); const double a = std::clamp (1.0 - std::exp (-kTwoPiD * std::clamp (safeInc * sampleRate * (0.045 + 0.12 * (double) effNoise), 18.0, 440.0) / sampleRate), 0.002, 0.45); st.noiseAlpha[(size_t) p] = (float) a; st.noiseNorm[(size_t) p] = (float) std::sqrt (3.0 * (2.0 - a) / a); }
                    if (st.phase[(size_t) p] == 0u) st.phase[(size_t) p] = phase01To32 (std::fmod ((double) (i + 1) * 0.173 + (double) p * 0.61803398875, 1.0));
                }
                for (int p = pn; p < kMaxPartials; ++p) { st.inc[(size_t) p] = 0u; st.gainL[(size_t) p] = st.gainR[(size_t) p] = st.gainStepL[(size_t) p] = st.gainStepR[(size_t) p] = 0.0f; }
                st.init = true;
            }
            hasInitControl = true;
        }
        const float* cosLut = nullptr; const float* sinLut = nullptr;
        double sampleRate = 44100.0; int lastNodeCount = 0, ctrlCounter = 0;
        std::array<float, kMaxTimelineNodes> nodeGains {}; std::array<NodeVoiceState, kMaxTimelineNodes> nodeState {}; std::array<NodeEnvState, kMaxTimelineNodes> nodeEnvs {};
        std::array<double, kChorusGroups> chorusPhase {}; std::array<float, kChorusGroups> driftWalk {}; std::array<float, kChorusGroups> driftVel {};
        uint32_t driftRng = 0x9e3779b9u, fmPhase = 0u; bool hasInitControl = false, hasGlobalCtrl = false;
        float envTimeCursor = 0.0f, envDirection = 1.0f; Controls globalCtrl {};
    };

    class FrakmentsPreviewPlayer
    {
    public:
        void prepare (double sr) { sampleRate = sr > 0.0 ? sr : 44100.0; osc.prepare (sampleRate); gain = 0.0f; wantActive = false; }
        void trigger (const Fragment& frag)
        {
            auto prevSnap = std::make_shared<Snapshot>(); prevSnap->generation = ++previewSeq;
            BakedNode bn; bn.timelinePos = 0.5f; bn.regionStart01 = 0.0f; bn.regionEnd01 = 1.0f; bn.audio = bakeAudio (frag, -1, previewSeq);
            prevSnap->nodes.push_back (std::move (bn)); start (std::move (prevSnap));
        }
        void trigger (std::shared_ptr<const Snapshot> snap) { start (std::move (snap)); }
        void release() { stop(); }
        void start (std::shared_ptr<const Snapshot> snap) { const juce::SpinLock::ScopedLockType sl (lock); pendingSnap = std::move (snap); hasPending = true; wantActive = true; }
        void stop() { const juce::SpinLock::ScopedLockType sl (lock); wantActive = false; }
        void process (juce::AudioBuffer<float>& out) noexcept
        {
            bool activeNow = false;
            { const juce::SpinLock::ScopedTryLockType sl (lock); if (sl.isLocked()) { if (hasPending) { activeSnap = pendingSnap; pendingSnap.reset(); hasPending = false; osc.reset (0.0f); } activeNow = wantActive; } else activeNow = wantActive; }
            if ((! activeNow && gain <= 0.0001f) || activeSnap == nullptr) return;
            const int numSamples = out.getNumSamples(); if (numSamples <= 0 || out.getNumChannels() <= 0) return;
            float* outL = out.getWritePointer (0); float* outR = (out.getNumChannels() > 1) ? out.getWritePointer (1) : nullptr;
            const float attStep = (float) (1.0 / (0.012 * sampleRate)), relStep = (float) (1.0 / (0.080 * sampleRate));
            const double c3Dt = (double) kC3Hz / sampleRate; const Snapshot* snapPtr = activeSnap.get();
            for (int i = 0; i < numSamples; ++i)
            { gain = activeNow ? std::min (1.0f, gain + attStep) : std::max (0.0f, gain - relStep); if (gain <= 0.0001f) break; float sL = 0.0f, sR = 0.0f; osc.processStereoSample (snapPtr, 0.5f, c3Dt, 0.35, sL, sR); const float g = gain * 0.42f; outL[i] += sL * g; if (outR != nullptr) outR[i] += sR * g; }
        }
        void process (juce::AudioBuffer<float>& out, FrakmentsStore* storeA, FrakmentsStore* storeB) noexcept
        {
            FrakmentsStore* activeSt = nullptr; int slIdx = -1;
            if (storeA != nullptr && storeA->display.previewSlice.load (std::memory_order_relaxed) >= 0) { activeSt = storeA; slIdx = storeA->display.previewSlice.load (std::memory_order_relaxed); }
            else if (storeB != nullptr && storeB->display.previewSlice.load (std::memory_order_relaxed) >= 0) { activeSt = storeB; slIdx = storeB->display.previewSlice.load (std::memory_order_relaxed); }
            if (activeSt != nullptr && slIdx >= 0)
            { if (activeSt != lastPreviewStore || slIdx != lastPreviewSlice) { lastPreviewStore = activeSt; lastPreviewSlice = slIdx; const auto sd = activeSt->getSampleData(); const auto& sls = activeSt->getSlices(); if (sd != nullptr && slIdx < (int) sls.size()) trigger (extractSliceFragment (*sd, sls[(size_t) slIdx])); } }
            else if (lastPreviewSlice >= 0) { lastPreviewStore = nullptr; lastPreviewSlice = -1; stop(); }
            process (out);
        }
    private:
        juce::SpinLock lock; std::shared_ptr<const Snapshot> activeSnap, pendingSnap;
        bool hasPending = false, wantActive = false; float gain = 0.0f; double sampleRate = 44100.0; uint64_t previewSeq = 1;
        FrakmentsStore* lastPreviewStore = nullptr; int lastPreviewSlice = -1; FrakmentsOscillator osc;
    };
}
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "FrakmentsCore.h"
#include <algorithm>
#include <cmath>
#include <functional>

class FrakmentsDisplay final : public juce::Component,
                               public juce::FileDragAndDropTarget,
                               private juce::Timer
{
public:
    explicit FrakmentsDisplay (juce::AudioProcessorValueTreeState& state)
        : apvts (state)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        startTimerHz (24);
    }

    std::function<void()> onSelectionChanged;
    std::function<void (const juce::File&)> onAudioFile;
    std::function<void()> onExpand;

    void setStore (frakments::FrakmentsStore* s, const juce::String& prefix, bool big = false)
    {
        store = s;
        unitPrefix = prefix;
        bigMode = big;
        posRaw = apvts.getRawParameterValue (prefix + "frk_pos");
        hoveredSliceIdx = -1;
        hoveredEdgeSlice = -1;
        draggingSliceIdx = -1;
        draggingTimelineNode = -1;
        resizingSliceIdx = -1;
        resizingStartEdge = false;
        hoveredRegionNode = -1;
        hoveredRegionLeftEdge = false;
        resizingRegionNode = -1;
        resizingRegionLeftEdge = false;
        adsrOverlayOpen = false;
        draggingAdsrPoint = -1;
        hoveredAdsrPoint = -1;
        lastRev = 0;
        repaint();
    }
    static bool isSupportedAudioFile (const juce::String& path)
    {
        const auto ext = juce::File (path).getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".mp3" || ext == ".aif" || ext == ".aiff" || ext == ".flac";
    }

    static bool isSupportedGrainFile (const juce::String& path)
    {
        return juce::File (path).getFileExtension().toLowerCase() == ".frkgrain";
    }

    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (const auto& f : files)
            if (isSupportedAudioFile (f) || isSupportedGrainFile (f))
                return true;
        return false;
    }

    void fileDragEnter (const juce::StringArray& files, int, int) override
    {
        fileDragOver = true;
        draggingGrainPreset = false;
        for (const auto& f : files)
            if (isSupportedGrainFile (f)) { draggingGrainPreset = true; break; }
        repaint();
    }

    void fileDragExit (const juce::StringArray&) override
    {
        fileDragOver = false;
        draggingGrainPreset = false;
        repaint();
    }
    void filesDropped (const juce::StringArray& files, int x, int) override
    {
        fileDragOver = false;
        draggingGrainPreset = false;
        for (const auto& f : files)
        {
            if (isSupportedGrainFile (f))
            {
                if (store != nullptr)
                {
                    const float pos01 = xToTimelinePos ((float) x);
                    if (store->loadGrainFile (juce::File (f), pos01))
                    {
                        enableUnitIfNeeded();
                        adsrOverlayOpen = true;
                        if (onSelectionChanged) onSelectionChanged();
                    }
                }
                break;
            }
            if (isSupportedAudioFile (f))
            {
                if (onAudioFile)
                    onAudioFile (juce::File (f));
                break;
            }
        }
        lastRev = 0;
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (juce::Colour (0xff090d16));
        g.fillRoundedRectangle (bounds, 7.0f);
        const auto borderCol = fileDragOver
            ? (draggingGrainPreset ? juce::Colour (0xfff59e0b) : juce::Colour (0xff2ee6a6))
            : juce::Colour (0xff274770);
        g.setColour (borderCol);
        g.drawRoundedRectangle (bounds, 7.0f, fileDragOver ? 1.8f : 1.0f);

        if (store == nullptr)
            return;
        const auto waveArea     = getWaveArea();
        const auto timelineArea = getTimelineArea();
        const auto* selNode     = store->getSelectedNode();
        const bool showFullAdsr = (adsrOverlayOpen && selNode != nullptr);
        const float bgDim       = showFullAdsr ? 0.22f : 1.0f;

        g.setColour (juce::Colour (0xff0c121e));
        g.fillRoundedRectangle (waveArea, 5.0f);

        const auto& slices = store->getSlices();
        const float wX = waveArea.getX();
        const float wW = std::max (8.0f, waveArea.getWidth());
        const float wY = waveArea.getY();
        const float wH = waveArea.getHeight();
        const int previewIdx = store->display.previewSlice.load (std::memory_order_relaxed);

        for (int i = 0; i < (int) slices.size(); ++i)
        {
            const auto& sl = slices[(size_t) i];
            const float x0 = wX + sl.start01 * wW;
            const float x1 = wX + sl.end01   * wW;
            const bool isHover = (! showFullAdsr) && (i == hoveredSliceIdx || i == draggingSliceIdx || i == previewIdx);

            g.setColour (sl.colour.withAlpha ((isHover ? 0.30f : 0.14f) * bgDim));
            g.fillRect (juce::Rectangle<float> (x0, wY, std::max (1.0f, x1 - x0), wH));

            const bool edgeHi = (! showFullAdsr) && (i == hoveredEdgeSlice || i == resizingSliceIdx);
            g.setColour (sl.colour.withAlpha ((edgeHi ? 0.95f : 0.58f) * bgDim));
            g.drawLine (x0, wY, x0, wY + wH, edgeHi ? 2.0f : 1.0f);

            if (bigMode && ! showFullAdsr && (x1 - x0) > 22.0f)
            {
                g.setColour (sl.colour.withAlpha (0.88f));
                g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
                g.drawText (juce::String (i + 1), juce::roundToInt (x0 + 3.0f), juce::roundToInt (wY + 2.0f),
                            juce::roundToInt (x1 - x0 - 4.0f), 13, juce::Justification::left);
            }
        }
        const auto sd = store->getSampleData();
        if (sd != nullptr && sd->numSamples > 8 && ! sd->ch0.empty())
        {
            const float midY = wY + wH * 0.5f;
            const float maxHalfH = wH * 0.48f;
            const float ampH = wH * 0.44f;
            const int pixW = std::max (16, juce::roundToInt (wW));

            juce::Path wavePath;
            wavePath.preallocateSpace (pixW * 2 + 4);

            for (int px = 0; px < pixW; ++px)
            {
                const int s0 = (px * sd->numSamples) / pixW;
                const int s1 = std::max (s0 + 1, ((px + 1) * sd->numSamples) / pixW);
                float maxV = 0.0f;
                const int step = std::max (1, (s1 - s0) / 8);
                for (int s = s0; s < s1 && s < sd->numSamples; s += step)
                    maxV = std::max (maxV, std::abs (sd->ch0[(size_t) s]));

                const float x = wX + (float) px;
                const float dy = std::min (maxHalfH, maxV * ampH);
                if (px == 0) wavePath.startNewSubPath (x, midY - dy);
                else         wavePath.lineTo (x, midY - dy);
            }
            for (int px = pixW - 1; px >= 0; --px)
            {
                const int s0 = (px * sd->numSamples) / pixW;
                const int s1 = std::max (s0 + 1, ((px + 1) * sd->numSamples) / pixW);
                float maxV = 0.0f;
                const int step = std::max (1, (s1 - s0) / 8);
                for (int s = s0; s < s1 && s < sd->numSamples; s += step)
                    maxV = std::max (maxV, std::abs (sd->ch0[(size_t) s]));

                const float x = wX + (float) px;
                const float dy = std::min (maxHalfH, maxV * ampH);
                wavePath.lineTo (x, midY + dy);
            }
            wavePath.closeSubPath();

            const juce::Colour waveTint = slices.empty()
                ? juce::Colours::white
                : slices[0].colour.interpolatedWith (juce::Colours::white, 0.45f);
            g.setColour (waveTint.withAlpha (0.30f * bgDim));
            g.fillPath (wavePath);
            g.setColour (waveTint.withAlpha (0.76f * bgDim));
            g.strokePath (wavePath, juce::PathStrokeType (1.05f));
        }
        else if (store->getNodes().empty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.38f));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 12.5f : 10.0f, juce::Font::bold)));
            g.drawText ("EMPTY  -  DROP AUDIO OR .FRKGRAIN", waveArea.toNearestInt(), juce::Justification::centred);
        }

        if (showFullAdsr)
        {
            g.setColour (juce::Colour (0x8c070b14));
            g.fillRoundedRectangle (waveArea, 5.0f);

            const auto graph = getAdsrGraphRect();
            const float baseY = graph.getBottom();
            const auto pts = getAdsrPoints (*selNode, graph);

            g.setColour (juce::Colours::white.withAlpha (0.07f));
            for (int r = 1; r <= 3; ++r)
            {
                const float gy = graph.getY() + graph.getHeight() * ((float) r / 4.0f);
                g.drawHorizontalLine (juce::roundToInt (gy), graph.getX(), graph.getRight());
            }

            juce::Path fillP;
            fillP.startNewSubPath (graph.getX(), baseY);
            fillP.lineTo (pts[0]); fillP.lineTo (pts[1]); fillP.lineTo (pts[2]); fillP.lineTo (pts[3]);
            fillP.lineTo (pts[3].x, baseY); fillP.closeSubPath();

            juce::ColourGradient envGrad (selNode->colour.withAlpha (0.38f), graph.getX(), graph.getY(),
                                          selNode->colour.withAlpha (0.06f), graph.getX(), baseY, false);
            g.setGradientFill (envGrad);
            g.fillPath (fillP);

            juce::Path strokeP;
            strokeP.startNewSubPath (graph.getX(), baseY);
            strokeP.lineTo (pts[0]); strokeP.lineTo (pts[1]); strokeP.lineTo (pts[2]); strokeP.lineTo (pts[3]);
            g.setColour (selNode->colour.brighter (0.30f));
            g.strokePath (strokeP, juce::PathStrokeType (bigMode ? 2.4f : 1.9f));
            const char* labels[4] = { "A", "D", "S", "R" };
            for (int i = 0; i < 4; ++i)
            {
                const bool active = (draggingAdsrPoint == i || hoveredAdsrPoint == i);
                const float r = active ? (bigMode ? 7.0f : 5.5f) : (bigMode ? 5.5f : 4.2f);
                g.setColour (active ? juce::Colours::white : selNode->colour);
                g.fillEllipse (pts[i].x - r, pts[i].y - r, r * 2.0f, r * 2.0f);
                g.setColour (juce::Colour (0xff070b14));
                g.drawEllipse (pts[i].x - r, pts[i].y - r, r * 2.0f, r * 2.0f, 1.4f);

                g.setColour (juce::Colours::white.withAlpha (0.85f));
                g.setFont (juce::Font (juce::FontOptions (bigMode ? 10.0f : 8.5f, juce::Font::bold)));
                g.drawText (labels[i], juce::roundToInt (pts[i].x - 8.0f), juce::roundToInt (pts[i].y - 16.0f),
                            16, 12, juce::Justification::centred);
            }

            const juce::String header = "ADSR ENVELOPE  -  " + selNode->name.toUpperCase()
                                      + "   |   A: " + juce::String (juce::roundToInt (selNode->envAttackMs)) + "ms"
                                      + "   D: " + juce::String (juce::roundToInt (selNode->envDecayMs)) + "ms"
                                      + "   S: " + juce::String (juce::roundToInt (selNode->envSustain * 100.0f)) + "%"
                                      + "   R: " + juce::String (juce::roundToInt (selNode->envReleaseMs)) + "ms";
            g.setColour (selNode->colour.brighter (0.35f));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 11.0f : 9.0f, juce::Font::bold)));
            g.drawText (header, juce::roundToInt (waveArea.getX() + 8.0f), juce::roundToInt (waveArea.getY() + 4.0f),
                        juce::roundToInt (waveArea.getWidth() - 56.0f), 16, juce::Justification::left);

            const auto backR = getAdsrBackWaveRect();
            g.setColour (selNode->colour);
            g.fillRoundedRectangle (backR, 4.0f);
            g.setColour (juce::Colour (0xff07131d));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 10.0f : 8.5f, juce::Font::bold)));
            g.drawText ("WAVE", backR.toNearestInt(), juce::Justification::centred);
        }
        else if (store->getSampleName().isNotEmpty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.68f));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 11.0f : 9.5f, juce::Font::bold)));
            g.drawText (store->getSampleName(), waveArea.toNearestInt().reduced (6, 3), juce::Justification::topRight);
        }
        g.setColour (juce::Colour (0xff070a11));
        g.fillRoundedRectangle (timelineArea, 5.0f);
        g.setColour (juce::Colour (0xff273d5e));
        g.drawRoundedRectangle (timelineArea, 5.0f, 1.0f);

        const float padX = bigMode ? 14.0f : 9.0f;
        const float lineX0 = timelineArea.getX() + padX;
        const float lineX1 = timelineArea.getRight() - padX;
        const float lineW  = std::max (8.0f, lineX1 - lineX0);
        const float lineY  = timelineArea.getCentreY();
        const float barH   = bigMode ? 18.0f : 11.0f;

        g.setColour (juce::Colour (0xff121a2a));
        g.fillRoundedRectangle (juce::Rectangle<float> (lineX0, lineY - barH * 0.5f, lineW, barH), barH * 0.5f);

        const auto& nodes = store->getNodes();
        const int selIdx = store->getSelectedNodeIndex();
        if (nodes.empty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.4f));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 11.5f : 9.5f)));
            g.drawText ("DRAG SLICES OR .FRKGRAIN HERE", timelineArea.toNearestInt(), juce::Justification::centred);
        }
        else
        {
            for (int i = 0; i < (int) nodes.size(); ++i)
            {
                const auto& n = nodes[(size_t) i];
                const float rx0 = lineX0 + n.regionStart01 * lineW;
                const float rx1 = lineX0 + n.regionEnd01   * lineW;
                const float nx  = lineX0 + n.timelinePos   * lineW;
                const bool sel  = (i == selIdx);

                if (rx1 > rx0 + 1.0f)
                {
                    const auto spanRect = juce::Rectangle<float> (rx0, lineY - barH * 0.5f, rx1 - rx0, barH);
                    juce::ColourGradient regGrad (n.colour.withAlpha (0.14f), rx0, lineY,
                                                  n.colour.withAlpha (0.14f), rx1, lineY, false);
                    const float peakRel = std::clamp ((nx - rx0) / std::max (1.0f, rx1 - rx0), 0.05f, 0.95f);
                    regGrad.addColour (peakRel, n.colour.withAlpha (sel ? 0.58f : 0.36f));
                    g.setGradientFill (regGrad);
                    g.fillRoundedRectangle (spanRect, 3.0f);
                    g.setColour (n.colour.withAlpha (sel ? 0.92f : 0.55f));
                    g.drawRoundedRectangle (spanRect, 3.0f, sel ? 1.3f : 0.8f);

                    const bool leftHi  = (hoveredRegionNode == i && hoveredRegionLeftEdge)
                                      || (resizingRegionNode == i && resizingRegionLeftEdge);
                    const bool rightHi = (hoveredRegionNode == i && ! hoveredRegionLeftEdge)
                                      || (resizingRegionNode == i && ! resizingRegionLeftEdge);

                    g.setColour (leftHi ? juce::Colours::white : n.colour.brighter (0.35f));
                    g.fillRoundedRectangle (rx0 - 2.0f, lineY - barH * 0.62f, 4.0f, barH * 1.24f, 1.5f);

                    g.setColour (rightHi ? juce::Colours::white : n.colour.brighter (0.35f));
                    g.fillRoundedRectangle (rx1 - 2.0f, lineY - barH * 0.62f, 4.0f, barH * 1.24f, 1.5f);
                }
            }
        }

        float livePos = store->display.playhead01.load (std::memory_order_relaxed);
        const bool playing = livePos >= 0.0f;
        if (! playing)
            livePos = (posRaw != nullptr) ? posRaw->load (std::memory_order_relaxed) : 0.5f;
        const float curX = lineX0 + juce::jlimit (0.0f, 1.0f, livePos) * lineW;
        g.setColour (juce::Colours::white.withAlpha (playing ? 0.92f : 0.55f));
        g.drawLine (curX, timelineArea.getY() + 3.0f, curX, timelineArea.getBottom() - 3.0f, playing ? 2.0f : 1.2f);

        const float nodeR = bigMode ? 9.0f : 5.8f;
        for (int i = 0; i < (int) nodes.size(); ++i)
        {
            const auto& n = nodes[(size_t) i];
            const float nx = lineX0 + n.timelinePos * lineW;
            const bool sel = (i == selIdx);

            if (sel)
            {
                g.setColour (n.colour.withAlpha (0.35f));
                g.fillEllipse (nx - nodeR * 1.9f, lineY - nodeR * 1.9f, nodeR * 3.8f, nodeR * 3.8f);
            }

            g.setColour (n.colour);
            g.fillEllipse (nx - nodeR, lineY - nodeR, nodeR * 2.0f, nodeR * 2.0f);
            g.setColour (sel ? juce::Colours::white : juce::Colour (0xff090d16));
            g.drawEllipse (nx - nodeR, lineY - nodeR, nodeR * 2.0f, nodeR * 2.0f, sel ? 2.0f : 1.2f);

            if (bigMode)
            {
                g.setColour (juce::Colours::white.withAlpha (0.85f));
                g.setFont (juce::Font (juce::FontOptions (9.0f, juce::Font::bold)));
                const auto tag = (n.customFragment != nullptr) ? n.name.substring (0, 6) : ("S" + juce::String (n.sliceIndex + 1));
                g.drawText (tag, juce::roundToInt (nx - 22.0f), juce::roundToInt (lineY + nodeR + 1.0f), 44, 12, juce::Justification::centred);
            }
        }

        if (draggingSliceIdx >= 0 && draggingSliceIdx < (int) slices.size())
        {
            const auto col = slices[(size_t) draggingSliceIdx].colour;
            g.setColour (col.withAlpha (0.35f));
            g.fillEllipse (dragPos.x - 13.0f, dragPos.y - 13.0f, 26.0f, 26.0f);
            g.setColour (col);
            g.fillEllipse (dragPos.x - 7.0f, dragPos.y - 7.0f, 14.0f, 14.0f);
            g.setColour (juce::Colours::white);
            g.drawEllipse (dragPos.x - 7.0f, dragPos.y - 7.0f, 14.0f, 14.0f, 1.4f);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        const bool showFullAdsr = (adsrOverlayOpen && store->getSelectedNode() != nullptr);
        if (showFullAdsr && getWaveArea().contains (e.position))
        {
            const int ptIdx = findAdsrPointAt (e.position);
            if (ptIdx != hoveredAdsrPoint)
            {
                hoveredAdsrPoint = ptIdx;
                setMouseCursor (ptIdx >= 0 ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::PointingHandCursor);
                repaint();
            }
            return;
        }
        if (hoveredAdsrPoint >= 0) { hoveredAdsrPoint = -1; repaint(); }

        bool regLeft = false;
        const int regNode  = findRegionHandleAt (e.position, regLeft);
        bool isStart = false;
        const int edgeIdx  = (! showFullAdsr && regNode < 0 && bigMode) ? findSliceEdgeAt (e.position, isStart) : -1;
        const int slIdx    = (! showFullAdsr) ? findSliceAt (e.position) : -1;

        if (regNode != hoveredRegionNode || regLeft != hoveredRegionLeftEdge
            || edgeIdx != hoveredEdgeSlice || slIdx != hoveredSliceIdx)
        {
            hoveredRegionNode     = regNode;
            hoveredRegionLeftEdge = regLeft;
            hoveredEdgeSlice      = edgeIdx;
            hoveredSliceIdx       = slIdx;
            const bool resizeCursor = (regNode >= 0 || edgeIdx >= 0);
            setMouseCursor (resizeCursor ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor);
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        const bool showFullAdsr = (adsrOverlayOpen && store->getSelectedNode() != nullptr);
        if (showFullAdsr && getWaveArea().contains (e.position))
        {
            if (getAdsrBackWaveRect().contains (e.position))
            {
                adsrOverlayOpen = false;
                draggingAdsrPoint = -1;
                repaint();
                return;
            }
            const int ptIdx = findAdsrPointAt (e.position);
            if (ptIdx >= 0)
            {
                draggingAdsrPoint = ptIdx;
                updateAdsrFromMouse (e.position);
                return;
            }
            return;
        }

        bool regLeft = false;
        const int regNode = findRegionHandleAt (e.position, regLeft);
        if (regNode >= 0)
        {
            store->selectNode (regNode);
            resizingRegionNode     = regNode;
            resizingRegionLeftEdge = regLeft;
            if (onSelectionChanged) onSelectionChanged();
            repaint();
            return;
        }

        const int nodeIdx = findTimelineNodeAt (e.position);
        if (nodeIdx >= 0)
        {
            if (e.mods.isRightButtonDown())
            {
                store->removeNode (nodeIdx);
                if (store->getNodes().empty())
                    adsrOverlayOpen = false;
                if (onSelectionChanged) onSelectionChanged();
                repaint();
                return;
            }
            store->selectNode (nodeIdx);
            draggingTimelineNode = nodeIdx;
            if (onSelectionChanged) onSelectionChanged();
            repaint();
            return;
        }

        const int interiorNode = findRegionInteriorAt (e.position);
        if (interiorNode >= 0)
        {
            store->selectNode (interiorNode);
            adsrOverlayOpen = true;
            if (onSelectionChanged) onSelectionChanged();
            repaint();
            return;
        }

        if (bigMode && ! showFullAdsr)
        {
            bool isStart = false;
            const int edgeIdx = findSliceEdgeAt (e.position, isStart);
            if (edgeIdx >= 0)
            {
                resizingSliceIdx  = edgeIdx;
                resizingStartEdge = isStart;
                return;
            }
        }

        if (! showFullAdsr)
        {
            const int slIdx = findSliceAt (e.position);
            if (slIdx >= 0)
            {
                draggingSliceIdx = slIdx;
                dragPos = e.position;
                store->display.previewSlice.store (slIdx, std::memory_order_relaxed);
                repaint();
            }
        }
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        if (adsrOverlayOpen && getWaveArea().contains (e.position))
        {
            adsrOverlayOpen = false;
            repaint();
            return;
        }

        const int slIdx = findSliceAt (e.position);
        if (slIdx >= 0)
        {
            if (! bigMode && onExpand)
            {
                onExpand();
                return;
            }
            const float curPos = (posRaw != nullptr) ? posRaw->load (std::memory_order_relaxed) : 0.5f;
            store->addNode (slIdx, curPos);
            adsrOverlayOpen = true;
            if (onSelectionChanged) onSelectionChanged();
            repaint();
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        if (draggingAdsrPoint >= 0)
        {
            updateAdsrFromMouse (e.position);
            return;
        }

        if (resizingRegionNode >= 0)
        {
            const auto& nodes = store->getNodes();
            if (resizingRegionNode < (int) nodes.size())
            {
                const float normX = xToTimelinePos (e.position.x);
                const auto& nd = nodes[(size_t) resizingRegionNode];
                if (resizingRegionLeftEdge)
                    store->setNodeRegionBounds (resizingRegionNode, normX, nd.regionEnd01);
                else
                    store->setNodeRegionBounds (resizingRegionNode, nd.regionStart01, normX);
                if (onSelectionChanged) onSelectionChanged();
                repaint();
            }
            return;
        }

        if (draggingTimelineNode >= 0)
        {
            store->moveNode (draggingTimelineNode, xToTimelinePos (e.position.x));
            draggingTimelineNode = store->getSelectedNodeIndex();
            if (onSelectionChanged) onSelectionChanged();
            repaint();
        }

        else if (resizingSliceIdx >= 0)
        {
            const auto& slices = store->getSlices();
            if (resizingSliceIdx < (int) slices.size())
            {
                const float normX = xToWavePos (e.position.x);
                const auto& sl = slices[(size_t) resizingSliceIdx];
                if (resizingStartEdge)
                {
                    store->updateSliceBounds (resizingSliceIdx, normX, sl.end01);
                    if (resizingSliceIdx > 0)
                        store->updateSliceBounds (resizingSliceIdx - 1, slices[(size_t) (resizingSliceIdx - 1)].start01, normX);
                }
                else
                {
                    store->updateSliceBounds (resizingSliceIdx, sl.start01, normX);
                    if (resizingSliceIdx + 1 < (int) slices.size())
                        store->updateSliceBounds (resizingSliceIdx + 1, normX, slices[(size_t) (resizingSliceIdx + 1)].end01);
                }
                repaint();
            }
        }
        else if (draggingSliceIdx >= 0)
        {
            dragPos = e.position;
            repaint();
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        store->display.previewSlice.store (-1, std::memory_order_relaxed);
        draggingAdsrPoint = -1;

        if (draggingSliceIdx >= 0)
        {
            if (getTimelineArea().expanded (0.0f, 12.0f).contains (e.position))
            {
                store->addNode (draggingSliceIdx, xToTimelinePos (e.position.x));
                adsrOverlayOpen = true;
                if (onSelectionChanged) onSelectionChanged();
            }
            draggingSliceIdx = -1;
            repaint();
        }
        draggingTimelineNode = -1;
        resizingSliceIdx = -1;
        resizingRegionNode = -1;
    }

private:
    void enableUnitIfNeeded()
    {
        if (unitPrefix.isEmpty()) return;
        if (auto* p = apvts.getParameter (unitPrefix + "on"))
        {
            if (p->getValue() < 0.5f)
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (1.0f);
                p->endChangeGesture();
            }
        }
    }

    juce::Rectangle<float> getAdsrBackWaveRect() const
    {
        const auto w = getWaveArea();
        const float bw = bigMode ? 46.0f : 38.0f;
        const float bh = bigMode ? 18.0f : 14.0f;
        return { w.getRight() - bw - 6.0f, w.getY() + 4.0f, bw, bh };
    }

    juce::Rectangle<float> getAdsrGraphRect() const
    {
        const auto w = getWaveArea();
        return w.withTrimmedTop (bigMode ? 26.0f : 20.0f)
                .withTrimmedBottom (bigMode ? 12.0f : 8.0f)
                .reduced (bigMode ? 18.0f : 12.0f, 2.0f);
    }

    std::array<juce::Point<float>, 4> getAdsrPoints (const frakments::TimelineNode& n, juce::Rectangle<float> g) const
    {
        const float w = std::max (24.0f, g.getWidth());
        const float h = std::max (14.0f, g.getHeight());
        const float x0 = g.getX(), yBot = g.getBottom(), yTop = g.getY();
        const float aNorm = std::clamp ((n.envAttackMs - 5.0f) / 1995.0f, 0.0f, 1.0f);
        const float dNorm = std::clamp ((n.envDecayMs - 10.0f) / 1990.0f, 0.0f, 1.0f);
        const float sNorm = std::clamp (n.envSustain, 0.0f, 1.0f);
        const float rNorm = std::clamp ((n.envReleaseMs - 10.0f) / 2990.0f, 0.0f, 1.0f);
        const float ax = x0 + (0.03f + aNorm * 0.27f) * w;
        const float dx = ax + (0.04f + dNorm * 0.27f) * w;
        const float sx = dx + 0.14f * w;
        const float rx = std::min (g.getRight(), sx + (0.04f + rNorm * 0.24f) * w);
        return { juce::Point<float> (ax, yTop), juce::Point<float> (dx, yBot - sNorm * h),
                 juce::Point<float> (sx, yBot - sNorm * h), juce::Point<float> (rx, yBot) };
    }

    int findAdsrPointAt (juce::Point<float> pos) const
    {
        if (store == nullptr) return -1;
        const auto* n = store->getSelectedNode();
        if (n == nullptr) return -1;
        const auto pts = getAdsrPoints (*n, getAdsrGraphRect());
        int best = -1;
        float bestD = bigMode ? 14.0f : 11.0f;
        for (int i = 0; i < 4; ++i)
        {
            const float d = pos.getDistanceFrom (pts[(size_t) i]);
            if (d < bestD) { bestD = d; best = i; }
        }
        return best;
    }

    void updateAdsrFromMouse (juce::Point<float> pos)
    {
        if (store == nullptr || draggingAdsrPoint < 0) return;
        const int idx = store->getSelectedNodeIndex();
        const auto* n = store->getSelectedNode();
        if (idx < 0 || n == nullptr) return;
        const auto g = getAdsrGraphRect();
        const float w = std::max (24.0f, g.getWidth()), h = std::max (14.0f, g.getHeight());
        const auto pts = getAdsrPoints (*n, g);
        float aMs = n->envAttackMs, dMs = n->envDecayMs, sus = n->envSustain, rMs = n->envReleaseMs;
        if (draggingAdsrPoint == 0) aMs = 5.0f + std::clamp (((pos.x - g.getX()) / w - 0.03f) / 0.27f, 0.0f, 1.0f) * 1995.0f;
        else if (draggingAdsrPoint == 1) { dMs = 10.0f + std::clamp (((pos.x - pts[0].x) / w - 0.04f) / 0.27f, 0.0f, 1.0f) * 1990.0f; sus = std::clamp ((g.getBottom() - pos.y) / h, 0.0f, 1.0f); }
        else if (draggingAdsrPoint == 2) sus = std::clamp ((g.getBottom() - pos.y) / h, 0.0f, 1.0f);
        else if (draggingAdsrPoint == 3) rMs = 10.0f + std::clamp (((pos.x - pts[2].x) / w - 0.04f) / 0.24f, 0.0f, 1.0f) * 2990.0f;
        store->setNodeAdsr (idx, aMs, dMs, sus, rMs);
        if (onSelectionChanged) onSelectionChanged();
        repaint();
    }

    juce::Rectangle<float> getWaveArea() const { auto r = getLocalBounds().toFloat().reduced (5.0f); return r.withTrimmedBottom ((bigMode ? 54.0f : 32.0f) + 4.0f); }
    juce::Rectangle<float> getTimelineArea() const { auto r = getLocalBounds().toFloat().reduced (5.0f); return r.removeFromBottom (bigMode ? 54.0f : 32.0f); }
    float xToWavePos (float x) const { const auto w = getWaveArea(); return juce::jlimit (0.0f, 1.0f, (x - w.getX()) / std::max (8.0f, w.getWidth())); }
    float xToTimelinePos (float x) const { const auto tl = getTimelineArea(); const float padX = bigMode ? 14.0f : 9.0f; return juce::jlimit (0.0f, 1.0f, (x - (tl.getX() + padX)) / std::max (8.0f, tl.getWidth() - padX * 2.0f)); }
    int findRegionHandleAt (juce::Point<float> pos, bool& outIsLeft) const
    {
        if (store == nullptr) return -1;
        const auto tl = getTimelineArea(); if (! tl.expanded (0.0f, 6.0f).contains (pos)) return -1;
        const float padX = bigMode ? 14.0f : 9.0f, x0 = tl.getX() + padX, w = std::max (8.0f, tl.getWidth() - padX * 2.0f), tol = bigMode ? 6.5f : 5.0f;
        const auto& nodes = store->getNodes(); const int selIdx = store->getSelectedNodeIndex();
        auto checkNode = [&] (int i) -> int { if (i < 0 || i >= (int) nodes.size()) return -1; const auto& n = nodes[(size_t) i]; if (std::abs (pos.x - (x0 + n.regionStart01 * w)) <= tol) { outIsLeft = true; return i; } if (std::abs (pos.x - (x0 + n.regionEnd01 * w)) <= tol) { outIsLeft = false; return i; } return -1; };
        if (const int hitSel = checkNode (selIdx); hitSel >= 0) return hitSel;
        for (int i = 0; i < (int) nodes.size(); ++i) { if (i == selIdx) continue; if (const int hit = checkNode (i); hit >= 0) return hit; }
        return -1;
    }

    int findRegionInteriorAt (juce::Point<float> pos) const
    {
        if (store == nullptr) return -1;
        const auto tl = getTimelineArea(); if (! tl.expanded (0.0f, 4.0f).contains (pos)) return -1;
        const float padX = bigMode ? 14.0f : 9.0f, x0 = tl.getX() + padX, w = std::max (8.0f, tl.getWidth() - padX * 2.0f), tol = bigMode ? 6.5f : 5.0f;
        const auto& nodes = store->getNodes(); const int selIdx = store->getSelectedNodeIndex();
        auto insideNode = [&] (int i) -> bool { if (i < 0 || i >= (int) nodes.size()) return false; const auto& n = nodes[(size_t) i]; return (pos.x > x0 + n.regionStart01 * w + tol && pos.x < x0 + n.regionEnd01 * w - tol); };
        if (insideNode (selIdx)) return selIdx;
        for (int i = 0; i < (int) nodes.size(); ++i) { if (i == selIdx) continue; if (insideNode (i)) return i; }
        return -1;
    }

    int findSliceEdgeAt (juce::Point<float> pos, bool& outIsStart) const
    {
        if (store == nullptr) return -1; const auto w = getWaveArea(); if (! w.contains (pos)) return -1;
        const auto& slices = store->getSlices(); const float wX = w.getX(), wW = std::max (8.0f, w.getWidth());
        for (int i = 0; i < (int) slices.size(); ++i) { if (i > 0 && std::abs (pos.x - (wX + slices[(size_t) i].start01 * wW)) <= 5.0f) { outIsStart = true; return i; } if (i + 1 < (int) slices.size() && std::abs (pos.x - (wX + slices[(size_t) i].end01 * wW)) <= 5.0f) { outIsStart = false; return i; } }
        return -1;
    }

    int findSliceAt (juce::Point<float> pos) const { if (store == nullptr || ! getWaveArea().contains (pos)) return -1; const float nx = xToWavePos (pos.x); const auto& slices = store->getSlices(); for (int i = 0; i < (int) slices.size(); ++i) if (nx >= slices[(size_t) i].start01 && nx <= slices[(size_t) i].end01) return i; return -1; }
    int findTimelineNodeAt (juce::Point<float> pos) const { if (store == nullptr) return -1; const auto tl = getTimelineArea(); if (! tl.expanded (0.0f, 6.0f).contains (pos)) return -1; const float padX = bigMode ? 14.0f : 9.0f, x0 = tl.getX() + padX, w = std::max (8.0f, tl.getWidth() - padX * 2.0f), y = tl.getCentreY(); const auto& nodes = store->getNodes(); float bestD = bigMode ? 14.0f : 9.0f; int best = -1; for (int i = 0; i < (int) nodes.size(); ++i) { const float d = pos.getDistanceFrom ({ x0 + nodes[(size_t) i].timelinePos * w, y }); if (d < bestD) { bestD = d; best = i; } } return best; }
    void timerCallback() override { if (store == nullptr || ! isVisible()) return; const uint32_t rev = store->getUiRevision(); const float ph = store->display.playhead01.load (std::memory_order_relaxed); const float bp = (posRaw != nullptr) ? posRaw->load (std::memory_order_relaxed) : 0.5f; if (rev != lastRev || std::abs (ph - lastPlayhead) > 0.002f || std::abs (bp - lastBasePos) > 0.002f) { lastRev = rev; lastPlayhead = ph; lastBasePos = bp; repaint(); } }

    juce::AudioProcessorValueTreeState& apvts; frakments::FrakmentsStore* store = nullptr; juce::String unitPrefix; std::atomic<float>* posRaw = nullptr;
    bool bigMode = false, fileDragOver = false, draggingGrainPreset = false, resizingStartEdge = false, hoveredRegionLeftEdge = false, resizingRegionLeftEdge = false, adsrOverlayOpen = false;
    int hoveredSliceIdx = -1, hoveredEdgeSlice = -1, draggingSliceIdx = -1, draggingTimelineNode = -1, resizingSliceIdx = -1, hoveredRegionNode = -1, resizingRegionNode = -1, draggingAdsrPoint = -1, hoveredAdsrPoint = -1;
    juce::Point<float> dragPos; uint32_t lastRev = 0; float lastPlayhead = -2.0f, lastBasePos = -1.0f;
};
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "DiffraktParams.h"
#include "FrakmentsCore.h"
#include "FrakmentsDisplay.h"
#include <functional>
#include <memory>

class FrakmentsBigView final : public juce::Component,
                               public juce::FileDragAndDropTarget
{
public:
    FrakmentsBigView (juce::AudioProcessorValueTreeState& state,
                      std::function<int()> layerFn,
                      std::function<frakments::FrakmentsStore* (int)> storeFn,
                      std::function<void()> loadFileFn,
                      std::function<void()> closeFn)
        : apvts (state),
          getLayer (std::move (layerFn)),
          getStore (std::move (storeFn)),
          onLoadFile (std::move (loadFileFn)),
          onClose (std::move (closeFn)),
          display (state)
    {
        setWantsKeyboardFocus (true);
        display.onSelectionChanged = [this]
        {
            syncNodeKnobsFromStore();
            if (onNodeEditedFromBig)
                onNodeEditedFromBig();
        };
        addAndMakeVisible (display);

        const juce::Colour accent = diffrakt::oscAccent (diffrakt::OscFRK);
        const juce::Colour warm   (0xfff59e0b);
        const juce::Colour danger (0xfff43f5e);
        const juce::Colour dark   (0xff081814);

        auto setupBtn = [&] (FlatPillButton& b, const juce::String& text, juce::Colour col, std::function<void()> fn)
        {
            b.setButtonText (text);
            b.setOnColour (col, dark);
            b.onClick = std::move (fn);
            addAndMakeVisible (b);
        };
        setupBtn (loadBtn,       "LOAD",       accent, [this] { if (onLoadFile) onLoadFile(); });
        setupBtn (saveGrainBtn,  "SAVE GRAIN", warm,   [this] { saveSelectedGrainPreset(); });
        setupBtn (grainsDirBtn,  "GRAINS DIR", warm,   [this] { frakments::FrakmentsStore::getGrainsDirectory().revealToUser(); });
        setupBtn (sliceMinusBtn, "SL -",       accent, [this] { changeSliceCount (-2); });
        setupBtn (slicePlusBtn,  "SL +",       accent, [this] { changeSliceCount (+2); });
        setupBtn (autoPitchBtn,  "AUTO PITCH", accent, [this]
        {
            if (auto* s = activeStore())
            {
                s->setAutoPitch (! s->isAutoPitch());
                autoPitchBtn.setToggleState (s->isAutoPitch(), juce::dontSendNotification);
            }
        });
        setupBtn (autoBtn,       "AUTO",       accent, [this] { if (auto* s = activeStore()) { s->autoPopulateTwelve(); syncNodeKnobsFromStore(); } });
        setupBtn (randomBtn,     "RANDOM",     accent, [this] { if (auto* s = activeStore()) { s->randomizeTimeline (static_cast<uint32_t> (juce::Time::getMillisecondCounter())); syncNodeKnobsFromStore(); } });
        setupBtn (delBtn,        "DEL",        accent, [this] { if (auto* s = activeStore()) { s->removeNode (s->getSelectedNodeIndex()); syncNodeKnobsFromStore(); } });
        setupBtn (resetBtn,      "RESET",      danger, [this] { if (auto* s = activeStore()) { s->clearAll(); syncNodeKnobsFromStore(); if (onNodeEditedFromBig) onNodeEditedFromBig(); } });
        setupBtn (closeBtn,      "CLOSE",      accent, [this] { if (onClose) onClose(); });

        auto setupNodeKnob = [&] (NodeKnob& k, const juce::String& name, double minV, double maxV, double defV,
                                  bool bipolar, bool isPitch, juce::Colour col, bool isRatio = false)
        {
            k.label.setText (name, juce::dontSendNotification);
            k.label.setJustificationType (juce::Justification::centred);
            k.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.78f));
            k.label.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
            addAndMakeVisible (k.label);

            k.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
            k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 16);
            k.slider.setRange (minV, maxV, isPitch ? 1.0 : 0.005);
            if (isRatio) k.slider.setSkewFactorFromMidPoint (2.0);
            k.slider.setValue (defV, juce::dontSendNotification);
            k.slider.setDoubleClickReturnValue (true, defV);
            k.slider.setColour (juce::Slider::rotarySliderFillColourId, col);
            k.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
            k.slider.setColour (juce::Slider::thumbColourId, col.brighter (0.5f));
            k.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            k.slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.88f));
            if (bipolar) k.slider.getProperties().set ("bipolarArc", true);
            k.slider.onValueChange = [this] { pushNodeKnobsToStore(); };
            addAndMakeVisible (k.slider);
        };
        setupNodeKnob (kSize,     "SIZE",      40.0, 1100.0, 550.0, false, false, juce::Colour (0xff2ee6a6));
        kSize.slider.setRange (40.0, 1100.0, 5.0);
        kSize.slider.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v)) + " ms"; };

        setupNodeKnob (kStraight, "STRAIGHTEN", 0.0,  1.0, 0.0,  false, false, juce::Colour (0xff36d8e6));
        setupNodeKnob (kDetail,   "DETAIL",     0.0,  1.0, 1.0,  false, false, juce::Colour (0xff8be04e));
        setupNodeKnob (kNoise,    "NOISE",      0.0,  1.0, 0.0,  false, false, juce::Colour (0xffe85ca8));
        setupNodeKnob (kOrganic,  "ORGANIC",    0.0,  1.0, 0.25, false, false, juce::Colour (0xffb48cff));
        setupNodeKnob (kSpread,   "SPREAD",     0.0,  1.0, 0.45, false, false, juce::Colour (0xff56b4ff));
        setupNodeKnob (kFmAmt,    "FM AMT",     0.0,  1.0, 0.0,  false, false, juce::Colour (0xfff5842a));
        setupNodeKnob (kFmRatio,  "FM RATIO",   0.25, 12.0, 1.0, false, false, juce::Colour (0xfff2ba49), true);
        setupNodeKnob (kLevel,    "LEVEL",      0.0,  1.5, 1.0,  false, false, accent);
        setupNodeKnob (kPitch,    "PITCH",     -24.0, 24.0, 0.0, true,  true,  juce::Colour (0xfff2ba49));
        setupNodeKnob (kPan,      "PAN",       -1.0,  1.0, 0.0,  true,  false, juce::Colour (0xff56b4ff));

        kPitch.slider.textFromValueFunction = [] (double v)
        {
            const int st = juce::roundToInt (v);
            return (st > 0 ? "+" : "") + juce::String (st) + " st";
        };
        kPan.slider.textFromValueFunction = [] (double v)
        {
            if (std::abs (v) < 0.015) return juce::String ("C");
            return (v < 0.0 ? "L" : "R") + juce::String (juce::roundToInt (std::abs (v) * 100.0));
        };
        kLevel.slider.textFromValueFunction = [&s = kLevel.slider] (double v)
        {
            return juce::String (juce::roundToInt (s.valueToProportionOfLength (v) * 100.0)) + "%";
        };
        kFmRatio.slider.textFromValueFunction = [] (double v) { return juce::String (v, 2) + "x"; };
        kFmRatio.slider.valueFromTextFunction = [] (const juce::String& t) { return static_cast<double> (juce::jlimit (0.25f, 12.0f, t.getFloatValue())); };
        auto setupPctText = [] (NodeKnob& k)
        {
            k.slider.textFromValueFunction = [&s = k.slider] (double v)
            {
                return juce::String (juce::roundToInt (s.valueToProportionOfLength (v) * 100.0)) + "%";
            };
        };
        setupPctText (kStraight);
        setupPctText (kDetail);
        setupPctText (kNoise);
        setupPctText (kOrganic);
        setupPctText (kSpread);
        setupPctText (kFmAmt);

        kPos.label.setText ("POS", juce::dontSendNotification);
        kPos.label.setJustificationType (juce::Justification::centred);
        kPos.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.85f));
        kPos.label.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
        addAndMakeVisible (kPos.label);

        kPos.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        kPos.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 16);
        kPos.slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
        kPos.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
        kPos.slider.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
        kPos.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        kPos.slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.88f));
        setupPctText (kPos);
        addAndMakeVisible (kPos.slider);

        grainInfoLabel.setJustificationType (juce::Justification::centredLeft);
        grainInfoLabel.setColour (juce::Label::textColourId, accent);
        grainInfoLabel.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
        addAndMakeVisible (grainInfoLabel);
    }

    std::function<void()> onNodeEditedFromBig;

    void setAudioDropCallback (std::function<void (const juce::File&)> fn)
    {
        dropAudioFn = std::move (fn);
        display.onAudioFile = dropAudioFn;
    }
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (const auto& f : files)
            if (FrakmentsDisplay::isSupportedAudioFile (f) || FrakmentsDisplay::isSupportedGrainFile (f))
                return true;
        return false;
    }

    void filesDropped (const juce::StringArray& files, int x, int) override
    {
        for (const auto& f : files)
        {
            const juce::File file (f);
            if (FrakmentsDisplay::isSupportedGrainFile (f))
            {
                if (auto* s = activeStore())
                {
                    const float normX = juce::jlimit (0.0f, 1.0f, static_cast<float> (x) / static_cast<float> (std::max (1, getWidth())));
                    if (s->loadGrainFile (file, normX))
                    {
                        const auto p = diffrakt::unitPrefix (getLayer(), diffrakt::OscFRK);
                        if (auto* param = apvts.getParameter (p + "on"))
                        {
                            if (param->getValue() < 0.5f)
                            {
                                param->beginChangeGesture();
                                param->setValueNotifyingHost (1.0f);
                                param->endChangeGesture();
                            }
                        }
                        syncNodeKnobsFromStore();
                        if (onNodeEditedFromBig)
                            onNodeEditedFromBig();
                    }
                }
                break;
            }
            if (FrakmentsDisplay::isSupportedAudioFile (f))
            {
                if (dropAudioFn)
                    dropAudioFn (file);
                break;
            }
        }
    }
    void refresh()
    {
        const int layer = getLayer();
        const auto p = diffrakt::unitPrefix (layer, diffrakt::OscFRK);
        display.setStore (activeStore(), p, true);

        if (boundPrefix != p)
        {
            boundPrefix = p;
            posA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "frk_pos", kPos.slider);
        }

        syncNodeKnobsFromStore();
        repaint();
    }

    void syncNodeKnobsFromStore()
    {
        auto* s = activeStore();
        if (s == nullptr) return;
        autoPitchBtn.setToggleState (s->isAutoPitch(), juce::dontSendNotification);
        if (const auto* n = s->getSelectedNode())
        {
            updatingFromStore = true;
            kSize.slider.setValue     (n->sizeMs,     juce::dontSendNotification);
            kStraight.slider.setValue (n->straighten, juce::dontSendNotification);
            kDetail.slider.setValue   (n->detail,     juce::dontSendNotification);
            kNoise.slider.setValue    (n->noise,      juce::dontSendNotification);
            kOrganic.slider.setValue  (n->organic,    juce::dontSendNotification);
            kSpread.slider.setValue   (n->spread,     juce::dontSendNotification);
            kFmAmt.slider.setValue    (n->fmAmt,      juce::dontSendNotification);
            kFmRatio.slider.setValue  (n->fmRatio,    juce::dontSendNotification);
            kLevel.slider.setValue    (n->level,      juce::dontSendNotification);
            kPitch.slider.setValue    (n->pitchSemis, juce::dontSendNotification);
            kPan.slider.setValue      (n->pan,        juce::dontSendNotification);
            updatingFromStore = false;

            const int inPct  = juce::roundToInt ((n->timelinePos - n->regionStart01) * 100.0f);
            const int outPct = juce::roundToInt ((n->regionEnd01 - n->timelinePos) * 100.0f);
            grainInfoLabel.setText ("SELECTED NODE #" + juce::String (s->getSelectedNodeIndex() + 1)
                                    + "  (" + n->name + " / " + juce::String (s->getSliceCount()) + " slices)  @  "
                                    + juce::String (juce::roundToInt (n->timelinePos * 100.0f))
                                    + "%  |  IN " + juce::String (inPct) + "%  /  OUT " + juce::String (outPct) + "%",
                                    juce::dontSendNotification);
            grainInfoLabel.setColour (juce::Label::textColourId, n->colour);
        }
        else
        {
            grainInfoLabel.setText ("EMPTY  -  LOAD AUDIO SAMPLE OR .FRKGRAIN", juce::dontSendNotification);
            grainInfoLabel.setColour (juce::Label::textColourId, diffrakt::oscAccent (diffrakt::OscFRK));
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xf4070a11));
        g.setColour (diffrakt::oscAccent (diffrakt::OscFRK));
        g.setFont (juce::Font (juce::FontOptions (14.5f, juce::Font::bold)));
        g.drawText ("FRAKMENTS SLICER - LAYER " + juce::String (getLayer() == 0 ? "A" : "B"),
                    16, 10, 260, 22, juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.45f));
        g.setFont (juce::Font (juce::FontOptions (10.5f)));
        g.drawText ("Hold slice = preview  |  Click region bar = ADSR envelope  |  Drag handles = In/Out  |  Right-click node = delete  |  Esc = close",
                    16, getHeight() - 22, getWidth() - 32, 16, juce::Justification::left);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (14, 10);
        auto top = r.removeFromTop (24);
        top.removeFromLeft (255);

        closeBtn.setBounds      (top.removeFromRight (54));  top.removeFromRight (4);
        resetBtn.setBounds      (top.removeFromRight (54));  top.removeFromRight (4);
        delBtn.setBounds        (top.removeFromRight (44));  top.removeFromRight (4);
        randomBtn.setBounds     (top.removeFromRight (64));  top.removeFromRight (4);
        autoBtn.setBounds       (top.removeFromRight (48));  top.removeFromRight (4);
        autoPitchBtn.setBounds  (top.removeFromRight (80));  top.removeFromRight (4);
        slicePlusBtn.setBounds  (top.removeFromRight (44));  top.removeFromRight (3);
        sliceMinusBtn.setBounds (top.removeFromRight (44));  top.removeFromRight (4);
        grainsDirBtn.setBounds  (top.removeFromRight (76));  top.removeFromRight (4);
        saveGrainBtn.setBounds  (top.removeFromRight (78));  top.removeFromRight (4);
        loadBtn.setBounds       (top.removeFromRight (52));
        r.removeFromBottom (18);
        auto knobsRow = r.removeFromBottom (104);
        auto infoRow  = r.removeFromBottom (22);
        grainInfoLabel.setBounds (infoRow);

        r.removeFromTop (6);
        r.removeFromBottom (6);
        display.setBounds (r);

        NodeKnob* allKnobs[12] = { &kPos, &kSize, &kStraight, &kDetail, &kNoise, &kOrganic, &kSpread,
                                   &kFmAmt, &kFmRatio, &kLevel, &kPitch, &kPan };
        const int colW = knobsRow.getWidth() / 12;
        for (int i = 0; i < 12; ++i)
        {
            auto cell = knobsRow.removeFromLeft (colW);
            allKnobs[i]->label.setBounds  (cell.removeFromTop (18));
            allKnobs[i]->slider.setBounds (cell);
        }
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey)
        {
            if (onClose) onClose();
            return true;
        }
        return false;
    }

private:
    struct NodeKnob
    {
        juce::Slider slider;
        juce::Label label;
    };

    frakments::FrakmentsStore* activeStore() const
    {
        return getStore ? getStore (getLayer()) : nullptr;
    }
    void saveSelectedGrainPreset()
    {
        auto* s = activeStore();
        if (s == nullptr) return;
        const int nodeIdx = s->getSelectedNodeIndex();
        const auto* node = s->getSelectedNode();
        if (nodeIdx < 0 || node == nullptr) return;

        const juce::String baseName = node->name.isNotEmpty()
                                    ? juce::File::createLegalFileName (node->name)
                                    : ("Grain_" + juce::String (nodeIdx + 1));
        const auto defaultFile = frakments::FrakmentsStore::getGrainsDirectory()
                                     .getNonexistentChildFile (baseName, ".frkgrain", false);

        saveChooser = std::make_unique<juce::FileChooser> (
            "Save FRAKMENTS Grain (.frkgrain)",
            defaultFile,
            "*.frkgrain");

        juce::Component::SafePointer<FrakmentsBigView> safe (this);
        saveChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                      | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [safe, nodeIdx] (const juce::FileChooser& fc)
        {
            if (safe == nullptr) return;
            auto target = fc.getResult();
            if (target == juce::File()) return;
            if (! target.hasFileExtension (".frkgrain"))
                target = target.withFileExtension (".frkgrain");
            if (auto* st = safe->activeStore())
                st->saveNodeToGrainFile (nodeIdx, target);
        });
    }

    void changeSliceCount (int delta)
    {
        if (auto* s = activeStore())
        {
            const int next = juce::jlimit (2, frakments::kMaxSlices, s->getSliceCount() + delta);
            s->reslice (next);
            syncNodeKnobsFromStore();
            if (onNodeEditedFromBig)
                onNodeEditedFromBig();
        }
    }
    void pushNodeKnobsToStore()
    {
        if (updatingFromStore)
            return;
        if (auto* s = activeStore())
        {
            s->updateSelectedNodeFull (static_cast<float> (kLevel.slider.getValue()),
                                       static_cast<float> (kPitch.slider.getValue()),
                                       static_cast<float> (kStraight.slider.getValue()),
                                       static_cast<float> (kDetail.slider.getValue()),
                                       static_cast<float> (kNoise.slider.getValue()),
                                       static_cast<float> (kOrganic.slider.getValue()),
                                       static_cast<float> (kSpread.slider.getValue()),
                                       static_cast<float> (kFmAmt.slider.getValue()),
                                       static_cast<float> (kFmRatio.slider.getValue()),
                                       static_cast<float> (kPan.slider.getValue()),
                                       static_cast<float> (kSize.slider.getValue()));
            if (onNodeEditedFromBig)
                onNodeEditedFromBig();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    std::function<int()> getLayer;
    std::function<frakments::FrakmentsStore* (int)> getStore;
    std::function<void()> onLoadFile;
    std::function<void()> onClose;
    std::function<void (const juce::File&)> dropAudioFn;

    FrakmentsDisplay display;
    FlatPillButton loadBtn, saveGrainBtn, grainsDirBtn, sliceMinusBtn, slicePlusBtn;
    FlatPillButton autoPitchBtn, autoBtn, randomBtn, delBtn, resetBtn, closeBtn;
    NodeKnob kLevel, kPitch, kPan;
    NodeKnob kPos, kSize, kStraight, kDetail, kNoise, kOrganic, kSpread, kFmAmt, kFmRatio;
    juce::Label grainInfoLabel;

    std::unique_ptr<juce::FileChooser> saveChooser;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> posA;
    juce::String boundPrefix;
    bool updatingFromStore = false;
};


