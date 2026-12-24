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
        float stepBeats = 0.25f;
        int   steps = 16;
        float gate = 0.8f, smooth = 0.2f, mix = 1.0f;      // STUTTER (y mix comun)
        float sizeBeats = 0.25f, speed = 1.0f, xfade = 0.1f;  // LOOP
        float decay = 1.0f, attack = 0.0f, release = 0.0f;    // LOOP (0..1)
        std::array<float, kMaxSteps> level {};   // STUTTER: 0..1
        std::array<int, kMaxSteps> cell {};      // LOOP: 0 vacio, 1 inicio, 2 continua
    };

    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        const size_t size = (size_t) (sampleRate * 8.0);
        for (auto& c : ring)
            c.assign (size, 0.0f);
        writePos = 0;
        reset();
    }

    void reset()
    {
        gateEnv = 0.0f;
        inBlock = false;
        lastStep = -1;
        lastBeat = 0.0;
        count = 0;
        env = 0.0f;
        declick = 0;
        heldL = heldR = 0.0f;
        lastMix = -1.0f;
    }

    // Vuelve al paso 1 sin cortar de golpe lo que este sonando
    void restart() noexcept
    {
        if (env > 0.0f)
            declick = declickLen();
        env = 0.0f;
        inBlock = false;
        lastStep = -1;
        lastBeat = 0.0;
    }

    // beat = posicion en negras de la primera muestra
    void process (float* left, float* right, int numSamples, double beat, double bpm, const Settings& s) noexcept
    {
        const int size = (int) ring[0].size();
        if (size <= 0 || numSamples <= 0)
            return;

        const int steps = std::clamp (s.steps, 1, kMaxSteps);
        const double beatInc = bpm / (60.0 * sampleRate);
        const float gateStep = 1.0f / (float) (sampleRate * (0.0007 + 0.02 * s.smooth));
        // Attack y Release: de 2 ms a 500 ms
        const float attackStep  = 1.0f / (float) (sampleRate * (0.002 + 0.5 * s.attack * s.attack));
        const float releaseStep = 1.0f / (float) (sampleRate * (0.002 + 0.5 * s.release * s.release));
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
                    if (c == 1 || (c != 0 && ! inBlock))
                        startBlock (s, k, steps, beatInc, size);
                    inBlock = c != 0;
                }

                // historial de entrada: se congela una vez capturado el fragmento
                const bool looping = (inBlock || env > 0.0f) && count >= slice;
                if (! looping)
                {
                    ring[0][(size_t) writePos] = inL;
                    ring[1][(size_t) writePos] = inR;
                    writePos = (writePos + 1) % size;
                }

                env = inBlock ? std::min (1.0f, env + attackStep) : std::max (0.0f, env - releaseStep);

                float outL = inL, outR = inR;

                if (env > 0.0f)
                {
                    // fundido entre el final del fragmento y lo que sonaba justo antes
                    const float fade = std::max ((float) (sampleRate * 0.002), s.xfade * 0.5f * (float) slice);
                    const bool firstPass = count < slice;
                    const double pos = firstPass ? (double) count : phase;
                    const float t = std::clamp ((float) ((pos - ((double) slice - fade)) / fade), 0.0f, 1.0f);

                    float loopL = firstPass ? inL : read (0, pos, size);
                    float loopR = firstPass ? inR : read (1, pos, size);
                    if (t > 0.0f)
                    {
                        loopL += t * (read (0, pos - slice, size) - loopL);
                        loopR += t * (read (1, pos - slice, size) - loopR);
                    }

                    // Decay: el loop se apaga al llegar a esa fraccion del bloque
                    float g = 1.0f;
                    if (s.decay < 0.999f)
                        g = std::max (0.0f, 1.0f - (float) count / (std::max (0.01f, s.decay) * (float) blockLength));
                    if (! firstPass)
                        g *= std::min (1.0f, std::fabs (s.speed) * 20.0f);   // Speed 0 = parado

                    outL = inL + env * (g * loopL - inL);
                    outR = inR + env * (g * loopR - inR);

                    if (! firstPass)
                    {
                        phase = std::fmod (phase + (double) s.speed, (double) slice);
                        if (phase < 0.0)
                            phase += (double) slice;
                    }

                    if (count < 0x3fffffff)
                        ++count;
                    if (count == slice)
                        phase = s.speed < 0.0f ? (double) slice - 1.0 : 0.0;
                }

                wetL = outL;
                wetR = outR;

                if (declick > 0)
                {
                    const float f = (float) declick / (float) declickLen();
                    wetL += (heldL - wetL) * f;
                    wetR += (heldR - wetR) * f;
                    --declick;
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
    int declickLen() const noexcept { return 1 + (int) (sampleRate * 0.003); }

    void startBlock (const Settings& s, int k, int steps, double beatInc, int size) noexcept
    {
        if (env > 0.0f && count >= slice)
            declick = declickLen();

        int length = 1;
        while (length < steps && s.cell[(size_t) ((k + length) % steps)] == 2)
            ++length;

        blockLength = std::max (1, (int) std::lround (length * s.stepBeats / beatInc));
        slice = std::clamp ((int) std::lround (s.sizeBeats / beatInc), 256, size / 3);
        count = 0;
        phase = 0.0;
        env = 0.0f;
    }

    // offset relativo al inicio del fragmento (negativo = audio anterior)
    float read (int ch, double offset, int size) const noexcept
    {
        // writePos queda al final de lo grabado: el fragmento empieza "recorded" muestras atras
        const int recorded = std::min (count + 1, slice);
        double index = (double) (writePos - recorded) + offset;
        index = std::fmod (index + 2.0 * size, (double) size);
        const int a = (int) index;
        const int b = (a + 1) % size;
        const float frac = (float) (index - a);
        const auto& data = ring[(size_t) ch];
        return data[(size_t) a] + frac * (data[(size_t) b] - data[(size_t) a]);
    }

    double sampleRate = 44100.0;
    std::array<std::vector<float>, 2> ring;
    bool inBlock = false;
    long long lastStep = -1;
    double lastBeat = 0.0, phase = 0.0;
    int writePos = 0, count = 0, slice = 256, blockLength = 1, declick = 0;
    float env = 0.0f, gateEnv = 0.0f, lastMix = -1.0f, heldL = 0.0f, heldR = 0.0f;
};
