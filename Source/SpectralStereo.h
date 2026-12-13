#pragma once

// Falso estereo para una senal mono (C++ puro, sin JUCE): cadena de pasa-todos que genera
// una version decorrelada de la senal y la reparte entre canal medio/lateral. Los graves
// (por debajo de ~200 Hz) se quedan en el centro.

#include <algorithm>
#include <cmath>
#include <vector>

namespace spectral
{
class FakeStereo
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate > 0.0 ? sampleRate : 44100.0;
        static const int lens48k[kStages] = { 113, 199, 337, 509 };
        for (int i = 0; i < kStages; ++i)
        {
            const int len = std::max (8, (int) std::lround ((double) lens48k[i] * sr / 48000.0));
            buf[i].assign ((size_t) len, 0.0f);
            pos[i] = 0;
        }
        hpCoef = std::exp (-2.0f * 3.14159265f * 200.0f / (float) sr);
        reset();
    }

    void reset() noexcept
    {
        for (auto& b : buf) std::fill (b.begin(), b.end(), 0.0f);
        for (auto& p : pos) p = 0;
        hpState = 0.0f;
        lpState = 0.0f;
    }

    // width 0..1: 0 deja la senal tal cual
    void process (double& left, double& right, float width) noexcept
    {
        if (width <= 0.0005f || buf[0].empty())
            return;

        const float m = 0.5f * (float) (left + right);
        const float s = 0.5f * (float) (left - right);

        float d = m;
        for (int i = 0; i < kStages; ++i)
        {
            auto& b = buf[i];
            float& in = pos[i] < 0 ? d : d;
            const float delayed = b[(size_t) pos[i]];
            const float y = -g * in + delayed;
            b[(size_t) pos[i]] = in + g * y;
            pos[i] = (pos[i] + 1) % (int) b.size();
            d = y;
        }

        // los graves no se decorrelan: filtro paso alto de un polo sobre la senal lateral anadida
        lpState = (1.0f - hpCoef) * d + hpCoef * lpState;
        if (std::abs (lpState) < 1.0e-15f) lpState = 0.0f;
        const float side = d - lpState;

        const float w = std::clamp (width, 0.0f, 1.0f);
        const float s2 = s + w * 0.9f * side;
        const float norm = 1.0f / std::sqrt (1.0f + 0.4f * w * w);
        left  = (double) ((m + s2) * norm);
        right = (double) ((m - s2) * norm);
    }

private:
    static constexpr int kStages = 4;
    static constexpr float g = 0.55f;
    double sr = 44100.0;
    std::vector<float> buf[kStages];
    int pos[kStages] {};
    float hpCoef = 0.97f, hpState = 0.0f, lpState = 0.0f;
};
} // namespace spectral
