#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "PhaserParameters.h"

// ============================================================================
//  PhaserDsp
//  Primitivas DSP TPT (Zero-Delay Feedback) de maxima calidad para PHASER:
//    - All-Pass de 1.er orden TPT (cero zippering bajo modulacion rapida).
//    - All-Pass SVF de 2.o orden TPT (notches resonantes profundos).
//    - Saturacion analogica OTA, DC-blocker y filtro High-Pass TPT.
//    - Evaluacion de formas de LFO en turnos [0, 1).
//  Solo cabecera, sin asignaciones de memoria.
// ============================================================================
namespace phaser_dsp
{
    inline constexpr float kPi    = 3.14159265358979323846f;
    inline constexpr float kTwoPi = 6.28318530717958647692f;
    inline constexpr int   kMaxStages = 12;

    inline float wrap01 (float x) noexcept
    {
        x -= std::floor (x);
        return x;
    }

    inline float fastTanh (float x) noexcept
    {
        if (x > 4.97f)  return 1.0f;
        if (x < -4.97f) return -1.0f;

        const float x2  = x * x;
        const float num = x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2)));
        const float den = 135135.0f + x2 * (62370.0f + x2 * (3150.0f + x2 * 28.0f));
        return std::clamp (num / den, -1.0f, 1.0f);
    }

    // Saturacion estilo OTA con ligera asimetria calida
    inline float otaSaturate (float x, float warmth) noexcept
    {
        if (warmth <= 0.001f)
            return std::clamp (x, -2.0f, 2.0f);

        const float drive = 1.0f + warmth * 2.5f;
        const float bias  = 0.05f * warmth;
        const float sat   = fastTanh (x * drive + bias) - fastTanh (bias);
        const float norm  = sat / fastTanh (drive);
        return x + warmth * 0.75f * (norm - x);
    }

    inline float softLimit (float x) noexcept
    {
        const float a = std::abs (x);
        if (a <= 0.90f)
            return x;
        const float y = 0.90f + 0.15f * fastTanh ((a - 0.90f) * 5.0f);
        return x < 0.0f ? -y : y;
    }

    inline float evalLfo (float phaseTurns, PhaserLfoShape shape, float driftSignal, float shSignal) noexcept
    {
        const float t = wrap01 (phaseTurns);
        switch (shape)
        {
            case PhaserLfoShape::Sine:
                return std::sin (kTwoPi * t);

            case PhaserLfoShape::Triangle:
                return 1.0f - 4.0f * std::abs (t - 0.5f);

            case PhaserLfoShape::Rounded:
            {
                const float tri = 1.0f - 4.0f * std::abs (t - 0.5f);
                return fastTanh (1.65f * tri) * 1.0766f;
            }

            case PhaserLfoShape::ExpSine:
            {
                const float s = std::sin (kTwoPi * t);
                return 0.65f * s + 0.35f * s * std::abs (s);
            }

            case PhaserLfoShape::Drift:
                return std::clamp (0.76f * std::sin (kTwoPi * t) + 0.24f * driftSignal, -1.0f, 1.0f);

            case PhaserLfoShape::SampleHold:
                return std::clamp (shSignal, -1.0f, 1.0f);
        }
        return std::sin (kTwoPi * t);
    }

    // Convierte posicion bipolar LFO [-1, 1] a frecuencia de corte exponencial (octavas)
    inline float sweepFrequency (float centerHz, float depth, float lfoVal, double sampleRate) noexcept
    {
        const float maxSafe = static_cast<float> (sampleRate) * 0.42f;
        const float octaves = 3.4f * depth * lfoVal;
        const float freq    = centerHz * std::pow (2.0f, octaves);
        return std::clamp (freq, 22.0f, std::max (40.0f, maxSafe));
    }

    // All-Pass TPT de 1.er orden: H(s) = (1 - s/wc) / (1 + s/wc) = 2*LP - 1
    struct TptAllPass1
    {
        float z1 = 0.0f;

        void reset() noexcept { z1 = 0.0f; }

        static float computeCoeff (float hz, double sampleRate) noexcept
        {
            const float maxSafe = static_cast<float> (sampleRate) * 0.42f;
            const float clamped = std::clamp (hz, 20.0f, std::max (40.0f, maxSafe));
            const float w = std::tan (kPi * clamped / static_cast<float> (sampleRate));
            return w / (1.0f + w);
        }

        float process (float x, float g) noexcept
        {
            const float v  = (x - z1) * g;
            const float lp = v + z1;
            z1 = lp + v;
            return 2.0f * lp - x;
        }
    };

    // All-Pass TPT SVF de 2.o orden (Cytomic): cada etapa crea un notch profundo con Q ajustable
    struct TptAllPass2
    {
        float ic1eq = 0.0f;
        float ic2eq = 0.0f;

        void reset() noexcept
        {
            ic1eq = 0.0f;
            ic2eq = 0.0f;
        }

        struct Coeffs { float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f, k = 1.0f; };

        static Coeffs computeCoeffs (float hz, float q, double sampleRate) noexcept
        {
            const float maxSafe = static_cast<float> (sampleRate) * 0.42f;
            const float clamped = std::clamp (hz, 20.0f, std::max (40.0f, maxSafe));
            const float g = std::tan (kPi * clamped / static_cast<float> (sampleRate));
            const float k = 1.0f / std::max (0.35f, q);

            Coeffs c;
            c.k  = k;
            c.a1 = 1.0f / (1.0f + g * (g + k));
            c.a2 = g * c.a1;
            c.a3 = g * c.a2;
            return c;
        }

        float process (float x, const Coeffs& c) noexcept
        {
            const float v3 = x - ic2eq;
            const float v1 = c.a1 * ic1eq + c.a2 * v3;
            const float v2 = ic2eq + c.a2 * ic1eq + c.a3 * v3;
            ic1eq = 2.0f * v1 - ic1eq;
            ic2eq = 2.0f * v2 - ic2eq;
            return x - 2.0f * c.k * v1;
        }
    };

    struct TptHighPass1
    {
        float z1 = 0.0f;
        float g  = 0.0f;

        void reset() noexcept { z1 = 0.0f; }

        void setCutoff (float hz, double sampleRate) noexcept
        {
            const float maxSafe = static_cast<float> (sampleRate) * 0.42f;
            const float clamped = std::clamp (hz, 15.0f, std::max (30.0f, maxSafe));
            const float w = std::tan (kPi * clamped / static_cast<float> (sampleRate));
            g = w / (1.0f + w);
        }

        float process (float x) noexcept
        {
            const float v  = (x - z1) * g;
            const float lp = v + z1;
            z1 = lp + v;
            return x - lp;
        }
    };

    struct DcBlocker
    {
        float x1 = 0.0f;
        float y1 = 0.0f;

        void reset() noexcept
        {
            x1 = 0.0f;
            y1 = 0.0f;
        }

        float process (float x) noexcept
        {
            const float y = x - x1 + 0.996f * y1;
            x1 = x;
            y1 = y;
            return y;
        }
    };
}
