#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "FlangerParameters.h"

// ============================================================================
//  FlangerDsp
//  Primitivas DSP para el modulo FLANGER:
//    - Linea de retardo fraccionaria con interpolacion cubica Catmull-Rom.
//    - Filtros TPT de 1 polo (HPF/LPF estables) y DC blocker.
//    - Saturacion BBD/cinta y limitador de realimentacion.
//    - Evaluacion de LFOs y calculo de retardo exponencial/TZF.
//  Solo cabecera, sin asignaciones en process().
// ============================================================================
namespace flanger_dsp
{
    inline constexpr float kPi         = 3.14159265358979323846f;
    inline constexpr float kTwoPi      = 6.28318530717958647692f;
    inline constexpr float kTzDryRefMs = 10.0f;   // retardo fijo de la referencia dry en Through-Zero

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

    inline float softLimit (float x) noexcept
    {
        const float a = std::abs (x);
        if (a <= 0.88f)
            return x;
        const float y = 0.88f + 0.14f * fastTanh ((a - 0.88f) * 5.5f);
        return x < 0.0f ? -y : y;
    }

    inline float bbdSaturate (float x, float warmth) noexcept
    {
        if (warmth <= 0.001f)
            return x;

        const float drive = 1.0f + warmth * 2.4f;
        const float bias  = 0.055f * warmth;
        const float sat   = fastTanh (x * drive + bias) - fastTanh (bias);
        const float norm  = sat / fastTanh (drive);
        return x + warmth * 0.72f * (norm - x);
    }

    // Devuelve LFO en [0, 1] (para facilitar curvas exponenciales y bipolares)
    inline float evalLfo01 (float phaseTurns, FlangerLfoShape shape, float driftSignal, float shSignal) noexcept
    {
        const float t = wrap01 (phaseTurns);
        switch (shape)
        {
            case FlangerLfoShape::Sine:
                return 0.5f * (1.0f + std::sin (kTwoPi * t));

            case FlangerLfoShape::Triangle:
                return 1.0f - 2.0f * std::abs (t - 0.5f);

            case FlangerLfoShape::Rounded:
            {
                const float triBip = 1.0f - 4.0f * std::abs (t - 0.5f);
                return 0.5f + 0.5f * (fastTanh (1.65f * triBip) * 1.0766f);
            }

            case FlangerLfoShape::ExpBBD:
            {
                // Curva tipica de reloj BBD: pasa mas tiempo en los agudos (retardo corto) y barre suavemente los graves
                const float tri = 1.0f - 2.0f * std::abs (t - 0.5f);
                return tri * tri * (0.35f + 0.65f * tri);
            }

            case FlangerLfoShape::Drift:
            {
                const float s = 0.76f * std::sin (kTwoPi * t) + 0.24f * driftSignal;
                return std::clamp (0.5f + 0.5f * s, 0.0f, 1.0f);
            }

            case FlangerLfoShape::SampleHold:
                return std::clamp (0.5f + 0.5f * shSignal, 0.0f, 1.0f);
        }
        return 0.5f * (1.0f + std::sin (kTwoPi * t));
    }

    // Calcula el retardo en ms para cada modo
    inline float computeDelayMs (FlangerMode mode, float baseMs, float depth, float lfo01) noexcept
    {
        const float lfoBip = 2.0f * lfo01 - 1.0f;

        if (mode == FlangerMode::ThroughZero)
        {
            // Barre simetricamente alrededor de kTzDryRefMs (10 ms), cruzando el retardo exacto de la senal dry
            const float maxExc = std::min (9.2f, 1.4f + baseMs * 0.55f);
            return kTzDryRefMs + depth * maxExc * lfoBip;
        }

        if (mode == FlangerMode::AnalogBBD)
        {
            // Barrido exponencial entre dMin y dMax para peines musicales uniformes
            const float dMin = std::max (0.25f, baseMs * (1.0f - 0.72f * depth));
            const float dMax = std::min (20.0f, baseMs + depth * (2.5f + baseMs * 1.35f));
            return dMin * std::pow (dMax / dMin, lfo01);
        }

        // Jet / StereoCross / DualTap
        const float dMin = std::max (0.18f, baseMs * (1.0f - 0.78f * depth));
        const float dMax = std::min (22.0f, baseMs + depth * (2.2f + baseMs * 1.25f));
        return dMin + (dMax - dMin) * lfo01;
    }

    struct TptOnePole
    {
        float z1 = 0.0f;
        float g  = 0.0f;

        void reset() noexcept { z1 = 0.0f; }

        void setCutoff (float hz, double sampleRate) noexcept
        {
            const float maxSafe = static_cast<float> (sampleRate) * 0.45f;
            const float clamped = std::clamp (hz, 15.0f, std::max (30.0f, maxSafe));
            const float w = std::tan (kPi * clamped / static_cast<float> (sampleRate));
            g = w / (1.0f + w);
        }

        float processLP (float x) noexcept
        {
            const float v  = (x - z1) * g;
            const float lp = v + z1;
            z1 = lp + v;
            return lp;
        }

        float processHP (float x) noexcept
        {
            return x - processLP (x);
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

    class FractionalDelayLine
    {
    public:
        void prepare (double sampleRate, float maxDelayMs)
        {
            const int minSamples = static_cast<int> (std::ceil (sampleRate * static_cast<double> (maxDelayMs) * 0.001)) + 32;
            int size = 1024;
            while (size < minSamples)
                size <<= 1;

            buffer.assign (static_cast<size_t> (size), 0.0f);
            mask = size - 1;
            writeIdx = 0;
        }

        void reset() noexcept
        {
            std::fill (buffer.begin(), buffer.end(), 0.0f);
            writeIdx = 0;
        }

        void push (float sample) noexcept
        {
            buffer[static_cast<size_t> (writeIdx)] = sample;
            writeIdx = (writeIdx + 1) & mask;
        }

        float readCubic (float delaySamples) const noexcept
        {
            const float maxAllowed = static_cast<float> (mask - 4);
            const float d          = std::clamp (delaySamples, 1.0f, maxAllowed);
            const int   dInt       = static_cast<int> (std::floor (d));
            const float frac       = d - static_cast<float> (dInt);

            const int i1 = (writeIdx - 1 - dInt) & mask;
            const int i0 = (i1 + 1) & mask;
            const int i2 = (i1 - 1) & mask;
            const int i3 = (i1 - 2) & mask;

            const float p0 = buffer[static_cast<size_t> (i0)];
            const float p1 = buffer[static_cast<size_t> (i1)];
            const float p2 = buffer[static_cast<size_t> (i2)];
            const float p3 = buffer[static_cast<size_t> (i3)];

            const float c0 = p1;
            const float c1 = 0.5f * (p2 - p0);
            const float c2 = p0 - 2.5f * p1 + 2.0f * p2 - 0.5f * p3;
            const float c3 = 0.5f * (p3 - p0) + 1.5f * (p1 - p2);

            return ((c3 * frac + c2) * frac + c1) * frac + c0;
        }

    private:
        std::vector<float> buffer;
        int mask = 0;
        int writeIdx = 0;
    };
}
