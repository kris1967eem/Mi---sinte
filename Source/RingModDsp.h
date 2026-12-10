#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "RingModParameters.h"

// ============================================================================
//  RingModDsp
//  Primitivas DSP ligeras (O(1) por muestra, sin allocaciones en audio thread):
//    - Oscilador portador con PolyBLEP minimo
//    - Modelado rapido de puente de diodos
//    - Transformada Hilbert IIR (Olli Niemitalo, 2x4 secciones all-pass) para SSB
//    - Pitch Shifter Dual-Tap con interpolacion cubica Hermite
//    - Filtros 1-polo LowCut, HighCut y DC Blocker
// ============================================================================
namespace ringmod_dsp
{
    inline constexpr float kPi    = juce::MathConstants<float>::pi;
    inline constexpr float kTwoPi = juce::MathConstants<float>::twoPi;

    inline float wrap01 (float p) noexcept
    {
        p -= std::floor (p);
        return (p < 0.0f) ? (p + 1.0f) : p;
    }

    inline float flushDenormal (float x) noexcept
    {
        return (std::abs (x) < 1.0e-20f) ? 0.0f : x;
    }

    // Aproximacion racional rapida de tanh (|x| <= ~3 muy fiel, saturacion suave)
    inline float fastTanh (float x) noexcept
    {
        const float x2 = x * x;
        return x * (27.0f + x2) / (27.0f + 9.0f * x2);
    }

    // Curva suave de conduccion de diodo (C1-continua, cero exp/pow)
    inline float diodeCurve (float x) noexcept
    {
        return (x <= 0.0f) ? 0.0f : (x * x) / (x + 0.35f);
    }

    inline float polyBlep (float t, float dt) noexcept
    {
        if (dt <= 0.0f)
            return 0.0f;

        if (t < dt)
        {
            const float x = t / dt;
            return x + x - x * x - 1.0f;
        }
        if (t > 1.0f - dt)
        {
            const float x = (t - 1.0f) / dt;
            return x * x + x + x + 1.0f;
        }
        return 0.0f;
    }

    inline float evalCarrier (float phase01, float dt, RingModWave wave, float shValue) noexcept
    {
        const float ph = wrap01 (phase01);

        switch (wave)
        {
            case RingModWave::Sine:
                return std::sin (kTwoPi * ph);

            case RingModWave::Triangle:
                return 1.0f - 4.0f * std::abs (ph - 0.5f);

            case RingModWave::Saw:
                return (2.0f * ph - 1.0f) - polyBlep (ph, dt);

            case RingModWave::Square:
            {
                float sq = (ph < 0.5f) ? 1.0f : -1.0f;
                sq += polyBlep (ph, dt);
                sq -= polyBlep (wrap01 (ph + 0.5f), dt);
                return sq;
            }

            case RingModWave::Harmonic:
                return 0.78f * std::sin (kTwoPi * ph) + 0.22f * std::sin (2.0f * kTwoPi * ph);

            case RingModWave::SampleHold:
                return shValue;
        }

        return 0.0f;
    }

    struct OnePoleFilter
    {
        void reset() noexcept { z1 = 0.0f; }

        void setLowPass (float hz, float sr) noexcept
        {
            const float fc = std::clamp (hz, 20.0f, 0.48f * sr);
            alpha = 1.0f - std::exp (-kTwoPi * fc / sr);
        }

        void setHighPass (float hz, float sr) noexcept
        {
            const float fc = std::clamp (hz, 5.0f, 0.45f * sr);
            alpha = 1.0f - std::exp (-kTwoPi * fc / sr);
        }

        float processLP (float x) noexcept
        {
            z1 = flushDenormal (z1 + alpha * (x - z1));
            return z1;
        }

        float processHP (float x) noexcept
        {
            z1 = flushDenormal (z1 + alpha * (x - z1));
            return x - z1;
        }

        float alpha = 0.5f;
        float z1 = 0.0f;
    };

    struct DcBlocker
    {
        void reset() noexcept { x1 = 0.0f; y1 = 0.0f; }

