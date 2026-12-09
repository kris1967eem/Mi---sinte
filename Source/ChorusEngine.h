#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "ChorusDsp.h"
#include "ChorusParameters.h"

// ============================================================================
//  ChorusEngine
//  Motor DSP del efecto CHORUS (5 modos: Classic, Dimension, Ensemble, Detune, Vibrato).
//  - Sin asignaciones ni bloqueos en process().
//  - Bypass, cambio de modo y parametros suavizados sin clics.
//  - Auto-reposo (idle sleep) cuando la entrada y la cola llevan > 2.5 s en silencio.
// ============================================================================
class ChorusEngine
{
public:
    explicit ChorusEngine (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts)
    {
    }

    void prepare (double newSampleRate, int maxBlockSize)
    {
        sampleRate = std::max (8000.0, newSampleRate);
        maxBlock   = std::max (1, maxBlockSize);

        // Hasta 140 ms para cubrir delay (40 ms) + excursion + ventana de pitch detune (50 ms)
        delayL.prepare (sampleRate, 140.0f);
        delayR.prepare (sampleRate, 140.0f);

        fadeStep = 1.0f / static_cast<float> (std::max (1, static_cast<int> (std::lround (0.015 * sampleRate))));

        for (auto* sm : { &enableSm, &mixSm, &delaySm, &depthSm, &feedbackSm, &spreadSm, &warmthSm, &outGainSm })
            sm->reset (sampleRate, 0.02);

        reset();
    }

    void reset()
    {
        delayL.reset();
        delayR.reset();
        hpfL.reset(); hpfR.reset();
        lpfL.reset(); lpfR.reset();
        bbdLpL.reset(); bbdLpR.reset();
        dcL.reset(); dcR.reset();

        lfoPhase     = 0.0f;
        driftPhase1  = 0.13f;
        driftPhase2  = 0.67f;
        detunePhaseL = 0.0f;
        detunePhaseR = 0.25f;
        fbSampleL    = 0.0f;
        fbSampleR    = 0.0f;

        active        = false;
        asleep        = false;
        silentSamples = 0;
        modePhase     = ModeFade::Stable;
        modeFadeGain  = 1.0f;

        const auto s = raw.read();
        activeMode   = s.mode;
        pendingMode  = s.mode;

        enableSm  .setCurrentAndTargetValue (s.on ? 1.0f : 0.0f);
        mixSm     .setCurrentAndTargetValue (s.mix);
        delaySm   .setCurrentAndTargetValue (s.delayMs);
        depthSm   .setCurrentAndTargetValue (s.depth);
        feedbackSm.setCurrentAndTargetValue (s.feedback);
        spreadSm  .setCurrentAndTargetValue (s.spread);
        warmthSm  .setCurrentAndTargetValue (s.warmth);
        outGainSm .setCurrentAndTargetValue (dbToGain (s.outputDb));

        lastLowCutHz  = -1.0f;
        lastHighCutHz = -1.0f;
    }

