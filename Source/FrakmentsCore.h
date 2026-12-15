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
    inline constexpr int kPartFftSize      = 1 << kPartFftOrder;     // 8192 (~186 ms) para resolucion de parciales
    inline constexpr int kFragRawLen       = 16384;                  // ~371 ms de audio capturado por grano
    inline constexpr int kMaxPartials      = 48;                     // hasta 48 parciales estereo complejos por grano
    inline constexpr int kNumEvoFrames     = 4;                      // 4 frames suaves de micro-evolucion timbrica (p >= 1)
    inline constexpr int kCtrlBlock        = 32;                     // control-rate cada 32 muestras (~0.67 ms @ 48kHz)
    inline constexpr int kMaxActiveSlots   = 80;                     // pool de parciales activos
    inline constexpr int kSineLutOrder     = 12;
    inline constexpr int kSineLutSize      = 1 << kSineLutOrder;     // 4096 muestras + 1 guardia
    inline constexpr uint32_t kSineShift   = 32u - static_cast<uint32_t> (kSineLutOrder);
    inline constexpr uint32_t kSineFracMask = (1u << kSineShift) - 1u;
    inline constexpr float kSineInvFrac    = 1.0f / static_cast<float> (1u << kSineShift);
    inline constexpr uint32_t kQuarterPhase = 0x40000000u;           // +90 grados para coseno exacto sin coste
    inline constexpr int kChorusBufSize    = 1024;
    inline constexpr int kChorusMask       = kChorusBufSize - 1;
    inline constexpr int kMaxCloudFrags    = 36;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kNumNoiseBands    = 16;
    inline constexpr float kC4Hz           = 261.625565f;
    inline constexpr float kTwoPiF         = 6.28318530718f;
    inline constexpr float kHalfPiF        = 1.57079632679f;
    inline constexpr float kPiF            = 3.14159265359f;

    inline const std::array<float, kSineLutSize + 1>& getSineLut() noexcept
    {
        static const auto lut = [] ()
        {
            std::array<float, kSineLutSize + 1> t {};
            for (int i = 0; i < kSineLutSize; ++i)
                t[static_cast<size_t> (i)] = std::sin (kTwoPiF * static_cast<float> (i) / static_cast<float> (kSineLutSize));
            t[static_cast<size_t> (kSineLutSize)] = t[0];
            return t;
        }();
        return lut;
    }

    // Fases base naturales por indice de parcial (p=0 en 0, p>=1 dispersas para evitar timbre robotico tipo diente de sierra)
    inline const std::array<uint32_t, kMaxPartials>& getCoherentPartPhases() noexcept
    {
        static const auto ph = [] ()
        {
            std::array<uint32_t, kMaxPartials> arr {};
            arr[0] = 0u;
            for (int p = 1; p < kMaxPartials; ++p)
            {
                const double g = std::fmod (static_cast<double> (p) * 0.6180339887498949 + 0.17 * std::sin (static_cast<double> (p) * 1.91), 1.0);
                const double pos01 = (g < 0.0) ? (g + 1.0) : g;
                arr[static_cast<size_t> (p)] = static_cast<uint32_t> (pos01 * 4294967296.0);
            }
            return arr;
        }();
        return ph;
    }

    inline float lookupSine32 (uint32_t phase, const float* lut) noexcept
    {
        const uint32_t idx = phase >> kSineShift;
        const float frac = static_cast<float> (phase & kSineFracMask) * kSineInvFrac;
        const float y0 = lut[idx];
        return y0 + (lut[idx + 1u] - y0) * frac;
    }

    inline void computeConstantPowerStereoPan (float pan, float& gLL, float& gLR, float& gRL, float& gRR) noexcept
    {
        const float p = std::clamp (pan, -1.0f, 1.0f);
        if (std::abs (p) < 1.0e-5f)
        {
            gLL = 1.0f; gLR = 0.0f; gRL = 0.0f; gRR = 1.0f;
            return;
        }
        const float angle = (p + 1.0f) * 0.7853981633974483f;
        constexpr float kSqrt2 = 1.4142135623730951f;
        constexpr float kInvSqrt2 = 0.7071067811865475f;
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
        float straighten = 0.0f;   // 0..1 (0 = timbre fiel real del sample, 1 = aplanado tipo wavetable conservando acorde)
        float detail = 1.0f;       // 0..1 (1 = todos los parciales, 0 = senoidal pura sin fugas)
        float noise = 0.0f;        // 0..1 (convierte progresivamente los parciales en ruido afinado)
        float organic = 0.0f;      // 0..1 (movimiento + amplitud estereo + chorus dimensional)
        float pan = 0.0f;          // -1..+1 panoramizacion estereo individual del grano
        juce::Colour colour { 0xff2ee6a6 };
    };

    struct Partial
    {
        float baseRatio = 1.0f;
        float ampL = 0.0f;
        float ampR = 0.0f;
        float cosLR = 1.0f;        // fase real entre canal L y R extraida del sample
        float sinLR = 0.0f;
        float flatAmpL = 0.0f;     // envolvente aplanada tipo wavetable (STRAIGHTEN = 100%, conservando acorde)
        float flatAmpR = 0.0f;
        float flatCosLR = 1.0f;
        float flatSinLR = 0.0f;
        std::array<float, kNumEvoFrames> evoGain { 1.0f, 1.0f, 1.0f, 1.0f };
        float power = 0.0f;
    };

    struct BakedAudio
    {
        uint64_t sampleRevision = 0;
        int cloudIndex = -1;
        float refFreqHz = kC4Hz;
        float bakedSampleRate = 44100.0f;
        float noiseBright = 0.5f;
        float noiseWarmth = 0.5f;
        float p0BoostToPure = 1.0f; // compensa suavemente si la fundamental es muy debil al bajar DETAIL a 0%
        int numPartials = 0;
        std::array<Partial, kMaxPartials> partials {};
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

    // Nube de fabrica rica, organica y estereo real (con formantes, fase L/R natural y evolucion sutil sin wobble en la fundamental)
    inline std::vector<Fragment> createDefaultCloud()
    {
        std::vector<Fragment> cloud;
        cloud.reserve (16);

        struct PresetSpec { float bright; float noise; float oddMix; float formant; float hue; float width; };
        static constexpr PresetSpec kSpecs[16] =
        {
            { 0.14f, 0.04f, 0.25f, 2.5f, 0.02f, 0.32f },
            { 0.22f, 0.08f, 0.50f, 3.2f, 0.08f, 0.42f },
            { 0.30f, 0.14f, 0.65f, 4.1f, 0.14f, 0.48f },
            { 0.38f, 0.06f, 0.35f, 5.0f, 0.20f, 0.54f },
            { 0.45f, 0.18f, 0.58f, 3.6f, 0.28f, 0.60f },
            { 0.52f, 0.10f, 0.78f, 6.2f, 0.36f, 0.45f },
            { 0.58f, 0.22f, 0.48f, 4.8f, 0.43f, 0.68f },
            { 0.65f, 0.10f, 0.42f, 7.5f, 0.49f, 0.58f },
            { 0.72f, 0.16f, 0.72f, 5.5f, 0.55f, 0.72f },
            { 0.78f, 0.25f, 0.62f, 8.8f, 0.61f, 0.62f },
            { 0.84f, 0.10f, 0.44f, 6.8f, 0.67f, 0.76f },
            { 0.88f, 0.18f, 0.76f, 9.6f, 0.73f, 0.64f },
            { 0.92f, 0.08f, 0.32f, 11.2f, 0.79f, 0.80f },
            { 0.95f, 0.30f, 0.86f, 7.2f, 0.85f, 0.70f },
            { 0.60f, 0.35f, 0.52f, 4.4f, 0.91f, 0.82f },
            { 0.44f, 0.12f, 0.88f, 5.8f, 0.97f, 0.56f }
        };

        for (int i = 0; i < 16; ++i)
        {
            const auto& sp = kSpecs[i];
            Fragment f;
            f.id = i;
            f.brightness = sp.bright;
            f.noisiness = sp.noise;
            f.energy = 0.80f;
            f.sourcePos01 = static_cast<float> (i) / 15.0f;
            f.cloudX = 0.07f + 0.86f * f.sourcePos01;
            f.cloudY = 0.15f + 0.70f * (1.0f - sp.bright);
            f.colour = juce::Colour::fromHSV (sp.hue, 0.80f, 0.92f, 1.0f);
            f.refFreqHz = kC4Hz;
            f.sampleRate = 44100.0f;
            f.isStereo = true;

            f.rawAudioL.assign (static_cast<size_t> (kFragRawLen), 0.0f);
            f.rawAudioR.assign (static_cast<size_t> (kFragRawLen), 0.0f);
            const float roll = 0.68f + (1.0f - sp.bright) * 1.45f;
            const double wBase = 6.28318530718 * static_cast<double> (kC4Hz) / 44100.0;

            for (int h = 1; h <= 36; ++h)
            {
                const float hf = static_cast<float> (h);
                const bool isOdd = (h % 2) == 1;
                const float oddW = isOdd ? 1.0f : (1.0f - 0.52f * sp.oddMix);
                // Resonancia formante calida para cuerpo tipo pad/cuerda/coro (no simple onda plana)
                const float df = (hf - sp.formant) / (1.8f + sp.bright * 3.5f);
                const float formantBoost = 1.0f + 0.85f * std::exp (-df * df);

                // Ligera riqueza inarmonica/shimmer SOLO en armonicos superiores (h >= 5); fundamental y bajos intactos
                const float det = (h >= 5)
                    ? (std::sin (hf * 2.13f + static_cast<float> (i) * 1.7f) * 0.012f * (0.3f + sp.bright))
                    : 0.0f;
                const float ratio = hf + det;
                const float mag = std::pow (hf, -roll) * oddW * formantBoost
                                * (0.72f + 0.28f * std::cos (hf * (0.42f + sp.bright * 0.9f) + static_cast<float> (i)));

                const float panH = (h == 1) ? 0.0f
                    : std::sin (hf * 1.61803f + static_cast<float> (i) * 0.85f) * sp.width * 0.65f;
                const float ang = (panH + 1.0f) * 0.78539816f;
                const float magL = mag * std::cos (ang) * 1.4142135f;
                const float magR = mag * std::sin (ang) * 1.4142135f;

                const float phL = static_cast<float> (h) * 2.39996f + static_cast<float> (i) * 0.41f;
                // Diferencia de fase estereo L/R natural para amplitud calida en h >= 2
                const float dPhi = (h >= 2) ? (sp.width * 1.35f * std::sin (hf * 1.17f + static_cast<float> (i))) : 0.0f;
                const float phR = phL + dPhi;
                const double w1 = wBase * static_cast<double> (ratio);

                // Micro-evolucion suave solo en armonicos altos (h >= 5) durante la ventana del grano
                const float evoDepth = (h >= 5) ? (0.18f * std::min (1.0f, (hf - 4.0f) / 10.0f)) : 0.0f;
                const double evoW = 6.28318530718 * (0.35 + 0.15 * std::sin (hf * 0.73f)) / static_cast<double> (kFragRawLen);

                for (int s = 0; s < kFragRawLen; ++s)
                {
                    const float env = (evoDepth > 0.0f) ? (1.0f + evoDepth * std::sin (static_cast<float> (evoW * static_cast<double> (s)) + hf)) : 1.0f;
                    const float arg = static_cast<float> (w1 * static_cast<double> (s));
                    f.rawAudioL[static_cast<size_t> (s)] += (magL * env) * std::sin (arg + phL);
                    f.rawAudioR[static_cast<size_t> (s)] += (magR * env) * std::sin (arg + phR);
                }
            }

            double eSum = 0.0;
            for (int s = 0; s < kFragRawLen; ++s)
            {
                const double l = static_cast<double> (f.rawAudioL[static_cast<size_t> (s)]);
                const double r = static_cast<double> (f.rawAudioR[static_cast<size_t> (s)]);
                eSum += 0.5 * (l * l + r * r);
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

    // Analiza el sample completo capturando fragmentos estereo reales
    inline std::vector<Fragment> analyzeSampleToCloud (const SamplerData& data)
    {
        if (data.numSamples < 256 || data.ch0.empty())
            return {};

        const int totalSamples = data.numSamples;
        const double sr = data.sampleRate > 0.0 ? data.sampleRate : 44100.0;
        const bool hasCh1 = (data.numChannels > 1 && static_cast<int> (data.ch1.size()) >= totalSamples);

        auto readMonoSample = [&] (int idx, bool useLeftOnly) noexcept -> float
        {
            const int ci = std::clamp (idx, 0, totalSamples - 1);
            const float s0 = data.ch0[static_cast<size_t> (ci)];
            if (hasCh1 && ! useLeftOnly)
                return 0.5f * (s0 + data.ch1[static_cast<size_t> (ci)]);
            return s0;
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
                const float s = readMonoSample (st + i, false);
                e += static_cast<double> (s) * static_cast<double> (s);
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

            bool useLeftOnly = false;
            if (hasCh1)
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
                    useLeftOnly = true;
            }

            Fragment frag;
            frag.id = fi;
            frag.sampleRate = static_cast<float> (sr);
            frag.sourcePos01 = static_cast<float> (center) / static_cast<float> (std::max (1, totalSamples - 1));
            frag.isStereo = hasCh1;
            frag.rawAudioL.resize (static_cast<size_t> (rawLen));
            frag.rawAudioR.resize (static_cast<size_t> (rawLen));

            std::vector<float> monoSlice (static_cast<size_t> (rawLen));
            double rmsAcc = 0.0;
            for (int i = 0; i < rawLen; ++i)
            {
                const int ci = std::clamp (sliceStart + i, 0, totalSamples - 1);
                const float sl = data.ch0[static_cast<size_t> (ci)];
                const float srSamp = hasCh1 ? data.ch1[static_cast<size_t> (ci)] : sl;
                frag.rawAudioL[static_cast<size_t> (i)] = sl;
                frag.rawAudioR[static_cast<size_t> (i)] = srSamp;

                const float sm = useLeftOnly ? sl : (0.5f * (sl + srSamp));
                monoSlice[static_cast<size_t> (i)] = sm;
                rmsAcc += 0.5 * (static_cast<double> (sl) * static_cast<double> (sl)
                               + static_cast<double> (srSamp) * static_cast<double> (srSamp));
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
                    const float wAna = 0.5f * (1.0f - std::cos (kTwoPiF * static_cast<float> (i) / static_cast<float> (std::max (1, anaSubLen - 1))));
                    fftBuf[static_cast<size_t> (padOff + i)] = monoSlice[static_cast<size_t> (subSt + i)] * wAna;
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
            for (int b = 2; b < numBins; ++b)
            {
                const float hz = static_cast<float> (b) * binHz;
                if (hz >= 40.0f && hz <= 16000.0f)
                {
                    const float m = avgMag[static_cast<size_t> (b)];
                    const double logF = std::log2 (static_cast<double> (hz) / 40.0) / std::log2 (16000.0 / 40.0);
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
            estimatePitchCmndf (monoSlice.data() + pitchOff, pitchWin, sr, estHz, estClarity);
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

    // Extrae hasta 48 parciales estereo complejos (fase real L/R, micro-evolucion suave en superiores y perfil wavetable para STRAIGHTEN)
    inline std::shared_ptr<const BakedAudio> bakeAudio (const Fragment& frag, int cloudIdx, uint64_t sampleRev)
    {
        auto audio = std::make_shared<BakedAudio>();
        audio->sampleRevision = sampleRev;
        audio->cloudIndex = cloudIdx;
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
        if (rawLen < 32)
            return audio;

        const bool hasRight = frag.isStereo && static_cast<int> (frag.rawAudioR.size()) == rawLen;
        juce::dsp::FFT fft (kPartFftOrder);
        const int numBins = kPartFftSize / 2;
        const int anaWinLen = std::min (kPartFftSize, rawLen);
        const int numAnaFrames = (rawLen >= kPartFftSize + 512) ? kNumEvoFrames : 1;
        const float binHz = audio->bakedSampleRate / static_cast<float> (kPartFftSize);

        std::vector<float> hann (static_cast<size_t> (anaWinLen), 0.0f);
        for (int n = 0; n < anaWinLen; ++n)
            hann[static_cast<size_t> (n)] = 0.5f * (1.0f - std::cos (kTwoPiF * static_cast<float> (n) / static_cast<float> (std::max (1, anaWinLen - 1))));

        std::vector<float> fftBufL (static_cast<size_t> (kPartFftSize * 2), 0.0f);
        std::vector<float> fftBufR (static_cast<size_t> (kPartFftSize * 2), 0.0f);
        std::vector<float> framePow (static_cast<size_t> (kNumEvoFrames * numBins), 0.0f);
        std::vector<double> avgPowL (static_cast<size_t> (numBins), 0.0);
        std::vector<double> avgPowR (static_cast<size_t> (numBins), 0.0);
        std::vector<double> crossRe (static_cast<size_t> (numBins), 0.0);
        std::vector<double> crossIm (static_cast<size_t> (numBins), 0.0);

        for (int f = 0; f < numAnaFrames; ++f)
        {
            const int st = (numAnaFrames == 1)
                ? 0
                : static_cast<int> (std::round (static_cast<double> (f) / static_cast<double> (numAnaFrames - 1) * static_cast<double> (rawLen - anaWinLen)));
            const int padOff = (kPartFftSize - anaWinLen) / 2;

            std::fill (fftBufL.begin(), fftBufL.end(), 0.0f);
            for (int n = 0; n < anaWinLen; ++n)
                fftBufL[static_cast<size_t> (padOff + n)] = frag.rawAudioL[static_cast<size_t> (st + n)] * hann[static_cast<size_t> (n)];
            fft.performRealOnlyForwardTransform (fftBufL.data());

            if (hasRight)
            {
                std::fill (fftBufR.begin(), fftBufR.end(), 0.0f);
                for (int n = 0; n < anaWinLen; ++n)
                    fftBufR[static_cast<size_t> (padOff + n)] = frag.rawAudioR[static_cast<size_t> (st + n)] * hann[static_cast<size_t> (n)];
                fft.performRealOnlyForwardTransform (fftBufR.data());
            }

            float* fPowRow = framePow.data() + static_cast<size_t> (f * numBins);
            for (int b = 1; b < numBins; ++b)
            {
                const double reL = static_cast<double> (fftBufL[static_cast<size_t> (2 * b)]);
                const double imL = static_cast<double> (fftBufL[static_cast<size_t> (2 * b + 1)]);
                const double pL = reL * reL + imL * imL;
                avgPowL[static_cast<size_t> (b)] += pL;

                if (hasRight)
                {
                    const double reR = static_cast<double> (fftBufR[static_cast<size_t> (2 * b)]);
                    const double imR = static_cast<double> (fftBufR[static_cast<size_t> (2 * b + 1)]);
                    const double pR = reR * reR + imR * imR;
                    avgPowR[static_cast<size_t> (b)] += pR;
                    // Espectro cruzado R * conj(L) -> angulo = phiR - phiL
                    crossRe[static_cast<size_t> (b)] += (reR * reL + imR * imL);
                    crossIm[static_cast<size_t> (b)] += (imR * reL - reR * imL);
                    fPowRow[b] = static_cast<float> (0.5 * (pL + pR));
                }
                else
                {
                    avgPowR[static_cast<size_t> (b)] += pL;
                    crossRe[static_cast<size_t> (b)] += pL;
                    fPowRow[b] = static_cast<float> (pL);
                }
            }
        }

        if (numAnaFrames == 1)
        {
            for (int f = 1; f < kNumEvoFrames; ++f)
                std::copy_n (framePow.data(), static_cast<size_t> (numBins), framePow.data() + static_cast<size_t> (f * numBins));
        }

        const double invFrames = 1.0 / static_cast<double> (numAnaFrames);
        std::vector<float> totalMag (static_cast<size_t> (numBins), 0.0f);
        float globalMaxMag = 0.0f;
        for (int b = 1; b < numBins; ++b)
        {
            avgPowL[static_cast<size_t> (b)] *= invFrames;
            avgPowR[static_cast<size_t> (b)] *= invFrames;
            const float m = static_cast<float> (std::sqrt (0.5 * (avgPowL[static_cast<size_t> (b)] + avgPowR[static_cast<size_t> (b)])));
            totalMag[static_cast<size_t> (b)] = m;
            globalMaxMag = std::max (globalMaxMag, m);
        }

        if (globalMaxMag <= 1.0e-7f)
            return audio;

        struct RawPeak
        {
            int bin = 0;
            float hz = kC4Hz;
            float ampL = 0.0f;
            float ampR = 0.0f;
            float cosLR = 1.0f;
            float sinLR = 0.0f;
            std::array<float, kNumEvoFrames> evoGain { 1.0f, 1.0f, 1.0f, 1.0f };
            float power = 0.0f;
            float sortScore = 0.0f;
        };

        std::vector<RawPeak> peaks;
        peaks.reserve (384);

        const int minBin = std::max (2, static_cast<int> (std::ceil (28.0f / binHz)));
        const int maxBin = std::min (numBins - 3, static_cast<int> (std::floor (17500.0f / binHz)));
        const float magFloor = globalMaxMag * 0.0014f;

        for (int b = minBin; b <= maxBin; ++b)
        {
            const float mc = totalMag[static_cast<size_t> (b)];
            const float ml = totalMag[static_cast<size_t> (b - 1)];
            const float mr = totalMag[static_cast<size_t> (b + 1)];
            if (mc < magFloor || mc < ml || mc <= mr)
                continue;

            const float l0 = std::log (std::max (1.0e-9f, ml));
            const float l1 = std::log (std::max (1.0e-9f, mc));
            const float l2 = std::log (std::max (1.0e-9f, mr));
            const float den = l0 - 2.0f * l1 + l2;
            const float delta = (std::abs (den) > 1.0e-9f) ? std::clamp (0.5f * (l0 - l2) / den, -0.5f, 0.5f) : 0.0f;
            const float peakHz = std::max (25.0f, (static_cast<float> (b) + delta) * binHz);

            const double pL = avgPowL[static_cast<size_t> (b - 1)] + avgPowL[static_cast<size_t> (b)] + avgPowL[static_cast<size_t> (b + 1)];
            const double pR = avgPowR[static_cast<size_t> (b - 1)] + avgPowR[static_cast<size_t> (b)] + avgPowR[static_cast<size_t> (b + 1)];
            const float aL = static_cast<float> (std::sqrt (pL));
            const float aR = static_cast<float> (std::sqrt (pR));
            const float pw = static_cast<float> (0.5 * (pL + pR));

            // Fase diferencial real L/R medida en el lobulo principal
            const double cr = crossRe[static_cast<size_t> (b - 1)] + crossRe[static_cast<size_t> (b)] + crossRe[static_cast<size_t> (b + 1)];
            const double ci = crossIm[static_cast<size_t> (b - 1)] + crossIm[static_cast<size_t> (b)] + crossIm[static_cast<size_t> (b + 1)];
            const double cMag = std::hypot (cr, ci);
            const float cosLR = (cMag > 1.0e-12) ? static_cast<float> (cr / cMag) : 1.0f;
            const float sinLR = (cMag > 1.0e-12) ? static_cast<float> (ci / cMag) : 0.0f;

            // Evolucion temporal por frame alrededor del pico
            RawPeak pk;
            pk.bin = b;
            pk.hz = peakHz;
            pk.ampL = aL;
            pk.ampR = aR;
            pk.cosLR = cosLR;
            pk.sinLR = sinLR;
            pk.power = pw;
            const float spectralBalance = 1.0f / (1.0f + 0.00012f * peakHz);
            pk.sortScore = pw * (0.55f + 0.45f * spectralBalance);

            const double avgFrameP = std::max (1.0e-14, 0.5 * (pL + pR));
            for (int f = 0; f < kNumEvoFrames; ++f)
            {
                const float* row = framePow.data() + static_cast<size_t> (f * numBins);
                const double fp = static_cast<double> (row[b - 1]) + static_cast<double> (row[b]) + static_cast<double> (row[b + 1]);
                const float ratioG = static_cast<float> (std::sqrt (std::max (0.0, fp) / avgFrameP));
                pk.evoGain[static_cast<size_t> (f)] = std::clamp (ratioG, 0.48f, 1.58f);
            }

            peaks.push_back (pk);
        }

        if (peaks.empty())
        {
            RawPeak fb;
            fb.hz = audio->refFreqHz;
            fb.ampL = fb.ampR = 1.0f;
            fb.power = fb.sortScore = 1.0f;
            peaks.push_back (fb);
        }

        // Ordenar por potencia y fusionar solo lobulos FFT duplicados (< 0.85 * binHz, ~4.5 Hz) para conservar riqueza y unison real
        std::sort (peaks.begin(), peaks.end(), [] (const RawPeak& a, const RawPeak& b)
        {
            return a.power > b.power;
        });

        const float minSepHz = std::max (3.5f, binHz * 0.85f);
        std::vector<RawPeak> merged;
        merged.reserve (kMaxPartials * 2);
        for (const auto& pk : peaks)
        {
            bool absorbed = false;
            for (auto& dst : merged)
            {
                if (std::abs (pk.hz - dst.hz) < minSepHz)
                {
                    dst.ampL = std::hypot (dst.ampL, pk.ampL);
                    dst.ampR = std::hypot (dst.ampR, pk.ampR);
                    dst.power += pk.power;
                    const float spectralBalance = 1.0f / (1.0f + 0.00012f * dst.hz);
                    dst.sortScore = dst.power * (0.55f + 0.45f * spectralBalance);
                    absorbed = true;
                    break;
                }
            }
            if (! absorbed)
            {
                merged.push_back (pk);
                if (static_cast<int> (merged.size()) >= kMaxPartials * 2)
                    break;
            }
        }

        // Identificar parcial 0 (fundamental) limpio para que DETAIL = 0% deje una senoidal pura
        float maxPow = 0.0f;
        for (const auto& pk : merged)
            maxPow = std::max (maxPow, pk.power);

        int fundIdx = -1;
        for (int i = 0; i < static_cast<int> (merged.size()); ++i)
        {
            const auto& pk = merged[static_cast<size_t> (i)];
            const bool nearRef = (std::abs (pk.hz / std::max (20.0f, audio->refFreqHz) - 1.0f) < 0.06f);
            const float minP = nearRef ? (maxPow * 0.03f) : (maxPow * 0.05f);
            if (pk.hz <= 1400.0f && pk.power >= minP)
            {
                if (fundIdx < 0 || pk.hz < merged[static_cast<size_t> (fundIdx)].hz)
                    fundIdx = i;
            }
        }
        if (fundIdx < 0)
            fundIdx = 0;

        if (fundIdx != 0)
            std::swap (merged[0], merged[static_cast<size_t> (fundIdx)]);

        if (merged.size() > 2)
        {
            std::sort (merged.begin() + 1, merged.end(), [] (const RawPeak& a, const RawPeak& b)
            {
                return a.sortScore > b.sortScore;
            });
        }

        const int count = std::min (kMaxPartials, static_cast<int> (merged.size()));
        audio->numPartials = count;

        // Normalizar energia RMS estereo total
        double sumPow = 0.0;
        for (int i = 0; i < count; ++i)
            sumPow += 0.5 * (static_cast<double> (merged[static_cast<size_t> (i)].ampL) * static_cast<double> (merged[static_cast<size_t> (i)].ampL)
                           + static_cast<double> (merged[static_cast<size_t> (i)].ampR) * static_cast<double> (merged[static_cast<size_t> (i)].ampR));

        const float targetRms = 0.34f * (0.76f + 0.24f * frag.energy);
        const float gain = (sumPow > 1.0e-12) ? (targetRms / static_cast<float> (std::sqrt (sumPow))) : 0.0f;

        // Detectar hasta 4 raices del acorde usando ratios exactos (sin redondeo 12-TET que desafinaba armonicos)
        struct ChordAnchor { float ratio; float strength; };
        std::vector<ChordAnchor> anchors;
        anchors.reserve (4);
        for (int i = 0; i < count && static_cast<int> (anchors.size()) < 4; ++i)
        {
            const float r = std::clamp (merged[static_cast<size_t> (i)].hz / audio->refFreqHz, 0.06f, 64.0f);
            if (i > 0 && merged[static_cast<size_t> (i)].power < maxPow * 0.14f)
                continue;

            bool isHarmonicOfAnchor = false;
            for (const auto& anc : anchors)
            {
                const float h = std::round (r / anc.ratio);
                if (h >= 1.0f && h <= 8.0f && std::abs (r / (h * anc.ratio) - 1.0f) < 0.024f)
                {
                    isHarmonicOfAnchor = true;
                    break;
                }
            }
            if (! isHarmonicOfAnchor)
            {
                const float relAmp = std::sqrt (std::max (1.0e-6f, merged[static_cast<size_t> (i)].power / std::max (1.0e-8f, maxPow)));
                anchors.push_back ({ r, std::clamp (relAmp, 0.35f, 1.0f) });
            }
        }
        if (anchors.empty())
            anchors.push_back ({ 1.0f, 1.0f });

        // Calcular perfil wavetable para STRAIGHTEN (aplana detalle/resonancias e inarmonicidades manteniendo acorde y brillo base)
        double straightPow = 0.0;
        std::array<float, kMaxPartials> sAmpL {};
        std::array<float, kMaxPartials> sAmpR {};

        for (int i = 0; i < count; ++i)
        {
            const auto& src = merged[static_cast<size_t> (i)];
            auto& dst = audio->partials[static_cast<size_t> (i)];
            const float rawR = std::clamp (src.hz / audio->refFreqHz, 0.06f, 64.0f);
            dst.baseRatio = rawR;

            dst.ampL = src.ampL * gain;
            dst.ampR = src.ampR * gain;
            dst.cosLR = src.cosLR;
            dst.sinLR = src.sinLR;
            dst.power = 0.5f * (dst.ampL * dst.ampL + dst.ampR * dst.ampR);

            // Micro-evolucion: p=0 totalmente constante (cero wah-wah); bajos muy estables; superiores respiran con naturalidad
            if (i == 0)
            {
                dst.evoGain = { 1.0f, 1.0f, 1.0f, 1.0f };
            }
            else
            {
                const float evoScale = (i <= 4) ? 0.22f : 0.74f;
                for (int f = 0; f < kNumEvoFrames; ++f)
                    dst.evoGain[static_cast<size_t> (f)] = 1.0f + (src.evoGain[static_cast<size_t> (f)] - 1.0f) * evoScale;
            }

            // Evaluar si el parcial pertenece a una serie armonica limpia del acorde (para STRAIGHTEN tipo wavetable)
            float bestHarmWeight = 0.0f;
            float bestHarmNum = 1.0f;
            float bestAncStrength = 1.0f;
            for (size_t ai = 0; ai < anchors.size(); ++ai)
            {
                const float anc = anchors[ai].ratio;
                const float h = std::round (rawR / anc);
                if (h >= 1.0f && h <= 16.0f)
                {
                    const float err = std::abs (rawR / (h * anc) - 1.0f);
                    if (err < 0.016f)
                    {
                        const float ancImportance = (ai == 0) ? 1.0f : 0.88f;
                        const float candW = ancImportance * (1.0f - err / 0.018f);
                        if (candW > bestHarmWeight)
                        {
                            bestHarmWeight = candW;
                            bestHarmNum = h;
                            bestAncStrength = anchors[ai].strength;
                        }
                    }
                }
            }
            if (i == 0)
            {
                bestHarmWeight = 1.0f;
                bestHarmNum = 1.0f;
                bestAncStrength = anchors[0].strength;
            }

            // Curva wavetable suave y nivelada: elimina picos formantes agresivos e inarmonicidad dejando una tabla limpia
            const float avgLR = 0.5f * (dst.ampL + dst.ampR);
            const float wtCurve = bestAncStrength / std::pow (std::max (1.0f, bestHarmNum), 0.86f - 0.32f * frag.brightness);
            const float smoothedMag = (0.22f * avgLR + 0.78f * (targetRms * 0.44f * wtCurve)) * bestHarmWeight;

            // En STRAIGHTEN = 100%, el estereo se centra suavemente y la fase L/R se alinea como wavetable enfocada
            sAmpL[static_cast<size_t> (i)] = 0.88f * smoothedMag + 0.12f * dst.ampL * bestHarmWeight;
            sAmpR[static_cast<size_t> (i)] = 0.88f * smoothedMag + 0.12f * dst.ampR * bestHarmWeight;
            straightPow += 0.5 * (static_cast<double> (sAmpL[static_cast<size_t> (i)]) * static_cast<double> (sAmpL[static_cast<size_t> (i)])
                                + static_cast<double> (sAmpR[static_cast<size_t> (i)]) * static_cast<double> (sAmpR[static_cast<size_t> (i)]));

            // Alinear fase L/R suavemente hacia mono-coherente en STRAIGHTEN
            const float dPhi = std::atan2 (src.sinLR, src.cosLR) * 0.18f;
            dst.flatCosLR = std::cos (dPhi);
            dst.flatSinLR = std::sin (dPhi);
        }

        // Igualar energia RMS de STRAIGHTEN = 100% con el grano original para que aplanar nunca baje ni dispare volumen
        const float straightGain = (straightPow > 1.0e-12)
            ? ((targetRms * 0.94f) / static_cast<float> (std::sqrt (straightPow)))
            : 1.0f;
        for (int i = 0; i < count; ++i)
        {
            auto& dst = audio->partials[static_cast<size_t> (i)];
            dst.flatAmpL = sAmpL[static_cast<size_t> (i)] * straightGain;
            dst.flatAmpR = sAmpR[static_cast<size_t> (i)] * straightGain;
        }

        // Factor de compensacion suave para p=0 al bajar DETAIL a 0% (deja una senoidal clara y limpia sin ahogarse)
        const float p0Rms = std::sqrt (std::max (1.0e-8f, 0.5f * (audio->partials[0].ampL * audio->partials[0].ampL
                                                                  + audio->partials[0].ampR * audio->partials[0].ampR)));
        audio->p0BoostToPure = std::clamp (0.24f / p0Rms, 1.0f, 2.8f);

        return audio;
    }

    inline BakedNode makeBakedNode (const TimelineNode& node, std::shared_ptr<const BakedAudio> audio)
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
        out.audio       = std::move (audio);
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
            cloud = createDefaultCloud();
            sampleName = "ABYSSAL DEFAULT";
            samplePath.clear();
            snapshot.reset();
            autoPopulateFour();
        }

        bool loadFromSamplerData (const SamplerData& data, const juce::String& fullPath)
        {
            auto analyzed = analyzeSampleToCloud (data);
            if (analyzed.empty())
                return false;

            ++sampleRevision;
            cloud = std::move (analyzed);
            sampleName = data.name;
            samplePath = fullPath;
            snapshot.reset();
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
                n.timelinePos = (count == 1) ? 0.5f : std::clamp (static_cast<float> (i) / static_cast<float> (count - 1) + (rng.nextFloat() - 0.5f) * 0.08f, 0.02f, 0.98f);
                n.level       = 0.85f + rng.nextFloat() * 0.25f;
                static constexpr float kMusicalPitches[5] = { -12.0f, 0.0f, 0.0f, 0.0f, 12.0f };
                n.pitchSemis  = kMusicalPitches[rng.nextInt (5)];
                n.straighten  = 0.0f;
                n.detail      = 1.0f;
                n.noise       = 0.0f;
                n.organic     = 0.0f;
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

                if (reusedAudio == nullptr)
                {
                    for (const auto& already : next->nodes)
                    {
                        if (already.audio != nullptr
                            && already.audio->sampleRevision == sampleRevision
                            && already.audio->cloudIndex == ci)
                        {
                            reusedAudio = already.audio;
                            break;
                        }
                    }
                }

                auto audioPtr = (reusedAudio != nullptr)
                                    ? reusedAudio
                                    : bakeAudio (cloud[static_cast<size_t> (ci)], ci, sampleRevision);
                next->nodes.push_back (makeBakedNode (n, std::move (audioPtr)));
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

    // Oscilador estereo complejo de parciales: fase real L/R, micro-evolucion calida sin wah-wah y baja CPU
    class FrakmentsOscillator
    {
    public:
        void prepare (double sr)
        {
            sampleRate = sr > 0.0 ? sr : 44100.0;
            (void) getSineLut();
            (void) getCoherentPartPhases();
            reset (0.0f);
        }

        void reset (float startPhase01)
        {
            const float wrapPh = startPhase01 - std::floor (startPhase01);
            const uint32_t basePh = static_cast<uint32_t> (static_cast<double> (wrapPh) * 4294967296.0);
            const auto& partPh = getCoherentPartPhases();

            for (int n = 0; n < kMaxTimelineNodes; ++n)
            {
                auto& ns = nodeStates[static_cast<size_t> (n)];
                for (int p = 0; p < kMaxPartials; ++p)
                {
                    // Cada parcial usa su fase natural coherente entre nodos (cero buzz robotico, cero cancelacion en morphing)
                    ns.phases[static_cast<size_t> (p)] = basePh + partPh[static_cast<size_t> (p)];
                    ns.noiseRng[static_cast<size_t> (p)] = 0x9e3779b9u
                        ^ (static_cast<uint32_t> (n) * 73856093u + static_cast<uint32_t> (p) * 19349663u + 1u);
                    ns.noiseLp[static_cast<size_t> (p)] = 0.0f;
                    ns.lastLSin[static_cast<size_t> (p)] = 0.0f;
                    ns.lastLCos[static_cast<size_t> (p)] = 0.0f;
                    ns.lastRSin[static_cast<size_t> (p)] = 0.0f;
                    ns.lastRCos[static_cast<size_t> (p)] = 0.0f;
                    ns.lastNoiseL[static_cast<size_t> (p)] = 0.0f;
                    ns.lastNoiseR[static_cast<size_t> (p)] = 0.0f;
                }
            }

            nodeGains.fill (0.0f);
            hasInitGains = false;
            firstControlTick = true;
            lastSnapPtr = nullptr;
            ctrlCountdown = 0;
            numPure = 0;
            numNoisy = 0;
            chorusActive = false;
            chorusD1 = 220.0f;
            chorusD2 = 340.0f;
            chorusInc1 = 0.0f;
            chorusInc2 = 0.0f;
            chorusMix = 0.0f;
            evoPhase = static_cast<double> (wrapPh) * 0.37;
            orgPhase = static_cast<double> (wrapPh);
            chorusPhase = static_cast<double> (wrapPh) * 0.618;
            chorusWrite = 0;
            chorusBufL.fill (0.0f);
            chorusBufR.fill (0.0f);
        }

        void processStereo (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                            float decaySec, float& outL, float& outR) noexcept
        {
            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0)
            {
                outL = 0.0f;
                outR = 0.0f;
                return;
            }

            if (ctrlCountdown <= 0 || snap != lastSnapPtr)
            {
                const int span = kCtrlBlock;
                flushSlotsToNodes();
                rebuildControlBlock (snap, pos01, baseDt, voiceSeed, decaySec, span);
                ctrlCountdown = span;
                lastSnapPtr = snap;
            }

            const float* lut = getSineLut().data();
            float sumL = 0.0f;
            float sumR = 0.0f;

            for (int k = 0; k < numPure; ++k)
            {
                auto& s = pureHot[static_cast<size_t> (k)];
                const float sinP = lookupSine32 (s.phase, lut);
                const float cosP = lookupSine32 (s.phase + kQuarterPhase, lut);
                sumL += sinP * s.lSin + cosP * s.lCos;
                sumR += sinP * s.rSin + cosP * s.rCos;
                s.phase += s.inc;
                s.lSin += s.dlSin;
                s.lCos += s.dlCos;
                s.rSin += s.drSin;
                s.rCos += s.drCos;
            }

            for (int k = 0; k < numNoisy; ++k)
            {
                auto& s = noisyHot[static_cast<size_t> (k)];
                s.rng ^= s.rng << 13;
                s.rng ^= s.rng >> 17;
                s.rng ^= s.rng << 5;
                const float white = static_cast<float> (static_cast<int32_t> (s.rng)) * (1.0f / 2147483648.0f);
                s.lp += (white - s.lp) * s.nAlpha;

                const float sinP = lookupSine32 (s.phase, lut);
                const float cosP = lookupSine32 (s.phase + kQuarterPhase, lut);
                const float nMod = sinP * s.lp * s.nNorm;
                sumL += sinP * s.lSin + cosP * s.lCos + nMod * s.noiseL;
                sumR += sinP * s.rSin + cosP * s.rCos + nMod * s.noiseR;

                s.phase += s.inc;
                s.lSin += s.dlSin;
                s.lCos += s.dlCos;
                s.rSin += s.drSin;
                s.rCos += s.drCos;
                s.noiseL += s.dnoiseL;
                s.noiseR += s.dnoiseR;
            }

            if (chorusActive)
                applyChorusSample (sumL, sumR);

            --ctrlCountdown;
            outL = sumL;
            outR = sumR;
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  float decaySec, float& outL, float& outR) noexcept
        {
            processStereo (snap, pos01, baseDt, voiceSeed, decaySec, outL, outR);
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  float decaySec, double& outL, double& outR) noexcept
        {
            float l = 0.0f, r = 0.0f;
            processStereo (snap, pos01, baseDt, voiceSeed, decaySec, l, r);
            outL = static_cast<double> (l);
            outR = static_cast<double> (r);
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  float& outL, float& outR) noexcept
        {
            processStereo (snap, pos01, baseDt, voiceSeed, 0.45f, outL, outR);
        }

        void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                                  double& outL, double& outR) noexcept
        {
            float l = 0.0f, r = 0.0f;
            processStereo (snap, pos01, baseDt, voiceSeed, 0.45f, l, r);
            outL = static_cast<double> (l);
            outR = static_cast<double> (r);
        }

        void processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                            float decaySec, float& outL, float& outR) noexcept
        {
            processStereo (snap, pos01, baseDt, voiceSeed, decaySec, outL, outR);
        }

        float processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                             float decaySec = 0.45f) noexcept
        {
            float l = 0.0f, r = 0.0f;
            processStereo (snap, pos01, baseDt, voiceSeed, decaySec, l, r);
            return 0.5f * (l + r);
        }

        void processChunk (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                           float decaySec, float* outL, float* outR, int numSamples) noexcept
        {
            if (numSamples <= 0)
                return;

            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0)
            {
                std::fill_n (outL, numSamples, 0.0f);
                if (outR != nullptr)
                    std::fill_n (outR, numSamples, 0.0f);
                return;
            }

            int offset = 0;
            const float* lut = getSineLut().data();

            while (offset < numSamples)
            {
                const int subN = std::min (kCtrlBlock, numSamples - offset);
                flushSlotsToNodes();
                rebuildControlBlock (snap, pos01, baseDt, voiceSeed, decaySec, subN);
                lastSnapPtr = snap;
                ctrlCountdown = 0;

                float bufL[kCtrlBlock] {};
                float bufR[kCtrlBlock] {};

                for (int k = 0; k < numPure; ++k)
                {
                    auto& s = pureHot[static_cast<size_t> (k)];
                    uint32_t ph = s.phase;
                    const uint32_t inc = s.inc;
                    float ls = s.lSin, lc = s.lCos, rs = s.rSin, rc = s.rCos;
                    const float dls = s.dlSin, dlc = s.dlCos, drs = s.drSin, drc = s.drCos;

                    for (int i = 0; i < subN; ++i)
                    {
                        const float sinP = lookupSine32 (ph, lut);
                        const float cosP = lookupSine32 (ph + kQuarterPhase, lut);
                        bufL[i] += sinP * ls + cosP * lc;
                        bufR[i] += sinP * rs + cosP * rc;
                        ph += inc;
                        ls += dls; lc += dlc;
                        rs += drs; rc += drc;
                    }
                    s.phase = ph;
                    s.lSin = ls; s.lCos = lc;
                    s.rSin = rs; s.rCos = rc;
                }

                for (int k = 0; k < numNoisy; ++k)
                {
                    auto& s = noisyHot[static_cast<size_t> (k)];
                    uint32_t ph = s.phase;
                    const uint32_t inc = s.inc;
                    uint32_t rng = s.rng;
                    float lp = s.lp;
                    const float alpha = s.nAlpha;
                    const float norm = s.nNorm;
                    float ls = s.lSin, lc = s.lCos, rs = s.rSin, rc = s.rCos;
                    float nL = s.noiseL, nR = s.noiseR;
                    const float dls = s.dlSin, dlc = s.dlCos, drs = s.drSin, drc = s.drCos;
                    const float dnL = s.dnoiseL, dnR = s.dnoiseR;

                    for (int i = 0; i < subN; ++i)
                    {
                        rng ^= rng << 13;
                        rng ^= rng >> 17;
                        rng ^= rng << 5;
                        const float white = static_cast<float> (static_cast<int32_t> (rng)) * (1.0f / 2147483648.0f);
                        lp += (white - lp) * alpha;
                        const float sinP = lookupSine32 (ph, lut);
                        const float cosP = lookupSine32 (ph + kQuarterPhase, lut);
                        const float nMod = sinP * lp * norm;
                        bufL[i] += sinP * ls + cosP * lc + nMod * nL;
                        bufR[i] += sinP * rs + cosP * rc + nMod * nR;
                        ph += inc;
                        ls += dls; lc += dlc;
                        rs += drs; rc += drc;
                        nL += dnL; nR += dnR;
                    }
                    s.phase = ph;
                    s.rng = rng;
                    s.lp = lp;
                    s.lSin = ls; s.lCos = lc;
                    s.rSin = rs; s.rCos = rc;
                    s.noiseL = nL; s.noiseR = nR;
                }

                if (chorusActive)
                {
                    for (int i = 0; i < subN; ++i)
                        applyChorusSample (bufL[i], bufR[i]);
                }

                for (int i = 0; i < subN; ++i)
                {
                    outL[offset + i] = bufL[i];
                    if (outR != nullptr)
                        outR[offset + i] = bufR[i];
                }

                offset += subN;
            }
        }

    private:
        struct NodeState
        {
            std::array<uint32_t, kMaxPartials> phases {};
            std::array<uint32_t, kMaxPartials> noiseRng {};
            std::array<float, kMaxPartials>    noiseLp {};
            std::array<float, kMaxPartials>    lastLSin {};
            std::array<float, kMaxPartials>    lastLCos {};
            std::array<float, kMaxPartials>    lastRSin {};
            std::array<float, kMaxPartials>    lastRCos {};
            std::array<float, kMaxPartials>    lastNoiseL {};
            std::array<float, kMaxPartials>    lastNoiseR {};
        };

        struct PureSlotHot
        {
            uint32_t phase = 0;
            uint32_t inc = 0;
            float lSin = 0.0f;
            float lCos = 0.0f;
            float rSin = 0.0f;
            float rCos = 0.0f;
            float dlSin = 0.0f;
            float dlCos = 0.0f;
            float drSin = 0.0f;
            float drCos = 0.0f;
        };

        struct NoisySlotHot
        {
            uint32_t phase = 0;
            uint32_t inc = 0;
            uint32_t rng = 1u;
            float lp = 0.0f;
            float nAlpha = 0.05f;
            float nNorm = 1.0f;
            float lSin = 0.0f;
            float lCos = 0.0f;
            float rSin = 0.0f;
            float rCos = 0.0f;
            float dlSin = 0.0f;
            float dlCos = 0.0f;
            float drSin = 0.0f;
            float drCos = 0.0f;
            float noiseL = 0.0f;
            float noiseR = 0.0f;
            float dnoiseL = 0.0f;
            float dnoiseR = 0.0f;
        };

        struct SlotMeta
        {
            uint8_t ownerNode = 0;
            uint8_t ownerPart = 0;
            uint8_t syncCount = 0;
            std::array<uint8_t, 3> syncNodes {};
            std::array<uint8_t, 3> syncParts {};
            float weightSum = 0.0f;
            double weightedInc = 0.0;
        };

        void applyChorusSample (float& sumL, float& sumR) noexcept
        {
            chorusBufL[static_cast<size_t> (chorusWrite)] = sumL;
            chorusBufR[static_cast<size_t> (chorusWrite)] = sumR;

            auto readDelay = [this] (const std::array<float, kChorusBufSize>& buf, float delaySamples) noexcept -> float
            {
                const float rPos = static_cast<float> (chorusWrite) - delaySamples;
                const int i0 = static_cast<int> (std::floor (rPos)) & kChorusMask;
                const int i1 = (i0 + 1) & kChorusMask;
                const float frac = rPos - std::floor (rPos);
                return buf[static_cast<size_t> (i0)] + (buf[static_cast<size_t> (i1)] - buf[static_cast<size_t> (i0)]) * frac;
            };

            const float chL = 0.65f * readDelay (chorusBufL, chorusD1) + 0.35f * readDelay (chorusBufR, chorusD2);
            const float chR = 0.65f * readDelay (chorusBufR, chorusD2) + 0.35f * readDelay (chorusBufL, chorusD1);

            sumL = sumL * (1.0f - 0.16f * chorusMix) + chL * (0.42f * chorusMix);
            sumR = sumR * (1.0f - 0.16f * chorusMix) + chR * (0.42f * chorusMix);

            chorusD1 += chorusInc1;
            chorusD2 += chorusInc2;
            chorusWrite = (chorusWrite + 1) & kChorusMask;
        }

        void flushSlotsToNodes() noexcept
        {
            for (int k = 0; k < numPure; ++k)
            {
                const auto& h = pureHot[static_cast<size_t> (k)];
                const auto& m = pureMeta[static_cast<size_t> (k)];
                auto& owner = nodeStates[m.ownerNode];
                owner.phases[m.ownerPart] = h.phase;
                owner.lastLSin[m.ownerPart] = h.lSin;
                owner.lastLCos[m.ownerPart] = h.lCos;
                owner.lastRSin[m.ownerPart] = h.rSin;
                owner.lastRCos[m.ownerPart] = h.rCos;
                owner.lastNoiseL[m.ownerPart] = 0.0f;
                owner.lastNoiseR[m.ownerPart] = 0.0f;

                for (uint8_t s = 0; s < m.syncCount; ++s)
                {
                    auto& sec = nodeStates[m.syncNodes[s]];
                    const uint8_t sp = m.syncParts[s];
                    sec.phases[sp] = h.phase;
                    sec.lastLSin[sp] = h.lSin;
                    sec.lastLCos[sp] = h.lCos;
                    sec.lastRSin[sp] = h.rSin;
                    sec.lastRCos[sp] = h.rCos;
                    sec.lastNoiseL[sp] = 0.0f;
                    sec.lastNoiseR[sp] = 0.0f;
                }
            }

            for (int k = 0; k < numNoisy; ++k)
            {
                const auto& h = noisyHot[static_cast<size_t> (k)];
                const auto& m = noisyMeta[static_cast<size_t> (k)];
                auto& owner = nodeStates[m.ownerNode];
                owner.phases[m.ownerPart] = h.phase;
                owner.noiseRng[m.ownerPart] = h.rng;
                owner.noiseLp[m.ownerPart] = h.lp;
                owner.lastLSin[m.ownerPart] = h.lSin;
                owner.lastLCos[m.ownerPart] = h.lCos;
                owner.lastRSin[m.ownerPart] = h.rSin;
                owner.lastRCos[m.ownerPart] = h.rCos;
                owner.lastNoiseL[m.ownerPart] = h.noiseL;
                owner.lastNoiseR[m.ownerPart] = h.noiseR;

                for (uint8_t s = 0; s < m.syncCount; ++s)
                {
                    auto& sec = nodeStates[m.syncNodes[s]];
                    const uint8_t sp = m.syncParts[s];
                    sec.phases[sp] = h.phase;
                    sec.lastLSin[sp] = h.lSin;
                    sec.lastLCos[sp] = h.lCos;
                    sec.lastRSin[sp] = h.rSin;
                    sec.lastRCos[sp] = h.rCos;
                    sec.lastNoiseL[sp] = h.noiseL;
                    sec.lastNoiseR[sp] = h.noiseR;
                }
            }
        }

        void rebuildControlBlock (const Snapshot* snap, float pos01, double baseDt,
                                  double voiceSeed, float decaySec, int spanSamples) noexcept
        {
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
                    if (pos01 >= nodes[static_cast<size_t> (i)].timelinePos && pos01 <= nodes[static_cast<size_t> (i + 1)].timelinePos)
                    {
                        idxA = i;
                        idxB = i + 1;
                        const float span = std::max (1.0e-5f, nodes[static_cast<size_t> (idxB)].timelinePos - nodes[static_cast<size_t> (idxA)].timelinePos);
                        const float rawT = std::clamp ((pos01 - nodes[static_cast<size_t> (idxA)].timelinePos) / span, 0.0f, 1.0f);
                        // Meseta de aislamiento proporcional (+-1.8% absoluto en linea temporal) para que colocar POS sobre un grano aisle al 100% ese nodo
                        const float plateau = std::min (0.20f, std::max (0.06f, 0.018f / span));
                        if (rawT <= plateau)
                            t = 0.0f;
                        else if (rawT >= 1.0f - plateau)
                            t = 1.0f;
                        else
                        {
                            const float u = (rawT - plateau) / (1.0f - 2.0f * plateau);
                            t = u * u * (3.0f - 2.0f * u);
                        }
                        break;
                    }
                }
            }

            const float wA = (idxA == idxB) ? 1.0f : std::cos (t * kHalfPiF);
            const float wB = (idxA == idxB) ? 0.0f : std::sin (t * kHalfPiF);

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
                const double dtCtrl = static_cast<double> (spanSamples) / sampleRate;
                const float cIn  = static_cast<float> (1.0 - std::exp (-dtCtrl / tauIn));
                const float cOut = static_cast<float> (1.0 - std::exp (-dtCtrl / tauOut));

                for (int i = 0; i < count; ++i)
                {
                    const float tg = targetW[static_cast<size_t> (i)];
                    float& g = nodeGains[static_cast<size_t> (i)];
                    const float coef = (tg >= g) ? cIn : cOut;
                    g += (tg - g) * coef;
                    if (g < 1.0e-5f && tg <= 1.0e-5f)
                        g = 0.0f;
                }
                for (int i = count; i < kMaxTimelineNodes; ++i)
                    nodeGains[static_cast<size_t> (i)] *= (1.0f - cOut);
            }

            float sumSq = 0.0f;
            for (int i = 0; i < count; ++i)
                sumSq += nodeGains[static_cast<size_t> (i)] * nodeGains[static_cast<size_t> (i)];
            const float gainNorm = (sumSq > 1.0f) ? (1.0f / std::sqrt (sumSq)) : 1.0f;

            struct ActiveNode { int idx; float gain; };
            std::array<ActiveNode, 3> topNodes { { { -1, 0.0f }, { -1, 0.0f }, { -1, 0.0f } } };
            int numTop = 0;
            for (int i = 0; i < count; ++i)
            {
                const float g = nodeGains[static_cast<size_t> (i)] * gainNorm;
                if (g <= 0.0012f || nodes[static_cast<size_t> (i)].audio == nullptr)
                    continue;
                if (numTop < 3)
                {
                    topNodes[static_cast<size_t> (numTop++)] = { i, g };
                    std::sort (topNodes.begin(), topNodes.begin() + numTop, [] (const ActiveNode& a, const ActiveNode& b)
                    {
                        return a.gain > b.gain;
                    });
                }
                else if (g > topNodes[2].gain)
                {
                    topNodes[2] = { i, g };
                    std::sort (topNodes.begin(), topNodes.end(), [] (const ActiveNode& a, const ActiveNode& b)
                    {
                        return a.gain > b.gain;
                    });
                }
            }

            const float dtSec = static_cast<float> (spanSamples) / static_cast<float> (sampleRate);

            // Micro-evolucion suave lenta (0.42 Hz ping-pong en coseno suave) aplicada solo a parciales p>=1 y reducida por STRAIGHTEN
            evoPhase += 0.42 * static_cast<double> (dtSec);
            if (evoPhase >= 1.0) evoPhase -= std::floor (evoPhase);
            const float triPos = 0.5f * (1.0f - std::cos (kTwoPiF * static_cast<float> (evoPhase)));
            const float fSpan = triPos * static_cast<float> (kNumEvoFrames - 1);
            const int eF0 = std::clamp (static_cast<int> (std::floor (fSpan)), 0, kNumEvoFrames - 1);
            const int eF1 = std::min (kNumEvoFrames - 1, eF0 + 1);
            const float eFrac = fSpan - static_cast<float> (eF0);

            orgPhase += (0.21 + 0.11 * voiceSeed) * static_cast<double> (dtSec);
            if (orgPhase >= 1.0) orgPhase -= std::floor (orgPhase);
            const float orgLfo = std::sin (kTwoPiF * static_cast<float> (orgPhase));

            const auto& nA = nodes[static_cast<size_t> (idxA)];
            const auto& nB = nodes[static_cast<size_t> (idxB)];
            const float orgEff = nA.organicAmt * (1.0f - t) + nB.organicAmt * t;

            if (orgEff > 0.002f)
            {
                chorusActive = true;
                chorusMix = orgEff;
                const float chRate = 0.34f + 0.48f * orgEff;
                const double chNext = chorusPhase + static_cast<double> (chRate * dtSec);
                const float d1Now = 220.0f + 105.0f * orgEff * std::sin (kTwoPiF * static_cast<float> (chorusPhase));
                const float d2Now = 340.0f + 105.0f * orgEff * std::cos (kTwoPiF * static_cast<float> (chorusPhase));
                const float d1End = 220.0f + 105.0f * orgEff * std::sin (kTwoPiF * static_cast<float> (chNext));
                const float d2End = 340.0f + 105.0f * orgEff * std::cos (kTwoPiF * static_cast<float> (chNext));
                const float invSpan = 1.0f / static_cast<float> (std::max (1, spanSamples));
                chorusD1 = d1Now;
                chorusD2 = d2Now;
                chorusInc1 = (d1End - d1Now) * invSpan;
                chorusInc2 = (d2End - d2Now) * invSpan;
                chorusPhase = chNext - std::floor (chNext);
            }
            else
            {
                chorusActive = false;
                chorusMix = 0.0f;
            }

            numPure = 0;
            numNoisy = 0;

            if (numTop == 0)
            {
                firstControlTick = false;
                return;
            }

            bool anyNoise = false;
            for (int ti = 0; ti < numTop; ++ti)
            {
                if (nodes[static_cast<size_t> (topNodes[static_cast<size_t> (ti)].idx)].noiseAmt > 0.002f)
                {
                    anyNoise = true;
                    break;
                }
            }

            const float invSpan = 1.0f / static_cast<float> (std::max (1, spanSamples));
            const double baseHz = baseDt * sampleRate;
            const double nyqLo = 0.41 * sampleRate;
            const double nyqHi = 0.46 * sampleRate;
            const double nyqSpanInv = 1.0 / std::max (1.0, nyqHi - nyqLo);
            const double hzToUint32 = 4294967296.0 / sampleRate;

            for (int ti = 0; ti < numTop; ++ti)
            {
                const int nodeIdx = topNodes[static_cast<size_t> (ti)].idx;
                const float nodeGain = topNodes[static_cast<size_t> (ti)].gain;
                const auto& bn = nodes[static_cast<size_t> (nodeIdx)];
                const auto& ba = *bn.audio;
                const int numP = std::min (kMaxPartials, ba.numPartials);
                if (numP <= 0)
                    continue;

                // DETAIL: corte limpio garantizado a 1 sola senoidal cuando detail <= 0.5%
                const float detClamped = (bn.detail <= 0.005f) ? 0.0f : std::clamp (bn.detail, 0.0f, 1.0f);
                const float activeF = 1.0f + std::pow (detClamped, 1.35f) * static_cast<float> (numP - 1);
                const int activeFloor = std::min (numP, static_cast<int> (std::floor (activeF)));
                const float fracLast = activeF - static_cast<float> (activeFloor);
                const int activeCeil = (detClamped <= 0.0f) ? 1
                    : ((fracLast > 0.001f) ? std::min (numP, activeFloor + 1) : activeFloor);

                // Compensacion suave del fundamental al acercarse a 0% para que la senoidal mantenga presencia musical
                const float lowDetT = std::clamp (1.0f - detClamped * 3.0f, 0.0f, 1.0f);
                const float p0PureComp = 1.0f + (ba.p0BoostToPure - 1.0f) * (lowDetT * lowDetT);

                const float str = bn.straighten;
                const float nAmt = bn.noiseAmt;
                const float noiseCos = (nAmt > 0.002f) ? std::cos (nAmt * kHalfPiF) : 1.0f;
                const float noiseSin = (nAmt > 0.002f) ? std::sin (nAmt * kHalfPiF) : 0.0f;

                float gLL = 1.0f, gLR = 0.0f, gRL = 0.0f, gRR = 1.0f;
                computeConstantPowerStereoPan (bn.pan, gLL, gLR, gRL, gRR);

                const float baseScale = nodeGain * bn.level;
                const double pitchHzMul = baseHz * static_cast<double> (bn.pitchRatio);
                auto& nState = nodeStates[static_cast<size_t> (nodeIdx)];

                for (int p = 0; p < activeCeil; ++p)
                {
                    const auto& prt = ba.partials[static_cast<size_t> (p)];
                    float detailW = 1.0f;
                    if (p == activeCeil - 1 && fracLast > 0.001f && activeCeil > activeFloor)
                        detailW = fracLast;
                    if (p == 0)
                        detailW *= p0PureComp;

                    // Frecuencia fija estable al girar STRAIGHTEN (cero pitch modulado!)
                    double hzEff = pitchHzMul * static_cast<double> (prt.baseRatio);

                    if (bn.organicAmt > 0.003f)
                    {
                        const float dir = (p & 1) ? 1.0f : -1.0f;
                        hzEff *= 1.0 + static_cast<double> (dir * orgLfo * 0.0024f * bn.organicAmt);
                    }

                    if (hzEff < 12.0 || hzEff >= nyqHi)
                        continue;

                    float nyqGain = 1.0f;
                    if (hzEff > nyqLo)
                    {
                        const float nt = static_cast<float> ((hzEff - nyqLo) * nyqSpanInv);
                        nyqGain = 0.5f * (1.0f + std::cos (kPiF * nt));
                    }

                    // Micro-evolucion timbrica viva en parciales p>=1, reducida a 1.0 conforme sube STRAIGHTEN
                    const float rawEvo = prt.evoGain[static_cast<size_t> (eF0)]
                                       + (prt.evoGain[static_cast<size_t> (eF1)] - prt.evoGain[static_cast<size_t> (eF0)]) * eFrac;
                    const float evoW = (p == 0) ? 1.0f : (1.0f + (rawEvo - 1.0f) * (1.0f - str));

                    // Crossfade suave entre grano real vivo (str=0) y tabla wavetable aplanada (str=1)
                    const float aL0 = (prt.ampL * evoW) * (1.0f - str) + prt.flatAmpL * str;
                    const float aR0 = (prt.ampR * evoW) * (1.0f - str) + prt.flatAmpR * str;
                    const float cLR = prt.cosLR * (1.0f - str) + prt.flatCosLR * str;
                    const float sLR = prt.sinLR * (1.0f - str) + prt.flatSinLR * str;

                    const float ampScale = baseScale * detailW * nyqGain;
                    const float lSinSrc = aL0 * ampScale;
                    const float rSinSrc = aR0 * cLR * ampScale;
                    const float rCosSrc = aR0 * sLR * ampScale;

                    const float panLS = gLL * lSinSrc + gLR * rSinSrc;
                    const float panLC = gLR * rCosSrc;
                    const float panRS = gRL * lSinSrc + gRR * rSinSrc;
                    const float panRC = gRR * rCosSrc;

                    const float magAbs = std::max ({ std::abs (panLS), std::abs (panLC), std::abs (panRS), std::abs (panRC) });
                    if (magAbs < (p == 0 ? 1.0e-6f : 8.0e-5f))
                        continue;

                    const double incD = hzEff * hzToUint32;
                    const uint32_t inc = static_cast<uint32_t> (std::max (1.0, incD));

                    if (! anyNoise)
                    {
                        int matchedSlot = -1;
                        if (ti > 0)
                        {
                            for (int k = 0; k < numPure; ++k)
                            {
                                if (pureMeta[static_cast<size_t> (k)].ownerNode == static_cast<uint8_t> (nodeIdx))
                                    continue;
                                const uint32_t slotInc = pureHot[static_cast<size_t> (k)].inc;
                                const int64_t diff = static_cast<int64_t> (inc) - static_cast<int64_t> (slotInc);
                                const int64_t tol = static_cast<int64_t> (slotInc / 160u); // ~10 cents solo entre nodos distintos
                                if (std::abs (diff) <= tol && pureMeta[static_cast<size_t> (k)].syncCount < 3)
                                {
                                    matchedSlot = k;
                                    break;
                                }
                            }
                        }

                        if (matchedSlot >= 0)
                        {
                            auto& s = pureHot[static_cast<size_t> (matchedSlot)];
                            auto& m = pureMeta[static_cast<size_t> (matchedSlot)];
                            const float tLS = s.lSin + s.dlSin * static_cast<float> (spanSamples) + panLS;
                            const float tLC = s.lCos + s.dlCos * static_cast<float> (spanSamples) + panLC;
                            const float tRS = s.rSin + s.drSin * static_cast<float> (spanSamples) + panRS;
                            const float tRC = s.rCos + s.drCos * static_cast<float> (spanSamples) + panRC;

                            m.weightedInc += incD * static_cast<double> (magAbs);
                            m.weightSum += magAbs;
                            s.inc = static_cast<uint32_t> (std::max (1.0, m.weightedInc / static_cast<double> (m.weightSum)));
                            s.dlSin = firstControlTick ? 0.0f : (tLS - s.lSin) * invSpan;
                            s.dlCos = firstControlTick ? 0.0f : (tLC - s.lCos) * invSpan;
                            s.drSin = firstControlTick ? 0.0f : (tRS - s.rSin) * invSpan;
                            s.drCos = firstControlTick ? 0.0f : (tRC - s.rCos) * invSpan;
                            if (firstControlTick)
                            {
                                s.lSin = tLS; s.lCos = tLC;
                                s.rSin = tRS; s.rCos = tRC;
                            }

                            m.syncNodes[m.syncCount] = static_cast<uint8_t> (nodeIdx);
                            m.syncParts[m.syncCount] = static_cast<uint8_t> (p);
                            ++m.syncCount;
                        }
                        else if (numPure < kMaxActiveSlots)
                        {
                            const float prevLS = firstControlTick ? panLS : nState.lastLSin[static_cast<size_t> (p)];
                            const float prevLC = firstControlTick ? panLC : nState.lastLCos[static_cast<size_t> (p)];
                            const float prevRS = firstControlTick ? panRS : nState.lastRSin[static_cast<size_t> (p)];
                            const float prevRC = firstControlTick ? panRC : nState.lastRCos[static_cast<size_t> (p)];

                            auto& s = pureHot[static_cast<size_t> (numPure)];
                            auto& m = pureMeta[static_cast<size_t> (numPure)];
                            s.phase = nState.phases[static_cast<size_t> (p)];
                            s.inc = inc;
                            s.lSin = prevLS;
                            s.lCos = prevLC;
                            s.rSin = prevRS;
                            s.rCos = prevRC;
                            s.dlSin = firstControlTick ? 0.0f : (panLS - prevLS) * invSpan;
                            s.dlCos = firstControlTick ? 0.0f : (panLC - prevLC) * invSpan;
                            s.drSin = firstControlTick ? 0.0f : (panRS - prevRS) * invSpan;
                            s.drCos = firstControlTick ? 0.0f : (panRC - prevRC) * invSpan;

                            m.ownerNode = static_cast<uint8_t> (nodeIdx);
                            m.ownerPart = static_cast<uint8_t> (p);
                            m.syncCount = 0;
                            m.weightSum = magAbs;
                            m.weightedInc = incD * static_cast<double> (magAbs);
                            ++numPure;
                        }
                    }
                    else
                    {
                        const float pLS = panLS * noiseCos;
                        const float pLC = panLC * noiseCos;
                        const float pRS = panRS * noiseCos;
                        const float pRC = panRC * noiseCos;
                        const float nL = std::hypot (panLS, panLC) * noiseSin;
                        const float nR = std::hypot (panRS, panRC) * noiseSin;

                        int matchedSlot = -1;
                        if (ti > 0)
                        {
                            for (int k = 0; k < numNoisy; ++k)
                            {
                                if (noisyMeta[static_cast<size_t> (k)].ownerNode == static_cast<uint8_t> (nodeIdx))
                                    continue;
                                const uint32_t slotInc = noisyHot[static_cast<size_t> (k)].inc;
                                const int64_t diff = static_cast<int64_t> (inc) - static_cast<int64_t> (slotInc);
                                const int64_t tol = static_cast<int64_t> (slotInc / 160u);
                                if (std::abs (diff) <= tol && noisyMeta[static_cast<size_t> (k)].syncCount < 3)
                                {
                                    matchedSlot = k;
                                    break;
                                }
                            }
                        }

                        if (matchedSlot >= 0)
                        {
                            auto& s = noisyHot[static_cast<size_t> (matchedSlot)];
                            auto& m = noisyMeta[static_cast<size_t> (matchedSlot)];
                            const float tLS = s.lSin + s.dlSin * static_cast<float> (spanSamples) + pLS;
                            const float tLC = s.lCos + s.dlCos * static_cast<float> (spanSamples) + pLC;
                            const float tRS = s.rSin + s.drSin * static_cast<float> (spanSamples) + pRS;
                            const float tRC = s.rCos + s.drCos * static_cast<float> (spanSamples) + pRC;
                            const float tNL = s.noiseL + s.dnoiseL * static_cast<float> (spanSamples) + nL;
                            const float tNR = s.noiseR + s.dnoiseR * static_cast<float> (spanSamples) + nR;

                            m.weightedInc += incD * static_cast<double> (magAbs);
                            m.weightSum += magAbs;
                            s.inc = static_cast<uint32_t> (std::max (1.0, m.weightedInc / static_cast<double> (m.weightSum)));
                            s.dlSin = firstControlTick ? 0.0f : (tLS - s.lSin) * invSpan;
                            s.dlCos = firstControlTick ? 0.0f : (tLC - s.lCos) * invSpan;
                            s.drSin = firstControlTick ? 0.0f : (tRS - s.rSin) * invSpan;
                            s.drCos = firstControlTick ? 0.0f : (tRC - s.rCos) * invSpan;
                            s.dnoiseL = firstControlTick ? 0.0f : (tNL - s.noiseL) * invSpan;
                            s.dnoiseR = firstControlTick ? 0.0f : (tNR - s.noiseR) * invSpan;
                            if (firstControlTick)
                            {
                                s.lSin = tLS; s.lCos = tLC;
                                s.rSin = tRS; s.rCos = tRC;
                                s.noiseL = tNL; s.noiseR = tNR;
                            }

                            m.syncNodes[m.syncCount] = static_cast<uint8_t> (nodeIdx);
                            m.syncParts[m.syncCount] = static_cast<uint8_t> (p);
                            ++m.syncCount;
                        }
                        else if (numNoisy < kMaxActiveSlots)
                        {
                            const float bwHz = std::clamp (static_cast<float> (hzEff) * (0.045f + 0.14f * nAmt), 18.0f, 950.0f);
                            const float alpha = std::clamp (static_cast<float> (1.0 - std::exp (-kTwoPiF * bwHz / sampleRate)), 0.002f, 0.35f);
                            const float norm = 1.414f * std::sqrt ((2.0f - alpha) / std::max (0.001f, alpha));

                            const float prevLS = firstControlTick ? pLS : nState.lastLSin[static_cast<size_t> (p)];
                            const float prevLC = firstControlTick ? pLC : nState.lastLCos[static_cast<size_t> (p)];
                            const float prevRS = firstControlTick ? pRS : nState.lastRSin[static_cast<size_t> (p)];
                            const float prevRC = firstControlTick ? pRC : nState.lastRCos[static_cast<size_t> (p)];
                            const float prevNL = firstControlTick ? nL : nState.lastNoiseL[static_cast<size_t> (p)];
                            const float prevNR = firstControlTick ? nR : nState.lastNoiseR[static_cast<size_t> (p)];

                            auto& s = noisyHot[static_cast<size_t> (numNoisy)];
                            auto& m = noisyMeta[static_cast<size_t> (numNoisy)];
                            s.phase = nState.phases[static_cast<size_t> (p)];
                            s.inc = inc;
                            s.rng = nState.noiseRng[static_cast<size_t> (p)];
                            s.lp = nState.noiseLp[static_cast<size_t> (p)];
                            s.nAlpha = alpha;
                            s.nNorm = norm;
                            s.lSin = prevLS;
                            s.lCos = prevLC;
                            s.rSin = prevRS;
                            s.rCos = prevRC;
                            s.dlSin = firstControlTick ? 0.0f : (pLS - prevLS) * invSpan;
                            s.dlCos = firstControlTick ? 0.0f : (pLC - prevLC) * invSpan;
                            s.drSin = firstControlTick ? 0.0f : (pRS - prevRS) * invSpan;
                            s.drCos = firstControlTick ? 0.0f : (pRC - prevRC) * invSpan;
                            s.noiseL = prevNL;
                            s.noiseR = prevNR;
                            s.dnoiseL = firstControlTick ? 0.0f : (nL - prevNL) * invSpan;
                            s.dnoiseR = firstControlTick ? 0.0f : (nR - prevNR) * invSpan;

                            m.ownerNode = static_cast<uint8_t> (nodeIdx);
                            m.ownerPart = static_cast<uint8_t> (p);
                            m.syncCount = 0;
                            m.weightSum = magAbs;
                            m.weightedInc = incD * static_cast<double> (magAbs);
                            ++numNoisy;
                        }
                    }
                }
            }

            firstControlTick = false;
        }

        double sampleRate = 44100.0;
        std::array<NodeState, kMaxTimelineNodes> nodeStates {};
        std::array<float, kMaxTimelineNodes> nodeGains {};
        bool hasInitGains = false;
        bool firstControlTick = true;
        const Snapshot* lastSnapPtr = nullptr;
        int ctrlCountdown = 0;

        int numPure = 0;
        int numNoisy = 0;
        std::array<PureSlotHot, kMaxActiveSlots> pureHot {};
        std::array<SlotMeta, kMaxActiveSlots>    pureMeta {};
        std::array<NoisySlotHot, kMaxActiveSlots> noisyHot {};
        std::array<SlotMeta, kMaxActiveSlots>     noisyMeta {};

        double evoPhase = 0.0;
        double orgPhase = 0.0;
        double chorusPhase = 0.0;
        bool chorusActive = false;
        float chorusMix = 0.0f;
        float chorusD1 = 220.0f;
        float chorusD2 = 340.0f;
        float chorusInc1 = 0.0f;
        float chorusInc2 = 0.0f;
        int chorusWrite = 0;
        std::array<float, kChorusBufSize> chorusBufL {};
        std::array<float, kChorusBufSize> chorusBufR {};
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

            auto audio = bakeAudio (frag, frag.id, 0);
            auto prevSnap = std::make_shared<Snapshot>();
            prevSnap->nodes.push_back (makeBakedNode (temp, std::move (audio)));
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

            float bufL[64] {};
            float bufR[64] {};
            int off = 0;
            while (off < numSamples)
            {
                const int n = std::min (64, numSamples - off);
                osc.processChunk (snapPtr, 0.5f, c4Dt, 0.35, 0.25f, bufL, bufR, n);
                for (int i = 0; i < n; ++i)
                {
                    if (activeNow)
                        gain = std::min (1.0f, gain + attStep);
                    else
                        gain = std::max (0.0f, gain - relStep);

                    if (gain <= 0.0001f)
                        return;

                    const float g = gain * 0.42f;
                    outL[off + i] += bufL[i] * g;
                    if (outR != nullptr)
                        outR[off + i] += bufR[i] * g;
                }
                off += n;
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