        void prepare (float sr) noexcept
        {
            coef = std::clamp (1.0f - (kTwoPi * 12.0f / std::max (8000.0f, sr)), 0.98f, 0.9998f);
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

    // Transformada de Hilbert IIR (Olli Niemitalo): 2 ramas x 4 secciones all-pass de 2o orden.
    // Desfase de 90 grados (+/- 0.7 deg) de 20 Hz a 20 kHz con coste de ~16 MACs por muestra.
    struct HilbertNetwork
    {
        void reset() noexcept
        {
            for (auto& s : secA) s.reset();
            for (auto& s : secB) s.reset();
            delayA = 0.0f;
        }

        void process (float x, float& outI, float& outQ) noexcept
        {
            static constexpr float kCoefA[4] =
            {
                0.6923878f * 0.6923878f,
                0.9360654322959f * 0.9360654322959f,
                0.9882295226860f * 0.9882295226860f,
                0.9987488452737f * 0.9987488452737f
            };
            static constexpr float kCoefB[4] =
            {
                0.4021921162426f * 0.4021921162426f,
                0.8561710882420f * 0.8561710882420f,
                0.9722909545651f * 0.9722909545651f,
                0.9952884791278f * 0.9952884791278f
            };

            float a = x;
            for (size_t i = 0; i < 4; ++i)
                a = secA[i].process (a, kCoefA[i]);

            // Retardo de 1 muestra en la rama A para alinear exactamente la fase en cuadratura
            outI = delayA;
            delayA = a;

            float b = x;
            for (size_t i = 0; i < 4; ++i)
                b = secB[i].process (b, kCoefB[i]);

            outQ = b;
        }

    private:
        struct AllPass2
        {
            void reset() noexcept { x1 = x2 = y1 = y2 = 0.0f; }

            float process (float x, float c) noexcept
            {
                const float y = c * (x + y2) - x2;
                x2 = x1;
                x1 = x;
                y2 = y1;
                y1 = flushDenormal (y);
                return y;
            }

            float x1 = 0.0f, x2 = 0.0f;
            float y1 = 0.0f, y2 = 0.0f;
        };

        std::array<AllPass2, 4> secA;
        std::array<AllPass2, 4> secB;
        float delayA = 0.0f;
    };

    // Pitch Shifter Dual-Tap en el dominio del tiempo (cero FFT, baja CPU).
    // Dos cabezales de lectura en contrafase con ventana sinusoidal de potencia constante
    // e interpolacion cubica Hermite de 4 puntos.
    struct DualTapPitchShifter
    {
        void prepare (float sr)
        {
            const int minNeeded = std::max (4096, static_cast<int> (std::ceil (0.12f * std::max (8000.0f, sr))));
            int size = 4096;
            while (size < minNeeded)
                size <<= 1;

            buf.assign (static_cast<size_t> (size), 0.0f);
            mask = size - 1;
            maxWindowSamples = static_cast<float> (size) * 0.45f;
            reset();
        }

        void reset() noexcept
        {
            std::fill (buf.begin(), buf.end(), 0.0f);
            writeIdx = 0;
            phase = 0.0f;
            fbState = 0.0f;
        }

        float getMaxWindow() const noexcept { return maxWindowSamples; }

        float process (float in, float pitchRatio, float windowSamples, float feedback) noexcept
        {
            if (buf.empty())
                return in;

            const float w = std::clamp (windowSamples, 128.0f, maxWindowSamples);
            const float r = std::clamp (pitchRatio, 0.125f, 8.0f);

            const float toWrite = std::clamp (in + feedback * fastTanh (fbState * 1.15f), -2.5f, 2.5f);
            buf[static_cast<size_t> (writeIdx)] = toWrite;

            const float dp = (1.0f - r) / w;
            phase = wrap01 (phase + dp);
            const float ph2 = wrap01 (phase + 0.5f);

            const float d1 = 2.0f + phase * w;
            const float d2 = 2.0f + ph2 * w;

            const float w1 = std::sin (kPi * phase);
            const float w2 = std::sqrt (std::max (0.0f, 1.0f - w1 * w1));

            const float out = w1 * readCubic (d1) + w2 * readCubic (d2);
            fbState = flushDenormal (out);

            writeIdx = (writeIdx + 1) & mask;
            return out;
        }

    private:
        float readCubic (float delaySamples) const noexcept
        {
            const int bufLen = static_cast<int> (buf.size());
            const float readPos = static_cast<float> (writeIdx) - delaySamples;
            const float baseFloor = std::floor (readPos);
            const int idx1 = static_cast<int> (baseFloor) + bufLen;
            const float frac = readPos - baseFloor;

            const float y0 = buf[static_cast<size_t> ((idx1 - 1) & mask)];
            const float y1 = buf[static_cast<size_t> (idx1 & mask)];
            const float y2 = buf[static_cast<size_t> ((idx1 + 1) & mask)];
            const float y3 = buf[static_cast<size_t> ((idx1 + 2) & mask)];

            const float c0 = y1;
            const float c1 = 0.5f * (y2 - y0);
            const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
            const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            return ((c3 * frac + c2) * frac + c1) * frac + c0;
        }

        std::vector<float> buf;
        int   mask             = 0;
        int   writeIdx         = 0;
        float maxWindowSamples = 1800.0f;
        float phase            = 0.0f;
        float fbState          = 0.0f;
    };
}
