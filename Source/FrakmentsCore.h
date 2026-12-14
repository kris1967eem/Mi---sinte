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
    inline constexpr int kPsFftOrder       = 13;
    inline constexpr int kPsFftSize        = 1 << kPsFftOrder;       // 8192 (~186 ms) para PaulStretch suave
    inline constexpr int kPsHopSize        = 2048;                   // 75% overlap -> energia 100% constante
    inline constexpr int kFreezeOrder      = 16;
    inline constexpr int kFreezeLen        = 1 << kFreezeOrder;      // 65536 (~1.48 s) bucle circular sin costuras
    inline constexpr int kFreezeMask       = kFreezeLen - 1;
    inline constexpr int kFragRawLen       = 16384;                  // ~371 ms de audio capturado por grano
    inline constexpr int kNumMipBands      = 3;                      // 0: full, 1: <=10kHz, 2: <=4.8kHz
    inline constexpr int kMaxCloudFrags    = 36;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kNumNoiseBands    = 16;
    inline constexpr float kC4Hz           = 261.625565f;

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
        std::vector<float> rawAudio;
        std::array<float, kNumNoiseBands> noiseEnv {};
    };

    struct TimelineNode
    {
        int cloudIndex = 0;
        float timelinePos = 0.0f;  // 0..1
        float level = 1.0f;        // 0..1.5
        float pitchSemis = 0.0f;   // -24..+24
        float straighten = 0.0f;   // 0..1 (0 = timbre crudo real del sample, 1 = cuantizado armonico)
        float detail = 0.85f;      // 0..1 (nitidez espectral vs pad aterciopelado)
        float noise = 0.0f;        // 0..1
        float organic = 0.20f;     // 0..1
        juce::Colour colour { 0xff2ee6a6 };
    };

    struct BakedAudio
    {
        int cloudIndex = -1;
        float straighten = 0.0f;
        float detail = 0.85f;
        float refFreqHz = kC4Hz;
        float bakedSampleRate = 44100.0f;
        float noiseBright = 0.5f;
        float noiseWarmth = 0.5f;
        std::array<std::vector<float>, kNumMipBands> bands {};
    };

    struct BakedNode
    {
        float timelinePos = 0.0f;
        float level = 1.0f;
        float pitchSemis = 0.0f;
        float pitchRatio = 1.0f;
        float noiseAmt = 0.0f;
        float organicAmt = 0.20f;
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
        const int minLag = std::max (4, (int) std::floor (sr / 750.0));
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

    // Separa los circulos en la nube (compensando aspecto 3:1 del panel) para seleccion comoda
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

    // Nube de fabrica rica con audio real sintetizado para que PaulStretch suene desde el primer segundo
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
            f.sourcePos01 = (float) i / 15.0f;
            f.cloudX = 0.07f + 0.86f * f.sourcePos01;
            f.cloudY = 0.15f + 0.70f * (1.0f - sp.bright);
            f.colour = juce::Colour::fromHSV (sp.hue, 0.80f, 0.92f, 1.0f);
            f.refFreqHz = kC4Hz;
            f.sampleRate = 44100.0f;

            f.rawAudio.assign ((size_t) kFragRawLen, 0.0f);
            const float roll = 0.85f + (1.0f - sp.bright) * 1.85f;
            const double wBase = 6.28318530718 * (double) kC4Hz / 44100.0;

            for (int h = 1; h <= 24; ++h)
            {
                const bool isOdd = (h % 2) == 1;
                const float oddW = isOdd ? 1.0f : (1.0f - 0.60f * sp.oddMix);
                const float det = std::sin ((float) h * 2.13f + (float) i * 1.7f) * sp.inharm * 0.18f;
                const float ratio = std::max (1.0f, (float) h + det);
                const float mag = std::pow ((float) h, -roll) * oddW
                                * (0.68f + 0.32f * std::cos ((float) h * (0.45f + sp.bright * 1.1f) + (float) i));
                const float ph0 = 3.14159265f * (float) h * (float) (h + 1) / 24.0f + (float) i * 0.41f;
                const double w1 = wBase * (double) ratio;
                const double w2 = wBase * (double) ratio * (1.0 + 0.0022 * (double) ((h & 1) ? 1.0 : -1.0));

                for (int s = 0; s < kFragRawLen; ++s)
                {
                    const double ds = (double) s;
                    f.rawAudio[(size_t) s] += mag * 0.55f * (std::sin ((float) (w1 * ds) + ph0)
                                                           + std::sin ((float) (w2 * ds) + ph0 + 0.7f));
                }
            }

            double eSum = 0.0;
            for (int s = 0; s < kFragRawLen; ++s)
                eSum += (double) f.rawAudio[(size_t) s] * (double) f.rawAudio[(size_t) s];
            const float invRms = 0.25f / (float) std::sqrt (std::max (1.0e-8, eSum / (double) kFragRawLen));
            for (float& s : f.rawAudio)
                s *= invRms;

            for (int b = 0; b < kNumNoiseBands; ++b)
            {
                const float bn = (float) b / (float) (kNumNoiseBands - 1);
                const float d = bn - sp.bright;
                f.noiseEnv[(size_t) b] = std::exp (-d * d * 4.5f) * (0.35f + 0.65f * sp.noise);
            }
            cloud.push_back (std::move (f));
        }

        separateCloudOrbs (cloud);
        return cloud;
    }

    // Analiza el sample completo capturando fragmentos grandes (~371 ms) para congelacion PaulStretch fiel
    inline std::vector<Fragment> analyzeSampleToCloud (const SamplerData& data)
    {
        if (data.numSamples < 256 || data.ch0.empty())
            return {};

        const int totalSamples = data.numSamples;
        const double sr = data.sampleRate > 0.0 ? data.sampleRate : 44100.0;

        auto readMonoSample = [&] (int idx, bool useLeftOnly) noexcept -> float
        {
            const int ci = std::clamp (idx, 0, totalSamples - 1);
            const float s0 = data.ch0[(size_t) ci];
            if (data.numChannels > 1 && ! useLeftOnly && ! data.ch1.empty())
                return 0.5f * (s0 + data.ch1[(size_t) ci]);
            return s0;
        };

        // 1. Escaneo completo del 0% al 100% de la muestra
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
                const float s = readMonoSample (st + i, false);
                e += (double) s * (double) s;
                ++cnt;
            }
            const float rms = (float) std::sqrt (e / (double) std::max (1, cnt));
            maxRms = std::max (maxRms, rms);
            wins.push_back ({ center, rms });
        }

        if (maxRms < 1.0e-6f)
            return {};

        // Umbral bajo para incluir ataques, cuerpos y colas suaves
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
        std::vector<float> hann ((size_t) kAnalysisFftSize, 0.0f);
        for (int i = 0; i < kAnalysisFftSize; ++i)
            hann[(size_t) i] = 0.5f * (1.0f - std::cos (6.28318530718f * (float) i / (float) (kAnalysisFftSize - 1)));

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

            // Detectar si L y R estan contrafase para evitar cancelacion al pasar a mono
            bool useLeftOnly = false;
            if (data.numChannels > 1 && ! data.ch1.empty())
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
            frag.sourcePos01 = (float) center / (float) std::max (1, totalSamples - 1);
            frag.rawAudio.resize ((size_t) rawLen);

            double rmsAcc = 0.0;
            for (int i = 0; i < rawLen; ++i)
            {
                const float s = readMonoSample (sliceStart + i, useLeftOnly);
                frag.rawAudio[(size_t) i] = s;
                rmsAcc += (double) s * (double) s;
            }
            const float fragRms = (float) std::sqrt (rmsAcc / (double) std::max (1, rawLen));
            frag.energy = std::clamp (fragRms / std::max (1.0e-5f, maxRms), 0.12f, 1.0f);

            // Promediar hasta 3 FFT de 4096 muestras dentro del fragmento para brillo/ruido/colores
            std::vector<float> avgMag ((size_t) numBins, 0.0f);
            const int anaSubLen = std::min (kAnalysisFftSize, rawLen);
            const int anaFrames = (rawLen >= kAnalysisFftSize * 2) ? 3 : 1;

            for (int sub = 0; sub < anaFrames; ++sub)
            {
                int subSt = 0;
                if (anaFrames > 1)
                    subSt = (int) std::round ((double) sub / (double) (anaFrames - 1) * (double) (rawLen - anaSubLen));
                else
                    subSt = std::max (0, (rawLen - anaSubLen) / 2);

                std::fill (fftBuf.begin(), fftBuf.end(), 0.0f);
                const int padOff = (kAnalysisFftSize - anaSubLen) / 2;
                for (int i = 0; i < anaSubLen; ++i)
                {
                    const float wAna = 0.5f * (1.0f - std::cos (6.28318530718f * (float) i / (float) std::max (1, anaSubLen - 1)));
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

            // Envolvente de ruido en 16 bandas logaritmicas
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

            // Estimar afinacion solo si este fragmento es monofonico muy claro
            float estHz = kC4Hz, estClarity = 0.0f;
            const int pitchWin = std::min (4096, rawLen);
            const int pitchOff = std::max (0, (rawLen - pitchWin) / 2);
            estimatePitchCmndf (frag.rawAudio.data() + pitchOff, pitchWin, sr, estHz, estClarity);
            if (estClarity >= 0.78f && frag.energy >= 0.16f)
                pitchCandidates.push_back ({ estHz, estClarity * frag.energy });

            cloud.push_back (std::move (frag));
        }

        // Consenso global de afinacion para evitar saltos/desafinaciones entre granos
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

            // Solo bloqueamos afinacion automatica si la mayoria de la muestra es tonal de una sola nota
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

    // Genera los buffers PaulStretch continuos (3 bandas anti-aliasing) fuera del hilo de audio
    inline std::shared_ptr<const BakedAudio> bakeAudio (const Fragment& frag, int cloudIdx,
                                                        float straighten, float detail)
    {
        auto audio = std::make_shared<BakedAudio>();
        audio->cloudIndex = cloudIdx;
        audio->straighten = straighten;
        audio->detail = detail;
        audio->refFreqHz = frag.refFreqHz;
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

        for (auto& bandVec : audio->bands)
            bandVec.assign ((size_t) (kFreezeLen + 4), 0.0f);

        const int rawLen = (int) frag.rawAudio.size();
        if (rawLen < 32)
            return audio;

        // 1. Extraer hasta 5 tramas de analisis FFT 8192 a lo largo del fragmento (~371 ms)
        juce::dsp::FFT psFft (kPsFftOrder);
        const int numBins = kPsFftSize / 2;
        const int anaWinLen = std::min (kPsFftSize, rawLen);
        const int numAnaFrames = (rawLen >= kPsFftSize + 1024) ? 5 : 1;

        std::vector<std::vector<float>> anaMags ((size_t) numAnaFrames, std::vector<float> ((size_t) numBins, 0.0f));
        std::vector<float> fftWork ((size_t) (kPsFftSize * 2), 0.0f);

        for (int f = 0; f < numAnaFrames; ++f)
        {
            const int st = (numAnaFrames == 1)
                ? 0
                : (int) std::round ((double) f / (double) (numAnaFrames - 1) * (double) (rawLen - anaWinLen));
            const int padOff = (kPsFftSize - anaWinLen) / 2;

            std::fill (fftWork.begin(), fftWork.end(), 0.0f);
            for (int n = 0; n < anaWinLen; ++n)
            {
                const float w = 0.5f * (1.0f - std::cos (6.28318530718f * (float) n / (float) std::max (1, anaWinLen - 1)));
                fftWork[(size_t) (padOff + n)] = frag.rawAudio[(size_t) (st + n)] * w;
            }
            psFft.performRealOnlyForwardTransform (fftWork.data());

            for (int b = 1; b < numBins; ++b)
            {
                const float re = fftWork[(size_t) (2 * b)];
                const float im = fftWork[(size_t) (2 * b + 1)];
                anaMags[(size_t) f][(size_t) b] = std::hypot (re, im);
            }
        }

        // 2. Aplicar DETAIL (suavizado/calidez) y STRAIGHTEN (cuantizacion armonica) al espectro
        const float blurAmt = std::clamp (1.0f - detail, 0.0f, 1.0f);
        const int blurRadius = (int) std::round (blurAmt * 18.0f);
        const float f0Bin = std::max (2.0f, frag.refFreqHz * (float) kPsFftSize / audio->bakedSampleRate);
        const float combSigma = 0.65f + (1.0f - straighten) * 1.5f;
        const float lpBinCut = (float) numBins * (0.14f + 0.86f * std::pow (detail, 1.4f));

        std::vector<float> tmpMag ((size_t) numBins, 0.0f);
        for (int f = 0; f < numAnaFrames; ++f)
        {
            auto& m = anaMags[(size_t) f];

            if (blurRadius > 0)
            {
                for (int pass = 0; pass < 2; ++pass)
                {
                    std::fill (tmpMag.begin(), tmpMag.end(), 0.0f);
                    for (int b = 1; b < numBins; ++b)
                    {
                        const int bLo = std::max (1, b - blurRadius);
                        const int bHi = std::min (numBins - 1, b + blurRadius);
                        double acc = 0.0;
                        for (int k = bLo; k <= bHi; ++k)
                            acc += (double) m[(size_t) k];
                        tmpMag[(size_t) b] = (float) (acc / (double) (bHi - bLo + 1));
                    }
                    m = tmpMag;
                }
            }

            for (int b = 1; b < numBins; ++b)
            {
                float v = m[(size_t) b];

                if (blurAmt > 0.005f && (float) b > lpBinCut * 0.6f)
                {
                    const float ratio = (float) b / std::max (1.0f, lpBinCut);
                    const float tilt = 1.0f / (1.0f + std::pow (ratio, 2.5f + 2.5f * blurAmt));
                    v *= (1.0f - blurAmt) + blurAmt * tilt;
                }

                if (straighten > 0.002f)
                {
                    const float harmIdx = std::max (1.0f, std::round ((float) b / f0Bin));
                    const float dist = (float) b - harmIdx * f0Bin;
                    const float comb = std::exp (-(dist * dist) / (2.0f * combSigma * combSigma));
                    const float mask = (1.0f - straighten) + straighten * (comb * 1.85f + 0.03f);
                    v *= mask;
                }

                m[(size_t) b] = v;
            }
        }

        // 3. Sintesis PaulStretch circular (sin puntos de corte ni efecto ametralladora)
        std::vector<float> synthWin ((size_t) kPsFftSize, 0.0f);
        for (int n = 0; n < kPsFftSize; ++n)
            synthWin[(size_t) n] = std::sin (3.14159265359f * ((float) n + 0.5f) / (float) kPsFftSize);

        auto& band0 = audio->bands[0];
        constexpr int kNumSteps = kFreezeLen / kPsHopSize; // 32 tramas solapadas al 75%
        uint32_t rng = 0x517cc1b7u ^ (uint32_t) (cloudIdx * 7919 + 12345);

        const int maxSynthBin = std::min (numBins - 1, (int) std::floor ((double) kPsFftSize * 0.45));

        for (int step = 0; step < kNumSteps; ++step)
        {
            const float pos01 = (float) step / (float) kNumSteps;
            const float tri = 1.0f - std::abs (2.0f * pos01 - 1.0f); // ping-pong suave 0..1..0
            const float fPos = tri * (float) std::max (0, numAnaFrames - 1);
            const int fA = std::clamp ((int) std::floor (fPos), 0, numAnaFrames - 1);
            const int fB = std::min (numAnaFrames - 1, fA + 1);
            const float fFrac = fPos - (float) fA;

            std::fill (fftWork.begin(), fftWork.end(), 0.0f);
            for (int b = 1; b <= maxSynthBin; ++b)
            {
                const float mag = anaMags[(size_t) fA][(size_t) b] * (1.0f - fFrac)
                                + anaMags[(size_t) fB][(size_t) b] * fFrac;

                rng ^= rng << 13;
                rng ^= rng >> 17;
                rng ^= rng << 5;
                const float phi = (float) (rng & 0x00ffffffu) * (6.28318530718f / 16777216.0f);

                const float re = mag * std::cos (phi);
                const float im = mag * std::sin (phi);
                fftWork[(size_t) (2 * b)] = re;
                fftWork[(size_t) (2 * b + 1)] = im;
                fftWork[(size_t) (2 * (kPsFftSize - b))] = re;
                fftWork[(size_t) (2 * (kPsFftSize - b) + 1)] = -im;
            }

            psFft.performRealOnlyInverseTransform (fftWork.data());

            const int writeStart = step * kPsHopSize;
            for (int n = 0; n < kPsFftSize; ++n)
            {
                const int dst = (writeStart + n) & kFreezeMask;
                band0[(size_t) dst] += fftWork[(size_t) n] * synthWin[(size_t) n];
            }
        }

        // Normalizar energia RMS de forma consistente y suave
        double sumSq = 0.0;
        for (int i = 0; i < kFreezeLen; ++i)
            sumSq += (double) band0[(size_t) i] * (double) band0[(size_t) i];

        const double curRms = std::sqrt (sumSq / (double) kFreezeLen);
        const float targetRms = 0.36f * (0.72f + 0.28f * frag.energy);
        const float gain = (curRms > 1.0e-8) ? (targetRms / (float) curRms) : 0.0f;

        for (int i = 0; i < kFreezeLen; ++i)
        {
            float v = band0[(size_t) i] * gain;
            if (std::abs (v) > 1.35f)
                v = 1.35f * std::tanh (v / 1.35f);
            band0[(size_t) i] = v;
        }
        for (int k = 0; k < 4; ++k)
            band0[(size_t) (kFreezeLen + k)] = band0[(size_t) k];

        // 4. Generar bandas anti-aliasing fase-coherentes (banda 1 <= 10 kHz, banda 2 <= 4.8 kHz)
        juce::dsp::FFT longFft (kFreezeOrder);
        std::vector<float> specBuf ((size_t) (kFreezeLen * 2), 0.0f);
        std::vector<float> lpWork ((size_t) (kFreezeLen * 2), 0.0f);

        for (int i = 0; i < kFreezeLen; ++i)
            specBuf[(size_t) i] = band0[(size_t) i];
        longFft.performRealOnlyForwardTransform (specBuf.data());

        auto makeBandLimited = [&] (int bandIdx, int maxBin)
        {
            auto& dstBand = audio->bands[(size_t) bandIdx];
            std::fill (lpWork.begin(), lpWork.end(), 0.0f);
            const int rollStart = (int) ((float) maxBin * 0.85f);
            const int rollWidth = std::max (1, maxBin - rollStart);

            for (int b = 1; b <= maxBin; ++b)
            {
                float w = 1.0f;
                if (b > rollStart)
                    w = 0.5f * (1.0f + std::cos (3.14159265359f * (float) (b - rollStart) / (float) rollWidth));
                const float re = specBuf[(size_t) (2 * b)] * w;
                const float im = specBuf[(size_t) (2 * b + 1)] * w;
                lpWork[(size_t) (2 * b)] = re;
                lpWork[(size_t) (2 * b + 1)] = im;
                lpWork[(size_t) (2 * (kFreezeLen - b))] = re;
                lpWork[(size_t) (2 * (kFreezeLen - b) + 1)] = -im;
            }

            longFft.performRealOnlyInverseTransform (lpWork.data());
            const float invN = 1.0f / (float) kFreezeLen;
            for (int i = 0; i < kFreezeLen; ++i)
                dstBand[(size_t) i] = lpWork[(size_t) i] * invN;
            for (int k = 0; k < 4; ++k)
                dstBand[(size_t) (kFreezeLen + k)] = dstBand[(size_t) k];
        };

        makeBandLimited (1, (int) (0.21f * (float) kFreezeLen));
        makeBandLimited (2, (int) (0.10f * (float) kFreezeLen));

        return audio;
    }

    inline BakedNode bakeNode (const Fragment& frag, const TimelineNode& node,
                               const BakedAudio* cachedAudio = nullptr)
    {
        BakedNode out;
        out.timelinePos = node.timelinePos;
        out.level       = node.level;
        out.pitchSemis  = node.pitchSemis;
        out.pitchRatio  = std::exp2 (node.pitchSemis / 12.0f);
        out.noiseAmt    = node.noise;
        out.organicAmt  = node.organic;

        if (cachedAudio != nullptr
            && cachedAudio->cloudIndex == node.cloudIndex
            && std::abs (cachedAudio->straighten - node.straighten) < 1.0e-4f
            && std::abs (cachedAudio->detail - node.detail) < 1.0e-4f)
        {
            // Se reutiliza al instante sin recalcular FFT
        }
        else
        {
            out.audio = bakeAudio (frag, node.cloudIndex, node.straighten, node.detail);
        }
        return out;
    }

    // Almacen de la nube + linea temporal por capa (A y B)
    class FrakmentsStore
    {
    public:
        std::function<void (std::shared_ptr<const Snapshot>)> onSnapshotReady;
        std::function<void (std::shared_ptr<const Snapshot>)> onPreviewStart;
        std::function<void()> onPreviewStop;

        FrakmentsStore()
        {
            resetToDefault();
        }

        void resetToDefault()
        {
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
            TimelineNode temp;
            temp.cloudIndex  = ci;
            temp.timelinePos = 0.5f;
            temp.level       = 1.0f;
            temp.pitchSemis  = 0.0f;
            temp.straighten  = 0.0f;
            temp.detail      = 0.85f;
            temp.noise       = 0.0f;
            temp.organic     = 0.20f;
            temp.colour      = cloud[(size_t) ci].colour;

            auto prevSnap = std::make_shared<Snapshot>();
            BakedNode bn = bakeNode (cloud[(size_t) ci], temp);
            prevSnap->nodes.push_back (std::move (bn));
            onPreviewStart (prevSnap);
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
                n.detail      = 0.85f;
                n.noise       = 0.0f;
                n.organic     = 0.20f;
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
                n.level       = 0.82f + rng.nextFloat() * 0.25f;
                static constexpr float kMusicalPitches[5] = { -12.0f, 0.0f, 0.0f, 0.0f, 12.0f };
                n.pitchSemis  = kMusicalPitches[rng.nextInt (5)];
                n.straighten  = rng.nextFloat() * 0.35f;
                n.detail      = 0.65f + rng.nextFloat() * 0.35f;
                n.noise       = rng.nextFloat() * 0.12f;
                n.organic     = 0.12f + rng.nextFloat() * 0.35f;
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
                                 float detail, float noise, float organic)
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
                  << n.noise << "," << n.organic;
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
                            && prevNode.audio->cloudIndex == ci
                            && std::abs (prevNode.audio->straighten - n.straighten) < 1.0e-4f
                            && std::abs (prevNode.audio->detail - n.detail) < 1.0e-4f)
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
                bn.noiseAmt    = n.noise;
                bn.organicAmt  = n.organic;
                bn.audio       = (reusedAudio != nullptr)
                                     ? reusedAudio
                                     : bakeAudio (cloud[(size_t) ci], ci, n.straighten, n.detail);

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
        juce::String sampleName;
        juce::String samplePath;
        std::shared_ptr<const Snapshot> snapshot;
        std::atomic<uint32_t> uiRev { 1 };
    };

    // Oscilador en tiempo real por voz con crossfade envolvente (G.DECAY) y lectura PaulStretch continua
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
            for (int i = 0; i < kMaxTimelineNodes; ++i)
            {
                const double spread = std::fmod ((double) startPhase01 + (double) i * 0.2731, 1.0);
                nodePhases[(size_t) i] = spread * (double) kFreezeLen;
            }
            nodeGains.fill (0.0f);
            hasInitGains = false;
            orgPhase = (double) startPhase01;
            rngState = 0x9e3779b9u ^ (uint32_t) (startPhase01 * 65535.0f + 1.0f);
            noiseLp = noiseHp = 0.0f;
        }

        float processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                             float decaySec = 0.45f) noexcept
        {
            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0)
                return 0.0f;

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
                const double clampedDec = std::max (0.008, (double) decaySec);
                const double tauIn  = std::clamp (clampedDec * 0.25, 0.008, 0.22);
                const double tauOut = clampedDec * 0.42;
                const float cIn  = (float) (1.0 - std::exp (-1.0 / (tauIn  * sampleRate)));
                const float cOut = (float) (1.0 - std::exp (-1.0 / (tauOut * sampleRate)));

                for (int i = 0; i < count; ++i)
                {
                    const float tg = targetW[(size_t) i];
                    float& g = nodeGains[(size_t) i];
                    const float coef = (tg >= g) ? cIn : cOut;
                    g += (tg - g) * coef;
                }
                for (int i = count; i < kMaxTimelineNodes; ++i)
                    nodeGains[(size_t) i] *= (1.0f - cOut);
            }

            float sumSq = 0.0f;
            for (int i = 0; i < count; ++i)
                sumSq += nodeGains[(size_t) i] * nodeGains[(size_t) i];
            const float gainNorm = (sumSq > 1.0f) ? (1.0f / std::sqrt (sumSq)) : 1.0f;

            // Oscilador organico suave para respiracion del grano congelado
            orgPhase += (0.24 + 0.14 * voiceSeed) / sampleRate;
            if (orgPhase >= 1.0) orgPhase -= 1.0;
            const float orgLfo = 0.5f + 0.5f * std::sin (6.2831853f * (float) orgPhase);

            const auto& nA = nodes[(size_t) idxA];
            const auto& nB = nodes[(size_t) idxB];
            const float orgEff = nA.organicAmt * (1.0f - t) + nB.organicAmt * t;
            const double orgDetune = 1.0 + (double) ((orgLfo - 0.5f) * 0.0042f * orgEff);

            auto sampleCubic = [] (const float* buf, double ph) noexcept -> float
            {
                const int i1 = (int) ph & kFreezeMask;
                const int i0 = (i1 - 1) & kFreezeMask;
                const int i2 = (i1 + 1) & kFreezeMask;
                const int i3 = (i1 + 2) & kFreezeMask;
                const float fr = (float) (ph - std::floor (ph));
                const float y0 = buf[i0];
                const float y1 = buf[i1];
                const float y2 = buf[i2];
                const float y3 = buf[i3];
                const float c0 = y1;
                const float c1 = 0.5f * (y2 - y0);
                const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
                const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                return ((c3 * fr + c2) * fr + c1) * fr + c0;
            };

            auto sampleNode = [&] (int idx, const BakedNode& bn) noexcept -> float
            {
                if (bn.audio == nullptr)
                    return 0.0f;

                const auto& ba = *bn.audio;
                const double stepRaw = (baseDt * (double) bn.pitchRatio * orgDetune * (double) ba.bakedSampleRate)
                                     / (double) std::max (20.0f, ba.refFreqHz);
                const double step = std::clamp (stepRaw, 0.02, 16.0);

                int band = 0;
                if      (step > 2.35) band = 2;
                else if (step > 1.18) band = 1;

                const float* buf = ba.bands[(size_t) band].data();
                double& ph = nodePhases[(size_t) idx];
                float v = sampleCubic (buf, ph);

                if (bn.organicAmt > 0.01f)
                {
                    const double ph2 = ph + (double) kFreezeLen * 0.381966 + (double) (orgLfo * 180.0f * bn.organicAmt);
                    const float v2 = sampleCubic (buf, ph2);
                    const float mix = 0.38f * bn.organicAmt;
                    v = (v + v2 * mix) / std::sqrt (1.0f + mix * mix);
                }

                ph += step;
                if (ph >= (double) kFreezeLen)
                    ph = std::fmod (ph, (double) kFreezeLen);

                return v * bn.level;
            };

            float sig = 0.0f;
            for (int i = 0; i < count; ++i)
            {
                const float g = nodeGains[(size_t) i] * gainNorm;
                if (g > 0.0008f)
                    sig += sampleNode (i, nodes[(size_t) i]) * g;
            }

            const float nAmt = nA.noiseAmt + (nB.noiseAmt - nA.noiseAmt) * t;
            if (nAmt > 0.002f && nA.audio != nullptr)
            {
                const float bA = nA.audio->noiseBright;
                const float bB = (nB.audio != nullptr) ? nB.audio->noiseBright : bA;
                const float nBright = bA + (bB - bA) * t;

                rngState ^= rngState << 13;
                rngState ^= rngState >> 17;
                rngState ^= rngState << 5;
                const float w = (float) (int32_t) rngState * (1.0f / 2147483648.0f);
                const float lpCoeff = 0.04f + 0.55f * nBright;
                noiseLp += (w - noiseLp) * lpCoeff;
                noiseHp += (noiseLp - noiseHp) * (0.005f + 0.06f * nBright);
                const float shapedNoise = noiseLp - noiseHp * (0.65f * nBright);
                sig += shapedNoise * nAmt * 0.18f;
            }

            return sig;
        }

    private:
        double sampleRate = 44100.0;
        std::array<double, kMaxTimelineNodes> nodePhases {};
        std::array<float, kMaxTimelineNodes>  nodeGains {};
        bool hasInitGains = false;
        double orgPhase = 0.0;
        uint32_t rngState = 0x12345678u;
        float noiseLp = 0.0f, noiseHp = 0.0f;
    };

    // Reproductor de escucha previa al pulsar sobre los circulos de la nube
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

                const float s = osc.processSample (snapPtr, 0.5f, c4Dt, 0.35, 0.25f) * gain * 0.38f;
                outL[i] += s;
                if (outR != nullptr)
                    outR[i] += s;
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
