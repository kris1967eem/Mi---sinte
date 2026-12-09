#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "ChorusParameters.h"

// ============================================================================
//  ChorusDsp
//  Primitivas DSP para el modulo CHORUS:
//    - Linea de retardo fraccionaria con interpolacion cubica Catmull-Rom.
//    - Filtros TPT de 1 polo (HPF/LPF incondicionalmente estables) y DC blocker.
//    - Saturacion suave BBD y limitador de realimentacion.
//    - Formas de LFO en turnos [0, 1).
//  Solo cabecera, sin asignaciones en process().
// ============================================================================
namespace chorus_dsp
{
    inline constexpr float kPi    = 3.14159265358979323846f;
    inline constexpr float kTwoPi = 6.28318530717958647692f;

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
        if (a <= 0.85f)
            return x;
        const float y = 0.85f + 0.15f * fastTanh ((a - 0.85f) * 6.0f);
        return x < 0.0f ? -y : y;
    }

    // Saturacion calida estilo BBD con ligera asimetria de armonicos pares
    inline float bbdSaturate (float x, float warmth) noexcept
    {
        if (warmth <= 0.001f)
            return x;

        const float drive = 1.0f + warmth * 2.2f;
        const float bias  = 0.06f * warmth;
        const float sat   = fastTanh (x * drive + bias) - fastTanh (bias);
        const float norm  = sat / fastTanh (drive);
        return x + warmth * 0.7f * (norm - x);
    }

    inline float evalLfo (float phaseTurns, ChorusLfoShape shape, float driftSignal) noexcept
    {
        const float t = wrap01 (phaseTurns);
        switch (shape)
        {
            case ChorusLfoShape::Sine:
                return std::sin (kTwoPi * t);

            case ChorusLfoShape::Triangle:
                return 1.0f - 4.0f * std::abs (t - 0.5f);

            case ChorusLfoShape::Rounded:
            {
                const float tri = 1.0f - 4.0f * std::abs (t - 0.5f);
                return fastTanh (1.65f * tri) * 1.0766f;
            }

            case ChorusLfoShape::Drift:
                return std::clamp (0.78f * std::sin (kTwoPi * t) + 0.22f * driftSignal, -1.0f, 1.0f);
        }
        return std::sin (kTwoPi * t);
    }

    struct TptOnePole
    {
        float z1 = 0.0f;
        float g  = 0.0f;

        void reset() noexcept { z1 = 0.0f; }

        void setCutoff (float hz, double sampleRate) noexcept
        {
            const float maxHz   = static_cast<float> (sampleRate) * 0.45f;
            const float clamped = std::clamp (hz, 10.0f, std::max (20.0f, maxHz));
            const float w       = std::tan (kPi * clamped / static_cast<float> (sampleRate));
            g = w / (1.0f + w);
        }

        float processLP (float x) noexcept
        {
            const float v = (x - z1) * g;
            const float y = v + z1;
            z1 = y + v;
            return y;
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

        // Lee con retardo >= 1.0 muestras respecto a la ultima muestra insertada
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
