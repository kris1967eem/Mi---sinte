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
    inline constexpr int kFftOrder         = 11;
    inline constexpr int kFftSize          = 1 << kFftOrder; // 2048
    inline constexpr int kTableSize        = 2048;
    inline constexpr int kCyclesPerTable   = 8;    // resolucion 0.125 armonica sin clic de loop
    inline constexpr int kNumOctaveBands   = 7;
    inline constexpr int kMaxPartials      = 48;
    inline constexpr int kMaxCloudFrags    = 32;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kNumNoiseBands    = 16;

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

        std::array<float, kMaxPartials> partialRatio {};
        std::array<float, kMaxPartials> partialMag {};
        std::array<float, kMaxPartials> partialPhase {};
        int numPartials = 0;

        std::array<float, kNumNoiseBands> noiseEnv {};
    };

    struct TimelineNode
    {
        int cloudIndex = 0;
        float timelinePos = 0.0f;  // 0..1
        float level = 1.0f;        // 0..1.5
        float pitchSemis = 0.0f;   // -24..+24
        float straighten = 0.35f;  // 0..1
        float detail = 0.65f;      // 0..1
        float noise = 0.15f;       // 0..1
        float organic = 0.25f;     // 0..1
        juce::Colour colour { 0xff2ee6a6 };
    };

    struct BakedNode
    {
        float timelinePos = 0.0f;
        float level = 1.0f;
        float pitchSemis = 0.0f;
        float pitchRatio = 1.0f;
        float noiseAmt = 0.15f;
        float organicAmt = 0.25f;
        float noiseBright = 0.5f;
        float noiseWarmth = 0.5f;

        // Tablas precalculadas por banda de octava (+1 muestra de cierre circular)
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

    // Genera una nube de fragmentos de fabrica para que FRAKMENTS suene desde el primer segundo
    inline std::vector<Fragment> createDefaultCloud()
    {
        std::vector<Fragment> cloud;
        cloud.reserve (16);

        struct PresetSpec { float bright; float noise; float oddMix; float inharm; float hue; };
        static constexpr PresetSpec kSpecs[16] =
        {
            { 0.12f, 0.06f, 0.20f, 0.00f, 0.03f }, // Warm Sub Pad (rojo calido)
            { 0.22f, 0.10f, 0.55f, 0.04f, 0.08f }, // Amber Organ
            { 0.30f, 0.18f, 0.70f, 0.12f, 0.12f }, // Brass Glow
            { 0.38f, 0.08f, 0.35f, 0.02f, 0.18f }, // Golden Choir
            { 0.45f, 0.25f, 0.60f, 0.15f, 0.28f }, // Forest Reed
            { 0.52f, 0.12f, 0.85f, 0.05f, 0.38f }, // Jade String
            { 0.58f, 0.30f, 0.50f, 0.22f, 0.44f }, // Abyssal Sea
            { 0.65f, 0.14f, 0.40f, 0.08f, 0.48f }, // Turquoise Glass
            { 0.72f, 0.22f, 0.75f, 0.30f, 0.53f }, // Cyan Shimmer
            { 0.78f, 0.38f, 0.65f, 0.18f, 0.58f }, // Ice Breath
            { 0.84f, 0.15f, 0.45f, 0.42f, 0.64f }, // Cobalt Bell
            { 0.88f, 0.28f, 0.80f, 0.25f, 0.72f }, // Indigo Choir
            { 0.92f, 0.10f, 0.30f, 0.55f, 0.78f }, // Violet Crystal
            { 0.95f, 0.45f, 0.90f, 0.35f, 0.85f }, // Magenta Air
            { 0.60f, 0.55f, 0.50f, 0.10f, 0.92f }, // Rose Mist
            { 0.42f, 0.16f, 0.95f, 0.65f, 0.97f }  // Crimson Metallic
        };

        for (int i = 0; i < 16; ++i)
        {
            const auto& sp = kSpecs[i];
            Fragment f;
            f.id = i;
            f.brightness = sp.bright;
            f.noisiness  = sp.noise;
            f.energy     = 0.72f;
            f.sourcePos01 = (float) i / 15.0f;
            f.cloudX = 0.08f + 0.84f * ((float) (i % 8) / 7.0f + ((i / 8) * 0.05f - 0.025f));
            f.cloudY = 0.16f + 0.68f * (1.0f - sp.bright);
            f.colour = juce::Colour::fromHSV (sp.hue, 0.68f + 0.25f * (1.0f - sp.noise), 0.88f, 1.0f);

            const float roll = 0.7f + (1.0f - sp.bright) * 1.9f;
            int pCount = 0;
            for (int h = 1; h <= 36 && pCount < kMaxPartials; ++h)
            {
                const bool isOdd = (h % 2) == 1;
                const float oddW = isOdd ? 1.0f : (1.0f - 0.65f * sp.oddMix);
                const float det = std::sin ((float) h * 2.13f + (float) i * 1.7f) * sp.inharm * 0.42f;
                const float ratio = std::max (0.75f, (float) h + det);
                const float mag = std::pow ((float) h, -roll) * oddW
                                * (0.65f + 0.35f * std::cos ((float) h * (0.4f + sp.bright * 1.1f) + (float) i));
                f.partialRatio[(size_t) pCount] = ratio;
                f.partialMag[(size_t) pCount]   = std::max (0.001f, mag);
                f.partialPhase[(size_t) pCount] = std::fmod ((float) h * 1.618f + (float) i * 0.73f, 6.283185f);
                ++pCount;
            }
            f.numPartials = pCount;

            for (int b = 0; b < kNumNoiseBands; ++b)
            {
                const float bn = (float) b / (float) (kNumNoiseBands - 1);
                const float d = bn - sp.bright;
                f.noiseEnv[(size_t) b] = std::exp (-d * d * 5.0f) * (0.4f + 0.6f * sp.noise);
            }
            cloud.push_back (f);
        }
        return cloud;
    }

    // Analiza un archivo de audio cargado (fuera del hilo de audio) y construye la nube coloreada
    inline std::vector<Fragment> analyzeSampleToCloud (const SamplerData& data)
    {
        if (data.numSamples < kFftSize)
            return {};

        const int totalSamples = data.numSamples;
        const double sr = data.sampleRate > 0.0 ? data.sampleRate : 44100.0;

        // Recorremos hasta kMaxCloudFrags ventanas espaciadas por la muestra
        std::vector<int> candidateStarts;
        const int maxCandidates = 64;
        const int maxStart = std::max (1, totalSamples - kFftSize);
        float maxRms = 0.0f;

        struct WinInfo { int start; float rms; };
        std::vector<WinInfo> wins;
        wins.reserve (maxCandidates);

        for (int c = 0; c < maxCandidates; ++c)
        {
            const int st = (int) ((double) c / (double) (maxCandidates - 1) * (double) maxStart);
            double e = 0.0;
            for (int i = 0; i < kFftSize; i += 4)
            {
                const int idx = std::min (totalSamples - 1, st + i);
                float s = data.ch0[(size_t) idx];
                if (data.numChannels > 1)
                    s = 0.5f * (s + data.ch1[(size_t) idx]);
                e += (double) s * (double) s;
            }
            const float rms = (float) std::sqrt (e / (double) (kFftSize / 4));
            maxRms = std::max (maxRms, rms);
            wins.push_back ({ st, rms });
        }

        if (maxRms < 1.0e-5f)
            return {};

        const float thresh = maxRms * 0.08f;
        for (const auto& w : wins)
        {
            if (w.rms >= thresh)
                candidateStarts.push_back (w.start);
        }
        if (candidateStarts.empty())
            candidateStarts.push_back (0);

        // Seleccionar hasta kMaxCloudFrags distribuidos uniformemente entre las zonas con audio
        std::vector<int> selectedStarts;
        const int targetCount = std::min (kMaxCloudFrags, (int) candidateStarts.size());
        for (int i = 0; i < targetCount; ++i)
        {
            const int idx = (targetCount == 1) ? 0
                : (int) std::round ((double) i / (double) (targetCount - 1) * (double) (candidateStarts.size() - 1));
            selectedStarts.push_back (candidateStarts[(size_t) idx]);
        }

        juce::dsp::FFT fft (kFftOrder);
        std::vector<float> fftData ((size_t) (kFftSize * 2), 0.0f);
        std::vector<float> hann ((size_t) kFftSize, 0.0f);
        for (int i = 0; i < kFftSize; ++i)
            hann[(size_t) i] = 0.5f * (1.0f - std::cos (6.28318530718f * (float) i / (float) (kFftSize - 1)));

        const int numBins = kFftSize / 2;
        const float binHz = (float) (sr / (double) kFftSize);

        std::vector<Fragment> cloud;
        cloud.reserve (selectedStarts.size());

        for (int fi = 0; fi < (int) selectedStarts.size(); ++fi)
        {
            const int st = selectedStarts[(size_t) fi];
            std::fill (fftData.begin(), fftData.end(), 0.0f);

            double rmsAcc = 0.0;
            for (int i = 0; i < kFftSize; ++i)
            {
                const int idx = std::min (totalSamples - 1, st + i);
                float s = data.ch0[(size_t) idx];
                if (data.numChannels > 1)
                    s = 0.5f * (s + data.ch1[(size_t) idx]);
                rmsAcc += (double) s * (double) s;
                fftData[(size_t) i] = s * hann[(size_t) i];
            }

            fft.performRealOnlyForwardTransform (fftData.data());

            std::vector<float> mag ((size_t) numBins, 0.0f);
            std::vector<float> ph  ((size_t) numBins, 0.0f);
            double sumMag = 0.0;
            double weightedLogFreq = 0.0;
            double logMagSum = 0.0;
            double linMagSum = 0.0;

            for (int b = 2; b < numBins; ++b)
            {
                const float re = fftData[(size_t) (2 * b)];
                const float im = fftData[(size_t) (2 * b + 1)];
                const float m = std::hypot (re, im);
                mag[(size_t) b] = m;
                ph[(size_t) b]  = std::atan2 (im, re);

                const float hz = (float) b * binHz;
                if (hz >= 40.0f && hz <= 16000.0f)
                {
                    const double logF = std::log2 ((double) hz / 40.0) / std::log2 (16000.0 / 40.0);
                    sumMag += (double) m;
                    weightedLogFreq += logF * (double) m;
                    linMagSum += (double) m + 1.0e-7;
                    logMagSum += std::log ((double) m + 1.0e-7);
                }
            }

            const float brightness = (sumMag > 1.0e-8) ? std::clamp ((float) (weightedLogFreq / sumMag), 0.0f, 1.0f) : 0.5f;
            const int flatCount = std::max (1, numBins - 4);
            const float geoMean = (float) std::exp (logMagSum / (double) flatCount);
            const float ariMean = (float) (linMagSum / (double) flatCount);
            const float flatness = (ariMean > 1.0e-8f) ? std::clamp (geoMean / ariMean, 0.0f, 1.0f) : 0.2f;

            // Estimar frecuencia fundamental dominante entre 55 Hz y 900 Hz
            int f0Bin = 3;
            float bestF0Score = -1.0f;
            const int minBin = std::max (2, (int) std::floor (55.0f / binHz));
            const int maxBin = std::min (numBins / 4, (int) std::ceil (900.0f / binHz));
            for (int b = minBin; b <= maxBin; ++b)
            {
                float score = mag[(size_t) b];
                if (2 * b < numBins) score += 0.55f * mag[(size_t) (2 * b)];
                if (3 * b < numBins) score += 0.35f * mag[(size_t) (3 * b)];
                if (score > bestF0Score)
                {
                    bestF0Score = score;
                    f0Bin = b;
                }
            }
            const float f0Hz = std::max (45.0f, (float) f0Bin * binHz);

            // Extraer picos espectrales locales
            struct Peak { int bin; float m; };
            std::vector<Peak> peaks;
            for (int b = 2; b < numBins - 1; ++b)
            {
                if (mag[(size_t) b] >= mag[(size_t) (b - 1)] && mag[(size_t) b] >= mag[(size_t) (b + 1)] && mag[(size_t) b] > 1.0e-5f)
                    peaks.push_back ({ b, mag[(size_t) b] });
            }
            std::sort (peaks.begin(), peaks.end(), [] (const Peak& a, const Peak& b) { return a.m > b.m; });

            Fragment frag;
            frag.id = fi;
            frag.sourcePos01 = (float) st / (float) std::max (1, totalSamples - 1);
            frag.brightness  = brightness;
            frag.noisiness   = std::clamp (flatness * 1.8f, 0.05f, 0.95f);
            frag.energy      = std::clamp ((float) std::sqrt (rmsAcc / (double) kFftSize) / std::max (1.0e-4f, maxRms), 0.15f, 1.0f);

            // Mapa visual tipo Abyss: color segun brillo espectral + ruido + posicion
            const float hue = std::fmod (0.04f + brightness * 0.78f + frag.sourcePos01 * 0.10f, 1.0f);
            const float sat = std::clamp (0.88f - frag.noisiness * 0.38f, 0.35f, 0.96f);
            const float val = std::clamp (0.62f + frag.energy * 0.38f, 0.55f, 1.0f);
            frag.colour = juce::Colour::fromHSV (hue, sat, val, 1.0f);

            const float jitterY = 0.06f * std::sin ((float) fi * 2.3999f);
            const float jitterX = 0.04f * std::cos ((float) fi * 1.732f);
            frag.cloudX = std::clamp (0.07f + 0.86f * frag.sourcePos01 + jitterX, 0.06f, 0.94f);
            frag.cloudY = std::clamp (0.14f + 0.72f * (1.0f - brightness) + jitterY, 0.12f, 0.88f);

            const int pCount = std::min (kMaxPartials, (int) peaks.size());
            float maxPeakMag = (pCount > 0) ? peaks[0].m : 1.0f;
            for (int p = 0; p < pCount; ++p)
            {
                const int b = peaks[(size_t) p].bin;
                const float ratio = std::clamp (((float) b * binHz) / f0Hz, 0.5f, 64.0f);
                frag.partialRatio[(size_t) p] = ratio;
                frag.partialMag[(size_t) p]   = peaks[(size_t) p].m / std::max (1.0e-6f, maxPeakMag);
                frag.partialPhase[(size_t) p] = ph[(size_t) b];
            }
            frag.numPartials = pCount;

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
                    sumB += (double) mag[(size_t) b];
                frag.noiseEnv[(size_t) band] = (float) (sumB / (double) std::max (1, b1 - b0));
                maxBand = std::max (maxBand, frag.noiseEnv[(size_t) band]);
            }
            for (int band = 0; band < kNumNoiseBands; ++band)
                frag.noiseEnv[(size_t) band] /= maxBand;

            cloud.push_back (frag);
        }

        return cloud;
    }

    // Precalcula las tablas espectrales de un nodo de la linea temporal (fuera del hilo de audio)
    inline BakedNode bakeNode (const Fragment& frag, const TimelineNode& node)
    {
        BakedNode out;
        out.timelinePos = node.timelinePos;
        out.level       = node.level;
        out.pitchSemis  = node.pitchSemis;
        out.pitchRatio  = std::exp2 (node.pitchSemis / 12.0f);
        out.noiseAmt    = node.noise;
        out.organicAmt  = node.organic;

        // Perfil espectral de ruido resumido (brillo y calidez)
        double lowN = 0.0, highN = 0.0;
        for (int b = 0; b < kNumNoiseBands; ++b)
        {
            if (b < kNumNoiseBands / 2) lowN  += (double) frag.noiseEnv[(size_t) b];
            else                        highN += (double) frag.noiseEnv[(size_t) b];
        }
        const double totN = std::max (1.0e-5, lowN + highN);
        out.noiseBright = std::clamp ((float) (highN / totN) * (0.45f + 0.75f * node.detail), 0.05f, 0.98f);
        out.noiseWarmth = std::clamp ((float) (lowN  / totN), 0.1f, 0.95f);

        static constexpr int kMaxCyclesForBand[kNumOctaveBands] = { 512, 256, 128, 64, 32, 16, 8 };

        // Normalizamos la energia del grano segun banda base
        std::array<float, kTableSize> baseA {}, baseB {};

        for (int band = 0; band < kNumOctaveBands; ++band)
        {
            std::fill (baseA.begin(), baseA.end(), 0.0f);
            std::fill (baseB.begin(), baseB.end(), 0.0f);

            const int maxCycles = kMaxCyclesForBand[band];

            for (int p = 0; p < frag.numPartials; ++p)
            {
                const float rawRatio  = frag.partialRatio[(size_t) p];
                const float harmRatio = std::max (1.0f, std::round (rawRatio));
                const float effRatio  = rawRatio + (harmRatio - rawRatio) * node.straighten;

                const int cycRaw  = std::max (1, (int) std::round (effRatio * (float) kCyclesPerTable));
                const int cycPure = std::max (kCyclesPerTable, (int) std::round (harmRatio) * kCyclesPerTable);

                // Mezcla suave entre resolucion 1/8 armonica y armonico puro segun Straighten
                const float wPure = node.straighten;
                const float wRaw  = 1.0f - wPure;

                // Detail: a menor detail, suaviza agudos y comprime contraste; a mayor detail, nitidez maxima
                const float tiltPow = (1.0f - node.detail) * 1.85f;
                const float contrastExp = 0.45f + 0.75f * node.detail;
                float amp = std::pow (std::max (1.0e-4f, frag.partialMag[(size_t) p]), contrastExp)
                          / std::pow (std::max (1.0f, effRatio), tiltPow);

                // Con Straighten alto, limpia ligeramente fases dispersas
                const float phA = frag.partialPhase[(size_t) p] * (1.0f - 0.85f * node.straighten);
                const float phB = phA + 1.5707963f * (0.4f + 0.6f * node.organic) * ((p & 1) ? 1.0f : -1.0f);
                const float ampB = amp * (1.0f + 0.18f * node.organic * ((p & 1) ? 1.0f : -1.0f));

                auto addPartial = [&] (int cyc, float g)
                {
                    if (cyc <= 0 || cyc > maxCycles || g < 1.0e-5f)
                        return;
                    const float step = 6.28318530718f * (float) cyc / (float) kTableSize;
                    for (int s = 0; s < kTableSize; ++s)
                    {
                        const float arg = step * (float) s;
                        baseA[(size_t) s] += g * std::sin (arg + phA);
                        baseB[(size_t) s] += (ampB / std::max (1.0e-5f, amp)) * g * std::sin (arg + phB);
                    }
                };

                addPartial (cycRaw,  amp * wRaw);
                addPartial (cycPure, amp * wPure);
            }

            // Si por algun filtro quedo vacia la banda, asegurar fundamental suave
            double rmsA = 0.0, rmsB = 0.0;
            for (int s = 0; s < kTableSize; ++s)
            {
                rmsA += (double) baseA[(size_t) s] * (double) baseA[(size_t) s];
                rmsB += (double) baseB[(size_t) s] * (double) baseB[(size_t) s];
            }
            if (rmsA < 1.0e-7)
            {
                const float step = 6.28318530718f * (float) kCyclesPerTable / (float) kTableSize;
                for (int s = 0; s < kTableSize; ++s)
                {
                    const float v = std::sin (step * (float) s);
                    baseA[(size_t) s] = v;
                    baseB[(size_t) s] = v;
                }
                rmsA = rmsB = (double) kTableSize * 0.5;
            }

            const float normA = 0.35f / (float) std::sqrt (rmsA / (double) kTableSize);
            const float normB = 0.35f / (float) std::sqrt (std::max (1.0e-7, rmsB) / (double) kTableSize);

            for (int s = 0; s < kTableSize; ++s)
            {
                out.tableA[(size_t) band][(size_t) s] = std::clamp (baseA[(size_t) s] * normA, -1.5f, 1.5f);
                out.tableB[(size_t) band][(size_t) s] = std::clamp (baseB[(size_t) s] * normB, -1.5f, 1.5f);
            }
            out.tableA[(size_t) band][(size_t) kTableSize] = out.tableA[(size_t) band][0];
            out.tableB[(size_t) band][(size_t) kTableSize] = out.tableB[(size_t) band][0];
        }

        return out;
    }

    // Almacen de la nube + linea temporal por capa (A y B)
    class FrakmentsStore
    {
    public:
        std::function<void (std::shared_ptr<const Snapshot>)> onSnapshotReady;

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
                n.pitchSemis  = (i == 2) ? 12.0f : 0.0f; // 3er grano una octava arriba por defecto para pads!
                n.straighten  = 0.35f;
                n.detail      = 0.65f;
                n.noise       = 0.14f;
                n.organic     = 0.30f;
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
            const int count = 3 + rng.nextInt (4); // 3 a 6 granos
            for (int i = 0; i < count; ++i)
            {
                const int idx = rng.nextInt ((int) cloud.size());
                TimelineNode n;
                n.cloudIndex  = idx;
                n.timelinePos = (count == 1) ? 0.5f : std::clamp ((float) i / (float) (count - 1) + (rng.nextFloat() - 0.5f) * 0.08f, 0.02f, 0.98f);
                n.level       = 0.75f + rng.nextFloat() * 0.35f;
                static constexpr float kMusicalPitches[5] = { -12.0f, 0.0f, 0.0f, 7.0f, 12.0f };
                n.pitchSemis  = kMusicalPitches[rng.nextInt (5)];
                n.straighten  = rng.nextFloat() * 0.8f;
                n.detail      = 0.3f + rng.nextFloat() * 0.7f;
                n.noise       = rng.nextFloat() * 0.35f;
                n.organic     = 0.2f + rng.nextFloat() * 0.6f;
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
            for (const auto& n : nodes)
            {
                if (cloud.empty()) break;
                const int ci = juce::jlimit (0, (int) cloud.size() - 1, n.cloudIndex);
                next->nodes.push_back (bakeNode (cloud[(size_t) ci], n));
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

    // Oscilador en tiempo real por voz de unison (consumo minimo de CPU)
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
            nodePhases.fill ((double) startPhase01);
            orgPhase = (double) startPhase01;
            rngState = 0x9e3779b9u ^ (uint32_t) (startPhase01 * 65535.0f + 1.0f);
            noiseLp = noiseHp = 0.0f;
        }

        float processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed) noexcept
        {
            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0)
                return 0.0f;

            const auto& nodes = snap->nodes;
            const int count = (int) nodes.size();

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

            // Fundido equal-power para evitar caidas de volumen entre granos
            const float wA = std::cos (t * 1.5707963f);
            const float wB = (idxA == idxB) ? 0.0f : std::sin (t * 1.5707963f);

            // Oscilador organico ultra-ligero para respiracion viva
            orgPhase += (0.28 + 0.17 * voiceSeed) / sampleRate;
            if (orgPhase >= 1.0) orgPhase -= 1.0;
            const float orgLfo = 0.5f + 0.5f * std::sin (6.2831853f * (float) orgPhase);

            const auto& nA = nodes[(size_t) idxA];
            const float orgEff = nA.organicAmt * (1.0f - t) + nodes[(size_t) idxB].organicAmt * t;
            const double orgDetune = 1.0 + (double) ((orgLfo - 0.5f) * 0.0045f * orgEff);

            auto sampleNode = [&] (int idx, const BakedNode& bn) noexcept -> float
            {
                const double dtFund = baseDt * (double) bn.pitchRatio * orgDetune;
                const double dtTbl  = std::min (0.45, dtFund / (double) kCyclesPerTable);

                // Elegimos banda anti-aliasing segun frecuencia
                const float maxHarm = (float) (0.42 / std::max (1.0e-5, dtFund));
                int band = kNumOctaveBands - 1;
                if      (maxHarm >= 64.0f) band = 0;
                else if (maxHarm >= 32.0f) band = 1;
                else if (maxHarm >= 16.0f) band = 2;
                else if (maxHarm >= 8.0f)  band = 3;
                else if (maxHarm >= 4.0f)  band = 4;
                else if (maxHarm >= 2.0f)  band = 5;

                double& ph = nodePhases[(size_t) idx];
                const double pIdx = ph * (double) kTableSize;
                const int i0 = (int) pIdx & (kTableSize - 1);
                const float fr = (float) (pIdx - (double) i0);

                const auto& tA = bn.tableA[(size_t) band];
                const auto& tB = bn.tableB[(size_t) band];
                const float vA = tA[(size_t) i0] + (tA[(size_t) (i0 + 1)] - tA[(size_t) i0]) * fr;
                const float vB = tB[(size_t) i0] + (tB[(size_t) (i0 + 1)] - tB[(size_t) i0]) * fr;

                ph += dtTbl;
                if (ph >= 1.0) ph -= std::floor (ph);

                const float orgMix = orgLfo * bn.organicAmt;
                return (vA + (vB - vA) * orgMix) * bn.level;
            };

            float sig = sampleNode (idxA, nA) * wA;
            if (wB > 0.0005f)
                sig += sampleNode (idxB, nodes[(size_t) idxB]) * wB;

            // Capa ligera de ruido moldeada segun el espectro del grano
            const float nAmt = nA.noiseAmt + (nodes[(size_t) idxB].noiseAmt - nA.noiseAmt) * t;
            if (nAmt > 0.002f)
            {
                rngState ^= rngState << 13;
                rngState ^= rngState >> 17;
                rngState ^= rngState << 5;
                const float w = (float) (int32_t) rngState * (1.0f / 2147483648.0f);
                const float nBright = nA.noiseBright + (nodes[(size_t) idxB].noiseBright - nA.noiseBright) * t;
                const float lpCoeff = 0.04f + 0.55f * nBright;
                noiseLp += (w - noiseLp) * lpCoeff;
                noiseHp += (noiseLp - noiseHp) * (0.005f + 0.06f * nBright);
                const float shapedNoise = noiseLp - noiseHp * (0.65f * nBright);
                sig += shapedNoise * nAmt * 0.24f;
            }

            return sig;
        }

    private:
        double sampleRate = 44100.0;
        std::array<double, kMaxTimelineNodes> nodePhases {};
        double orgPhase = 0.0;
        uint32_t rngState = 0x12345678u;
        float noiseLp = 0.0f, noiseHp = 0.0f;
    };
}
