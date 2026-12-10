#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "RingModDsp.h"
#include "RingModParameters.h"

// ============================================================================
//  RingModEngine
//  Motor estereo de Ring Modulation, Pitch Shifter y efectos de modulacion.
//  Cero allocaciones en tiempo real, denormal-safe, suavizado anti-clicks.
// ============================================================================
class RingModEngine
{
public:
    explicit RingModEngine (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts)
    {
    }

    void setLastNotePtr (const std::atomic<float>* notePtr) noexcept
    {
        lastNotePtr = notePtr;
    }

    void prepare (double newSampleRate, int /*maxBlockSize*/)
    {
        sampleRate = (newSampleRate > 1000.0) ? static_cast<float> (newSampleRate) : 44100.0f;

        // Suavizado de parametros (~12 ms)
        smoothAlpha = 1.0f - std::exp (-1.0f / (0.012f * sampleRate));

        for (int ch = 0; ch < 2; ++ch)
        {
            lowCutFilter[ch].reset();
            highCutFilter[ch].reset();
            dcBlocker[ch].prepare (sampleRate);
            dcBlocker[ch].reset();
            hilbert[ch].reset();
            pitchShifter[ch].prepare (sampleRate);
            fbState[ch] = 0.0f;
            holdSample[ch] = 0.0f;
            holdAccum[ch] = 0.0f;
        }

        reset();
    }

    void reset()
    {
        phase = 0.0f;
        shL = 0.0f;
        shTargetL = 0.0f;
        shR = 0.0f;
        shTargetR = 0.0f;
        prevPhaseR = 0.0f;
        rngState = 0x12345678u;

        for (int ch = 0; ch < 2; ++ch)
        {
            lowCutFilter[ch].reset();
            highCutFilter[ch].reset();
            dcBlocker[ch].reset();
            hilbert[ch].reset();
            pitchShifter[ch].reset();
            fbState[ch] = 0.0f;
            holdSample[ch] = 0.0f;
            holdAccum[ch] = 0.0f;
        }

        const auto cfg = raw.read();
        smFreq          = cfg.freqHz;
        smDepth         = cfg.depth;
        smCharacter     = cfg.character;
        smSpread        = cfg.spread;
        smMix           = cfg.mix;
        smOutGain       = dbToGain (cfg.outputDb);
        smPitchRatio    = computePitchTarget (cfg);
        smWindowSamples = computePitchWindowSamples (cfg);
    }