    void process (juce::AudioBuffer<float>& buffer, double bpm) noexcept
    {
        const int total = buffer.getNumSamples();
        if (total <= 0 || buffer.getNumChannels() < 2)
            return;

        juce::ScopedNoDenormals noDenormals;

        const auto s = raw.read();

        enableSm  .setTargetValue (s.on ? 1.0f : 0.0f);
        mixSm     .setTargetValue (s.mix);
        delaySm   .setTargetValue (s.delayMs);
        depthSm   .setTargetValue (s.depth);
        feedbackSm.setTargetValue (s.feedback);
        spreadSm  .setTargetValue (s.spread);
        warmthSm  .setTargetValue (s.warmth);
        outGainSm .setTargetValue (dbToGain (s.outputDb));

        // Apagado completo: sin gasto de CPU
        if (! s.on && ! enableSm.isSmoothing() && enableSm.getCurrentValue() <= 0.0f)
        {
            if (active)
            {
                clearAudioState();
                active = false;
            }
            activeMode = s.mode;
            pendingMode = s.mode;
            modePhase = ModeFade::Stable;
            modeFadeGain = 1.0f;
            return;
        }

        // Mix a 0: deja pasar la senal limpia
        const bool mixOff = s.mix < 0.0001f && ! mixSm.isSmoothing() && mixSm.getCurrentValue() < 0.0001f;
        if (mixOff)
        {
            if (active)
            {
                clearAudioState();
                active = false;
            }
            activeMode = s.mode;
            pendingMode = s.mode;
            modePhase = ModeFade::Stable;
            modeFadeGain = 1.0f;
            return;
        }

        float* left  = buffer.getWritePointer (0);
        float* right = buffer.getWritePointer (1);

        float inputPeak = 0.0f;
        for (int i = 0; i < total; ++i)
            inputPeak = std::max (inputPeak, std::max (std::abs (left[i]), std::abs (right[i])));

        if (! active)
        {
            active = true;
            asleep = false;
            silentSamples = 0;
            activeMode = s.mode;
            pendingMode = s.mode;
            modePhase = ModeFade::Stable;
            modeFadeGain = 1.0f;
            clearAudioState();
        }
        else if (asleep)
        {
            if (inputPeak < kSilence)
            {
                activeMode = s.mode;
                pendingMode = s.mode;
                for (int i = 0; i < total; ++i)
                {
                    enableSm.getNextValue();
                    mixSm.getNextValue();
                    delaySm.getNextValue();
                    depthSm.getNextValue();
                    feedbackSm.getNextValue();
                    spreadSm.getNextValue();
                    warmthSm.getNextValue();
                    outGainSm.getNextValue();
                }
                return;
            }

            asleep = false;
            silentSamples = 0;
            activeMode = s.mode;
            pendingMode = s.mode;
            clearAudioState();
        }

        // Cambio de modo sin clics (15 ms fade-out -> reset -> 15 ms fade-in)
        if (modePhase == ModeFade::Stable && s.mode != activeMode)
        {
            pendingMode = s.mode;
            modePhase = ModeFade::FadeOut;
        }
        else if (modePhase != ModeFade::Stable)
        {
            pendingMode = s.mode;
        }

        // Actualiza filtros solo si cambia la frecuencia de corte
        if (std::abs (s.lowCutHz - lastLowCutHz) > 0.1f)
        {
            lastLowCutHz = s.lowCutHz;
            hpfL.setCutoff (s.lowCutHz, sampleRate);
            hpfR.setCutoff (s.lowCutHz, sampleRate);
        }
        if (std::abs (s.highCutHz - lastHighCutHz) > 0.5f)
        {
            lastHighCutHz = s.highCutHz;
            lpfL.setCutoff (s.highCutHz, sampleRate);
            lpfR.setCutoff (s.highCutHz, sampleRate);
        }

        const float rateHz = s.sync ? ChorusParams::getSyncedRateHz (s.division, bpm) : s.rateHz;
        const float lfoInc = rateHz / static_cast<float> (sampleRate);
        const float drift1Inc = 0.23f / static_cast<float> (sampleRate);
        const float drift2Inc = 0.37f / static_cast<float> (sampleRate);
        const float msToSmp   = static_cast<float> (sampleRate * 0.001);

        // Ventana de pitch-shift para el modo Detune (46 ms)
        const float grainWinSamples = 46.0f * msToSmp;
        const float bbdCutoffHz = 12500.0f - 7000.0f * warmthSm.getCurrentValue();
        bbdLpL.setCutoff (bbdCutoffHz, sampleRate);
        bbdLpR.setCutoff (bbdCutoffHz, sampleRate);

        float wetPeak = 0.0f;

        for (int i = 0; i < total; ++i)
        {
            const float en     = enableSm.getNextValue();
            const float mix    = mixSm.getNextValue();
            const float baseMs = delaySm.getNextValue();
            const float depth  = depthSm.getNextValue();
            const float fb     = feedbackSm.getNextValue();
            const float spread = spreadSm.getNextValue();
            const float warmth = warmthSm.getNextValue();
            const float outG   = outGainSm.getNextValue();

            // Rampa de cambio de modo
            if (modePhase == ModeFade::FadeOut)
            {
                modeFadeGain = std::max (0.0f, modeFadeGain - fadeStep);
                if (modeFadeGain <= 0.0f)
                {
                    clearAudioState();
                    activeMode = pendingMode;
                    modePhase = ModeFade::FadeIn;
                }
            }
            else if (modePhase == ModeFade::FadeIn)
            {
                modeFadeGain = std::min (1.0f, modeFadeGain + fadeStep);
                if (modeFadeGain >= 1.0f)
                    modePhase = ModeFade::Stable;
            }

            const float dryL = left[i];
            const float dryR = right[i];

            // Realimentacion filtrada por DC blocker y limitada suavemente
            const float inL = chorus_dsp::softLimit (dryL + chorus_dsp::bbdSaturate (fbSampleL * fb, warmth * 0.6f));
            const float inR = chorus_dsp::softLimit (dryR + chorus_dsp::bbdSaturate (fbSampleR * fb, warmth * 0.6f));

            delayL.push (inL);
            delayR.push (inR);

            // LFO + deriva organica lenta
            const float driftVal = 0.55f * std::sin (chorus_dsp::kTwoPi * driftPhase1)
                                 + 0.45f * std::sin (chorus_dsp::kTwoPi * driftPhase2);

            float wetL = 0.0f;
            float wetR = 0.0f;

            switch (activeMode)
            {
                case ChorusMode::Classic:
                {
                    const float offsetTurns = 0.5f * spread; // hasta 180 deg entre L y R
                    const float lfoL = chorus_dsp::evalLfo (lfoPhase, s.shape, driftVal);
                    const float lfoR = chorus_dsp::evalLfo (lfoPhase + offsetTurns, s.shape, -driftVal);

                    const float excMs = depth * std::min (baseMs * 0.78f, 9.5f);
                    const float dL    = (baseMs + excMs * lfoL) * msToSmp;
                    const float dR    = (baseMs + excMs * lfoR) * msToSmp;

                    wetL = delayL.readCubic (dL);
                    wetR = delayR.readCubic (dR);
                    break;
                }

                case ChorusMode::Dimension:
                {
                    // Cuatro voces en cuadratura / anti-fase con cruce M/S sutil (estilo Dimension D)
                    const float phaseR = lfoPhase + 0.5f * spread;
                    const float lfoL1  = chorus_dsp::evalLfo (lfoPhase, s.shape, driftVal);
                    const float lfoL2  = chorus_dsp::evalLfo (lfoPhase + 0.5f, s.shape, -driftVal);
                    const float lfoR1  = chorus_dsp::evalLfo (phaseR, s.shape, driftVal);
                    const float lfoR2  = chorus_dsp::evalLfo (phaseR + 0.5f, s.shape, -driftVal);

                    const float excMs = depth * std::min (baseMs * 0.65f, 6.5f);
                    const float tapL1 = delayL.readCubic ((baseMs + excMs * lfoL1) * msToSmp);
                    const float tapL2 = delayL.readCubic ((baseMs * 1.12f + excMs * lfoL2) * msToSmp);
                    const float tapR1 = delayR.readCubic ((baseMs + excMs * lfoR1) * msToSmp);
                    const float tapR2 = delayR.readCubic ((baseMs * 1.12f + excMs * lfoR2) * msToSmp);

                    const float sumL  = 0.5f * (tapL1 + tapL2);
                    const float sumR  = 0.5f * (tapR1 + tapR2);
                    const float cross = 0.28f * spread;
                    wetL = sumL - cross * sumR;
                    wetR = sumR - cross * sumL;
                    break;
                }

                case ChorusMode::Ensemble:
                {
                    // Tri-Chorus: 3 fases a 0, 120 y 240 grados + ligero barrido de brillo/espacio
                    const float excMs = depth * std::min (baseMs * 0.72f, 8.5f);
                    const float sOff  = 0.1666667f * spread; // desplazamiento entre L y R

                    float accL = 0.0f;
                    float accR = 0.0f;
                    static constexpr float kBaseOffsets[3] = { 0.85f, 1.0f, 1.18f };
                    for (int t = 0; t < 3; ++t)
                    {
                        const float ph = static_cast<float> (t) * 0.3333333f;
                        const float mL = chorus_dsp::evalLfo (lfoPhase + ph, s.shape, driftVal);
                        const float mR = chorus_dsp::evalLfo (lfoPhase + ph + sOff, s.shape, -driftVal);

                        accL += delayL.readCubic ((baseMs * kBaseOffsets[t] + excMs * mL) * msToSmp);
                        accR += delayR.readCubic ((baseMs * kBaseOffsets[t] + excMs * mR) * msToSmp);
                    }
                    // Normalizacion 1/sqrt(3) aproximada (0.58)
                    wetL = accL * 0.577f;
                    wetR = accR * 0.577f;
                    break;
                }

                case ChorusMode::Detune:
                {
                    // Micro-pitch shifting estereo con doble cabeza y ventana Hann (sin tambaleo ciclico)
                    const float maxCents = 28.0f * depth * (0.25f + 0.75f * spread);
                    const float ratioL   = std::pow (2.0f, -maxCents / 1200.0f);
                    const float ratioR   = std::pow (2.0f,  maxCents / 1200.0f);

                    const float incL = (1.0f - ratioL) / grainWinSamples;
                    const float incR = (1.0f - ratioR) / grainWinSamples;

                    detunePhaseL = chorus_dsp::wrap01 (detunePhaseL + incL);
                    detunePhaseR = chorus_dsp::wrap01 (detunePhaseR + incR);

                    const float lfoMod = 0.6f * depth * chorus_dsp::evalLfo (lfoPhase, ChorusLfoShape::Sine, driftVal);
                    const float baseSmpL = std::max (1.0f, (baseMs + lfoMod) * msToSmp);
                    const float baseSmpR = std::max (1.0f, (baseMs * (1.0f + 0.15f * spread) - lfoMod) * msToSmp);

                    auto readGrain = [&] (const chorus_dsp::FractionalDelayLine& dl, float baseSmp, float ph) noexcept
                    {
                        const float ph2 = chorus_dsp::wrap01 (ph + 0.5f);
                        const float w1  = 0.5f * (1.0f - std::cos (chorus_dsp::kTwoPi * ph));
                        const float w2  = 1.0f - w1;
                        const float s1  = dl.readCubic (baseSmp + ph  * grainWinSamples);
                        const float s2  = dl.readCubic (baseSmp + ph2 * grainWinSamples);
                        return s1 * w1 + s2 * w2;
                    };

                    wetL = readGrain (delayL, baseSmpL, detunePhaseL);
                    wetR = readGrain (delayR, baseSmpR, detunePhaseR);
                    break;
                }

                case ChorusMode::Vibrato:
                {
                    // Pitch vibrato estereo / cinta (a 100% mix es vibrato puro sin comb filtering)
                    const float offsetTurns = 0.25f * spread; // hasta 90 deg de amplitud estereo
                    const float lfoL = chorus_dsp::evalLfo (lfoPhase, s.shape, driftVal);
                    const float lfoR = chorus_dsp::evalLfo (lfoPhase + offsetTurns, s.shape, -driftVal);

                    const float excMs = depth * std::min (baseMs * 0.88f, 14.0f);
                    const float dL    = (baseMs + excMs * lfoL) * msToSmp;
                    const float dR    = (baseMs + excMs * lfoR) * msToSmp;

                    wetL = delayL.readCubic (dL);
                    wetR = delayR.readCubic (dR);
                    break;
                }
            }

            // Avance de LFOs
            lfoPhase    = chorus_dsp::wrap01 (lfoPhase + lfoInc);
            driftPhase1 = chorus_dsp::wrap01 (driftPhase1 + drift1Inc);
            driftPhase2 = chorus_dsp::wrap01 (driftPhase2 + drift2Inc);

            // Realimentacion limpia con DC blocker
            fbSampleL = dcL.process (wetL);
            fbSampleR = dcR.process (wetR);

            // Color analogo (Warmth) + filtros Low-Cut / High-Cut sobre la senal humeda
            if (warmth > 0.001f)
            {
                wetL = chorus_dsp::bbdSaturate (wetL, warmth);
                wetR = chorus_dsp::bbdSaturate (wetR, warmth);
                const float lpL = bbdLpL.processLP (wetL);
                const float lpR = bbdLpR.processLP (wetR);
                wetL = wetL + warmth * 0.45f * (lpL - wetL);
                wetR = wetR + warmth * 0.45f * (lpR - wetR);
            }

            if (s.lowCutHz > 20.5f)
            {
                wetL = hpfL.processHP (wetL);
                wetR = hpfR.processHP (wetR);
            }
            if (s.highCutHz < 19950.0f)
            {
                wetL = lpfL.processLP (wetL);
                wetR = lpfR.processLP (wetR);
            }

            wetL *= outG * modeFadeGain;
            wetR *= outG * modeFadeGain;

            wetPeak = std::max (wetPeak, std::max (std::abs (wetL), std::abs (wetR)));

            const float amount = mix * en;
            left[i]  = dryL + (wetL - dryL) * amount;
            right[i] = dryR + (wetR - dryR) * amount;
        }

        // Auto-reposo tras silencio sostenido
        if (modePhase == ModeFade::Stable && inputPeak < kSilence && wetPeak < kSilence)
        {
            silentSamples += total;
            const double tailSeconds = 2.5 + 3.0 * static_cast<double> (std::abs (s.feedback));
            if (static_cast<double> (silentSamples) >= tailSeconds * sampleRate)
            {
                clearAudioState();
                asleep = true;
                silentSamples = 0;
            }
        }
        else
        {
            silentSamples = 0;
        }
    }

private:
    enum class ModeFade { Stable, FadeOut, FadeIn };

