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
    inline constexpr int kAnalyzeSliceLen  = 6144;           // ~139 ms @ 44.1kHz para bucles reales limpios
    inline constexpr int kTableSize        = 2048;
    inline constexpr int kNumOctaveBands   = 7;
    inline constexpr int kNumGrainMips     = 4;
    inline constexpr int kMaxHarmonics     = 48;
    inline constexpr int kMaxCloudFrags    = 32;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kNumNoiseBands    = 16;

    struct GrainAudio
    {
        int loopLen = 2048;
        double sampleRate = 44100.0;
        float detectedHz = 261.6256f;
        float pitchConfidence = 0.0f;
        // 4 niveles anti-aliasing con 4 muestras de cierre circular al final
        std::array<std::vector<float>, kNumGrainMips> mips;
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

        std::shared_ptr<const GrainAudio> audio;
        std::array<float, kMaxHarmonics> harmMag {};
        std::array<float, kMaxHarmonics> harmPhase {};
        std::array<float, kNumNoiseBands> noiseEnv {};
    };

    struct TimelineNode
    {
        int cloudIndex = 0;
        float timelinePos = 0.0f;  // 0..1
        float level = 1.0f;        // 0..1.5
        float pitchSemis = 0.0f;   // -24..+24
        float straighten = 0.0f;   // 0 = audio fiel del sample, 1 = armonico puro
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
        float straightenAmt = 0.0f;
        float detailAmt = 0.85f;
        float noiseAmt = 0.0f;
        float organicAmt = 0.20f;
        float noiseBright = 0.5f;

        std::shared_ptr<const GrainAudio> audio;

        // Tablas armonicas puras de 1 ciclo (sin buzz metalico) para STRAIGHTEN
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

    // Detector de tono YIN con interpolacion parabolica (fuera del hilo de audio)
    inline float estimatePitchYIN (const float* x, int numSamples, double sr, float& outConfidence)
    {
        outConfidence = 0.0f;
        if (x == nullptr || numSamples < 512 || sr <= 100.0)
            return 261.6256f;

        const int W = std::min (numSamples, 2048);
        const int halfW = W / 2;
        const int tauMin = std::max (16, (int) std::floor (sr / 1100.0));
        const int tauMax = std::min (halfW - 2, (int) std::ceil (sr / 55.0));
        if (tauMax <= tauMin + 4)
            return 261.6256f;

        std::vector<float> diff ((size_t) (tauMax + 2), 0.0f);
        std::vector<float> cmnd ((size_t) (tauMax + 2), 1.0f);

        for (int tau = 1; tau <= tauMax + 1; ++tau)
        {
            double acc = 0.0;
            for (int j = 0; j < halfW; j += 2)
            {
                const double d = (double) x[j] - (double) x[j + tau];
                acc += d * d;
            }
            diff[(size_t) tau] = (float) acc;
        }

        double runSum = 0.0;
        for (int tau = 1; tau <= tauMax + 1; ++tau)
        {
            runSum += (double) diff[(size_t) tau];
            cmnd[(size_t) tau] = (runSum > 1.0e-12)
                ? (float) ((double) diff[(size_t) tau] * (double) tau / runSum)
                : 1.0f;
        }

        int bestTau = -1;
        float bestVal = 1.0f;

        // Buscamos el primer minimo local claro por debajo del umbral YIN
        for (int tau = tauMin; tau <= tauMax; ++tau)
        {
            if (cmnd[(size_t) tau] < 0.24f)
            {
                while (tau + 1 <= tauMax && cmnd[(size_t) (tau + 1)] < cmnd[(size_t) tau])
                    ++tau;
                bestTau = tau;
                bestVal = cmnd[(size_t) tau];
                break;
            }
        }

        if (bestTau < 0)
        {
            bestTau = tauMin;
            bestVal = cmnd[(size_t) tauMin];
            for (int tau = tauMin + 1; tau <= tauMax; ++tau)
            {
                if (cmnd[(size_t) tau] < bestVal)
                {
                    bestVal = cmnd[(size_t) tau];
                    bestTau = tau;
                }
            }
        }

        double exactTau = (double) bestTau;
        if (bestTau > 1 && bestTau < tauMax)
        {
            const double y0 = (double) cmnd[(size_t) (bestTau - 1)];
            const double y1 = (double) cmnd[(size_t) bestTau];
            const double y2 = (double) cmnd[(size_t) (bestTau + 1)];
            const double denom = 2.0 * (2.0 * y1 - y0 - y2);
            if (std::abs (denom) > 1.0e-9)
                exactTau += std::clamp ((y0 - y2) / denom, -0.5, 0.5);
        }

        outConfidence = std::clamp (1.0f - bestVal, 0.0f, 1.0f);
        if (outConfidence < 0.36f)
            return 261.6256f;

        return std::clamp ((float) (sr / std::max (16.0, exactTau)), 55.0f, 1100.0f);
    }

    // Construye un micro-bucle continuo sin clics ni comb-filtering + 4 niveles anti-aliasing
    inline std::shared_ptr<GrainAudio> buildSeamlessGrainAudio (const std::vector<float>& rawSlice,
                                                                double sr, float detectedHz, float pitchConf)
    {
        auto ga = std::make_shared<GrainAudio>();
        ga->sampleRate = sr > 0.0 ? sr : 44100.0;
        ga->detectedHz = detectedHz;
        ga->pitchConfidence = pitchConf;

        const int n = (int) rawSlice.size();
        if (n < 512)
        {
            ga->loopLen = 2048;
            for (int m = 0; m < kNumGrainMips; ++m)
                ga->mips[(size_t) m].assign ((size_t) (ga->loopLen + 4), 0.0f);
            return ga;
        }

        // Quitar DC
        std::vector<float> clean ((size_t) n, 0.0f);
        double mean = 0.0;
        for (float s : rawSlice) mean += (double) s;
        mean /= (double) n;
        for (int i = 0; i < n; ++i)
            clean[(size_t) i] = rawSlice[(size_t) i] - (float) mean;

        const int minLoop = std::min (1536, n / 2);
        const int maxLoop = std::min (4096, std::max (minLoop + 64, (n * 3) / 4));
        int bestLen = std::clamp (3072, minLoop, maxLoop);
        const int xfadeTarget = std::min (512, bestLen / 3);

        auto scoreOffset = [&] (int startIdx, int len, int xLen) -> float
        {
            if (startIdx + len + xLen >= n)
                return -1.0e9f;
            double dot = 0.0, eA = 0.0, eB = 0.0;
            for (int k = 0; k < xLen; k += 2)
            {
                const float a = clean[(size_t) (startIdx + k)];
                const float b = clean[(size_t) (startIdx + len + k)];
                dot += (double) a * (double) b;
                eA  += (double) a * (double) a;
                eB  += (double) b * (double) b;
            }
            const double denom = std::sqrt (std::max (1.0e-12, eA * eB));
            return (float) (dot / denom);
        };

        const int startIdx = std::max (0, (n - maxLoop - xfadeTarget) / 2);

        if (pitchConf >= 0.40f && detectedHz >= 55.0f)
        {
            const double period = ga->sampleRate / (double) detectedHz;
            const int periods = std::max (2, (int) std::round (3072.0 / period));
            const int nominalLen = std::clamp ((int) std::round ((double) periods * period), minLoop, maxLoop);
            const int searchRad = std::max (8, (int) std::round (period * 0.25));
            float bestCorr = -2.0f;
            bestLen = nominalLen;
            for (int dl = -searchRad; dl <= searchRad; ++dl)
            {
                const int cand = std::clamp (nominalLen + dl, minLoop, maxLoop);
                const float c = scoreOffset (startIdx, cand, std::min (256, cand / 4));
                if (c > bestCorr)
                {
                    bestCorr = c;
                    bestLen = cand;
                }
            }
        }
        else
        {
            float bestCorr = -2.0f;
            for (int cand = minLoop; cand <= maxLoop; cand += 8)
            {
                const float c = scoreOffset (startIdx, cand, std::min (400, cand / 4));
                if (c > bestCorr)
                {
                    bestCorr = c;
                    bestLen = cand;
                }
            }
            const int coarse = bestLen;
            for (int cand = std::max (minLoop, coarse - 8); cand <= std::min (maxLoop, coarse + 8); ++cand)
            {
                const float c = scoreOffset (startIdx, cand, std::min (400, cand / 4));
                if (c > bestCorr)
                {
                    bestCorr = c;
                    bestLen = cand;
                }
            }
        }

        const int xLen = std::min (xfadeTarget, bestLen / 3);
        const int tailAvail = std::max (0, n - (startIdx + bestLen));
        const int effXfade = std::min (xLen, tailAvail);

        ga->loopLen = bestLen;
        std::vector<float> base ((size_t) bestLen, 0.0f);
        for (int i = 0; i < bestLen; ++i)
            base[(size_t) i] = clean[(size_t) (startIdx + i)];

        // Crossfade sin clic en el cierre del bucle
        if (effXfade >= 16)
        {
            const float corrWeight = std::clamp (pitchConf, 0.0f, 1.0f);
            for (int i = 0; i < effXfade; ++i)
            {
                const float t = (float) i / (float) effXfade;
                // Mezcla lineal para ondas con fase alineada y equal-power para texturas complejas
                const float linIn  = 0.5f * (1.0f - std::cos (3.14159265f * t));
                const float linOut = 1.0f - linIn;
                const float epIn   = std::sin (t * 1.5707963f);
                const float epOut  = std::cos (t * 1.5707963f);

                const float gHead = epIn  + (linIn  - epIn)  * corrWeight;
                const float gTail = epOut + (linOut - epOut) * corrWeight;

                const float sHead = clean[(size_t) (startIdx + i)];
                const float sTail = clean[(size_t) (startIdx + bestLen + i)];
                base[(size_t) i] = sHead * gHead + sTail * gTail;
            }
        }

        // Normalizacion RMS musical para evitar picos o volumen bajo entre fragmentos
        double rms = 0.0;
        for (float s : base) rms += (double) s * (double) s;
        rms = std::sqrt (rms / (double) bestLen);
        const float norm = (rms > 1.0e-5) ? (0.30f / (float) rms) : 1.0f;

        auto writeGuardSamples = [bestLen] (std::vector<float>& buf)
        {
            buf.resize ((size_t) (bestLen + 4));
            for (int g = 0; g < 4; ++g)
                buf[(size_t) (bestLen + g)] = buf[(size_t) (g % bestLen)];
        };

        ga->mips[0].resize ((size_t) bestLen);
        for (int i = 0; i < bestLen; ++i)
            ga->mips[0][(size_t) i] = std::tanh (base[(size_t) i] * norm * 0.85f) * 1.15f;
        writeGuardSamples (ga->mips[0]);

        // Generamos mips 1..3 mediante filtro paso-bajo circular de fase cero (3 pasadas ida+vuelta)
        static constexpr float kMipAlpha[kNumGrainMips] = { 1.0f, 0.42f, 0.22f, 0.11f };
        for (int m = 1; m < kNumGrainMips; ++m)
        {
            std::vector<float> work (ga->mips[(size_t) (m - 1)].begin(),
                                     ga->mips[(size_t) (m - 1)].begin() + bestLen);
            const float alpha = kMipAlpha[m];
            for (int pass = 0; pass < 2; ++pass)
            {
                float y = work[(size_t) (bestLen - 1)];
                for (int k = 0; k < bestLen * 2; ++k)
                {
                    const int idx = k % bestLen;
                    y += (work[(size_t) idx] - y) * alpha;
                    if (k >= bestLen)
                        work[(size_t) idx] = y;
                }
                y = work[0];
                for (int k = bestLen * 2 - 1; k >= 0; --k)
                {
                    const int idx = k % bestLen;
                    y += (work[(size_t) idx] - y) * alpha;
                    if (k < bestLen)
                        work[(size_t) idx] = y;
                }
            }
            ga->mips[(size_t) m] = std::move (work);
            writeGuardSamples (ga->mips[(size_t) m]);
        }

        return ga;
    }

    // Genera una nube de fragmentos de fabrica musicales (tambien con audio real limpio)
    inline std::vector<Fragment> createDefaultCloud()
    {
        std::vector<Fragment> cloud;
        cloud.reserve (16);

        struct PresetSpec { float bright; float noise; float oddMix; float rich; float hue; };
        static constexpr PresetSpec kSpecs[16] =
        {
            { 0.14f, 0.04f, 0.20f, 0.15f, 0.03f }, // Warm Sub Pad
            { 0.24f, 0.08f, 0.55f, 0.28f, 0.08f }, // Amber Organ
            { 0.32f, 0.14f, 0.70f, 0.40f, 0.12f }, // Brass Glow
            { 0.40f, 0.06f, 0.35f, 0.32f, 0.18f }, // Golden Choir
            { 0.46f, 0.18f, 0.60f, 0.45f, 0.28f }, // Forest Reed
            { 0.54f, 0.10f, 0.80f, 0.55f, 0.38f }, // Jade String
            { 0.60f, 0.22f, 0.50f, 0.62f, 0.44f }, // Abyssal Sea
            { 0.66f, 0.12f, 0.40f, 0.58f, 0.48f }, // Turquoise Glass
            { 0.72f, 0.18f, 0.75f, 0.70f, 0.53f }, // Cyan Shimmer
            { 0.78f, 0.28f, 0.65f, 0.68f, 0.58f }, // Ice Breath
            { 0.84f, 0.12f, 0.45f, 0.75f, 0.64f }, // Cobalt Bell
            { 0.88f, 0.22f, 0.80f, 0.80f, 0.72f }, // Indigo Choir
            { 0.92f, 0.08f, 0.35f, 0.86f, 0.78f }, // Violet Crystal
            { 0.95f, 0.35f, 0.85f, 0.90f, 0.85f }, // Magenta Air
            { 0.58f, 0.40f, 0.50f, 0.48f, 0.92f }, // Rose Mist
            { 0.42f, 0.14f, 0.90f, 0.65f, 0.97f }  // Crimson Velvet
        };

        const double sr = 44100.0;
        const float rootHz = 261.6256f; // C4
        const double period = sr / (double) rootHz;
        const int loopLen = (int) std::round (18.0 * period); // 18 ciclos exactos = ~3034 muestras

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

            const float roll = 0.85f + (1.0f - sp.bright) * 1.8f;
            for (int h = 0; h < kMaxHarmonics; ++h)
            {
                const int hn = h + 1;
                const bool isOdd = (hn % 2) == 1;
                const float oddW = isOdd ? 1.0f : (1.0f - 0.55f * sp.oddMix);
                const float formant = 0.65f + 0.35f * std::cos ((float) hn * (0.35f + sp.bright * 0.9f) + (float) i * 0.6f);
                f.harmMag[(size_t) h] = std::pow ((float) hn, -roll) * oddW * formant;
                // Fase Schroeder musical (suave, cero zumbido de fase cero)
                f.harmPhase[(size_t) h] = 3.14159265f * (float) hn * (float) (hn - 1) / (float) kMaxHarmonics + (float) i * 0.37f;
            }

            // Construimos audio real rico y calido para el fragmento de fabrica
            std::vector<float> synthWave ((size_t) (loopLen + 512), 0.0f);
            for (int s = 0; s < loopLen + 512; ++s)
            {
                const double tSec = (double) s / sr;
                const double basePh = 6.28318530718 * (double) rootHz * tSec;
                const double slowShift = 0.15 * (double) sp.rich * std::sin (6.28318530718 * tSec / ((double) loopLen / sr));
                double v = 0.0;
                for (int h = 0; h < 24; ++h)
                    v += (double) f.harmMag[(size_t) h] * std::sin (basePh * (double) (h + 1) + (double) f.harmPhase[(size_t) h] + slowShift * (double) (h % 3));
                synthWave[(size_t) s] = (float) v;
            }
            f.audio = buildSeamlessGrainAudio (synthWave, sr, rootHz, 1.0f);

            for (int b = 0; b < kNumNoiseBands; ++b)
            {
                const float bn = (float) b / (float) (kNumNoiseBands - 1);
                const float d = bn - sp.bright;
                f.noiseEnv[(size_t) b] = std::exp (-d * d * 5.0f) * (0.3f + 0.7f * sp.noise);
            }
            cloud.push_back (f);
        }
        return cloud;
    }

    // Analiza un archivo de audio cargado (fuera del hilo de audio) y construye la nube coloreada real
    inline std::vector<Fragment> analyzeSampleToCloud (const SamplerData& data)
    {
        if (data.numSamples < kFftSize)
            return {};

        const int totalSamples = data.numSamples;
        const double sr = data.sampleRate > 0.0 ? data.sampleRate : 44100.0;
        const int sliceLen = std::min (kAnalyzeSliceLen, totalSamples);
        const int maxStart = std::max (1, totalSamples - sliceLen);

        struct WinInfo { int start; float rms; };
        const int maxCandidates = 64;
        std::vector<WinInfo> wins;
        wins.reserve (maxCandidates);
        float maxRms = 0.0f;

        for (int c = 0; c < maxCandidates; ++c)
        {
            const int st = (maxCandidates == 1) ? 0
                : (int) ((double) c / (double) (maxCandidates - 1) * (double) maxStart);
            double e = 0.0;
            const int checkN = std::min (kFftSize, sliceLen);
            for (int i = 0; i < checkN; i += 4)
            {
                const int idx = std::min (totalSamples - 1, st + i);
                float s = data.ch0[(size_t) idx];
                if (data.numChannels > 1)
                    s = 0.5f * (s + data.ch1[(size_t) idx]);
                e += (double) s * (double) s;
            }
            const float rms = (float) std::sqrt (e / (double) std::max (1, checkN / 4));
            maxRms = std::max (maxRms, rms);
            wins.push_back ({ st, rms });
        }

        if (maxRms < 1.0e-5f)
            return {};

        const float thresh = maxRms * 0.08f;
        std::vector<int> candidateStarts;
        for (const auto& w : wins)
        {
            if (w.rms >= thresh)
                candidateStarts.push_back (w.start);
        }
        if (candidateStarts.empty())
            candidateStarts.push_back (0);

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

        std::vector<float> sliceMono;
        sliceMono.reserve ((size_t) sliceLen);

        for (int fi = 0; fi < (int) selectedStarts.size(); ++fi)
        {
            const int st = selectedStarts[(size_t) fi];
            sliceMono.resize ((size_t) sliceLen);

            double rmsAcc = 0.0;
            for (int i = 0; i < sliceLen; ++i)
            {
                const int idx = std::min (totalSamples - 1, st + i);
                float s = data.ch0[(size_t) idx];
                if (data.numChannels > 1)
                    s = 0.5f * (s + data.ch1[(size_t) idx]);
                sliceMono[(size_t) i] = s;
                rmsAcc += (double) s * (double) s;
            }

            // 1. Deteccion precisa de tono (YIN) en el centro del fragmento
            const int yinStart = std::max (0, (sliceLen - kFftSize) / 2);
            float pitchConf = 0.0f;
            const float f0Hz = estimatePitchYIN (sliceMono.data() + yinStart, std::min (kFftSize, sliceLen - yinStart), sr, pitchConf);

            // 2. Micro-bucle continuo y fiel del audio real
            auto grainAudio = buildSeamlessGrainAudio (sliceMono, sr, f0Hz, pitchConf);

            // 3. FFT para color visual y tabla armonica pura (para STRAIGHTEN)
            std::fill (fftData.begin(), fftData.end(), 0.0f);
            for (int i = 0; i < kFftSize; ++i)
                fftData[(size_t) i] = sliceMono[(size_t) (yinStart + i)] * hann[(size_t) i];

            fft.performRealOnlyForwardTransform (fftData.data());

            std::vector<float> mag ((size_t) numBins, 0.0f);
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

            Fragment frag;
            frag.id = fi;
            frag.audio = std::move (grainAudio);
            frag.sourcePos01 = (float) st / (float) std::max (1, totalSamples - 1);
            frag.brightness  = brightness;
            frag.noisiness   = std::clamp (flatness * 1.8f, 0.05f, 0.95f);
            frag.energy      = std::clamp ((float) std::sqrt (rmsAcc / (double) sliceLen) / std::max (1.0e-4f, maxRms), 0.15f, 1.0f);

            const float hue = std::fmod (0.04f + brightness * 0.78f + frag.sourcePos01 * 0.10f, 1.0f);
            const float sat = std::clamp (0.88f - frag.noisiness * 0.38f, 0.35f, 0.96f);
            const float val = std::clamp (0.62f + frag.energy * 0.38f, 0.55f, 1.0f);
            frag.colour = juce::Colour::fromHSV (hue, sat, val, 1.0f);

            const float jitterY = 0.06f * std::sin ((float) fi * 2.3999f);
            const float jitterX = 0.04f * std::cos ((float) fi * 1.732f);
            frag.cloudX = std::clamp (0.07f + 0.86f * frag.sourcePos01 + jitterX, 0.06f, 0.94f);
            frag.cloudY = std::clamp (0.14f + 0.72f * (1.0f - brightness) + jitterY, 0.12f, 0.88f);

            // Extraemos amplitudes armonicas reales en multiplos enteros de f0Hz
            float maxHarmAmp = 1.0e-6f;
            for (int h = 0; h < kMaxHarmonics; ++h)
            {
                const float targetHz = (float) (h + 1) * f0Hz;
                if (targetHz >= (float) (sr * 0.45))
                {
                    frag.harmMag[(size_t) h] = 0.0f;
                    continue;
                }
                const float exactBin = targetHz / binHz;
                const int bMin = std::clamp ((int) std::floor (exactBin - 1.5f), 2, numBins - 1);
                const int bMax = std::clamp ((int) std::ceil  (exactBin + 1.5f), bMin, numBins - 1);
                float peakM = 0.0f;
                for (int b = bMin; b <= bMax; ++b)
                    peakM = std::max (peakM, mag[(size_t) b]);

                frag.harmMag[(size_t) h] = peakM;
                frag.harmPhase[(size_t) h] = 3.14159265f * (float) (h + 1) * (float) h / (float) kMaxHarmonics;
                maxHarmAmp = std::max (maxHarmAmp, peakM);
            }
            for (int h = 0; h < kMaxHarmonics; ++h)
                frag.harmMag[(size_t) h] /= maxHarmAmp;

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

    // Precalcula la referencia del grano real + tabla armonica limpia (fuera del hilo de audio)
    inline BakedNode bakeNode (const Fragment& frag, const TimelineNode& node)
    {
        BakedNode out;
        out.timelinePos   = node.timelinePos;
        out.level         = node.level;
        out.pitchSemis    = node.pitchSemis;
        out.pitchRatio    = std::exp2 (node.pitchSemis / 12.0f);
        out.straightenAmt = node.straighten;
        out.detailAmt     = node.detail;
        out.noiseAmt      = node.noise;
        out.organicAmt    = node.organic;
        out.audio         = frag.audio;

        double lowN = 0.0, highN = 0.0;
        for (int b = 0; b < kNumNoiseBands; ++b)
        {
            if (b < kNumNoiseBands / 2) lowN  += (double) frag.noiseEnv[(size_t) b];
            else                        highN += (double) frag.noiseEnv[(size_t) b];
        }
        const double totN = std::max (1.0e-5, lowN + highN);
        out.noiseBright = std::clamp ((float) (highN / totN) * (0.45f + 0.75f * node.detail), 0.05f, 0.98f);

        // Tabla armonica pura de 1 ciclo (multiplos enteros h = 1..48, cero ruido metalico)
        static constexpr int kMaxHarmForBand[kNumOctaveBands] = { 48, 32, 16, 8, 4, 2, 1 };
        std::array<float, kTableSize> baseA {}, baseB {};

        for (int band = 0; band < kNumOctaveBands; ++band)
        {
            std::fill (baseA.begin(), baseA.end(), 0.0f);
            std::fill (baseB.begin(), baseB.end(), 0.0f);

            const int maxHarm = kMaxHarmForBand[band];
            for (int h = 0; h < maxHarm && h < kMaxHarmonics; ++h)
            {
                const int hn = h + 1;
                const float rawMag = frag.harmMag[(size_t) h];
                if (rawMag < 1.0e-4f)
                    continue;

                const float tiltPow = (1.0f - node.detail) * 2.15f;
                const float amp = std::pow (rawMag, 0.65f + 0.45f * node.detail)
                                / std::pow ((float) hn, tiltPow);
                if (amp < 1.0e-4f)
                    continue;

                const float phA = frag.harmPhase[(size_t) h];
                const float phB = phA + 1.4f * (0.35f + 0.65f * node.organic) * ((h & 1) ? 1.0f : -1.0f);
                const float ampB = amp * (1.0f + 0.22f * node.organic * ((h & 1) ? 1.0f : -1.0f));

                const float step = 6.28318530718f * (float) hn / (float) kTableSize;
                for (int s = 0; s < kTableSize; ++s)
                {
                    const float arg = step * (float) s;
                    baseA[(size_t) s] += amp  * std::sin (arg + phA);
                    baseB[(size_t) s] += ampB * std::sin (arg + phB);
                }
            }

            double rmsA = 0.0, rmsB = 0.0;
            for (int s = 0; s < kTableSize; ++s)
            {
                rmsA += (double) baseA[(size_t) s] * (double) baseA[(size_t) s];
                rmsB += (double) baseB[(size_t) s] * (double) baseB[(size_t) s];
            }
            if (rmsA < 1.0e-7)
            {
                const float step = 6.28318530718f / (float) kTableSize;
                for (int s = 0; s < kTableSize; ++s)
                {
                    const float v = std::sin (step * (float) s);
                    baseA[(size_t) s] = v;
                    baseB[(size_t) s] = v;
                }
                rmsA = rmsB = (double) kTableSize * 0.5;
            }

            const float normA = 0.30f / (float) std::sqrt (rmsA / (double) kTableSize);
            const float normB = 0.30f / (float) std::sqrt (std::max (1.0e-7, rmsB) / (double) kTableSize);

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
        std::function<void (const Fragment&)> onPreviewStart;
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

        void startOrbPreview (int cloudIdx) const
        {
            if (cloudIdx >= 0 && cloudIdx < (int) cloud.size() && onPreviewStart)
                onPreviewStart (cloud[(size_t) cloudIdx]);
        }

        void stopOrbPreview() const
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

            static constexpr float kPos[4] = { 0.06f, 0.35f, 0.65f, 0.94f };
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
                n.level       = 0.80f + rng.nextFloat() * 0.30f;
                static constexpr float kMusicalPitches[5] = { -12.0f, 0.0f, 0.0f, 7.0f, 12.0f };
                n.pitchSemis  = kMusicalPitches[rng.nextInt (5)];
                n.straighten  = rng.nextFloat() * 0.35f;
                n.detail      = 0.55f + rng.nextFloat() * 0.45f;
                n.noise       = rng.nextFloat() * 0.15f;
                n.organic     = 0.15f + rng.nextFloat() * 0.45f;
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

    // Oscilador en tiempo real por voz de unison (bucle real sin metalicidad + crossfade con decay)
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
            harmPhases.fill ((double) startPhase01);
            samplePhases.fill ((double) startPhase01 * 512.0);
            nodeGains.fill (0.0f);
            detailLp.fill (0.0f);
            needsGainSnap = true;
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

            // 1. Pesos espaciales objetivo en la posicion actual de la linea
            std::array<float, kMaxTimelineNodes> targetW {};
            if (count == 1 || pos01 <= nodes[0].timelinePos)
            {
                targetW[0] = 1.0f;
            }
            else if (pos01 >= nodes[(size_t) (count - 1)].timelinePos)
            {
                targetW[(size_t) (count - 1)] = 1.0f;
            }
            else
            {
                for (int i = 0; i < count - 1; ++i)
                {
                    if (pos01 >= nodes[(size_t) i].timelinePos && pos01 <= nodes[(size_t) (i + 1)].timelinePos)
                    {
                        const float span = std::max (1.0e-5f, nodes[(size_t) (i + 1)].timelinePos - nodes[(size_t) i].timelinePos);
                        const float t = std::clamp ((pos01 - nodes[(size_t) i].timelinePos) / span, 0.0f, 1.0f);
                        targetW[(size_t) i]       = std::cos (t * 1.5707963f);
                        targetW[(size_t) (i + 1)] = std::sin (t * 1.5707963f);
                        break;
                    }
                }
            }

            // 2. Suavizado temporal (crossfade / decay entre granos)
            if (needsGainSnap)
            {
                for (int i = 0; i < count; ++i)
                    nodeGains[(size_t) i] = targetW[(size_t) i];
                needsGainSnap = false;
            }
            else
            {
                const float dClamp = std::clamp (decaySec, 0.01f, 3.0f);
                const float alphaIn  = 1.0f - std::exp (-1.0f / (float) (std::max (0.004, (double) dClamp * 0.16) * sampleRate));
                const float alphaOut = 1.0f - std::exp (-1.0f / (float) (std::max (0.008, (double) dClamp * 0.45) * sampleRate));

                for (int i = 0; i < count; ++i)
                {
                    const float tgt = targetW[(size_t) i];
                    float& g = nodeGains[(size_t) i];
                    if (tgt > g)
                        g += (tgt - g) * alphaIn;
                    else
                        g += (tgt - g) * alphaOut;

                    if (g < 1.0e-5f && tgt <= 0.0f)
                        g = 0.0f;
                }
            }
            for (int i = count; i < kMaxTimelineNodes; ++i)
                nodeGains[(size_t) i] = 0.0f;

            // LFO organico muy suave
            orgPhase += (0.28 + 0.17 * voiceSeed) / sampleRate;
            if (orgPhase >= 1.0) orgPhase -= 1.0;
            const float orgLfo = 0.5f + 0.5f * std::sin (6.2831853f * (float) orgPhase);

            float sumSig = 0.0f;
            float sumSq  = 0.0f;
            float weightedNoise = 0.0f;
            float weightedBright = 0.0f;
            float sumWeight = 0.0f;

            for (int i = 0; i < count; ++i)
            {
                const float gNode = nodeGains[(size_t) i];
                if (gNode <= 0.0004f)
                    continue;

                const auto& bn = nodes[(size_t) i];
                const double orgDetune = 1.0 + (double) ((orgLfo - 0.5f) * 0.0055f * bn.organicAmt);
                const double dtFund = baseDt * (double) bn.pitchRatio * orgDetune;
                const double noteHz = dtFund * sampleRate;

                float grainSig = 0.0f;
                float harmSig  = 0.0f;

                // Capa A: Micro-bucle real del audio cargado (STRAIGHTEN bajo/medio)
                if (bn.straightenAmt < 0.999f && bn.audio != nullptr && bn.audio->loopLen > 16)
                {
                    const auto* ga = bn.audio.get();
                    const double detHz = std::max (20.0, (double) ga->detectedHz);
                    const double dtSample = (noteHz / detHz) * (ga->sampleRate / sampleRate);

                    int mip = 0;
                    if      (dtSample > 4.2) mip = 3;
                    else if (dtSample > 2.1) mip = 2;
                    else if (dtSample > 1.15) mip = 1;

                    const auto& buf = ga->mips[(size_t) mip];
                    const int len = ga->loopLen;

                    double& sp = samplePhases[(size_t) i];
                    if (sp >= (double) len) sp = std::fmod (sp, (double) len);
                    if (sp < 0.0) sp = 0.0;

                    const int i0 = std::clamp ((int) sp, 0, len - 1);
                    const float fr = (float) (sp - (double) i0);
                    grainSig = buf[(size_t) i0] + (buf[(size_t) (i0 + 1)] - buf[(size_t) i0]) * fr;

                    // Organic: segunda lectura ligeramente desplazada para efecto chorus vivo
                    if (bn.organicAmt > 0.02f)
                    {
                        double sp2 = sp + (double) len * (0.37 + 0.06 * (double) orgLfo);
                        if (sp2 >= (double) len) sp2 -= (double) len;
                        const int j0 = std::clamp ((int) sp2, 0, len - 1);
                        const float jfr = (float) (sp2 - (double) j0);
                        const float g2 = buf[(size_t) j0] + (buf[(size_t) (j0 + 1)] - buf[(size_t) j0]) * jfr;
                        grainSig = grainSig * (1.0f - 0.35f * bn.organicAmt) + g2 * (0.45f * bn.organicAmt);
                    }

                    // Detail: esculpe suavemente los agudos del fragmento real
                    if (bn.detailAmt < 0.98f)
                    {
                        const float lpCoef = std::clamp (0.025f + bn.detailAmt * bn.detailAmt * 0.90f, 0.025f, 0.99f);
                        detailLp[(size_t) i] += (grainSig - detailLp[(size_t) i]) * lpCoef;
                        grainSig = detailLp[(size_t) i];
                    }
                    else
                    {
                        detailLp[(size_t) i] = grainSig;
                    }

                    sp += dtSample;
                    if (sp >= (double) len)
                        sp -= std::floor (sp / (double) len) * (double) len;
                }

                // Capa B: Resintesis armonica pura de 1 ciclo (STRAIGHTEN medio/alto)
                if (bn.straightenAmt > 0.001f)
                {
                    const float maxHarm = (float) (0.42 / std::max (1.0e-5, dtFund));
                    int band = kNumOctaveBands - 1;
                    if      (maxHarm >= 48.0f) band = 0;
                    else if (maxHarm >= 24.0f) band = 1;
                    else if (maxHarm >= 12.0f) band = 2;
                    else if (maxHarm >= 6.0f)  band = 3;
                    else if (maxHarm >= 3.0f)  band = 4;
                    else if (maxHarm >= 1.5f)  band = 5;

                    double& hp = harmPhases[(size_t) i];
                    const double pIdx = hp * (double) kTableSize;
                    const int i0 = (int) pIdx & (kTableSize - 1);
                    const float fr = (float) (pIdx - (double) i0);

                    const auto& tA = bn.tableA[(size_t) band];
                    const auto& tB = bn.tableB[(size_t) band];
                    const float vA = tA[(size_t) i0] + (tA[(size_t) (i0 + 1)] - tA[(size_t) i0]) * fr;
                    const float vB = tB[(size_t) i0] + (tB[(size_t) (i0 + 1)] - tB[(size_t) i0]) * fr;

                    hp += std::min (0.45, dtFund);
                    if (hp >= 1.0) hp -= std::floor (hp);

                    harmSig = vA + (vB - vA) * (orgLfo * bn.organicAmt);
                }

                float nodeSig = grainSig;
                if (bn.straightenAmt >= 0.999f)
                    nodeSig = harmSig;
                else if (bn.straightenAmt > 0.001f)
                    nodeSig = grainSig * std::cos (bn.straightenAmt * 1.5707963f)
                            + harmSig  * std::sin (bn.straightenAmt * 1.5707963f);

                const float wEff = gNode;
                sumSig += nodeSig * bn.level * wEff;
                sumSq  += wEff * wEff;
                weightedNoise  += bn.noiseAmt * wEff;
                weightedBright += bn.noiseBright * wEff;
                sumWeight += wEff;
            }

            if (sumSq > 1.0e-6f)
                sumSig /= std::max (1.0f, std::sqrt (sumSq));

            if (sumWeight > 1.0e-4f)
            {
                const float nAmt    = weightedNoise  / sumWeight;
                const float nBright = weightedBright / sumWeight;
                if (nAmt > 0.002f)
                {
                    rngState ^= rngState << 13;
                    rngState ^= rngState >> 17;
                    rngState ^= rngState << 5;
                    const float w = (float) (int32_t) rngState * (1.0f / 2147483648.0f);
                    const float lpCoeff = 0.04f + 0.55f * nBright;
                    noiseLp += (w - noiseLp) * lpCoeff;
                    noiseHp += (noiseLp - noiseHp) * (0.005f + 0.06f * nBright);
                    const float shapedNoise = noiseLp - noiseHp * (0.65f * nBright);
                    sumSig += shapedNoise * nAmt * 0.22f;
                }
            }

            return sumSig;
        }

    private:
        double sampleRate = 44100.0;
        std::array<double, kMaxTimelineNodes> harmPhases {};
        std::array<double, kMaxTimelineNodes> samplePhases {};
        std::array<float, kMaxTimelineNodes>  nodeGains {};
        std::array<float, kMaxTimelineNodes>  detailLp {};
        bool needsGainSnap = true;
        double orgPhase = 0.0;
        uint32_t rngState = 0x12345678u;
        float noiseLp = 0.0f, noiseHp = 0.0f;
    };

    // Reproductor de preescucha directa al pulsar los circulos de la nube
    class FrakmentsPreviewPlayer
    {
    public:
        void prepare (double sr)
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            sampleRate = sr > 0.0 ? sr : 44100.0;
            osc.prepare (sampleRate);
            env = 0.0f;
            held = false;
            minHoldSamples = 0;
        }

        void trigger (const Fragment& frag)
        {
            TimelineNode previewNode;
            previewNode.timelinePos = 0.0f;
            previewNode.level       = 1.0f;
            previewNode.pitchSemis  = 0.0f;
            previewNode.straighten  = 0.0f;
            previewNode.detail      = 0.90f;
            previewNode.noise       = 0.0f;
            previewNode.organic     = 0.12f;

            auto nextSnap = std::make_shared<Snapshot>();
            nextSnap->nodes.push_back (bakeNode (frag, previewNode));
            const float hz = (frag.audio != nullptr && frag.audio->detectedHz > 20.0f)
                ? frag.audio->detectedHz
                : 261.6256f;

            const juce::SpinLock::ScopedLockType sl (lock);
            snap = std::move (nextSnap);
            previewHz = (double) hz;
            osc.reset (0.0f);
            held = true;
            minHoldSamples = (int) (sampleRate * 0.22);
        }

        void release()
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            held = false;
        }

        void process (juce::AudioBuffer<float>& out) noexcept
        {
            const juce::SpinLock::ScopedTryLockType sl (lock);
            if (! sl.isLocked() || snap == nullptr)
                return;

            if (! held && minHoldSamples <= 0 && env <= 0.0002f)
                return;

            const int numSamples = out.getNumSamples();
            const int numCh = out.getNumChannels();
            if (numSamples <= 0 || numCh < 1)
                return;

            float* outL = out.getWritePointer (0);
            float* outR = (numCh > 1) ? out.getWritePointer (1) : nullptr;

            const double dt = previewHz / std::max (1000.0, sampleRate);
            const float attCoef = 1.0f - std::exp (-1.0f / (0.006f * (float) sampleRate));
            const float relCoef = std::exp (-1.0f / (0.140f * (float) sampleRate));

            for (int i = 0; i < numSamples; ++i)
            {
                if (minHoldSamples > 0)
                    --minHoldSamples;

                if (held || minHoldSamples > 0)
                    env += (1.0f - env) * attCoef;
                else
                    env *= relCoef;

                if (env <= 0.0001f && ! held && minHoldSamples <= 0)
                {
                    env = 0.0f;
                    break;
                }

                const float s = osc.processSample (snap.get(), 0.0f, dt, 0.25, 0.05f) * env * 0.34f;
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
        double previewHz = 261.6256;
        bool held = false;
        int minHoldSamples = 0;
        float env = 0.0f;
    };
}
