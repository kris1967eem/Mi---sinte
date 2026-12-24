#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

// ============================================================================
//  StutterDsp  -  secuenciador de pasos sincronizado al tempo (sin JUCE)
//    STUTTER: cada paso tiene un volumen; los pasos vacios quedan en silencio.
//    LOOP:    los bloques dibujados capturan el audio en su inicio y lo repiten
//             mientras duran. Fuera de los bloques pasa el directo.
// ============================================================================
class StutterDsp
{
public:
    static constexpr int kMaxSteps = 64;

    struct Settings
    {
        bool  loopMode = false;
        float stepBeats = 0.25f, sliceBeats = 0.125f;
        int   steps = 16, pitch = 0;
        float gate = 0.8f, smooth = 0.2f, decay = 0.0f, mix = 1.0f;
        bool  reverse = false;
        std::array<float, kMaxSteps> level {};   // STUTTER: 0..1
        std::array<int, kMaxSteps> cell {};      // LOOP: 0 vacio, 1 inicio, 2 continua
    };

    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        const size_t size = (size_t) (sampleRate * 4.0);
        for (auto& c : capture)
            c.assign (size, 0.0f);
        reset();
    }

    void reset()
    {
        gateEnv = 0.0f;
        inBlock = false;
        lastStep = -1;
        lastBeat = 0.0;
        count = 0;
        xfade = 0;
        heldL = heldR = 0.0f;
        lastMix = -1.0f;
    }

    // Vuelve al paso 1 sin cortar de golpe lo que este sonando
    void restart() noexcept
    {
        if (inBlock && count >= slice)
            xfade = lastXfadeLen;
        inBlock = false;
        lastStep = -1;
        lastBeat = 0.0;
        count = 0;
    }

    // beat = posicion en negras de la primera muestra
    void process (float* left, float* right, int numSamples, double beat, double bpm, const Settings& s) noexcept
    {
        const int size = (int) capture[0].size();
        if (size <= 0 || numSamples <= 0)
            return;

        const int steps = std::clamp (s.steps, 1, kMaxSteps);
        const double beatInc = bpm / (60.0 * sampleRate);
        const float gateStep = 1.0f / (float) (sampleRate * (0.0007 + 0.02 * s.smooth));
        const int xfadeLen = (int) (sampleRate * (0.001 + 0.008 * s.smooth));
        lastXfadeLen = xfadeLen;
        const double ratio = std::pow (2.0, s.pitch / 12.0);
        const float mixFrom = lastMix < 0.0f ? s.mix : lastMix;
        const float mixStep = (s.mix - mixFrom) / (float) numSamples;
        lastMix = s.mix;

        for (int i = 0; i < numSamples; ++i, beat += beatInc)
        {
            const float inL = left[i], inR = right[i];
            float wetL = inL, wetR = inR;

            const double stepPos = beat / s.stepBeats;
            const long long absStep = (long long) std::floor (stepPos);
            const int k = (int) (((absStep % steps) + steps) % steps);

            if (! s.loopMode)
            {
                const double frac = stepPos - std::floor (stepPos);
                const float target = frac < s.gate ? s.level[(size_t) k] : 0.0f;
                gateEnv += std::clamp (target - gateEnv, -gateStep, gateStep);
                wetL *= gateEnv;
                wetR *= gateEnv;
            }
            else
            {
                const bool newStep = absStep != lastStep || beat < lastBeat - 0.01;
                lastStep = absStep;
                lastBeat = beat;

                if (newStep)
                {
                    const int c = s.cell[(size_t) k];
                    const bool starts = c == 1 || (c != 0 && ! inBlock);

                    // al cortar una repeticion se funde desde su ultima muestra
                    if (inBlock && (c == 0 || starts) && count >= slice)
                        xfade = xfadeLen;

                    if (starts)
                    {
                        count = 0;
                        slice = std::clamp ((int) std::lround (s.sliceBeats / beatInc), 64, size);
                    }
                    inBlock = c != 0;
                }

                if (inBlock)
                {
                    const int repeat = count / slice;          // 0 = captura en directo
                    const int pos = count % slice;
                    const float fadeLen = std::min ((float) slice * 0.25f, (float) xfadeLen + 1.0f);
                    const float fadeIn  = std::min (1.0f, (float) pos / fadeLen);
                    const float fadeOut = std::min (1.0f, (float) (slice - pos) / fadeLen);

                    if (repeat == 0)
                    {
                        capture[0][(size_t) pos] = inL;
                        capture[1][(size_t) pos] = inR;
                        wetL *= fadeOut;
                        wetR *= fadeOut;
                    }
                    else
                    {
                        double read = std::fmod ((double) pos * ratio, (double) slice);
                        const float wrapFade = ratio > 1.0
                            ? std::min (1.0f, (float) std::min (read, (double) slice - read) / fadeLen)
                            : 1.0f;
                        if (s.reverse)
                            read = (double) (slice - 1) - read;
                        read = std::max (0.0, read);

                        const int a = (int) read;
                        const int b = (a + 1) % slice;
                        const float frac = (float) (read - a);
                        const float g = fadeIn * fadeOut * wrapFade
                                      * std::pow (1.0f - 0.6f * s.decay, (float) (repeat - 1));

                        wetL = g * (capture[0][(size_t) a] + frac * (capture[0][(size_t) b] - capture[0][(size_t) a]));
                        wetR = g * (capture[1][(size_t) a] + frac * (capture[1][(size_t) b] - capture[1][(size_t) a]));
                    }

                    if (count < 0x3fffffff)
                        ++count;
                }

                if (xfade > 0)
                {
                    const float f = (float) xfade / (float) std::max (1, xfadeLen);
                    wetL += (heldL - wetL) * f;
                    wetR += (heldR - wetR) * f;
                    --xfade;
                }
                else
                {
                    heldL = wetL;
                    heldR = wetR;
                }
            }

            const float m = mixFrom + mixStep * (float) (i + 1);
            left[i]  = inL + m * (wetL - inL);
            right[i] = inR + m * (wetR - inR);
        }
    }

private:
    double sampleRate = 44100.0;
    std::vector<float> capture[2];
    bool inBlock = false;
    long long lastStep = -1;
    double lastBeat = 0.0;
    int count = 0, slice = 64, xfade = 0, lastXfadeLen = 0;
    float gateEnv = 0.0f, lastMix = -1.0f, heldL = 0.0f, heldR = 0.0f;
};