    static float dbToGain (float db) noexcept
    {
        return std::pow (10.0f, db * 0.05f);
    }

    void clearAudioState() noexcept
    {
        delayL.reset();
        delayR.reset();
        hpfL.reset(); hpfR.reset();
        lpfL.reset(); lpfR.reset();
        bbdLpL.reset(); bbdLpR.reset();
        dcL.reset(); dcR.reset();
        fbSampleL = 0.0f;
        fbSampleR = 0.0f;
    }

    using Smoothed = juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>;

    ChorusParams::RawParams raw;

    chorus_dsp::FractionalDelayLine delayL, delayR;
    chorus_dsp::TptOnePole hpfL, hpfR, lpfL, lpfR, bbdLpL, bbdLpR;
    chorus_dsp::DcBlocker dcL, dcR;

    double sampleRate = 44100.0;
    int maxBlock = 512;

    Smoothed enableSm, mixSm, delaySm, depthSm, feedbackSm, spreadSm, warmthSm, outGainSm;

    float lfoPhase     = 0.0f;
    float driftPhase1  = 0.13f;
    float driftPhase2  = 0.67f;
    float detunePhaseL = 0.0f;
    float detunePhaseR = 0.25f;
    float fbSampleL    = 0.0f;
    float fbSampleR    = 0.0f;

    float lastLowCutHz  = -1.0f;
    float lastHighCutHz = -1.0f;

    static constexpr float kSilence = 3.0e-5f;
    bool active = false;
    bool asleep = false;
    std::int64_t silentSamples = 0;

    ChorusMode activeMode  = ChorusMode::Classic;
    ChorusMode pendingMode = ChorusMode::Classic;
    ModeFade modePhase     = ModeFade::Stable;
    float modeFadeGain     = 1.0f;
    float fadeStep         = 0.0015f;
};
