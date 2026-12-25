#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

#include "IDelayAlgorithm.h"

// ============================================================================
//  TonalDelay
//  Ecos a TIME L / TIME R que pasan por un resonador afinado: las repeticiones
//  "cantan" en una nota fija o en la ultima tecla pulsada (NOTE = KEY).
// ============================================================================
class TonalDelay final : public IDelayAlgorithm
{
public:
    void setLastNotePtr (const std::atomic<float>* notePtr) noexcept { lastNote = notePtr; }

    void prepare (double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        for (auto& c : channels)
        {
            c.echo.assign ((size_t) (sampleRate * 5.05) + 4, 0.0f);
            c.comb.assign ((size_t) (sampleRate / 20.0) + 4, 0.0f);
        }
        reset();
    }

    void reset() override
    {
        for (auto& c : channels)
        {
            std::fill (c.echo.begin(), c.echo.end(), 0.0f);
            std::fill (c.comb.begin(), c.comb.end(), 0.0f);
            c.echoWrite = c.combWrite = 0;
            c.filter = 0.0f;
            c.delay = -1.0f;
        }
        period = -1.0f;
    }

    void setParameters (const DelayAlgorithmParams& p) override
    {
        channels[0].target = std::max (2.0f, (float) (p.timeMsL * 0.001 * sampleRate));
        channels[1].target = std::max (2.0f, (float) (p.timeMsR * 0.001 * sampleRate));
        feedback = std::clamp (p.feedback, 0.0f, 0.95f);
        amount = std::clamp (p.tonalAmount, 0.0f, 1.0f);
        resonance = 0.70f + 0.29f * std::clamp (p.tonalReso, 0.0f, 1.0f);
        brightness = 0.12f + 0.86f * std::clamp (p.tonalBright, 0.0f, 1.0f);

        float note = std::round (p.tonalNote);
        if (note < 24.0f)                       // KEY: sigue la ultima tecla
        {
            const float last = lastNote != nullptr ? lastNote->load (std::memory_order_relaxed) : -1.0f;
            note = (last >= 0.0f && last <= 127.0f) ? last : 60.0f;
        }

        const double frequency = 440.0 * std::pow (2.0, (note - 69.0) / 12.0);
        // se descuenta el retardo que anade el filtro para mantener la afinacion
        const double filterDelay = (1.0 - brightness) / brightness;
        targetPeriod = (float) std::max (2.0, sampleRate / frequency - filterDelay);
    }

    void process (const float* inL, const float* inR, float* wetL, float* wetR, int numSamples) noexcept override
    {
        const float* in[2] = { inL, inR };
        float* out[2] = { wetL, wetR };

        for (int i = 0; i < numSamples; ++i)
        {
            period = period < 0.0f ? targetPeriod : period + 0.004f * (targetPeriod - period);

            for (int ch = 0; ch < 2; ++ch)
            {
                auto& c = channels[(size_t) ch];
                c.delay = c.delay < 0.0f ? c.target : c.delay + 0.0008f * (c.target - c.delay);

                const float echo = read (c.echo, c.echoWrite, c.delay);
                const float ring = read (c.comb, c.combWrite, period);
                c.filter += brightness * (ring - c.filter);
                const float tuned = (1.0f - resonance) * echo + resonance * c.filter;

                c.comb[c.combWrite] = tuned;
                c.combWrite = (c.combWrite + 1) % c.comb.size();

                // la realimentacion no pasa de ganancia 1; el refuerzo es solo de salida
                c.echo[c.echoWrite] = in[ch][i] + feedback * (echo + amount * (tuned - echo));
                c.echoWrite = (c.echoWrite + 1) % c.echo.size();

                // compensa el nivel que pierde el resonador, con techo suave
                const float makeup = 1.3f * std::sqrt (std::sqrt ((1.0f + resonance) / (1.0f - resonance)));
                out[ch][i] = echo + amount * (std::tanh (makeup * tuned) - echo);
            }
        }
    }

    const char* getName() const noexcept override { return "Tonal"; }

private:
    struct Channel
    {
        std::vector<float> echo, comb;
        size_t echoWrite = 0, combWrite = 0;
        float filter = 0.0f, delay = -1.0f, target = 100.0f;
    };

    static float read (const std::vector<float>& line, size_t write, float delay) noexcept
    {
        const float d = std::clamp (delay, 1.0f, (float) line.size() - 2.0f);
        float position = (float) write - d;
        if (position < 0.0f)
            position += (float) line.size();
        const size_t a = (size_t) position % line.size();
        const float frac = position - std::floor (position);
        return line[a] + frac * (line[(a + 1) % line.size()] - line[a]);
    }

    double sampleRate = 44100.0;
    std::array<Channel, 2> channels;
    const std::atomic<float>* lastNote = nullptr;
    float feedback = 0.35f, amount = 0.8f, resonance = 0.9f, brightness = 0.6f;
    float period = -1.0f, targetPeriod = 100.0f;
};
