#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "FlangerDsp.h"
#include "FlangerParameters.h"

// ============================================================================
//  FlangerEngine
//  Motor DSP del efecto FLANGER (Through-Zero, Analog BBD, Jet, Stereo Cross, Dual-Tap).
//  - Sin asignaciones ni bloqueos en process().
//  - Bypass, cambio de modo y parametros suavizados sin clics.
//  - Auto-reposo (idle sleep) tras silencio sostenido.
// ============================================================================
class FlangerEngine
{
public:
    explicit FlangerEngine (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts)
    {
    }

    void prepare (double newSampleRate, int maxBlockSize)
    {
        sampleRate = std::max (8000.0, newSampleRate);
        maxBlock   = std::max (1, maxBlockSize);

        wetLineL.prepare (sampleRate, 60.0f);
        wetLineR.prepare (sampleRate, 60.0f);
        dryLineL.prepare (sampleRate, 30.0f);
        dryLineR.prepare (sampleRate, 30.0f);

        fadeStep = 1.0f / static_cast<float> (std::max (1, static_cast<int> (std::lround (0.015 * sampleRate))));

        for (auto* sm : { &enableSm, &mixSm, &delaySm, &depthSm, &feedbackSm, &spreadSm, &warmthSm, &outGainSm, &polaritySm })
            sm->reset (sampleRate, 0.02);

        reset();
    }

    void reset()
    {
        clearAudioState();

        lfoPhase    = 0.0f;
        driftPhase1 = 0.11f;
        driftPhase2 = 0.59f;
        shRng       = 0x6C078965u;
        shTargetL   = 0.0f;
        shTargetR   = 0.0f;
        shSmoothL   = 0.0f;
        shSmoothR   = 0.0f;

        active        = false;
        asleep        = false;
        silentSamples = 0;
        fadePhase     = FadePhase::Stable;
        fadeGain      = 1.0f;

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
        polaritySm.setCurrentAndTargetValue (s.invert ? -1.0f : 1.0f);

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
        polaritySm.setTargetValue (s.invert ? -1.0f : 1.0f);

        if (! s.on && ! enableSm.isSmoothing() && enableSm.getCurrentValue() <= 0.0f)
        {
            if (active)
            {
                clearAudioState();
                active = false;
            }
            activeMode  = s.mode;
            pendingMode = s.mode;
            fadePhase   = FadePhase::Stable;
            fadeGain    = 1.0f;
            return;
        }

        const bool mixOff = s.mix < 0.0001f && ! mixSm.isSmoothing() && mixSm.getCurrentValue() < 0.0001f;
        if (mixOff)
        {
            if (active)
            {
                clearAudioState();
                active = false;
            }
            activeMode  = s.mode;
            pendingMode = s.mode;
            fadePhase   = FadePhase::Stable;
            fadeGain    = 1.0f;
            return;
        }

        float* left  = buffer.getWritePointer (0);
        float* right = buffer.getWritePointer (1);

        float inputPeak = 0.0f;
        for (int i = 0; i < total; ++i)
            inputPeak = std::max (inputPeak, std::max (std::abs (left[i]), std::abs (right[i])));

        if (! active)
        {
            active        = true;
            asleep        = false;
            silentSamples = 0;
            activeMode    = s.mode;
            pendingMode   = s.mode;
            fadePhase     = FadePhase::Stable;
            fadeGain      = 1.0f;
            clearAudioState();
        }
        else if (asleep)
        {
            if (inputPeak < kSilence)
            {
                activeMode  = s.mode;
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
                    polaritySm.getNextValue();
                }
                return;
            }

            asleep        = false;
            silentSamples = 0;
            activeMode    = s.mode;
            pendingMode   = s.mode;
            clearAudioState();
        }

        if (fadePhase == FadePhase::Stable && s.mode != activeMode)
        {
            pendingMode = s.mode;
            fadePhase   = FadePhase::FadeOut;
        }
        else if (fadePhase != FadePhase::Stable)
        {
            pendingMode = s.mode;
        }

        if (std::abs (s.lowCutHz - lastLowCutHz) > 0.1f)
        {
            lastLowCutHz = s.lowCutHz;
            hpfL.setCutoff (s.lowCutHz, sampleRate);
            hpfR.setCutoff (s.lowCutHz, sampleRate);
            fbHpfL.setCutoff (std::max (25.0f, s.lowCutHz * 0.75f), sampleRate);
            fbHpfR.setCutoff (std::max (25.0f, s.lowCutHz * 0.75f), sampleRate);
        }
        if (std::abs (s.highCutHz - lastHighCutHz) > 0.5f)
        {
            lastHighCutHz = s.highCutHz;
            lpfL.setCutoff (s.highCutHz, sampleRate);
            lpfR.setCutoff (s.highCutHz, sampleRate);
            fbLpL.setCutoff (std::min (18500.0f, s.highCutHz), sampleRate);
            fbLpR.setCutoff (std::min (18500.0f, s.highCutHz), sampleRate);
        }

