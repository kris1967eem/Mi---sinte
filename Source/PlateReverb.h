#pragma once

#include "IReverbAlgorithm.h"
#include "ReverbDsp.h"

// ============================================================================
//  PlateReverb
//  Reverberacion de placa con tanque en "ocho" al estilo Dattorro (1997):
//    entrada mono -> paso bajo de ancho de banda -> 4 allpass de difusion en serie ->
//    dos ramas cruzadas (L -> R -> L), cada una con: allpass MODULADO, retardo largo, paso bajo (amortiguamiento),
//    ganancia de decaimiento, segundo allpass y segundo retardo;
//    la salida estereo sale de 7 puntos de cada rama con signos alternos.
//  No tiene reflexiones tempranas ni lineas cortas: la densidad se construye de golpe (brillante y densa),
//  que es lo que distingue una placa de una sala.
//  Las longitudes de referencia son las del articulo (a 29761 Hz) y se escalan a la frecuencia de muestreo.
// ============================================================================
class PlateReverb final : public IReverbAlgorithm
{
public:
    void prepare (double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        const double r = sampleRate / 29761.0;
        auto L = [r] (int refLen) { return std::max (4, (int) std::lround ((double) refLen * r)); };

        for (int i = 0; i < 4; ++i)
        {
            static constexpr int kInRef[4] = { 142, 107, 379, 277 };
            inAp[i].len = L (kInRef[i]);
            inAp[i].prepare (inAp[i].len + 4);
        }

        // Rama izquierda: AP modulado 672, retardo 4453, AP 1800, retardo 3720. Derecha: 908, 4217, 2656, 3163.
        const int refLen[2][4] = { { 672, 4453, 1800, 3720 }, { 908, 4217, 2656, 3163 } };
        const int modMargin = (int) std::ceil (24.0 * r);

        for (int b = 0; b < 2; ++b)
        {
            ap1[b].len = L (refLen[b][0]);
            ap1[b].prepare (ap1[b].len + modMargin + 4);
            del1[b].len = L (refLen[b][1]);
            del1[b].d.prepare (del1[b].len + 4);
            ap2[b].len = L (refLen[b][2]);
            ap2[b].prepare (ap2[b].len + 4);
            del2[b].len = L (refLen[b][3]);
            del2[b].d.prepare (del2[b].len + 4);
        }

        // Puntos de salida (muestras a 29761 Hz, todos dentro de la linea que los contiene)
        static constexpr int kTapL[7] = { 266, 2974, 1213, 1996, 1990, 187, 1066 };
        static constexpr int kTapR[7] = { 353, 3627, 1228, 2673, 2111, 335, 121 };
        for (int k = 0; k < 7; ++k)
        {
            tapL[k] = std::max (2, (int) std::lround ((double) kTapL[k] * r));
            tapR[k] = std::max (2, (int) std::lround ((double) kTapR[k] * r));
        }

        const int loopTotal = ap1[0].len + del1[0].len + ap2[0].len + del2[0].len
                            + ap1[1].len + del1[1].len + ap2[1].len + del2[1].len;
        loopSamples = (float) loopTotal;

        modDepth = (float) (8.0 * r);
        blockCoef = 1.0f - std::exp (-(float) kBlock / (0.12f * (float) sampleRate));
        reset();
    }

    void reset() override
    {
        for (auto& a : inAp) a.reset();
        for (int b = 0; b < 2; ++b)
        {
            ap1[b].reset();
            del1[b].d.reset();
            ap2[b].reset();
            del2[b].d.reset();
            damp[b].reset();
        }
        bandwidth.reset();
        lfoPhase[0] = 0.0f;
        lfoPhase[1] = 0.37f;
        feedL = feedR = 0.0f;
        blockPos = 0;
        snapPending = true;
    }