    void process (juce::AudioBuffer<float>& buffer, double bpm) noexcept
    {
        const auto cfg = raw.read();
        if (! cfg.on)
            return;

        const int numSamples = buffer.getNumSamples();
        const int numCh = std::min (2, buffer.getNumChannels());
        if (numSamples <= 0 || numCh <= 0)
            return;

        juce::ScopedNoDenormals noDenormals;

        // Frecuencia objetivo segun Sync / KeyTrack / Libre
        float baseHz = cfg.freqHz;
        if (cfg.sync)
        {
            baseHz = RingModParams::getSyncedRateHz (cfg.division, bpm);
        }
        else if (cfg.keyTrack)
        {
            const float midiNote = readMidiNote();
            baseHz = 440.0f * std::exp2 ((midiNote - 69.0f) / 12.0f);
        }

        const float targetHz      = std::clamp (baseHz * cfg.ratio, 0.05f, 0.45f * sampleRate);
        const float targetOutGain = dbToGain (cfg.outputDb);
        const float pol           = cfg.invert ? -1.0f : 1.0f;

        const bool  isPitchMode        = (cfg.mode == RingModMode::PitchShifter);
        const float pitchRatioTarget   = isPitchMode ? computePitchTarget (cfg)        : smPitchRatio;
        const float pitchWindowTarget  = isPitchMode ? computePitchWindowSamples (cfg) : smWindowSamples;

        for (int ch = 0; ch < numCh; ++ch)
        {
            lowCutFilter[ch].setHighPass (cfg.lowCutHz, sampleRate);
            highCutFilter[ch].setLowPass (cfg.highCutHz, sampleRate);
        }

        float* chL = buffer.getWritePointer (0);
        float* chR = (numCh > 1) ? buffer.getWritePointer (1) : nullptr;

        const bool useToneLP = (cfg.highCutHz < 19500.0f);
        const bool useToneHP = (cfg.lowCutHz > 22.0f);

        for (int i = 0; i < numSamples; ++i)
        {
            smFreq      += smoothAlpha * (targetHz      - smFreq);
            smDepth     += smoothAlpha * (cfg.depth     - smDepth);
            smCharacter += smoothAlpha * (cfg.character - smCharacter);
            smSpread    += smoothAlpha * (cfg.spread    - smSpread);
            smMix       += smoothAlpha * (cfg.mix       - smMix);
            smOutGain   += smoothAlpha * (targetOutGain - smOutGain);

            const float dt = std::clamp (smFreq / sampleRate, 0.0f, 0.45f);
            const float phL = phase;
            const float phR = ringmod_dsp::wrap01 (phase + smSpread * 0.5f);

            phase += dt;
            if (phase >= 1.0f)
            {
                phase -= std::floor (phase);
                shTargetL = nextRandomBipolar();
            }
            if (phR < prevPhaseR)
                shTargetR = nextRandomBipolar();
            prevPhaseR = phR;

            shL += 0.12f * (shTargetL - shL);
            shR += 0.12f * (shTargetR - shR);

            const float inL = chL[i];
            const float inR = (chR != nullptr) ? chR[i] : inL;

            float wetL = inL;
            float wetR = inR;

            switch (cfg.mode)
            {
                case RingModMode::ClassicRing:
                {
                    float modL = ringmod_dsp::evalCarrier (phL, dt, cfg.wave, shL);
                    float modR = ringmod_dsp::evalCarrier (phR, dt, cfg.wave, shR);

                    if (smCharacter > 0.001f)
                    {
                        const float drv = 1.0f + 2.5f * smCharacter;
                        const float norm = 1.0f / ringmod_dsp::fastTanh (drv);
                        modL = ringmod_dsp::fastTanh (modL * drv) * norm;
                        modR = ringmod_dsp::fastTanh (modR * drv) * norm;
                    }

                    const float sigL = (smCharacter > 0.001f) ? ringmod_dsp::fastTanh (inL * (1.0f + 0.8f * smCharacter)) : inL;
                    const float sigR = (smCharacter > 0.001f) ? ringmod_dsp::fastTanh (inR * (1.0f + 0.8f * smCharacter)) : inR;

                    wetL = sigL * ((1.0f - smDepth) + smDepth * modL);
                    wetR = sigR * ((1.0f - smDepth) + smDepth * modR);
                    break;
                }

                case RingModMode::DiodeRing:
                {
                    const float modL = ringmod_dsp::evalCarrier (phL, dt, cfg.wave, shL);
                    const float modR = ringmod_dsp::evalCarrier (phR, dt, cfg.wave, shR);
                    wetL = processDiodeBridge (inL, modL, smDepth, smCharacter);
                    wetR = processDiodeBridge (inR, modR, smDepth, smCharacter);
                    break;
                }

                case RingModMode::AmTremolo:
                {
                    const float modL = 0.5f + 0.5f * ringmod_dsp::evalCarrier (phL, dt, cfg.wave, shL);
                    const float modR = 0.5f + 0.5f * ringmod_dsp::evalCarrier (phR, dt, cfg.wave, shR);

                    const float k = 0.72f * smCharacter;
                    const float shapedL = modL / (1.0f - k * (1.0f - modL));
                    const float shapedR = modR / (1.0f - k * (1.0f - modR));

                    wetL = inL * ((1.0f - smDepth) + smDepth * shapedL);
                    wetR = inR * ((1.0f - smDepth) + smDepth * shapedR);
                    break;
                }

                case RingModMode::FreqShifter:
                {
                    const float fb = 0.65f * smCharacter;
                    const float xL = ringmod_dsp::fastTanh (inL + fb * fbState[0]);
                    const float xR = ringmod_dsp::fastTanh (inR + fb * fbState[1]);

                    float iL = 0.0f, qL = 0.0f;
                    float iR = 0.0f, qR = 0.0f;
                    hilbert[0].process (xL, iL, qL);
                    hilbert[1].process (xR, iR, qR);

                    const float cL = std::cos (ringmod_dsp::kTwoPi * phL);
                    const float sL = std::sin (ringmod_dsp::kTwoPi * phL);
                    const float cR = std::cos (ringmod_dsp::kTwoPi * phR);
                    const float sR = std::sin (ringmod_dsp::kTwoPi * phR);

                    const float shiftedL = cfg.invert ? (iL * cL + qL * sL) : (iL * cL - qL * sL);
                    const float shiftedR = cfg.invert ? (iR * cR + qR * sR) : (iR * cR - qR * sR);

                    fbState[0] = ringmod_dsp::flushDenormal (shiftedL);
                    fbState[1] = ringmod_dsp::flushDenormal (shiftedR);

                    wetL = inL * (1.0f - smDepth) + shiftedL * smDepth;
                    wetR = inR * (1.0f - smDepth) + shiftedR * smDepth;
                    break;
                }

                case RingModMode::SelfRing:
                {
                    const float drv = 1.0f + 3.0f * smCharacter;
                    const float sL = ringmod_dsp::fastTanh (inL * drv);
                    const float sR = ringmod_dsp::fastTanh ((inR + 0.04f * smSpread) * drv);

                    const float modL = sL * ((1.0f - smCharacter) * std::abs (sL) + smCharacter * sL);
                    const float modR = sR * ((1.0f - smCharacter) * std::abs (sR) + smCharacter * sR);

                    const float cleanL = dcBlocker[0].process (modL);
                    const float cleanR = dcBlocker[1].process (modR);

                    wetL = inL * (1.0f - smDepth) + cleanL * smDepth;
                    wetR = inR * (1.0f - smDepth) + cleanR * smDepth;
                    break;
                }

                case RingModMode::Wavefolder:
                {
                    const float foldGain = 1.0f + 3.5f * smDepth + 4.5f * smCharacter;
                    const float modL = ringmod_dsp::evalCarrier (phL, dt, cfg.wave, shL);
                    const float modR = ringmod_dsp::evalCarrier (phR, dt, cfg.wave, shR);
                    const float biasL = 0.55f * smDepth * modL;
                    const float biasR = 0.55f * smDepth * modR;

                    const float fL = dcBlocker[0].process (std::sin (inL * foldGain + biasL));
                    const float fR = dcBlocker[1].process (std::sin (inR * foldGain + biasR));

                    wetL = inL * (1.0f - smDepth) + fL * smDepth;
                    wetR = inR * (1.0f - smDepth) + fR * smDepth;
                    break;
                }

                case RingModMode::LoFiCrush:
                {
                    const float holdHz  = std::clamp (smFreq * 5.0f, 80.0f, sampleRate);
                    const float stepInc = std::clamp (holdHz / sampleRate, 0.001f, 1.0f);

                    holdAccum[0] += stepInc;
                    if (holdAccum[0] >= 1.0f)
                    {
                        holdAccum[0] -= std::floor (holdAccum[0]);
                        holdSample[0] = inL;
                    }

                    holdAccum[1] += stepInc * (1.0f - 0.15f * smSpread);
                    if (holdAccum[1] >= 1.0f)
                    {
                        holdAccum[1] -= std::floor (holdAccum[1]);
                        holdSample[1] = inR;
                    }

                    float qL = holdSample[0];
                    float qR = holdSample[1];

                    if (smCharacter > 0.005f)
                    {
                        const float bits = 16.0f - smCharacter * 13.5f;
                        const float levels = std::exp2 (bits);
                        const float invLevels = 1.0f / levels;
                        qL = std::round (qL * levels) * invLevels;
                        qR = std::round (qR * levels) * invLevels;
                    }

                    wetL = inL * (1.0f - smDepth) + qL * smDepth;
                    wetR = inR * (1.0f - smDepth) + qR * smDepth;
                    break;
                }

                case RingModMode::PitchShifter:
                {
                    smPitchRatio    += smoothAlpha * (pitchRatioTarget  - smPitchRatio);
                    smWindowSamples += smoothAlpha * (pitchWindowTarget - smWindowSamples);

                    const float detuneMul = 1.0f + 0.0204f * smSpread; // hasta +/-35 cents L/R
                    const float rL = std::clamp (smPitchRatio * detuneMul, 0.125f, 8.0f);
                    const float rR = std::clamp (smPitchRatio / detuneMul, 0.125f, 8.0f);
                    const float fb = 0.80f * smCharacter;

                    wetL = pitchShifter[0].process (inL, rL, smWindowSamples, fb);
                    wetR = pitchShifter[1].process (inR, rR, smWindowSamples, fb);
                    break;
                }
            }

            if (cfg.mode != RingModMode::FreqShifter)
            {
                wetL *= pol;
                wetR *= pol;
            }

            if (useToneHP)
            {
                wetL = lowCutFilter[0].processHP (wetL);
                wetR = lowCutFilter[1].processHP (wetR);
            }
            if (useToneLP)
            {
                wetL = highCutFilter[0].processLP (wetL);
                wetR = highCutFilter[1].processLP (wetR);
            }

            chL[i] = (inL * (1.0f - smMix) + wetL * smMix) * smOutGain;
            if (chR != nullptr)
                chR[i] = (inR * (1.0f - smMix) + wetR * smMix) * smOutGain;
        }
    }

private:
    float readMidiNote() const noexcept
    {
        if (lastNotePtr != nullptr)
        {
            const float n = lastNotePtr->load (std::memory_order_relaxed);
            if (n >= 0.0f && n <= 127.0f)
                return n;
        }
        return 60.0f;
    }

