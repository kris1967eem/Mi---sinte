#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>

#include "CompressorParameters.h"

// ============================================================================
//  CompressorDsp
//  Primitivas DSP ligeras para compresion dinamica multietapa:
//    - Conversiones lineales <-> dB protegidas contra denormales
//    - Calculador de curva (Hard/Soft Knee C1-continuo + modo Upward con gate)
//    - Filtros 1-polo para Sidechain HPF y DC Blocker
//    - Peak-Hold corto (sin latencia) para modo Brickwall Limiter
// ============================================================================
namespace comp_dsp
{
    inline constexpr float kTwoPi = juce::MathConstants<float>::twoPi;

    inline float flushDenormal (float x) noexcept
    {
        return (std::abs (x) < 1.0e-20f) ? 0.0f : x;
    }

    inline float fastTanh (float x) noexcept
    {
        const float x2 = x * x;
        return x * (27.0f + x2) / (27.0f + 9.0f * x2);
    }

    inline float linearToDb (float x) noexcept
    {
        const float ax = std::max (std::abs (x), 1.0e-5f); // piso -100 dBFS
        return 8.685889638f * std::log (ax);
    }

    inline float dbToLinear (float db) noexcept
    {
        return std::exp (std::clamp (db, -100.0f, 36.0f) * 0.11512925465f);
    }

    inline float calcTimeCoeff (float ms, float sr) noexcept
    {
        const float tauSec = std::max (0.00001f, ms * 0.001f);
        return 1.0f - std::exp (-1.0f / (tauSec * std::max (8000.0f, sr)));
    }

    // Soft-clipper de techo a -0.1 dBFS (0.9885): transparente por debajo de 0.85
    inline float softClipCeiling (float x) noexcept
    {
        constexpr float kKneeStart = 0.85f;
        constexpr float kCeiling   = 0.9885f;
        constexpr float kHeadroom  = kCeiling - kKneeStart;

        const float ax = std::abs (x);
        if (ax <= kKneeStart)
            return x;

        const float excess = (ax - kKneeStart) / kHeadroom;
        const float shaped = kKneeStart + kHeadroom * fastTanh (excess);
        return (x >= 0.0f) ? shaped : -shaped;
    }

    struct OnePoleHpf
    {
        void reset() noexcept { z1 = 0.0f; }

        void setCutoff (float hz, float sr) noexcept
        {
            const float fc = std::clamp (hz, 10.0f, 0.45f * sr);
            alpha = 1.0f - std::exp (-kTwoPi * fc / sr);
        }

        float process (float x) noexcept
        {
            z1 = flushDenormal (z1 + alpha * (x - z1));
            return x - z1;
        }

        float alpha = 0.01f;
        float z1 = 0.0f;
    };

    struct DcBlocker
    {
        void reset() noexcept { x1 = 0.0f; y1 = 0.0f; }

        void prepare (float sr) noexcept
        {
            coef = std::clamp (1.0f - (kTwoPi * 10.0f / std::max (8000.0f, sr)), 0.98f, 0.9998f);
        }

        float process (float x) noexcept
        {
            const float y = x - x1 + coef * y1;
            x1 = x;
            y1 = flushDenormal (y);
            return y1;
        }

        float coef = 0.998f;
        float x1 = 0.0f;
        float y1 = 0.0f;
    };

    // Peak-hold corto (~1.5 ms) para evitar distorsion en bajas frecuencias en modo Limiter
    struct PeakHold
    {
        void prepare (float sr) noexcept
        {
            holdSamples = std::max (1, static_cast<int> (std::round (0.0015f * std::max (8000.0f, sr))));
            reset();
        }

        void reset() noexcept
        {
            held = 0.0f;
            counter = 0;
        }

        float process (float absX) noexcept
        {
            if (absX >= held)
            {
                held = absX;
                counter = holdSamples;
            }
            else if (counter > 0)
            {
                --counter;
            }
            else
            {
                held = absX;
            }
            return held;
        }

        int holdSamples = 64;
        int counter = 0;
        float held = 0.0f;
    };

    // Curva de ganancia objetivo (en dB: <=0 comprime, >0 expande hacia arriba en modo Upward)
    inline float computeTargetGrDb (float inDb, CompressorMode mode, float threshDb, float ratio, float kneeDb) noexcept
    {
        float effRatio = std::max (1.0f, ratio);
        float effKnee  = std::max (0.0f, kneeDb);

        switch (mode)
        {
            case CompressorMode::CleanVCA:
                break;
            case CompressorMode::Opto:
                effKnee = std::max (effKnee, 10.0f);
                break;
            case CompressorMode::FET:
                effKnee *= 0.40f;
                break;
            case CompressorMode::Limiter:
                effRatio = 100.0f;
                effKnee *= 0.25f;
                break;
            case CompressorMode::Upward:
                effKnee = std::max (effKnee, 4.0f);
                break;
            case CompressorMode::Glue:
                effKnee = std::min (28.0f, effKnee + 4.0f);
                break;
        }

        const float slope = 1.0f - (1.0f / effRatio);
        const float over  = inDb - threshDb;

        float downGr = 0.0f;
        if (effKnee <= 0.05f)
        {
            if (over > 0.0f)
                downGr = -over * slope;
        }
        else
        {
            const float halfK = 0.5f * effKnee;
            if (over >= halfK)
            {
                downGr = -over * slope;
            }
            else if (over > -halfK)
            {
                const float d = over + halfK;
                downGr = -slope * (d * d) / (2.0f * effKnee);
            }
        }

        if (mode != CompressorMode::Upward)
            return downGr;

        // Compresion ascendente con puerta suave en el piso de ruido (-60 .. -48 dBFS)
        float upBoost = 0.0f;
        if (over < 0.0f)
        {
            const float gateWeight = std::clamp ((inDb + 60.0f) / 12.0f, 0.0f, 1.0f);
            const float upSlope    = 0.50f * slope;
            const float rawBoost   = std::min (18.0f, (-over) * upSlope);
            upBoost = rawBoost * gateWeight;
        }

        return downGr + upBoost;
    }

    inline float computeAutoMakeupDb (CompressorMode mode, float threshDb, float ratio, float kneeDb) noexcept
    {
        if (mode == CompressorMode::Limiter)
            return std::clamp (-threshDb * 0.72f, 0.0f, 18.0f);

        const float refGr = computeTargetGrDb (-10.0f, mode, threshDb, ratio, kneeDb);
        const float scale = (mode == CompressorMode::Upward) ? 0.40f : 0.85f;
        return std::clamp (-refGr * scale, 0.0f, 18.0f);
    }
}