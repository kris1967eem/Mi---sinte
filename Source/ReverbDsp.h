#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "DelayDspExtras.h"

// ============================================================================
//  Bloques de DSP de la Reverb (solo cabecera, sin dependencias de JUCE).
//  Todo se reserva en prepare(); nada de esto asigna memoria al procesar.
// ============================================================================
namespace ReverbDsp
{
    inline constexpr float kPi = 3.14159265358979f;

    inline bool isPrime (int n) noexcept
    {
        if (n < 2) return false;
        if (n % 2 == 0) return n == 2;
        for (int i = 3; i * i <= n; i += 2)
            if (n % i == 0) return false;
        return true;
    }

    inline int nextPrime (int n) noexcept
    {
        while (! isPrime (n))
            ++n;
        return n;
    }

    inline int nextPow2 (int n) noexcept
    {
        int s = 16;
        while (s < n) s <<= 1;
        return s;
    }

    // Generador pseudoaleatorio barato (xorshift32), salida en [-1, 1)
    struct Rng
    {
        explicit Rng (std::uint32_t seed = 0x2545f491u) noexcept : state (seed == 0 ? 1u : seed) {}

        float next() noexcept
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return (float) (std::int32_t) state * (1.0f / 2147483648.0f);
        }

        std::uint32_t state;
    };

    // Linea de retardo circular (potencia de 2). Se LEE antes de ESCRIBIR: read(D) = D muestras de retardo.
    struct Delay
    {
        std::vector<float> buf;
        std::uint32_t mask = 0, w = 0;

        void prepare (int maxSamples)
        {
            const int size = nextPow2 (maxSamples + 8);
            buf.assign ((size_t) size, 0.0f);
            mask = (std::uint32_t) size - 1u;
            w = 0;
        }

        void reset() noexcept
        {
            std::fill (buf.begin(), buf.end(), 0.0f);
            w = 0;
        }

        inline void write (float x) noexcept { buf[w & mask] = x; ++w; }

        inline float read (int d) const noexcept { return buf[(w - (std::uint32_t) d) & mask]; }

        // Retardo fraccionario (d >= 2) con interpolacion cubica de Hermite
        inline float readFrac (float d) const noexcept
        {
            const int i = (int) d;
            const float f = d - (float) i;
            const float xm1 = read (i - 1), x0 = read (i), x1 = read (i + 1), x2 = read (i + 2);
            const float c1 = 0.5f * (x1 - xm1);
            const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
            const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
            return ((c3 * f + c2) * f + c1) * f + x0;
        }
    };

    // Paso bajo de un polo
    struct Lp1
    {
        float s = 0.0f, a = 1.0f;

        void setCutoff (float hz, double sampleRate) noexcept
        {
            hz = std::clamp (hz, 20.0f, (float) (0.45 * sampleRate));
            a = 1.0f - std::exp (-2.0f * kPi * hz / (float) sampleRate);
        }

        inline float process (float x) noexcept { s += a * (x - s); return s; }
        void reset() noexcept { s = 0.0f; }
    };

    // Allpass de Schroeder: y = v - g w ; w = x + g v ; v = w retrasada
    struct Allpass
    {
        Delay d;
        int len = 1;
        float g = 0.5f;

        void prepare (int maxLen) { d.prepare (maxLen + 4); }
        void reset() noexcept { d.reset(); }

        inline float process (float x) noexcept
        {
            const float v = d.read (len);
            const float w = x + g * v;
            d.write (w);
            return v - g * w;
        }

        // Version con retardo modulado (fraccionario, >= 2)
        inline float processMod (float x, float delay) noexcept
        {
            const float v = d.readFrac (delay);
            const float w = x + g * v;
            d.write (w);
            return v - g * w;
        }
    };

    // Paso bajo resonante de 2 polos (TPT / ZDF)
    struct SvfLp
    {
        float s1 = 0.0f, s2 = 0.0f, g = 0.1f, r2 = 1.4f, h = 1.0f;

        void set (float fc, float q, double sampleRate) noexcept
        {
            fc = std::clamp (fc, 20.0f, (float) (0.45 * sampleRate));
            g = std::tan (kPi * fc / (float) sampleRate);
            r2 = 1.0f / std::max (q, 0.3f);
            h = 1.0f / (1.0f + r2 * g + g * g);
        }

        inline float process (float x) noexcept
        {
            const float hp = h * (x - s1 * (g + r2) - s2);
            const float bp = g * hp + s1;
            s1 = g * hp + bp;
            const float lp = g * bp + s2;
            s2 = g * bp + lp;
            return lp;
        }

        void reset() noexcept { s1 = s2 = 0.0f; }
    };

    // Transformada de Hadamard rapida (sin normalizar): N log N sumas
    template <int N>
    inline void hadamard (float* x) noexcept
    {
        for (int len = 1; len < N; len <<= 1)
            for (int i = 0; i < N; i += len << 1)
                for (int j = i; j < i + len; ++j)
                {
                    const float a = x[j], b = x[j + len];
                    x[j] = a + b;
                    x[j + len] = a - b;
                }
    }

    inline void hadamard (float* x, int n) noexcept
    {
        switch (n)
        {
            case 4:  hadamard<4> (x);  break;
            case 8:  hadamard<8> (x);  break;
            case 16: hadamard<16> (x); break;
            default: break;
        }
    }

    // Suavizado de un parametro a velocidad de bloque
    struct Slew
    {
        float v = 0.0f, target = 0.0f;
        void snap (float x) noexcept { v = target = x; }
        inline float step (float coef) noexcept { v += coef * (target - v); return v; }
    };

    // Cambio de tono por dos lectores con ventana Hann (sin Doppler acumulado): para el lazo del Shimmer.
    // Entra una senal mono; sale la misma transpuesta 'ratio' veces (2 = una octava arriba).
    struct PitchShifter
    {
        Delay line;
        float window = 3600.0f;
        float d0 = 0.0f, d1 = 1800.0f;

        void prepare (double sampleRate, double windowSeconds = 0.075)   // por defecto 75 ms
        {
            window = (float) (windowSeconds * sampleRate);
            line.prepare ((int) window + 16);
            reset();
        }

        void reset() noexcept
        {
            line.reset();
            d0 = 0.0f;
            d1 = 0.5f * window;
        }

        inline float process (float x, float ratio) noexcept
        {
            line.write (x);

            // Peso sin^2(pi d / W): los dos lectores, desfasados medio ciclo, suman exactamente 1
            const float s0 = DelayDsp::fastSinTurns (0.5f * d0 / window);
            const float s1 = DelayDsp::fastSinTurns (0.5f * d1 / window);
            const float y = s0 * s0 * line.readFrac (std::max (d0, 2.0f))
                          + s1 * s1 * line.readFrac (std::max (d1, 2.0f));

            const float step = ratio - 1.0f;
            d0 -= step;
            d1 -= step;
            if (d0 < 0.0f) d0 += window; else if (d0 >= window) d0 -= window;
            if (d1 < 0.0f) d1 += window; else if (d1 >= window) d1 -= window;

            return y;
        }
    };

    // Q maxima de un filtro de 2 polos para que (ganancia del lazo x ganancia de pico) <= 1
    inline float stableQLimit (float peakGainAllowed) noexcept
    {
        const float p = std::max (peakGainAllowed, 1.0f);
        return std::sqrt ((p * p + p * std::sqrt (p * p - 1.0f)) * 0.5f);
    }
}