    static float computePitchTarget (const RingModParams::Settings& cfg) noexcept
    {
        float baseRatio = std::clamp (cfg.ratio, 0.25f, 8.0f);
        if (cfg.sync)
        {
            const float semis = std::round (12.0f * std::log2 (baseRatio));
            baseRatio = std::exp2 (semis / 12.0f);
        }
        return std::clamp (std::exp2 (std::log2 (baseRatio) * cfg.depth), 0.125f, 8.0f);
    }

    float computePitchWindowSamples (const RingModParams::Settings& cfg) const noexcept
    {
        float ms = 32.5f;
        if (cfg.keyTrack)
        {
            const float norm = std::clamp ((readMidiNote() - 36.0f) / 48.0f, 0.0f, 1.0f);
            ms = 55.0f - norm * 37.0f; // 55 ms en graves .. 18 ms en agudos
        }
        else
        {
            const float norm = std::clamp (std::log (cfg.freqHz / 0.2f) / std::log (4000.0f / 0.2f), 0.0f, 1.0f);
            ms = 70.0f - norm * 58.0f; // 70 ms (lento) .. 12 ms (rapido)
        }
        return std::clamp (ms * 0.001f * sampleRate, 128.0f, pitchShifter[0].getMaxWindow());
    }

    static float dbToGain (float db) noexcept
    {
        return std::exp (db * 0.11512925465f);
    }