        const float rateHz    = s.sync ? FlangerParams::getSyncedRateHz (s.division, bpm) : s.rateHz;
        const float lfoInc    = rateHz / static_cast<float> (sampleRate);
        const float drift1Inc = 0.21f / static_cast<float> (sampleRate);
        const float drift2Inc = 0.33f / static_cast<float> (sampleRate);
        const float shSlew    = std::clamp (rateHz * 14.0f / static_cast<float> (sampleRate), 0.0005f, 0.25f);
        const float msToSmp   = static_cast<float> (sampleRate * 0.001);
        const float tzDrySmp  = flanger_dsp::kTzDryRefMs * msToSmp;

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
            const float pol    = polaritySm.getNextValue();

            if (fadePhase == FadePhase::FadeOut)
            {
                fadeGain = std::max (0.0f, fadeGain - fadeStep);
                if (fadeGain <= 0.0f)
                {
                    clearAudioState();
                    activeMode = pendingMode;
                    fadePhase  = FadePhase::FadeIn;
                }
            }
            else if (fadePhase == FadePhase::FadeIn)
            {
                fadeGain = std::min (1.0f, fadeGain + fadeStep);
                if (fadeGain >= 1.0f)
                    fadePhase = FadePhase::Stable;
            }

            const float dryL = left[i];
            const float dryR = right[i];

            // En Through-Zero la referencia dry pasa por una linea fija de kTzDryRefMs
            dryLineL.push (dryL);
            dryLineR.push (dryR);

            // Realimentacion (cruzada en StereoCross)
            float fbInL = fbSampleL;
            float fbInR = fbSampleR;
            if (activeMode == FlangerMode::StereoCross)
            {
                const float cross = 0.75f * spread;
                fbInL = fbSampleL * (1.0f - cross) + fbSampleR * cross;
                fbInR = fbSampleR * (1.0f - cross) + fbSampleL * cross;
            }

            const float loopL = flanger_dsp::bbdSaturate (fbInL * fb, warmth * 0.65f);
            const float loopR = flanger_dsp::bbdSaturate (fbInR * fb, warmth * 0.65f);

            wetLineL.push (flanger_dsp::softLimit (dryL + loopL));
            wetLineR.push (flanger_dsp::softLimit (dryR + loopR));

            // LFO + deriva + S&H
            const float driftVal = 0.56f * std::sin (flanger_dsp::kTwoPi * driftPhase1)
                                 + 0.44f * std::sin (flanger_dsp::kTwoPi * driftPhase2);

            shSmoothL += shSlew * (shTargetL - shSmoothL);
            shSmoothR += shSlew * (shTargetR - shSmoothR);

            const float lfoL = flanger_dsp::evalLfo01 (lfoPhase, s.shape, driftVal, shSmoothL);
            const float lfoR = flanger_dsp::evalLfo01 (lfoPhase + 0.5f * spread, s.shape, -driftVal, shSmoothR);

            const float dMsL = flanger_dsp::computeDelayMs (activeMode, baseMs, depth, lfoL);
            const float dMsR = flanger_dsp::computeDelayMs (activeMode, baseMs, depth, lfoR);

            float wetL = wetLineL.readCubic (dMsL * msToSmp);
            float wetR = wetLineR.readCubic (dMsR * msToSmp);

            if (activeMode == FlangerMode::DualTap)
            {
                const float lfoL2 = flanger_dsp::evalLfo01 (lfoPhase + 0.5f, s.shape, -driftVal, shSmoothR);
                const float lfoR2 = flanger_dsp::evalLfo01 (lfoPhase + 0.5f * spread + 0.5f, s.shape, driftVal, shSmoothL);
                const float dMsL2 = flanger_dsp::computeDelayMs (FlangerMode::AnalogBBD, baseMs * 1.45f, depth, lfoL2);
                const float dMsR2 = flanger_dsp::computeDelayMs (FlangerMode::AnalogBBD, baseMs * 1.45f, depth, lfoR2);

                wetL = 0.65f * wetL + 0.45f * wetLineL.readCubic (dMsL2 * msToSmp);
                wetR = 0.65f * wetR + 0.45f * wetLineR.readCubic (dMsR2 * msToSmp);
            }

            // Avance de LFOs
            const float prevLfo = lfoPhase;
            lfoPhase    = flanger_dsp::wrap01 (lfoPhase + lfoInc);
            driftPhase1 = flanger_dsp::wrap01 (driftPhase1 + drift1Inc);
            driftPhase2 = flanger_dsp::wrap01 (driftPhase2 + drift2Inc);
            if (lfoPhase < prevLfo)
            {
                shTargetL = nextRandomBipolar();
                shTargetR = (spread > 0.05f) ? (shTargetL + spread * (nextRandomBipolar() - shTargetL)) : shTargetL;
            }

