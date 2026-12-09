#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "PhaserDsp.h"
#include "PhaserParameters.h"

// ============================================================================
//  PhaserEngine
//  Motor DSP del efecto PHASER (Classic, Bi-Phase, Barber Up, Barber Down, Resonant).
//  - Sin asignaciones ni bloqueos en process().
//  - Cambio de modo/polos y bypass suavizados sin clics.
//  - Auto-reposo (idle sleep) tras silencio sostenido.
// ============================================================================
class PhaserEngine
{
public:
    explicit PhaserEngine (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts)
    {
    }

    void prepare (double newSampleRate, int maxBlockSize)
    {
        sampleRate = std::max (8000.0, newSampleRate);
        maxBlock   = std::max (1, maxBlockSize);

        fadeStep = 1.0f / static_cast<float> (std::max (1, static_cast<int> (std::lround (0.015 * sampleRate))));

        for (auto* sm : { &enableSm, &mixSm, &centerSm, &depthSm, &feedbackSm, &spreadSm, &warmthSm, &outGainSm, &polaritySm })
            sm->reset (sampleRate, 0.02);

        reset();
    }

    void reset()
    {
        clearAudioState();

        lfoPhase    = 0.0f;
        driftPhase1 = 0.17f;
        driftPhase2 = 0.61f;
        barberPrevL = { 0.0f, 0.5f };
        barberPrevR = { 0.0f, 0.5f };
        shRng       = 0x9E3779B9u;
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
        activeMode    = s.mode;
        pendingMode   = s.mode;
        activeStages  = s.stages;
        pendingStages = s.stages;

        enableSm  .setCurrentAndTargetValue (s.on ? 1.0f : 0.0f);
        mixSm     .setCurrentAndTargetValue (s.mix);
        centerSm  .setCurrentAndTargetValue (s.centerHz);
        depthSm   .setCurrentAndTargetValue (s.depth);
        feedbackSm.setCurrentAndTargetValue (s.feedback);
        spreadSm  .setCurrentAndTargetValue (s.spread);
        warmthSm  .setCurrentAndTargetValue (s.warmth);
        outGainSm .setCurrentAndTargetValue (dbToGain (s.outputDb));
        polaritySm.setCurrentAndTargetValue (s.invert ? -1.0f : 1.0f);

        lastLowCutHz = -1.0f;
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
        centerSm  .setTargetValue (s.centerHz);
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
            activeMode    = s.mode;
            pendingMode   = s.mode;
            activeStages  = s.stages;
            pendingStages = s.stages;
            fadePhase     = FadePhase::Stable;
            fadeGain      = 1.0f;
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
            activeMode    = s.mode;
            pendingMode   = s.mode;
            activeStages  = s.stages;
            pendingStages = s.stages;
            fadePhase     = FadePhase::Stable;
            fadeGain      = 1.0f;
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
            activeStages  = s.stages;
            pendingStages = s.stages;
            fadePhase     = FadePhase::Stable;
            fadeGain      = 1.0f;
            clearAudioState();
        }
        else if (asleep)
        {
            if (inputPeak < kSilence)
            {
                activeMode    = s.mode;
                pendingMode   = s.mode;
                activeStages  = s.stages;
                pendingStages = s.stages;
                for (int i = 0; i < total; ++i)
                {
                    enableSm.getNextValue();
                    mixSm.getNextValue();
                    centerSm.getNextValue();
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
            activeStages  = s.stages;
            pendingStages = s.stages;
            clearAudioState();
        }

        // Cambio sin clics al cambiar de modo o numero de polos
        if (fadePhase == FadePhase::Stable && (s.mode != activeMode || s.stages != activeStages))
        {
            pendingMode   = s.mode;
            pendingStages = s.stages;
            fadePhase     = FadePhase::FadeOut;
        }
        else if (fadePhase != FadePhase::Stable)
        {
            pendingMode   = s.mode;
            pendingStages = s.stages;
        }

        if (std::abs (s.lowCutHz - lastLowCutHz) > 0.1f)
        {
            lastLowCutHz = s.lowCutHz;
            hpfL.setCutoff (s.lowCutHz, sampleRate);
            hpfR.setCutoff (s.lowCutHz, sampleRate);
        }

        const float rateHz    = s.sync ? PhaserParams::getSyncedRateHz (s.division, bpm) : s.rateHz;
        const float lfoInc    = rateHz / static_cast<float> (sampleRate);
        const float drift1Inc = 0.19f / static_cast<float> (sampleRate);
        const float drift2Inc = 0.31f / static_cast<float> (sampleRate);
        const float shSlew    = std::clamp (rateHz * 14.0f / static_cast<float> (sampleRate), 0.0005f, 0.25f);

        float wetPeak = 0.0f;

        for (int i = 0; i < total; ++i)
        {
            const float en       = enableSm.getNextValue();
            const float mix      = mixSm.getNextValue();
            const float centerHz = centerSm.getNextValue();
            const float depth    = depthSm.getNextValue();
            const float fb       = feedbackSm.getNextValue();
            const float spread   = spreadSm.getNextValue();
            const float warmth   = warmthSm.getNextValue();
            const float outG     = outGainSm.getNextValue();
            const float pol      = polaritySm.getNextValue();

            if (fadePhase == FadePhase::FadeOut)
            {
                fadeGain = std::max (0.0f, fadeGain - fadeStep);
                if (fadeGain <= 0.0f)
                {
                    clearAudioState();
                    activeMode   = pendingMode;
                    activeStages = pendingStages;
                    fadePhase    = FadePhase::FadeIn;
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

            const float driftVal = 0.58f * std::sin (phaser_dsp::kTwoPi * driftPhase1)
                                 + 0.42f * std::sin (phaser_dsp::kTwoPi * driftPhase2);

            shSmoothL += shSlew * (shTargetL - shSmoothL);
            shSmoothR += shSlew * (shTargetR - shSmoothR);

            float wetL = 0.0f;
            float wetR = 0.0f;

            switch (activeMode)
            {
                case PhaserMode::Classic:
                {
                    const float lfoL = phaser_dsp::evalLfo (lfoPhase, s.shape, driftVal, shSmoothL);
                    const float lfoR = phaser_dsp::evalLfo (lfoPhase + 0.5f * spread, s.shape, -driftVal, shSmoothR);

                    const float fL = phaser_dsp::sweepFrequency (centerHz, depth, lfoL, sampleRate);
                    const float fR = phaser_dsp::sweepFrequency (centerHz, depth, lfoR, sampleRate);

                    const float gL = phaser_dsp::TptAllPass1::computeCoeff (fL, sampleRate);
                    const float gR = phaser_dsp::TptAllPass1::computeCoeff (fR, sampleRate);

                    float sigL = phaser_dsp::softLimit (dryL + phaser_dsp::otaSaturate (fbL[0] * fb, warmth));
                    float sigR = phaser_dsp::softLimit (dryR + phaser_dsp::otaSaturate (fbR[0] * fb, warmth));

                    for (int st = 0; st < activeStages; ++st)
                    {
                        sigL = ap1L[0][static_cast<size_t> (st)].process (sigL, gL);
                        sigR = ap1R[0][static_cast<size_t> (st)].process (sigR, gR);
                    }

                    fbL[0] = dcL[0].process (sigL);
                    fbR[0] = dcR[0].process (sigR);
                    wetL   = sigL;
                    wetR   = sigR;
                    break;
                }

                case PhaserMode::BiPhase:
                {
                    // Doble nucleo Bi-Phase con realimentacion cruzada estereo
                    const float lfoL = phaser_dsp::evalLfo (lfoPhase, s.shape, driftVal, shSmoothL);
                    const float lfoR = phaser_dsp::evalLfo (lfoPhase * 1.0f + 0.25f * spread, s.shape, -driftVal, shSmoothR);

                    const float fL = phaser_dsp::sweepFrequency (centerHz, depth, lfoL, sampleRate);
                    const float fR = phaser_dsp::sweepFrequency (centerHz * (1.0f + 0.14f * spread), depth, lfoR, sampleRate);

                    const float gL = phaser_dsp::TptAllPass1::computeCoeff (fL, sampleRate);
                    const float gR = phaser_dsp::TptAllPass1::computeCoeff (fR, sampleRate);

                    const float cross = 0.35f * spread;
                    const float fbInL = fbL[0] * (1.0f - cross) + fbR[0] * cross;
                    const float fbInR = fbR[0] * (1.0f - cross) + fbL[0] * cross;

                    float sigL = phaser_dsp::softLimit (dryL + phaser_dsp::otaSaturate (fbInL * fb, warmth));
                    float sigR = phaser_dsp::softLimit (dryR + phaser_dsp::otaSaturate (fbInR * fb, warmth));

                    for (int st = 0; st < activeStages; ++st)
                    {
                        sigL = ap1L[0][static_cast<size_t> (st)].process (sigL, gL);
                        sigR = ap1R[0][static_cast<size_t> (st)].process (sigR, gR);
                    }

                    fbL[0] = dcL[0].process (sigL);
                    fbR[0] = dcR[0].process (sigR);
                    wetL   = sigL;
                    wetR   = sigR;
                    break;
                }

                case PhaserMode::BarberUp:
                case PhaserMode::BarberDown:
                {
                    const bool isDown = (activeMode == PhaserMode::BarberDown);
                    const float octHalf = 0.45f + 3.1f * depth;

                    auto processBank = [&] (int bank, float basePhase, float& prevU,
                                            std::array<phaser_dsp::TptAllPass1, phaser_dsp::kMaxStages>& stagesArr,
                                            float& fbState, phaser_dsp::DcBlocker& dc, float inputSample) noexcept
                    {
                        const float rawU = phaser_dsp::wrap01 (basePhase + (bank == 1 ? 0.5f : 0.0f));
                        const float u    = isDown ? (1.0f - rawU) : rawU;

                        // Al cruzar la frontera (donde la ventana Hann es 0), reinicia estados sin clic
                        if ((! isDown && u < prevU) || (isDown && u > prevU))
                        {
                            for (int st = 0; st < activeStages; ++st)
                                stagesArr[static_cast<size_t> (st)].reset();
                            fbState = 0.0f;
                            dc.reset();
                        }
                        prevU = u;

                        const float hann = 0.5f * (1.0f - std::cos (phaser_dsp::kTwoPi * u));
                        const float normLfo = 2.0f * u - 1.0f;
                        const float freq = phaser_dsp::sweepFrequency (centerHz, octHalf / 3.4f, normLfo, sampleRate);
                        const float g    = phaser_dsp::TptAllPass1::computeCoeff (freq, sampleRate);

                        float sig = phaser_dsp::softLimit (inputSample + phaser_dsp::otaSaturate (fbState * fb, warmth));
                        for (int st = 0; st < activeStages; ++st)
                            sig = stagesArr[static_cast<size_t> (st)].process (sig, g);

                        fbState = dc.process (sig);
                        return sig * hann;
                    };

                    const float phaseR = lfoPhase + 0.25f * spread;
                    wetL = processBank (0, lfoPhase, barberPrevL[0], ap1L[0], fbL[0], dcL[0], dryL)
                         + processBank (1, lfoPhase, barberPrevL[1], ap1L[1], fbL[1], dcL[1], dryL);

                    wetR = processBank (0, phaseR,   barberPrevR[0], ap1R[0], fbR[0], dcR[0], dryR)
                         + processBank (1, phaseR,   barberPrevR[1], ap1R[1], fbR[1], dcR[1], dryR);
                    break;
                }

                case PhaserMode::Resonant:
                {
                    const float lfoL = phaser_dsp::evalLfo (lfoPhase, s.shape, driftVal, shSmoothL);
                    const float lfoR = phaser_dsp::evalLfo (lfoPhase + 0.5f * spread, s.shape, -driftVal, shSmoothR);

                    const float fL = phaser_dsp::sweepFrequency (centerHz, depth, lfoL, sampleRate);
                    const float fR = phaser_dsp::sweepFrequency (centerHz, depth, lfoR, sampleRate);

                    const float q  = 0.75f + 1.35f * std::abs (fb);
                    const auto cL  = phaser_dsp::TptAllPass2::computeCoeffs (fL, q, sampleRate);
                    const auto cR  = phaser_dsp::TptAllPass2::computeCoeffs (fR, q, sampleRate);

                    float sigL = phaser_dsp::softLimit (dryL + phaser_dsp::otaSaturate (fbL[0] * fb * 0.85f, warmth));
                    float sigR = phaser_dsp::softLimit (dryR + phaser_dsp::otaSaturate (fbR[0] * fb * 0.85f, warmth));

                    const int numSvf = std::max (1, activeStages / 2);
                    for (int st = 0; st < numSvf; ++st)
                    {
                        sigL = ap2L[static_cast<size_t> (st)].process (sigL, cL);
                        sigR = ap2R[static_cast<size_t> (st)].process (sigR, cR);
                    }

                    fbL[0] = dcL[0].process (sigL);
                    fbR[0] = dcR[0].process (sigR);
                    wetL   = sigL;
                    wetR   = sigR;
                    break;
                }
            }

            // Avance de LFOs y disparo S&H al cruzar el ciclo
            const float prevLfo = lfoPhase;
            lfoPhase    = phaser_dsp::wrap01 (lfoPhase + lfoInc);
            driftPhase1 = phaser_dsp::wrap01 (driftPhase1 + drift1Inc);
            driftPhase2 = phaser_dsp::wrap01 (driftPhase2 + drift2Inc);
            if (lfoPhase < prevLfo)
            {
                shTargetL = nextRandomBipolar();
                shTargetR = (spread > 0.05f) ? (shTargetL + spread * (nextRandomBipolar() - shTargetL)) : shTargetL;
            }

            // Color analogo y filtro High-Pass sobre la senal humeda
            if (warmth > 0.001f)
            {
                wetL = phaser_dsp::otaSaturate (wetL, warmth * 0.65f);
                wetR = phaser_dsp::otaSaturate (wetR, warmth * 0.65f);
            }

            if (s.lowCutHz > 20.5f)
            {
                wetL = hpfL.process (wetL);
                wetR = hpfR.process (wetR);
            }

            wetL *= pol * outG * fadeGain;
            wetR *= pol * outG * fadeGain;

            wetPeak = std::max (wetPeak, std::max (std::abs (wetL), std::abs (wetR)));

            const float amount = mix * en;
            left[i]  = dryL + (wetL - dryL) * amount;
            right[i] = dryR + (wetR - dryR) * amount;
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
        for (int b = 0; b < 2; ++b)
        {
            for (int st = 0; st < phaser_dsp::kMaxStages; ++st)
            {
                ap1L[static_cast<size_t> (b)][static_cast<size_t> (st)].reset();
                ap1R[static_cast<size_t> (b)][static_cast<size_t> (st)].reset();
            }
            dcL[static_cast<size_t> (b)].reset();
            dcR[static_cast<size_t> (b)].reset();
            fbL[static_cast<size_t> (b)] = 0.0f;
            fbR[static_cast<size_t> (b)] = 0.0f;
        }
        for (int st = 0; st < phaser_dsp::kMaxStages / 2; ++st)
        {
            ap2L[static_cast<size_t> (st)].reset();
            ap2R[static_cast<size_t> (st)].reset();
        }
        hpfL.reset();
        hpfR.reset();
    }

    using Smoothed = juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>;

    PhaserParams::RawParams raw;

    std::array<std::array<phaser_dsp::TptAllPass1, phaser_dsp::kMaxStages>, 2> ap1L {}, ap1R {};
    std::array<phaser_dsp::TptAllPass2, phaser_dsp::kMaxStages / 2> ap2L {}, ap2R {};
    std::array<phaser_dsp::DcBlocker, 2> dcL {}, dcR {};
    std::array<float, 2> fbL { 0.0f, 0.0f }, fbR { 0.0f, 0.0f };
    phaser_dsp::TptHighPass1 hpfL, hpfR;

    double sampleRate = 44100.0;
    int maxBlock = 512;

    Smoothed enableSm, mixSm, centerSm, depthSm, feedbackSm, spreadSm, warmthSm, outGainSm, polaritySm;

    float lfoPhase    = 0.0f;
    float driftPhase1 = 0.17f;
    float driftPhase2 = 0.61f;
    std::array<float, 2> barberPrevL { 0.0f, 0.5f }, barberPrevR { 0.0f, 0.5f };

    std::uint32_t shRng = 0x9E3779B9u;
    float shTargetL = 0.0f, shTargetR = 0.0f;
    float shSmoothL = 0.0f, shSmoothR = 0.0f;

    float lastLowCutHz = -1.0f;

    static constexpr float kSilence = 3.0e-5f;
    bool active = false;
    bool asleep = false;
    std::int64_t silentSamples = 0;

    PhaserMode activeMode  = PhaserMode::Classic;
    PhaserMode pendingMode = PhaserMode::Classic;
    int activeStages       = 6;
    int pendingStages      = 6;
    FadePhase fadePhase    = FadePhase::Stable;
    float fadeGain         = 1.0f;
    float fadeStep         = 0.0015f;
};