    static float processDiodeBridge (float in, float carrier, float depth, float character) noexcept
    {
        const float vC   = carrier * (0.35f + 0.65f * depth);
        const float vIn  = in * (0.45f + 0.85f * character);
        const float bias = 0.06f * character;

        const float pos = ringmod_dsp::diodeCurve (vC + vIn + bias) - ringmod_dsp::diodeCurve (vC - vIn);
        const float neg = ringmod_dsp::diodeCurve (-vC + vIn)       - ringmod_dsp::diodeCurve (-vC - vIn - bias);

        const float modulated = ringmod_dsp::fastTanh ((pos - neg) * 1.15f);
        return in * (1.0f - depth) + modulated * depth;
    }

    float nextRandomBipolar() noexcept
    {
        rngState = rngState * 1664525u + 1013904223u;
        const std::uint32_t mant = (rngState >> 9) | 0x3f800000u;
        float f = 0.0f;
        std::memcpy (&f, &mant, sizeof (f));
        return (f - 1.5f) * 2.0f;
    }

    RingModParams::RawParams raw;
    const std::atomic<float>* lastNotePtr = nullptr;

    float sampleRate  = 44100.0f;
    float smoothAlpha = 0.002f;

    float phase      = 0.0f;
    float prevPhaseR = 0.0f;
    float shL        = 0.0f;
    float shTargetL  = 0.0f;
    float shR        = 0.0f;
    float shTargetR  = 0.0f;
    std::uint32_t rngState = 0x12345678u;

    float smFreq          = 120.0f;
    float smDepth         = 1.0f;
    float smCharacter     = 0.25f;
    float smSpread        = 0.25f;
    float smMix           = 0.50f;
    float smOutGain       = 1.0f;
    float smPitchRatio    = 1.0f;
    float smWindowSamples = 1400.0f;

    std::array<ringmod_dsp::OnePoleFilter, 2>       lowCutFilter;
    std::array<ringmod_dsp::OnePoleFilter, 2>       highCutFilter;
    std::array<ringmod_dsp::DcBlocker, 2>           dcBlocker;
    std::array<ringmod_dsp::HilbertNetwork, 2>      hilbert;
    std::array<ringmod_dsp::DualTapPitchShifter, 2> pitchShifter;
    std::array<float, 2> fbState    { 0.0f, 0.0f };
    std::array<float, 2> holdSample { 0.0f, 0.0f };
    std::array<float, 2> holdAccum  { 0.0f, 0.0f };
};
