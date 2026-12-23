#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

// ============================================================================
//  StutterDsp  -  dos modos sincronizados al tempo (sin dependencias de JUCE)
//    STUTTER: puerta ritmica.
//    LOOP:    al empezar cada intervalo captura un fragmento y lo repite.
// ============================================================================
class StutterDsp
{
public:
    struct Settings
    {
        bool  loopMode = false;
        float sliceBeats = 0.25f, intervalBeats = 4.0f;
        float gate = 0.5f, smooth = 0.2f, decay = 0.0f, mix = 1.0f;
        int   repeats = 8, pitch = 0;
        bool  reverse = false;
    };

    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        const size_t size = (size_t) (sampleRate * 4.0);   // 1/4 de nota hasta 15 BPM
        for (auto& c : capture)
            c.assign (size, 0.0f);
        reset();
    }

    void reset()
    {
        started = false;
        gateEnv = 0.0f;
        count = 0;
        fromRepeat = false;
        heldL = heldR = 0.0f;
        lastMix = -1.0f;
    }

    // beat = posicion en negras de la primera muestra
    void process (float* left, float* right, int numSamples, double beat, double bpm, const Settings& s) noexcept
    {
        const int size = (int) capture[0].size();
        if (size <= 0 || numSamples <= 0)
            return;

        const double beatInc = bpm / (60.0 * sampleRate);
        const float gateStep = 1.0f / (float) (sampleRate * (0.0007 + 0.02 * s.smooth));
        const float mixFrom = lastMix < 0.0f ? s.mix : lastMix;
        const float mixStep = (s.mix - mixFrom) / (float) numSamples;
        lastMix = s.mix;

        for (int i = 0; i < numSamples; ++i, beat += beatInc)
        {
            const float inL = left[i], inR = right[i];
            float wetL = inL, wetR = inR;

            if (! s.loopMode)
            {
                const double cycle = beat / s.sliceBeats;
                const float target = (cycle - std::floor (cycle)) < s.gate ? 1.0f : 0.0f;
                gateEnv += std::clamp (target - gateEnv, -gateStep, gateStep);
                wetL *= gateEnv;
                wetR *= gateEnv;
            }
            else
            {
                const long long index = (long long) std::floor (beat / s.intervalBeats);
                if (! started || index > lastIndex || beat < lastBeat - 0.01)
                {
                    // si se corta una repeticion, se funde desde su ultima muestra
                    fromRepeat = started && count >= slice && count < slice * (s.repeats + 1);
                    started = true;
                    count = 0;
                    slice = std::clamp ((int) std::lround (s.sliceBeats / beatInc), 64, size);
                }
                lastIndex = index;
                lastBeat = beat;

                const int repeat = count / slice;          // 0 = captura en directo
                const int pos = count % slice;
                const float fadeLen = std::min ((float) slice * 0.25f,
                                                (float) (sampleRate * (0.001 + 0.008 * s.smooth)));
                const float fadeIn  = std::min (1.0f, (float) pos / fadeLen);
                const float fadeOut = std::min (1.0f, (float) (slice - pos) / fadeLen);

                if (repeat == 0)
                {
                    capture[0][(size_t) pos] = inL;
                    capture[1][(size_t) pos] = inR;
                    if (fromRepeat && pos < (int) fadeLen)
                    {
                        wetL = inL * fadeIn + heldL * (1.0f - fadeIn);
                        wetR = inR * fadeIn + heldR * (1.0f - fadeIn);
                    }
                    wetL *= fadeOut;
                    wetR *= fadeOut;
                }
                else if (repeat <= s.repeats)
                {
                    const double ratio = std::pow (2.0, s.pitch / 12.0);
                    double read = std::fmod ((double) pos * ratio, (double) slice);
                    // con pitch positivo el fragmento da la vuelta: fundido en la union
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
                else if (repeat == s.repeats + 1 && (float) pos < fadeLen && count < slice * (s.repeats + 2))
                {
                    wetL *= fadeIn;                        // vuelta suave al directo
                    wetR *= fadeIn;
                }

                if (! (repeat == 0 && fromRepeat && pos < (int) fadeLen))
                {
                    heldL = wetL;
                    heldR = wetR;
                }

                if (count < 0x3fffffff)
                    ++count;
            }

            const float m = mixFrom + mixStep * (float) (i + 1);
            left[i]  = inL + m * (wetL - inL);
            right[i] = inR + m * (wetR - inR);
        }
    }

private:
    double sampleRate = 44100.0;
    std::vector<float> capture[2];
    bool started = false;
    long long lastIndex = 0;
    double lastBeat = 0.0;
    int count = 0, slice = 64;
    bool fromRepeat = false;
    float heldL = 0.0f, heldR = 0.0f;
    float gateEnv = 0.0f, lastMix = -1.0f;
};
