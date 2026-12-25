#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "IReverbAlgorithm.h"

// ============================================================================
//  ReverseReverb
//  Reverb invertida en tiempo real: muchas reflexiones cuya ganancia CRECE con el
//  retardo y se corta de golpe. Cada nota genera un "swell" que sube hasta LENGTH
//  (knob DECAY: 0.2 a 3 s). DAMPING oscurece y DIFFUSION suaviza las reflexiones.
// ============================================================================
class ReverseReverb final : public IReverbAlgorithm
{
public:
    void prepare (double newSampleRate, int maxBlockSize) override
    {
        sampleRate = newSampleRate;
        size_t size = 1;
        while (size < (size_t) (sampleRate * 3.1) + (size_t) maxBlockSize + 8)
            size <<= 1;
        mask = size - 1;

        for (auto& line : lines)
            line.assign (size, 0.0f);

        // Posiciones y signos fijos (distintos en cada canal para abrir el estereo)
        std::uint32_t seed = 0x1234abcdu;
        auto random = [&seed]
        {
            seed = seed * 1664525u + 1013904223u;
            return (float) (seed >> 8) / 16777216.0f;
        };

        for (int ch = 0; ch < 2; ++ch)
            for (int k = 0; k < kTaps; ++k)
            {
                const float t = ((float) k + random()) / (float) kTaps;
                const float fadeOut = std::min (1.0f, (1.0f - t) * 40.0f);   // corte sin clic
                position[ch][(size_t) k] = t;
                gain[ch][(size_t) k] = (random() < 0.5f ? -1.0f : 1.0f) * t * t * fadeOut * kNorm;
            }

        for (int ch = 0; ch < 2; ++ch)
            for (int a = 0; a < 2; ++a)
            {
                static constexpr double kMs[2][2] = { { 4.7, 12.3 }, { 5.3, 13.7 } };
                diffusers[ch][a].assign (std::max ((size_t) 1, (size_t) (kMs[ch][a] * 0.001 * sampleRate)), 0.0f);
            }

        reset();
    }

    void reset() override
    {
        for (auto& line : lines)
            std::fill (line.begin(), line.end(), 0.0f);
        for (auto& channel : diffusers)
            for (auto& d : channel)
                std::fill (d.begin(), d.end(), 0.0f);

        index = {};
        lowpass = {};
        write = 0;
        length = -1.0f;
    }

    void setParameters (const ReverbSettings& s) override
    {
        targetLength = (float) (s.getDecaySeconds() * sampleRate);
        diffusion = 0.7f * s.diffusion;
        const double cutoff = 18000.0 * std::pow (0.07, (double) s.damping);   // 18 kHz -> 1.3 kHz
        lowCoef = (float) (1.0 - std::exp (-6.283185307 * std::min (cutoff, sampleRate * 0.45) / sampleRate));
    }

    void process (const float* inL, const float* inR, float* outL, float* outR, int numSamples) noexcept override
    {
        // el tamano cambia poco a poco para que mover el knob no chasquee
        length = length < 0.0f ? targetLength : length + 0.15f * (targetLength - length);
        const int maxDelay = std::min ((int) length, (int) (sampleRate * 3.0));

        const float* in[2] = { inL, inR };
        float* out[2] = { outL, outR };

        for (int ch = 0; ch < 2; ++ch)
        {
            auto& line = lines[(size_t) ch];

            for (int i = 0; i < numSamples; ++i)
            {
                float x = in[ch][i];
                for (int a = 0; a < 2; ++a)
                {
                    auto& d = diffusers[ch][a];
                    auto& p = index[(size_t) (ch * 2 + a)];
                    const float delayed = d[p];
                    const float v = x + diffusion * delayed;
                    x = delayed - diffusion * v;
                    d[p] = v;
                    p = (p + 1) % d.size();
                }
                line[(write + (size_t) i) & mask] = x;
                out[ch][i] = 0.0f;
            }

            for (int k = 0; k < kTaps; ++k)
            {
                const size_t delay = (size_t) (position[ch][(size_t) k] * (float) maxDelay) + 1;
                const size_t start = write + line.size() - delay;
                const float g = gain[ch][(size_t) k];
                for (int i = 0; i < numSamples; ++i)
                    out[ch][i] += g * line[(start + (size_t) i) & mask];
            }

            auto& z = lowpass[(size_t) ch];
            for (int i = 0; i < numSamples; ++i)
            {
                z += lowCoef * (out[ch][i] - z);
                out[ch][i] = z;
            }
        }

        write = (write + (size_t) numSamples) & mask;
    }

private:
    static constexpr int kTaps = 320;
    static constexpr float kNorm = 0.18f;    // ~ 1 / sqrt (kTaps / 5), con algo de margen

    double sampleRate = 44100.0;
    std::array<std::vector<float>, 2> lines;
    std::vector<float> diffusers[2][2];
    std::array<size_t, 4> index {};
    std::array<float, kTaps> position[2] {}, gain[2] {};
    std::array<float, 2> lowpass {};
    size_t write = 0, mask = 0;
    float length = -1.0f, targetLength = 22050.0f, diffusion = 0.5f, lowCoef = 0.5f;
};
