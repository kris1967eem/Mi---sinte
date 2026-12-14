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
    inline constexpr int kFftOrder         = 12;          // 4096 pts (~10.7 Hz/bin @ 44.1 kHz)
    inline constexpr int kFftSize          = 1 << kFftOrder;
    inline constexpr int kTableSize        = 2048;        // 1 ciclo puro: afinacion exacta y cero metralleta
    inline constexpr int kTableMask        = kTableSize - 1;
    inline constexpr int kNumOctaveBands   = 7;
    inline constexpr int kNumHarmonics     = 64;
    inline constexpr int kMaxCloudFrags    = 36;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kNumNoiseBands    = 16;
    inline constexpr int kEnvBands         = 64;

    struct Fragment
    {
        int id = 0;
        juce::Colour colour { 0xff2ee6a6 };
        float cloudX = 0.5f;
        float cloudY = 0.5f;
        float sourcePos01 = 0.0f;
        float brightness = 0.5f;
        float noisiness = 0.12f;
        float energy = 0.7f;
        float detectedHz = 261.6256f;
        float clarity = 0.5f;
        float oddEven = 0.5f;

        // Perfil armonico puro (1..64) extraido de la envolvente espectral/formante del audio real
        std::array<float, kNumHarmonics> harmMag {};
        std::array<float, kNumNoiseBands> noiseEnv {};
    };

    struct TimelineNode
    {
        int cloudIndex = 0;
        float timelinePos = 0.0f;  // 0..1
        float level = 1.0f;        // 0..1.5
        float pitchSemis = 0.0f;   // -24..+24
        float straighten = 0.0f;   // 0..1 (0 = timbre fiel del sample, 1 = onda limpia regularizada)
        float detail = 0.85f;      // 0..1
        float noise = 0.0f;        // 0..1
        float organic = 0.20f;     // 0..1
        juce::Colour colour { 0xff2ee6a6 };
    };

    struct BakedNode
    {
        float timelinePos = 0.0f;
        float level = 1.0f;
        float pitchSemis = 0.0f;
        float pitchRatio = 1.0f;
        float straighten = 0.0f;
        float detail = 0.85f;
        float noiseAmt = 0.0f;
        float organicAmt = 0.20f;
        float noiseBright = 0.5f;
        float noiseWarmth = 0.5f;

        // Tablas por banda de octava (+1 muestra de cierre circular) para cero aliasing
        std::array<std::array<float, kTableSize + 1>, kNumOctaveBands> tableA {};
        std::array<std::array<float, kTableSize + 1>, kNumOctaveBands> tableB {};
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

    namespace detail_dsp
    {
        inline std::pair<float, float> estimatePitchYIN (const float* mono, int count, double sr)
        {
            const int win = std::min (count, 2048);
            const int half = win / 2;
            if (half < 64)
                return { 261.6256f, 0.0f };

            const int minTau = std::max (8, (int) std::floor (sr / 1000.0));
            const int maxTau = std::min (half - 2, (int) std::ceil (sr / 50.0));
            if (maxTau <= minTau + 2)
                return { 261.6256f, 0.0f };

            std::vector<float> diff ((size_t) (maxTau + 1), 0.0f);
            std::vector<float> cmnd ((size_t) (maxTau + 1), 1.0f);

            double runningSum = 0.0;
            for (int tau = 1; tau <= maxTau; ++tau)
            {
                double acc = 0.0;
                for (int j = 0; j < half; ++j)
                {
                    const double d = (double) mono[j] - (double) mono[j + tau];
                    acc += d * d;
                }
                diff[(size_t) tau] = (float) acc;
                runningSum += acc;
                cmnd[(size_t) tau] = (runningSum > 1.0e-12)
                    ? (float) (acc * (double) tau / runningSum)
                    : 1.0f;
            }

            int bestTau = -1;
            float bestVal = 1.0f;
            for (int tau = minTau; tau <= maxTau - 1; ++tau)
            {
                if (cmnd[(size_t) tau] < 0.25f)
                {
                    while (tau + 1 <= maxTau && cmnd[(size_t) (tau + 1)] < cmnd[(size_t) tau])
                        ++tau;
                    bestTau = tau;
                    bestVal = cmnd[(size_t) tau];
                    break;
                }
            }

            if (bestTau < 0)
            {
                for (int tau = minTau; tau <= maxTau; ++tau)
                {
                    if (cmnd[(size_t) tau] < bestVal)
                    {
                        bestVal = cmnd[(size_t) tau];
                        bestTau = tau;
                    }
                }
            }

            if (bestTau < minTau)
                return { 261.6256f, 0.0f };

            float refinedTau = (float) bestTau;
            if (bestTau > minTau && bestTau < maxTau)
            {
                const float s0 = cmnd[(size_t) (bestTau - 1)];
                const float s1 = cmnd[(size_t) bestTau];
                const float s2 = cmnd[(size_t) (bestTau + 1)];
                const float denom = 2.0f * (2.0f * s1 - s2 - s0);
                if (std::abs (denom) > 1.0e-6f)
                    refinedTau += std::clamp ((s2 - s0) / denom, -0.5f, 0.5f);
            }

            const float hz = (float) (sr / std::max (4.0, (double) refinedTau));
            const float clarity = std::clamp (1.0f - bestVal, 0.0f, 1.0f);
            return { std::clamp (hz, 50.0f, 1000.0f), clarity };
        }

        // Relajacion espacial proporcional a la relacion de aspecto de la nube (~3:1)
        inline void separateCloudOrbs (std::vector<Fragment>& cloud)
        {
            const int count = (int) cloud.size();
            if (count <= 1)
                return;

            constexpr float aspectX = 3.1f;
            const float minDist = (count > 24) ? 0.225f : 0.26f;

            for (int iter = 0; iter < 32; ++iter)
            {
                for (int i = 0; i < count; ++i)
                {
                    for (int j = i + 1; j < count; ++j)
                    {
                        float dx = (cloud[(size_t) j].cloudX - cloud[(size_t) i].cloudX) * aspectX;
                        float dy = (cloud[(size_t) j].cloudY - cloud[(size_t) i].cloudY);
                        float d2 = dx * dx + dy * dy;

                        if (d2 < 1.0e-6f)
                        {
                            dx = 0.04f * std::cos ((float) (i + j) * 1.7f);
                            dy = 0.04f * std::sin ((float) (i + j) * 2.3f);
                            d2 = dx * dx + dy * dy;
                        }

                        const float dist = std::sqrt (d2);
                        if (dist < minDist)
                        {
                            const float push = 0.5f * (minDist - dist) / dist;
                            const float px = (dx * push) / aspectX;
                            const float py = dy * push;

                            cloud[(size_t) i].cloudX = std::clamp (cloud[(size_t) i].cloudX - px, 0.055f, 0.945f);
                            cloud[(size_t) i].cloudY = std::clamp (cloud[(size_t) i].cloudY - py, 0.145f, 0.855f);
                            cloud[(size_t) j].cloudX = std::clamp (cloud[(size_t) j].cloudX + px, 0.055f, 0.945f);
                            cloud[(size_t) j].cloudY = std::clamp (cloud[(size_t) j].cloudY + py, 0.145f, 0.855f);
                        }
                    }
                }
            }
        }
    }

    // Genera una nube de fabrica rica, variada y limpia para que FRAKMENTS suene musical desde el primer segundo
    inline std::vector<Fragment> createDefaultCloud()
    {
        std::vector<Fragment> cloud;
        cloud.reserve (20);

        struct PresetSpec { float bright; float noise; float oddMix; float formantHz; float formantAmt; float hue; };
        static constexpr PresetSpec kSpecs[20] =
        {
            { 0.10f, 0.03f, 0.25f,  260.0f, 0.35f, 0.01f }, // Deep Red Sub
            { 0.18f, 0.04f, 0.45f,  420.0f, 0.50f, 0.06f }, // Burnt Orange Cello
            { 0.26f, 0.06f, 0.65f,  580.0f, 0.65f, 0.10f }, // Amber Brass
            { 0.34f, 0.03f, 0.35f,  740.0f, 0.55f, 0.14f }, // Warm Gold Choir
            { 0.42f, 0.08f, 0.80f,  920.0f, 0.45f, 0.21f }, // Chartreuse Reed
            { 0.48f, 0.05f, 0.50f, 1100.0f, 0.60f, 0.30f }, // Emerald Pad
            { 0.54f, 0.10f, 0.72f, 1350.0f, 0.50f, 0.38f }, // Jade String
            { 0.60f, 0.04f, 0.40f, 1600.0f, 0.68f, 0.44f }, // Mint Vocal
            { 0.66f, 0.09f, 0.55f, 1950.0f, 0.55f, 0.49f }, // Turquoise Glass
            { 0.72f, 0.12f, 0.85f, 2250.0f, 0.42f, 0.54f }, // Cyan Shimmer
            { 0.78f, 0.16f, 0.60f, 2600.0f, 0.50f, 0.59f }, // Sky Air
            { 0.84f, 0.05f, 0.35f, 3000.0f, 0.72f, 0.64f }, // Cobalt Bell
            { 0.89f, 0.08f, 0.75f, 1500.0f, 0.62f, 0.69f }, // Royal Indigo
            { 0.75f, 0.04f, 0.48f, 1150.0f, 0.78f, 0.75f }, // Violet Organ
            { 0.63f, 0.11f, 0.68f,  860.0f, 0.65f, 0.80f }, // Orchid Formant
            { 0.50f, 0.14f, 0.52f, 1800.0f, 0.52f, 0.86f }, // Magenta Silk
            { 0.40f, 0.18f, 0.42f,  680.0f, 0.60f, 0.91f }, // Rose Breath
            { 0.30f, 0.07f, 0.88f,  520.0f, 0.45f, 0.95f }, // Crimson Hollow
            { 0.82f, 0.03f, 0.22f, 2800.0f, 0.80f, 0.51f }, // Crystal Harmonic
            { 0.22f, 0.05f, 0.62f,  340.0f, 0.55f, 0.04f }  // Terracotta Warm
        };

        for (int i = 0; i < 20; ++i)
        {
            const auto& sp = kSpecs[i];
            Fragment f;
            f.id = i;
            f.brightness = sp.bright;
            f.noisiness  = sp.noise;
            f.energy     = 0.78f;
            f.sourcePos01 = (float) i / 19.0f;
            f.oddEven    = sp.oddMix;
            f.clarity    = 0.92f;
            f.detectedHz = 130.8128f;
            f.cloudX = 0.07f + 0.86f * f.sourcePos01;
            f.cloudY = 0.16f + 0.68f * (1.0f - sp.bright);
            f.colour = juce::Colour::fromHSV (sp.hue, 0.84f, 0.94f, 1.0f);

            const float roll = 0.72f + (1.0f - sp.bright) * 1.85f;
            const float refF0 = 130.8128f;
            float maxH = 1.0e-5f;

            for (int h = 1; h <= kNumHarmonics; ++h)
            {
                const bool isOdd = (h & 1) == 1;
                const float oddW = isOdd ? 1.0f : (1.0f - 0.68f * sp.oddMix);
                const float hz = (float) h * refF0;
                const float logD = std::log2 (std::max (40.0f, hz) / sp.formantHz);
                const float formant = 1.0f + sp.formantAmt * 2.2f * std::exp (-logD * logD * 2.4f);
                const float taper = (h > 40) ? std::max (0.0f, 1.0f - (float) (h - 40) / 24.0f) : 1.0f;
                const float m = std::pow ((float) h, -roll) * oddW * formant * taper;
                f.harmMag[(size_t) (h - 1)] = m;
                maxH = std::max (maxH, m);
            }
            for (auto& m : f.harmMag)
                m /= maxH;

            for (int b = 0; b < kNumNoiseBands; ++b)
            {
                const float bn = (float) b / (float) (kNumNoiseBands - 1);
                const float d = bn - sp.bright;
                f.noiseEnv[(size_t) b] = std::exp (-d * d * 4.5f) * (0.35f + 0.65f * sp.noise);
            }
            cloud.push_back (f);
        }

        detail_dsp::separateCloudOrbs (cloud);
        return cloud;
    }

    // Analiza TODO el audio cargado (de 0% a 100%) y extrae hasta 36 fragmentos espectrales limpios
    inline std::vector<Fragment> analyzeSampleToCloud (const SamplerData& data)
    {
        if (data.numSamples < 256)
            return {};

        const int totalSamples = data.numSamples;
        const double sr = (data.sampleRate > 0.0) ? data.sampleRate : 44100.0;

        auto readMono = [&] (int idx) noexcept -> float
        {
            const int ci = std::clamp (idx, 0, totalSamples - 1);
            float s = data.ch0[(size_t) ci];
            if (data.numChannels > 1)
                s = 0.5f * (s + data.ch1[(size_t) ci]);
            return s;
        };

        // 1. Escaneamos 120 puntos distribuidos por TODA la muestra
        constexpr int kScanSteps = 120;
        const int evalLen = std::min (totalSamples, 2048);
        const int maxCenter = std::max (0, totalSamples - 1);

        struct Candidate { int center; float rms; };
        std::vector<Candidate> candidates;
        candidates.reserve (kScanSteps);
        float maxRms = 0.0f;

        for (int c = 0; c < kScanSteps; ++c)
        {
            const int center = (int) ((double) c / (double) (kScanSteps - 1) * (double) maxCenter);
            const int start = std::clamp (center - evalLen / 2, 0, std::max (0, totalSamples - evalLen));
            double acc = 0.0;
            for (int i = 0; i < evalLen; i += 2)
            {
                const float s = readMono (start + i);
                acc += (double) s * (double) s;
            }
            const float rms = (float) std::sqrt (acc / (double) std::max (1, evalLen / 2));
            maxRms = std::max (maxRms, rms);
            candidates.push_back ({ center, rms });
        }

        if (maxRms < 1.0e-5f)
            return {};

        // Umbral bajo (1.5%) para abarcar también colas, intros y partes suaves de toda la muestra
        std::vector<int> activeCenters;
        const float thresh = maxRms * 0.015f;
        for (const auto& cand : candidates)
        {
            if (cand.rms >= thresh)
                activeCenters.push_back (cand.center);
        }
        if (activeCenters.empty())
            activeCenters.push_back (maxCenter / 2);

        const int targetCount = std::min (kMaxCloudFrags, std::max (1, (int) activeCenters.size()));
        std::vector<int> selectedCenters;
        selectedCenters.reserve ((size_t) targetCount);
        for (int i = 0; i < targetCount; ++i)
        {
            const int idx = (targetCount == 1) ? 0
                : (int) std::round ((double) i / (double) (targetCount - 1) * (double) (activeCenters.size() - 1));
            selectedCenters.push_back (activeCenters[(size_t) idx]);
        }

        juce::dsp::FFT fft (kFftOrder);
        std::vector<float> fftData ((size_t) (kFftSize * 2), 0.0f);
        std::vector<float> hann ((size_t) kFftSize, 0.0f);
        double hannSum = 0.0;
        for (int i = 0; i < kFftSize; ++i)
        {
            const float w = 0.5f * (1.0f - std::cos (6.28318530718f * (float) i / (float) (kFftSize - 1)));
            hann[(size_t) i] = w;
            hannSum += (double) w;
        }
        const float fftScale = 2.0f / (float) std::max (1.0, hannSum);

        const int numBins = kFftSize / 2;
        const float binHz = (float) (sr / (double) kFftSize);

        std::vector<float> avgMag ((size_t) numBins, 0.0f);
        std::vector<float> rawSpecEnv ((size_t) kEnvBands, 0.0f);
        std::vector<float> smoothSpecEnv ((size_t) kEnvBands, 0.0f);
        std::vector<float> pitchSlice (2048, 0.0f);

        auto evalEnvAtHz = [&] (float hz) -> float
        {
            const float norm = std::log2 (std::clamp (hz, 45.0f, 16000.0f) / 45.0f)
                             / std::log2 (16000.0f / 45.0f);
            const float pos = norm * (float) (kEnvBands - 1);
            const int i0 = std::clamp ((int) std::floor (pos), 0, kEnvBands - 2);
            const float fr = std::clamp (pos - (float) i0, 0.0f, 1.0f);
            return smoothSpecEnv[(size_t) i0] + (smoothSpecEnv[(size_t) (i0 + 1)] - smoothSpecEnv[(size_t) i0]) * fr;
        };

        std::vector<Fragment> cloud;
        cloud.reserve (selectedCenters.size());

        for (int fi = 0; fi < (int) selectedCenters.size(); ++fi)
        {
            const int center = selectedCenters[(size_t) fi];
            std::fill (avgMag.begin(), avgMag.end(), 0.0f);

            // Promediamos 3 ventanas solapadas (-2048, 0, +2048) alrededor del punto elegido
            static constexpr int kFrameOffsets[3] = { -2048, 0, 2048 };
            double energyAcc = 0.0;

            for (int fIdx = 0; fIdx < 3; ++fIdx)
            {
                const int st = std::clamp (center + kFrameOffsets[fIdx] - kFftSize / 2,
                                           0, std::max (0, totalSamples - kFftSize));
                std::fill (fftData.begin(), fftData.end(), 0.0f);
                const int copyLen = std::min (kFftSize, totalSamples - st);
                for (int i = 0; i < copyLen; ++i)
                {
                    const float s = readMono (st + i);
                    if (fIdx == 1)
                        energyAcc += (double) s * (double) s;
                    fftData[(size_t) i] = s * hann[(size_t) i];
                }

                fft.performRealOnlyForwardTransform (fftData.data());

                for (int b = 1; b < numBins; ++b)
                {
                    const float re = fftData[(size_t) (2 * b)];
                    const float im = fftData[(size_t) (2 * b + 1)];
                    avgMag[(size_t) b] += std::hypot (re, im) * fftScale;
                }
            }

            for (int b = 1; b < numBins; ++b)
                avgMag[(size_t) b] *= (1.0f / 3.0f);

            // Deteccion YIN en ventana central de 2048 muestras (solo para muestrear bien el espectro tonal)
            const int pLen = std::min (2048, totalSamples);
            const int pStart = std::clamp (center - pLen / 2, 0, std::max (0, totalSamples - pLen));
            for (int i = 0; i < pLen; ++i)
                pitchSlice[(size_t) i] = readMono (pStart + i);

            const auto [detHz, clarity] = detail_dsp::estimatePitchYIN (pitchSlice.data(), pLen, sr);

            // Calculo de centroide, flatness y energia en bandas graves/agudas
            double sumMag = 0.0, weightedLogF = 0.0, logSum = 0.0, linSum = 0.0;
            double lowE = 0.0, midE = 0.0;
            int flatCount = 0;
            for (int b = 2; b < numBins; ++b)
            {
                const float hz = (float) b * binHz;
                if (hz < 45.0f || hz > 16000.0f)
                    continue;

                const float m = avgMag[(size_t) b];
                const double logF = std::log2 ((double) hz / 45.0) / std::log2 (16000.0 / 45.0);
                sumMag += (double) m;
                weightedLogF += logF * (double) m;
                linSum += (double) m + 1.0e-7;
                logSum += std::log ((double) m + 1.0e-7);
                ++flatCount;

                if (hz < 500.0f) lowE += (double) m;
                else if (hz < 3000.0f) midE += (double) m;
            }

            const float brightness = (sumMag > 1.0e-8)
                ? std::clamp ((float) (weightedLogF / sumMag), 0.0f, 1.0f)
                : 0.5f;
            const float geoMean = (flatCount > 0) ? (float) std::exp (logSum / (double) flatCount) : 0.0f;
            const float ariMean = (flatCount > 0) ? (float) (linSum / (double) flatCount) : 1.0f;
            const float flatness = (ariMean > 1.0e-8f) ? std::clamp (geoMean / ariMean, 0.0f, 1.0f) : 0.15f;

            // Envolvente espectral logaritmica suave en 64 bandas (45 Hz .. 16 kHz)
            for (int eb = 0; eb < kEnvBands; ++eb)
            {
                const float norm = (float) eb / (float) (kEnvBands - 1);
                const float fc = 45.0f * std::pow (16000.0f / 45.0f, norm);
                const float fLo = fc * 0.86f;
                const float fHi = fc * 1.16f;
                const int b0 = std::clamp ((int) std::floor (fLo / binHz), 1, numBins - 1);
                const int b1 = std::clamp ((int) std::ceil  (fHi / binHz), b0, numBins - 1);

                float peakB = 0.0f;
                double meanB = 0.0;
                for (int b = b0; b <= b1; ++b)
                {
                    peakB = std::max (peakB, avgMag[(size_t) b]);
                    meanB += (double) avgMag[(size_t) b];
                }
                const float avgB = (float) (meanB / (double) std::max (1, b1 - b0 + 1));
                rawSpecEnv[(size_t) eb] = 0.60f * avgB + 0.40f * peakB;
            }

            for (int eb = 0; eb < kEnvBands; ++eb)
            {
                const float prev = rawSpecEnv[(size_t) std::max (0, eb - 1)];
                const float curr = rawSpecEnv[(size_t) eb];
                const float next = rawSpecEnv[(size_t) std::min (kEnvBands - 1, eb + 1)];
                smoothSpecEnv[(size_t) eb] = 0.22f * prev + 0.56f * curr + 0.22f * next;
            }

            Fragment frag;
            frag.id          = fi;
            frag.sourcePos01 = (float) center / (float) std::max (1, totalSamples - 1);
            frag.brightness  = brightness;
            frag.noisiness   = std::clamp (flatness * 1.35f, 0.03f, 0.85f);
            frag.energy      = std::clamp ((float) std::sqrt (energyAcc / (double) kFftSize) / std::max (1.0e-4f, maxRms), 0.15f, 1.0f);
            frag.detectedHz  = detHz;
            frag.clarity     = clarity;

            // Extraemos los 64 armonicos puros combinando picos armonicos (si es tonal) y envolvente espectral suave
            const bool isTonal = (clarity >= 0.45f);
            const float refF0 = isTonal
                ? std::clamp (detHz, 65.0f, 520.0f)
                : (95.0f + brightness * 115.0f);

            const float tonalWeight = isTonal ? std::clamp ((clarity - 0.40f) * 1.5f, 0.0f, 0.72f) : 0.0f;

            double oddSum = 0.0, evenSum = 0.0;
            float maxH = 1.0e-6f;

            for (int h = 1; h <= kNumHarmonics; ++h)
            {
                const float fTarget = (float) h * refF0;
                float ampEnv = evalEnvAtHz (fTarget);
                float ampHarm = ampEnv;

                if (tonalWeight > 0.01f && fTarget < (float) (0.44 * sr))
                {
                    const int b0 = std::clamp ((int) std::floor ((fTarget * 0.93f) / binHz), 1, numBins - 1);
                    const int b1 = std::clamp ((int) std::ceil  ((fTarget * 1.07f) / binHz), b0, numBins - 1);
                    float localPeak = 0.0f;
                    for (int b = b0; b <= b1; ++b)
                        localPeak = std::max (localPeak, avgMag[(size_t) b]);
                    ampHarm = localPeak;
                }

                float combined = ampEnv * (1.0f - tonalWeight) + ampHarm * tonalWeight;

                // Caida suave por encima del armonico 34 para evitar zumbido agudo metalico
                if (h > 34)
                {
                    const float rollT = (float) (h - 34) / (float) (kNumHarmonics - 34);
                    combined *= std::max (0.0f, 1.0f - rollT * rollT);
                }

                frag.harmMag[(size_t) (h - 1)] = combined;
                maxH = std::max (maxH, combined);

                if (h <= 16)
                {
                    if ((h & 1) == 1) oddSum  += (double) combined;
                    else              evenSum += (double) combined;
                }
            }

            // Acondicionamiento antimetálico: suavizar picos estrechos aislados y anclar calidez de fundamental
            for (auto& m : frag.harmMag)
                m /= maxH;

            std::array<float, kNumHarmonics> conditioned = frag.harmMag;
            for (int h = 1; h < kNumHarmonics - 1; ++h)
            {
                const float nb = 0.5f * (frag.harmMag[(size_t) (h - 1)] + frag.harmMag[(size_t) (h + 1)]);
                conditioned[(size_t) h] = 0.62f * frag.harmMag[(size_t) h] + 0.38f * nb;
            }
            if (lowE + midE > 1.0e-6)
                conditioned[0] = std::max (conditioned[0], 0.28f);
            frag.harmMag = conditioned;

            // Normalizacion final de energia RMS armonica
            float finalMax = 1.0e-5f;
            for (float m : frag.harmMag) finalMax = std::max (finalMax, m);
            for (float& m : frag.harmMag) m /= finalMax;

            const double oeTot = oddSum + evenSum;
            frag.oddEven = (oeTot > 1.0e-7) ? std::clamp ((float) (oddSum / oeTot), 0.1f, 0.9f) : 0.5f;

            // Envolvente de ruido real en 16 bandas logaritmicas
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

            cloud.push_back (frag);
        }

        // 2. Normalizar brillo y distribuir coordenadas + paleta arcoiris completa para diferenciar bien cada grano
        float minB = 1.0f, maxB = 0.0f;
        for (const auto& f : cloud)
        {
            minB = std::min (minB, f.brightness);
            maxB = std::max (maxB, f.brightness);
        }
        const float spanB = std::max (0.04f, maxB - minB);

        for (int i = 0; i < (int) cloud.size(); ++i)
        {
            auto& f = cloud[(size_t) i];
            const float normB = std::clamp ((f.brightness - minB) / spanB, 0.0f, 1.0f);

            // Mezcla de brillo normalizado + posicion temporal + reparto aureo para paleta rica tipo Abyss
            const float hue = std::fmod (0.02f + normB * 0.58f + f.sourcePos01 * 0.28f
                                         + std::fmod ((float) i * 0.381966f, 0.14f), 1.0f);
            const float sat = std::clamp (0.80f + 0.16f * (1.0f - f.noisiness), 0.72f, 0.96f);
            const float val = std::clamp (0.76f + 0.24f * f.energy, 0.74f, 1.0f);
            f.colour = juce::Colour::fromHSV (hue, sat, val, 1.0f);

            const float spreadX = 0.045f * (f.oddEven - 0.5f);
            const float spreadY = 0.12f * std::sin ((float) i * 2.39996f);
            f.cloudX = std::clamp (0.07f + 0.86f * f.sourcePos01 + spreadX, 0.06f, 0.94f);
            f.cloudY = std::clamp (0.16f + 0.68f * (1.0f - normB) + spreadY, 0.15f, 0.85f);
        }

        detail_dsp::separateCloudOrbs (cloud);
        return cloud;
    }

    // Construye las 7 bandas anti-aliasing limpias para un nodo (fuera del hilo de audio)
    inline void bakeNode (const Fragment& frag, const TimelineNode& node, BakedNode& out)
    {
        out.timelinePos = node.timelinePos;
        out.level       = node.level;
        out.pitchSemis  = node.pitchSemis;
        out.pitchRatio  = std::exp2 (node.pitchSemis / 12.0f);
        out.straighten  = node.straighten;
        out.detail      = node.detail;
        out.noiseAmt    = node.noise;
        out.organicAmt  = node.organic;

        double lowN = 0.0, highN = 0.0;
        for (int b = 0; b < kNumNoiseBands; ++b)
        {
            if (b < kNumNoiseBands / 2) lowN  += (double) frag.noiseEnv[(size_t) b];
            else                        highN += (double) frag.noiseEnv[(size_t) b];
        }
        const double totN = std::max (1.0e-5, lowN + highN);
        out.noiseBright = std::clamp ((float) (highN / totN) * (0.45f + 0.75f * node.detail), 0.08f, 0.96f);
        out.noiseWarmth = std::clamp ((float) (lowN  / totN), 0.10f, 0.95f);

        // Maximos armonicos permitidos por banda de octava para cero aliasing
        static constexpr int kMaxHarmForBand[kNumOctaveBands] = { 64, 48, 32, 16, 8, 4, 2 };
        static constexpr double kTwoPiOverN = 6.283185307179586 / (double) kTableSize;

        const float straightSlope = 0.72f + (1.0f - node.detail) * 1.35f;
        const float detailPower   = (1.0f - node.detail) * 1.95f;
        const float detailBoost   = (node.detail > 0.85f) ? (node.detail - 0.85f) * 1.2f : 0.0f;

        std::array<float, kTableSize> baseA {}, baseB {};

        for (int band = 0; band < kNumOctaveBands; ++band)
        {
            std::fill (baseA.begin(), baseA.end(), 0.0f);
            std::fill (baseB.begin(), baseB.end(), 0.0f);

            const int maxHarm = std::min (kNumHarmonics, kMaxHarmForBand[band]);

            for (int h = 1; h <= maxHarm; ++h)
            {
                const float naturalMag  = std::max (0.0f, frag.harmMag[(size_t) (h - 1)]);
                const float straightMag = std::pow ((float) h, -straightSlope);
                float amp = naturalMag + (straightMag - naturalMag) * node.straighten;

                // Detail suaviza armonicos altos o realza presencia/formantes
                amp /= std::pow ((float) h, detailPower);
                if (detailBoost > 0.0f && h >= 3 && h <= 24)
                    amp *= (1.0f + detailBoost * 0.45f);

                // Ventana de transicion suave cerca del limite de cada banda para cero saltos entre octavas
                if (h > (maxHarm * 3) / 4 && maxHarm > 4)
                {
                    const float edge = (float) (maxHarm - h) / (float) std::max (1, maxHarm - (maxHarm * 3) / 4);
                    amp *= std::clamp (edge, 0.0f, 1.0f);
                }

                if (amp < 1.0e-5f)
                    continue;

                // Fase musical de Schroeder: sonido calido, denso y cero zumbido metalico
                const double schroederPh = juce::MathConstants<double>::pi * (double) h * (double) (h + 1) / 48.0;
                const double phA = schroederPh * (1.0 - 0.65 * (double) node.straighten);
                const double phB = phA + ((h & 1) ? 0.62 : -0.62) * (0.35 + 0.65 * (double) node.organic);
                const float ampB = amp * (1.0f + ((h & 1) ? 0.14f : -0.14f) * node.organic);

                const double step = kTwoPiOverN * (double) h;
                for (int s = 0; s < kTableSize; ++s)
                {
                    const double arg = step * (double) s;
                    baseA[(size_t) s] += amp  * (float) std::sin (arg + phA);
                    baseB[(size_t) s] += ampB * (float) std::sin (arg + phB);
                }
            }

            double rmsA = 0.0, rmsB = 0.0;
            for (int s = 0; s < kTableSize; ++s)
            {
                rmsA += (double) baseA[(size_t) s] * (double) baseA[(size_t) s];
                rmsB += (double) baseB[(size_t) s] * (double) baseB[(size_t) s];
            }

            if (rmsA < 1.0e-8)
            {
                for (int s = 0; s < kTableSize; ++s)
                {
                    const float v = (float) std::sin (kTwoPiOverN * (double) s);
                    baseA[(size_t) s] = v;
                    baseB[(size_t) s] = v;
                }
                rmsA = rmsB = (double) kTableSize * 0.5;
            }

            const float normA = 0.34f / (float) std::sqrt (rmsA / (double) kTableSize);
            const float normB = 0.34f / (float) std::sqrt (std::max (1.0e-8, rmsB) / (double) kTableSize);

            for (int s = 0; s < kTableSize; ++s)
            {
                out.tableA[(size_t) band][(size_t) s] = std::clamp (baseA[(size_t) s] * normA, -1.5f, 1.5f);
                out.tableB[(size_t) band][(size_t) s] = std::clamp (baseB[(size_t) s] * normB, -1.5f, 1.5f);
            }
            out.tableA[(size_t) band][(size_t) kTableSize] = out.tableA[(size_t) band][0];
            out.tableB[(size_t) band][(size_t) kTableSize] = out.tableB[(size_t) band][0];
        }
    }

    // Oscilador en tiempo real por voz de unison (bajo consumo de CPU y crossfade suave entre granos)
    class FrakmentsOscillator
    {
    public:
        void prepare (double sr)
        {
            sampleRate = (sr > 0.0) ? sr : 44100.0;
            reset (0.0f);
        }

        void reset (float startPhase01)
        {
            nodePhases.fill ((double) startPhase01);
            chorusPhases.fill ((double) startPhase01 * 0.7 + 0.17);
            nodeGains.fill (0.0f);
            hasInitGains = false;
            orgPhase = (double) startPhase01;
            rngState = 0x9e3779b9u ^ (uint32_t) (startPhase01 * 65535.0f + 1.0f);
            noiseLp = noiseHp = 0.0f;
        }

        float processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed, float decaySec = 0.45f) noexcept
        {
            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0)
                return 0.0f;

            const auto& nodes = snap->nodes;
            const int count = std::min (kMaxTimelineNodes, (int) nodes.size());

            // 1. Pesos espaciales objetivo segun el cursor pos01
            std::array<float, kMaxTimelineNodes> targetW {};
            int idxA = 0, idxB = 0;
            float t = 0.0f;

            if (count == 1 || pos01 <= nodes[0].timelinePos)
            {
                targetW[0] = 1.0f;
            }
            else if (pos01 >= nodes[(size_t) (count - 1)].timelinePos)
            {
                idxA = idxB = count - 1;
                targetW[(size_t) idxA] = 1.0f;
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
                        targetW[(size_t) idxA] = std::cos (t * 1.5707963f);
                        targetW[(size_t) idxB] = std::sin (t * 1.5707963f);
                        break;
                    }
                }
            }

            // 2. Envolvente de crossfade / G.DECAY: entrada suave sin clic y cola controlada al salir de cada grano
            if (! hasInitGains)
            {
                for (int i = 0; i < count; ++i)
                    nodeGains[(size_t) i] = targetW[(size_t) i];
                hasInitGains = true;
            }

            const float safeDecay = std::max (0.01f, decaySec);
            const float attCoeff  = 1.0f - std::exp (-1.0f / (float) (0.014 * sampleRate));
            const float decCoeff  = 1.0f - std::exp (-3.0f / (float) ((double) safeDecay * sampleRate));

            // Movimiento organico lento y vivo
            orgPhase += (0.24 + 0.14 * voiceSeed) / sampleRate;
            if (orgPhase >= 1.0) orgPhase -= 1.0;
            const float orgLfo = 0.5f + 0.5f * (float) std::sin (6.28318530718 * orgPhase);

            float sig = 0.0f;
            float sumSq = 0.0f;
            float activeNoiseAmt = 0.0f;
            float activeNoiseBright = 0.0f;
            float activeGainSum = 0.0f;

            for (int i = 0; i < count; ++i)
            {
                float& g = nodeGains[(size_t) i];
                const float tw = targetW[(size_t) i];
                g += (tw - g) * ((tw >= g) ? attCoeff : decCoeff);

                if (g < 0.0005f)
                    continue;

                const auto& bn = nodes[(size_t) i];
                const double dtBase = baseDt * (double) bn.pitchRatio;
                const double dtTone = std::min (0.45, dtBase * (1.0 + (double) ((orgLfo - 0.5f) * 0.0028f * bn.organicAmt)));

                // Elegimos banda anti-aliasing segun la frecuencia reproducida
                const float maxHarm = (float) (0.42 / std::max (1.0e-5, dtTone));
                int band = kNumOctaveBands - 1;
                if      (maxHarm >= 48.0f) band = 0;
                else if (maxHarm >= 32.0f) band = 1;
                else if (maxHarm >= 16.0f) band = 2;
                else if (maxHarm >= 8.0f)  band = 3;
                else if (maxHarm >= 4.0f)  band = 4;
                else if (maxHarm >= 2.0f)  band = 5;

                const auto& tA = bn.tableA[(size_t) band];
                const auto& tB = bn.tableB[(size_t) band];

                double& ph = nodePhases[(size_t) i];
                const double pIdx = ph * (double) kTableSize;
                const int i0 = (int) pIdx & kTableMask;
                const float fr = (float) (pIdx - (double) i0);

                const float vA = tA[(size_t) i0] + (tA[(size_t) (i0 + 1)] - tA[(size_t) i0]) * fr;
                const float vB = tB[(size_t) i0] + (tB[(size_t) (i0 + 1)] - tB[(size_t) i0]) * fr;

                ph += dtTone;
                if (ph >= 1.0) ph -= std::floor (ph);

                const float orgMix = orgLfo * bn.organicAmt;
                float nodeSig = vA + (vB - vA) * orgMix;

                // Micro-tap coral organico secundario para calidez liquida tipo Abyss sin efecto metralleta
                if (bn.organicAmt > 0.03f)
                {
                    double& cph = chorusPhases[(size_t) i];
                    const double dtChorus = std::min (0.45, dtBase * (1.0 - (double) (0.0038f * bn.organicAmt)));
                    const double cpIdx = cph * (double) kTableSize;
                    const int ci0 = (int) cpIdx & kTableMask;
                    const float cfr = (float) (cpIdx - (double) ci0);
                    const float cv = tB[(size_t) ci0] + (tB[(size_t) (ci0 + 1)] - tB[(size_t) ci0]) * cfr;

                    cph += dtChorus;
                    if (cph >= 1.0) cph -= std::floor (cph);

                    nodeSig = nodeSig * (1.0f - 0.25f * bn.organicAmt) + cv * (0.28f * bn.organicAmt);
                }

                const float weight = g * bn.level;
                sig += nodeSig * weight;
                sumSq += g * g;
                activeNoiseAmt += bn.noiseAmt * g;
                activeNoiseBright += bn.noiseBright * g;
                activeGainSum += g;
            }

            // Normalizacion equal-power en solapamientos largos para evitar picos de volumen
            if (sumSq > 1.001f)
                sig /= std::sqrt (sumSq);

            // Capa de aire/ruido esculpida segun el perfil espectral real del grano
            if (activeGainSum > 0.001f && activeNoiseAmt > 0.002f)
            {
                const float nAmt    = activeNoiseAmt / std::max (1.0f, std::sqrt (sumSq));
                const float nBright = activeNoiseBright / activeGainSum;

                rngState ^= rngState << 13;
                rngState ^= rngState >> 17;
                rngState ^= rngState << 5;
                const float w = (float) (int32_t) rngState * (1.0f / 2147483648.0f);

                const float lpCoeff = 0.04f + 0.55f * nBright;
                noiseLp += (w - noiseLp) * lpCoeff;
                noiseHp += (noiseLp - noiseHp) * (0.005f + 0.06f * nBright);
                const float shapedNoise = noiseLp - noiseHp * (0.65f * nBright);
                sig += shapedNoise * nAmt * 0.22f;
            }

            return sig;
        }

    private:
        double sampleRate = 44100.0;
        std::array<double, kMaxTimelineNodes> nodePhases {};
        std::array<double, kMaxTimelineNodes> chorusPhases {};
        std::array<float, kMaxTimelineNodes> nodeGains {};
        bool hasInitGains = false;
        double orgPhase = 0.0;
        uint32_t rngState = 0x12345678u;
        float noiseLp = 0.0f, noiseHp = 0.0f;
    };

    // Reproductor directo para preescuchar cualquier circulo de la nube al pulsarlo
    class FrakmentsPreviewPlayer
    {
    public:
        void prepare (double sr)
        {
            sampleRate = (sr > 0.0) ? sr : 44100.0;
            osc.prepare (sampleRate);
        }

        void trigger (const Fragment& frag)
        {
            auto nextSnap = std::make_shared<Snapshot>();
            nextSnap->nodes.resize (1);

            TimelineNode n;
            n.cloudIndex  = frag.id;
            n.timelinePos = 0.5f;
            n.level       = 1.0f;
            n.pitchSemis  = 0.0f;
            n.straighten  = 0.0f;
            n.detail      = 0.85f;
            n.noise       = 0.0f;
            n.organic     = 0.20f;
            n.colour      = frag.colour;
            bakeNode (frag, n, nextSnap->nodes[0]);

            const juce::SpinLock::ScopedLockType sl (lock);
            snap = std::move (nextSnap);
            osc.reset (0.0f);
            active = true;
            held = true;
            env = 0.0f;
            holdSamplesLeft = (int) (0.24 * sampleRate);
        }

        void release()
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            held = false;
        }

        void process (juce::AudioBuffer<float>& buffer) noexcept
        {
            const juce::SpinLock::ScopedTryLockType sl (lock);
            if (! sl.isLocked() || ! active || snap == nullptr)
                return;

            const int numSamples = buffer.getNumSamples();
            if (numSamples <= 0 || buffer.getNumChannels() == 0)
                return;

            float* outL = buffer.getWritePointer (0);
            float* outR = (buffer.getNumChannels() > 1) ? buffer.getWritePointer (1) : nullptr;

            const double dt = 261.6256 / std::max (8000.0, sampleRate);
            const float attInc = (float) (1.0 / (0.015 * sampleRate));
            const float relCoef = (float) std::exp (-1.0 / (0.09 * sampleRate));

            for (int i = 0; i < numSamples; ++i)
            {
                if (held || holdSamplesLeft > 0)
                {
                    if (holdSamplesLeft > 0)
                        --holdSamplesLeft;
                    env = std::min (1.0f, env + attInc);
                }
                else
                {
                    env *= relCoef;
                    if (env < 0.0002f)
                    {
                        env = 0.0f;
                        active = false;
                        break;
                    }
                }

                const float s = osc.processSample (snap.get(), 0.5f, dt, 0.35, 0.45f) * env * 0.42f;
                outL[i] += s;
                if (outR != nullptr)
                    outR[i] += s;
            }
        }

    private:
        juce::SpinLock lock;
        std::shared_ptr<const Snapshot> snap;
        FrakmentsOscillator osc;
        double sampleRate = 44100.0;
        bool active = false;
        bool held = false;
        float env = 0.0f;
        int holdSamplesLeft = 0;
    };

    // Almacen de la nube + linea temporal por capa (A y B)
    class FrakmentsStore
    {
    public:
        std::function<void (std::shared_ptr<const Snapshot>)> onSnapshotReady;
        std::function<void (const Fragment&)> onPreviewStart;
        std::function<void ()> onPreviewStop;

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
                n.level       = 0.85f + rng.nextFloat() * 0.25f;
                static constexpr float kMusicalPitches[5] = { -12.0f, 0.0f, 0.0f, 7.0f, 12.0f };
                n.pitchSemis  = kMusicalPitches[rng.nextInt (5)];
                n.straighten  = rng.nextFloat() * 0.45f;
                n.detail      = 0.55f + rng.nextFloat() * 0.45f;
                n.noise       = rng.nextFloat() * 0.15f;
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

        void startOrbPreview (int cloudIdx) const
        {
            if (onPreviewStart && cloudIdx >= 0 && cloudIdx < (int) cloud.size())
                onPreviewStart (cloud[(size_t) cloudIdx]);
        }

        void stopOrbPreview() const
        {
            if (onPreviewStop)
                onPreviewStop();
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
            next->nodes.resize (nodes.size());
            for (size_t i = 0; i < nodes.size(); ++i)
            {
                if (cloud.empty()) break;
                const int ci = juce::jlimit (0, (int) cloud.size() - 1, nodes[i].cloudIndex);
                bakeNode (cloud[(size_t) ci], nodes[i], next->nodes[i]);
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
}
