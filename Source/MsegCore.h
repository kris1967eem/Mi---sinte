#pragma once

#include <algorithm>
#include <array>
#include <cmath>

// ============================================================================
//  Nucleo de las MSEG (sin JUCE): forma, curvas y modos de reproduccion.
//  x en PASOS (0..32), y en 0..1, curve -1..1 (curvatura del tramo que sale del nodo).
// ============================================================================
namespace mseg
{
    inline constexpr int kNumMsegs = 6;
    inline constexpr int kMaxNodes = 256;
    inline constexpr int kMaxLength = 32;

    enum class Mode { KeyOn = 0, NoteOff, Loop, SustainLoop, SustainLoopRelease };

    struct Node { float x = 0.0f, y = 0.0f, curve = 0.0f; };

    struct Shape
    {
        std::array<Node, kMaxNodes> nodes {};
        int count = 2;
        float loopStart = 0.25f, loopEnd = 0.5f;  // compases (SUSTAIN LOOP)
        float span = 1.0f;                        // LENGTH con la que esta dibujada
        bool pingPong = false;                    // loop ida y vuelta

        static Shape makeDefault() noexcept
        {
            Shape s;
            // rampa que se queda en su valor final
            s.nodes[0] = { 0.0f, 0.0f, 0.0f };
            s.nodes[1] = { 1.0f, 1.0f, 0.0f };
            s.count = 2;
            return s;
        }
    };

    // Al cambiar LENGTH el dibujo se estira para ocupar la nueva duracion
    inline Shape scaled (Shape s, float length) noexcept
    {
        if (s.span <= 0.0f || std::fabs (s.span - length) < 0.001f)
            return s;

        const float k = length / s.span;
        for (int i = 0; i < s.count; ++i)
            s.nodes[(size_t) i].x *= k;
        s.loopStart *= k;
        s.loopEnd *= k;
        s.span = length;
        return s;
    }

    inline float bend (float t, float curve) noexcept
    {
        if (std::fabs (curve) < 0.001f)
            return t;
        const float k = curve * 8.0f;
        return (std::exp (k * t) - 1.0f) / (std::exp (k) - 1.0f);
    }

    inline float evaluate (const Shape& s, float x) noexcept
    {
        if (s.count <= 0)
            return 0.0f;
        if (x < s.nodes[0].x)
            return s.nodes[0].y;

        for (int i = 0; i + 1 < s.count; ++i)
        {
            const Node& a = s.nodes[(size_t) i];
            const Node& b = s.nodes[(size_t) i + 1];
            if (x < b.x)
                return a.y + (b.y - a.y) * bend ((x - a.x) / (b.x - a.x), a.curve);
        }
        return s.nodes[(size_t) s.count - 1].y;
    }

    // Posicion de reproduccion (una por voz, o una global en MONO)
    struct Player
    {
        double pos = 0.0;
        bool active = false, released = false;
        int direction = 1;

        void reset() noexcept { pos = 0.0; active = false; released = false; direction = 1; }

        void noteOn (Mode mode) noexcept
        {
            reset();
            active = mode != Mode::NoteOff;
        }

        void noteOff (Mode mode) noexcept
        {
            released = true;
            if (mode == Mode::NoteOff)
            {
                pos = 0.0;
                active = true;
            }
        }

        void advance (double steps, Mode mode, float length, const Shape& s) noexcept
        {
            if (! active)
                return;

            const double end = (double) length;
            const bool looping = mode == Mode::Loop || mode == Mode::SustainLoopRelease
                                 || (mode == Mode::SustainLoop && ! released);
            const double a = mode == Mode::Loop ? 0.0 : std::min ((double) s.loopStart, end);
            const double b = mode == Mode::Loop ? end : std::min ((double) s.loopEnd, end);

            if (! looping || b - a <= 0.01)
            {
                pos = std::min (pos + steps, end);   // se queda en la posicion final
                direction = 1;
                return;
            }

            if (s.pingPong)
            {
                pos += direction * steps;
                for (int i = 0; i < 8; ++i)
                {
                    if (direction > 0 && pos > b)      { pos = 2.0 * b - pos; direction = -1; }
                    else if (direction < 0 && pos < a) { pos = 2.0 * a - pos; direction = 1; }
                    else break;
                }
                pos = std::clamp (pos, 0.0, end);
                return;
            }

            direction = 1;
            pos += steps;
            if (pos >= b)
                pos = a + std::fmod (pos - a, b - a);
        }
    };

    // RATE: -1 = 16/1, 0 = 1/1, +1 = 1/64. Devuelve el indice continuo 0..10
    inline float rateIndex (float knob) noexcept
    {
        knob = std::clamp (knob, -1.0f, 1.0f);
        return knob <= 0.0f ? 4.0f * (1.0f + knob) : 4.0f + 6.0f * knob;
    }

    // Duracion del CICLO completo en negras, igual que en los LFO (1/1 = 4 negras)
    inline double cycleBeats (float knob, int timing, bool sync) noexcept
    {
        float p = rateIndex (knob);
        if (sync)
            p = std::round (p);
        const double beats = std::pow (2.0, 6.0 - (double) p);
        return beats * (timing == 1 ? 1.5 : timing == 2 ? 2.0 / 3.0 : 1.0);
    }
}