    void setParameters (const ReverbSettings& s) override
    {
        const float rt60 = std::max (0.05f, s.getDecaySeconds());
        const float dampFc = 14000.0f * std::pow (1800.0f / 14000.0f, std::clamp (s.damping, 0.0f, 1.0f));

        rtSlew.target = rt60;
        dampSlew.target = dampFc;
        diff1 = 0.60f + 0.20f * s.diffusion;       // allpass de entrada 1 y 2
        diff2 = 0.45f + 0.20f * s.diffusion;       // allpass de entrada 3 y 4
        decayDiff1 = 0.55f + 0.15f * s.diffusion;  // allpass modulados del tanque
        decayDiff2 = 0.40f + 0.10f * s.diffusion;  // segundos allpass del tanque

        inAp[0].g = inAp[1].g = diff1;
        inAp[2].g = inAp[3].g = diff2;

        if (snapPending)
        {
            rtSlew.snap (rt60);
            dampSlew.snap (dampFc);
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
    struct Line
    {
        ReverbDsp::Delay d;
        int len = 1;
    };

    void startBlock() noexcept
    {
        const float rt60 = rtSlew.step (blockCoef);
        const float fc = dampSlew.step (blockCoef);

        // Cada rama atraviesa media vuelta del tanque: perdida de 60 dB en rt60 segundos
        damp[0].setCutoff (fc, sampleRate);
        damp[1].setCutoff (fc, sampleRate);
        bandwidth.setCutoff (15000.0f, sampleRate);

        // El paso bajo del amortiguamiento le quita energia a la senal de banda ancha en cada pasada
        // (ganancia en potencia para ruido blanco: a / (2 - a)): se compensa para que el RT60 coincida.
        const float a = damp[0].a;
        const float lpLoss = std::sqrt (a / (2.0f - a));
        const float wanted = std::exp2 (-9.9658f * (0.5f * loopSamples) / ((float) sampleRate * rt60));
        decay = std::min (wanted / lpLoss, 0.9995f);

        // Ganancia de entrada: nivel independiente del decaimiento
        inputGain = std::sqrt (std::max (1.0f - decay * decay, 0.0005f));
    }

    inline void tick (float in, float& outL, float& outR) noexcept
    {
        // ---- Entrada: ancho de banda y difusion ----
        float x = bandwidth.process (in) * inputGain;
        for (auto& a : inAp)
            x = a.process (x);

        // ---- Tanque: cada rama recibe la salida de la otra ----
        float modOffset[2];
        for (int b = 0; b < 2; ++b)
        {
            lfoPhase[b] += (b == 0 ? 0.43f : 0.57f) / (float) sampleRate;
            lfoPhase[b] -= std::floor (lfoPhase[b]);
            modOffset[b] = modDepth * DelayDsp::fastSinTurns (lfoPhase[b]);
        }

        const float inL = x + decay * feedR;
        const float inR = x + decay * feedL;

        float v[2] = { inL, inR };
        for (int b = 0; b < 2; ++b)
        {
            ap1[b].g = decayDiff1;
            ap2[b].g = decayDiff2;

            float y = ap1[b].processMod (v[b], (float) ap1[b].len + modOffset[b]);
            del1[b].d.write (y);
            y = del1[b].d.read (del1[b].len);
            y = damp[b].process (y) * decay;
            y = ap2[b].process (y);
            del2[b].d.write (y);
        }

        feedL = del2[0].d.read (del2[0].len);
        feedR = del2[1].d.read (del2[1].len);

        // ---- Salida estereo: siete puntos de cada rama, signos alternos ----
        const auto& d1L = del1[0].d; const auto& d1R = del1[1].d;
        const auto& a2L = ap2[0].d;  const auto& a2R = ap2[1].d;
        const auto& d2L = del2[0].d; const auto& d2R = del2[1].d;

        const float l =  d1L.read (tapL[0]) + d1L.read (tapL[1]) - a2L.read (tapL[2]) + d2L.read (tapL[3])
                       - d1R.read (tapL[4]) - a2R.read (tapL[5]) - d2R.read (tapL[6]);
        const float r =  d1R.read (tapR[0]) + d1R.read (tapR[1]) - a2R.read (tapR[2]) + d2R.read (tapR[3])
                       - d1L.read (tapR[4]) - a2L.read (tapR[5]) - d2L.read (tapR[6]);

        outL = l * kOutScale;
        outR = r * kOutScale;
    }

    static constexpr float kOutScale = 0.6f;

    double sampleRate = 44100.0;
    ReverbDsp::Allpass inAp[4];
    ReverbDsp::Allpass ap1[2], ap2[2];
    Line del1[2], del2[2];
    ReverbDsp::Lp1 damp[2], bandwidth;
    int tapL[7] {}, tapR[7] {};

    ReverbDsp::Slew rtSlew, dampSlew;
    float diff1 = 0.7f, diff2 = 0.55f, decayDiff1 = 0.65f, decayDiff2 = 0.45f;
    float decay = 0.8f, inputGain = 0.3f, loopSamples = 20000.0f, modDepth = 8.0f;
    float lfoPhase[2] { 0.0f, 0.37f };
    float feedL = 0.0f, feedR = 0.0f;
    float blockCoef = 0.01f;
    int blockPos = 0;
    bool snapPending = true;
};