            // Acondicionamiento del lazo de realimentacion (DC blocker + damping LP/HP)
            float fbNextL = dcL.process (wetL);
            float fbNextR = dcR.process (wetR);
            if (s.lowCutHz > 20.5f)
            {
                fbNextL = fbHpfL.processHP (fbNextL);
                fbNextR = fbHpfR.processHP (fbNextR);
            }
            if (s.highCutHz < 19950.0f)
            {
                fbNextL = fbLpL.processLP (fbNextL);
                fbNextR = fbLpR.processLP (fbNextR);
            }
            fbSampleL = fbNextL;
            fbSampleR = fbNextR;

            // Color analogo y filtros de salida sobre wet
            if (warmth > 0.001f)
            {
                wetL = flanger_dsp::bbdSaturate (wetL, warmth * 0.7f);
                wetR = flanger_dsp::bbdSaturate (wetR, warmth * 0.7f);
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

            wetL *= pol * outG * fadeGain;
            wetR *= pol * outG * fadeGain;

            wetPeak = std::max (wetPeak, std::max (std::abs (wetL), std::abs (wetR)));

            const float refDryL = (activeMode == FlangerMode::ThroughZero) ? dryLineL.readCubic (tzDrySmp) : dryL;
            const float refDryR = (activeMode == FlangerMode::ThroughZero) ? dryLineR.readCubic (tzDrySmp) : dryR;

            const float amount = mix * en;
            left[i]  = refDryL + (wetL - refDryL) * amount;
            right[i] = refDryR + (wetR - refDryR) * amount;
        }

        if (fadePhase == FadePhase::Stable && inputPeak < kSilence && wetPeak < kSilence)
        {
            silentSamples += total;
            const double tailSeconds = 2.0 + 3.5 * static_cast<double> (std::abs (s.feedback));
            if (static_cast<double> (silentSamples) >= tailSeconds * sampleRate)
            {
                clearAudioState();
                asleep        = true;
                silentSamples = 0;
            }
        }
        else
        {
            silentSamples = 0;
        }
    }

private:
    enum class FadePhase { Stable, FadeOut, FadeIn };

    static float dbToGain (float db) noexcept
    {
        return std::pow (10.0f, db * 0.05f);
    }

    float nextRandomBipolar() noexcept
    {
        shRng ^= shRng << 13;
        shRng ^= shRng >> 17;
        shRng ^= shRng << 5;
        return static_cast<float> (static_cast<std::int32_t> (shRng)) / 2147483648.0f;
    }

    void clearAudioState() noexcept
    {
        wetLineL.reset();
        wetLineR.reset();
        dryLineL.reset();
        dryLineR.reset();
        hpfL.reset(); hpfR.reset();
        lpfL.reset(); lpfR.reset();
        fbHpfL.reset(); fbHpfR.reset();
        fbLpL.reset(); fbLpR.reset();
        dcL.reset(); dcR.reset();
        fbSampleL = 0.0f;
        fbSampleR = 0.0f;
    }

    using Smoothed = juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>;

    FlangerParams::RawParams raw;

    flanger_dsp::FractionalDelayLine wetLineL, wetLineR, dryLineL, dryLineR;
    flanger_dsp::TptOnePole hpfL, hpfR, lpfL, lpfR, fbHpfL, fbHpfR, fbLpL, fbLpR;
    flanger_dsp::DcBlocker dcL, dcR;

    double sampleRate = 44100.0;
    int maxBlock = 512;

    Smoothed enableSm, mixSm, delaySm, depthSm, feedbackSm, spreadSm, warmthSm, outGainSm, polaritySm;

    float lfoPhase    = 0.0f;
    float driftPhase1 = 0.11f;
    float driftPhase2 = 0.59f;
    std::uint32_t shRng = 0x6C078965u;
    float shTargetL = 0.0f, shTargetR = 0.0f;
    float shSmoothL = 0.0f, shSmoothR = 0.0f;

    float fbSampleL = 0.0f, fbSampleR = 0.0f;
    float lastLowCutHz  = -1.0f;
    float lastHighCutHz = -1.0f;

    static constexpr float kSilence = 3.0e-5f;
    bool active = false;
    bool asleep = false;
    std::int64_t silentSamples = 0;

    FlangerMode activeMode  = FlangerMode::AnalogBBD;
    FlangerMode pendingMode = FlangerMode::AnalogBBD;
    FadePhase fadePhase     = FadePhase::Stable;
    float fadeGain          = 1.0f;
    float fadeStep          = 0.0015f;
};
