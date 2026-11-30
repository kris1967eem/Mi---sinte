#pragma once

#include "IReverbAlgorithm.h"
#include "ReverbDsp.h"

// ============================================================================
//  SpringReverb
//  Modelo de reverberacion de muelle: dos muelles (L y R, de distinta longitud) en lazo cerrado.
//  Cada muelle es:   entrada filtrada (ancho de banda de un muelle real) -> suma con la realimentacion ->
//    cadena de 28 allpass de primer orden con coeficiente NEGATIVO (los graves viajan mas despacio que los
//    agudos: la dispersion que produce el "chirp"/goteo caracteristico) -> paso bajo -> retardo del muelle ->
//    ganancia de decaimiento -> de vuelta a la entrada.
//  DIFFUSION controla la cantidad de dispersion (cuanto "boing" tiene el goteo); DAMPING, el brillo del muelle.
// ============================================================================
class SpringReverb final : public IReverbAlgorithm
{
public:
    static constexpr int kSections = 28;

    void prepare (double newSampleRate, int) override
    {
        sampleRate = newSampleRate;

        // Retardos de los dos muelles (ms): distintos para que L y R no sean iguales
        static constexpr float kMs[2] = { 33.1f, 39.7f };
        for (int c = 0; c < 2; ++c)
        {
            loopLen[c] = std::max (8, ReverbDsp::nextPrime ((int) std::lround (kMs[c] * 0.001 * sampleRate)));
            loop[c].prepare (loopLen[c] + (int) std::ceil (sampleRate * 0.002) + 8);
        }

        blockCoef = 1.0f - std::exp (-(float) kBlock / (0.12f * (float) sampleRate));
        inputLp[0].setCutoff (4800.0f, sampleRate);
        inputLp[1].setCutoff (4800.0f, sampleRate);
        inputHp.setCutoff (110.0f, sampleRate);
        loopHp[0].setCutoff (70.0f, sampleRate);
        loopHp[1].setCutoff (70.0f, sampleRate);
        reset();
    }

    void reset() override
    {
        for (int c = 0; c < 2; ++c)
        {
            loop[c].reset();
            lp[c].reset();
            loopHp[c].reset();
            inputLp[c].reset();
            for (int s = 0; s < kSections; ++s)
                z[c][s] = 0.0f;
            y[c] = 0.0f;
        }
        inputHp.reset();
        lfoPhase[0] = 0.0f;
        lfoPhase[1] = 0.29f;
        blockPos = 0;
        snapPending = true;
    }

    void setParameters (const ReverbSettings& s) override
    {
        const float rt60 = std::max (0.05f, s.getDecaySeconds());
        const float fc = 6500.0f * std::pow (1500.0f / 6500.0f, std::clamp (s.damping, 0.0f, 1.0f));

        rtSlew.target = rt60;
        dampSlew.target = fc;
        coefTarget = -(0.60f + 0.28f * std::clamp (s.diffusion, 0.0f, 1.0f));   // -0.60 .. -0.88

        if (snapPending)
        {
            rtSlew.snap (rt60);
            dampSlew.snap (fc);
            coef = coefTarget;
            snapPending = false;
            blockPos = 0;
        }
    }

    void process (const float* inL, const float* inR, float* outL, float* outR, int numSamples) noexcept override
    {
        int pos = 0;
        while (pos < numSamples)
        {
            if (blockPos == 0)
                startBlock();

            const int chunk = std::min (kBlock - blockPos, numSamples - pos);
            for (int s = 0; s < chunk; ++s)
                tick (0.5f * (inL[pos + s] + inR[pos + s]), outL[pos + s], outR[pos + s]);

            blockPos = (blockPos + chunk) % kBlock;
            pos += chunk;
        }
    }

private:
    static constexpr int kBlock = 32;
    static constexpr float kRtCalibration = 1.12f;

    void startBlock() noexcept
    {
        const float rt60 = rtSlew.step (blockCoef);
        const float fc = dampSlew.step (blockCoef);
        coef += blockCoef * (coefTarget - coef);

        for (int c = 0; c < 2; ++c)
        {
            fb[c] = std::exp2 (-9.9658f * (float) loopLen[c] / ((float) sampleRate * rt60 * kRtCalibration));
            fb[c] = std::min (fb[c], 0.995f);
            lp[c].setCutoff (fc, sampleRate);
        }

        // Ganancia de entrada: nivel independiente del decaimiento
        const float g2 = 0.5f * (fb[0] * fb[0] + fb[1] * fb[1]);
        inputGain = std::sqrt (std::max (1.0f - g2, 0.0005f));
    }

    inline void tick (float in, float& outL, float& outR) noexcept
    {
        // Ancho de banda de entrada: sin graves por debajo de ~110 Hz, sin agudos por encima de ~4.8 kHz
        const float band = in - inputHp.process (in);
        float out[2];

        for (int c = 0; c < 2; ++c)
        {
            const float x = inputLp[c].process (band) * inputGain + fb[c] * y[c];

            // Dispersion: cadena de allpass de primer orden (a negativo: los graves tardan mas)
            float v = x;
            for (int s = 0; s < kSections; ++s)
            {
                const float o = coef * v + z[c][s];
                z[c][s] = v - coef * o;
                v = o;
            }

            v = lp[c].process (v);
            v -= loopHp[c].process (v);      // fuera continua y subgraves del lazo

            // Retardo del muelle con una modulacion minima (evita el flutter estatico)
            lfoPhase[c] += (c == 0 ? 0.37f : 0.51f) / (float) sampleRate;
            lfoPhase[c] -= std::floor (lfoPhase[c]);
            const float mod = 0.0006f * (float) sampleRate * DelayDsp::fastSinTurns (lfoPhase[c]);

            loop[c].write (v);
            y[c] = loop[c].readFrac ((float) loopLen[c] + mod);
            out[c] = y[c];
        }

        outL = out[0] * kOutScale;
        outR = out[1] * kOutScale;
    }

    static constexpr float kOutScale = 2.6f;

    double sampleRate = 44100.0;
    ReverbDsp::Delay loop[2];
    int loopLen[2] { 1500, 1800 };
    ReverbDsp::Lp1 lp[2], loopHp[2], inputLp[2], inputHp;
    float z[2][kSections] {};
    float y[2] { 0.0f, 0.0f };
    float fb[2] { 0.8f, 0.8f };
    float coef = -0.8f, coefTarget = -0.8f;
    float inputGain = 0.3f;
    float lfoPhase[2] { 0.0f, 0.29f };

    ReverbDsp::Slew rtSlew, dampSlew;
    float blockCoef = 0.01f;
    int blockPos = 0;
    bool snapPending = true;
};
