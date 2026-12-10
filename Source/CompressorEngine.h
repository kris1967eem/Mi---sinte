#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

#include "CompressorDsp.h"
#include "CompressorParameters.h"

// ============================================================================
//  CompressorEngine
//  Motor estereo de compresion multietapa con latencia cero.
//  Incluye SC HPF, Stereo Link variable, Auto-Release adaptativo, Auto-Makeup,
//  saturacion analogica (Warmth), Soft Ceiling y telemetria lock-free de GR.
// ============================================================================
class CompressorEngine
{
public:
    explicit CompressorEngine (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts)
    {
    }

    const std::atomic<float>* getGainReductionPtr() const noexcept { return &grDbAtomic; }
    const std::atomic<float>* getInputLevelPtr() const noexcept    { return &inDbAtomic; }

    void prepare (double newSampleRate, int /*maxBlockSize*/)
    {
        sampleRate = (newSampleRate > 1000.0) ? static_cast<float> (newSampleRate) : 44100.0f;

        smoothAlpha = comp_dsp::calcTimeCoeff (12.0f, sampleRate);
        rmsAlpha    = comp_dsp::calcTimeCoeff (10.0f, sampleRate);

        for (int ch = 0; ch < 2; ++ch)
        {
            scHpf[ch].reset();
            dcBlocker[ch].prepare (sampleRate);
            dcBlocker[ch].reset();
            peakHold[ch].prepare (sampleRate);
        }

        reset();
    }

    void reset()
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            scHpf[ch].reset();
            dcBlocker[ch].reset();
            peakHold[ch].reset();
            rmsSq[ch]     = 0.0f;
            grEnvDb[ch]   = 0.0f;
            slowEnvDb[ch] = 0.0f;
        }

        const auto cfg = raw.read();
        smThresh   = cfg.threshDb;
        smRatio    = cfg.ratio;
        smKnee     = cfg.kneeDb;
        smLink     = cfg.link;
        smWarmth   = cfg.warmth;
        smMix      = cfg.mix;
        smMakeupDb = cfg.makeupDb;
        smAutoDb   = cfg.autoGain ? comp_dsp::computeAutoMakeupDb (cfg.mode, cfg.threshDb, cfg.ratio, cfg.kneeDb) : 0.0f;

        grDbAtomic.store (0.0f, std::memory_order_relaxed);
        inDbAtomic.store (-90.0f, std::memory_order_relaxed);
    }

    void process (juce::AudioBuffer<float>& buffer, double /*bpm*/) noexcept
    {
        const auto cfg = raw.read();
        if (! cfg.on)
        {
            grDbAtomic.store (0.0f, std::memory_order_relaxed);
            inDbAtomic.store (-90.0f, std::memory_order_relaxed);
            return;
        }

        const int numSamples = buffer.getNumSamples();
        const int numCh = std::min (2, buffer.getNumChannels());
        if (numSamples <= 0 || numCh <= 0)
            return;

        juce::ScopedNoDenormals noDenormals;

        // Ajuste de constantes de tiempo segun el modo
        float effAttackMs  = cfg.attackMs;
        float effReleaseMs = cfg.releaseMs;
        bool  adaptiveRel  = cfg.autoRel;

        switch (cfg.mode)
        {
            case CompressorMode::CleanVCA:
                break;
            case CompressorMode::Opto:
                effAttackMs  = std::max (cfg.attackMs, 8.0f);
                effReleaseMs = std::max (cfg.releaseMs, 45.0f);
                adaptiveRel  = true;
                break;
            case CompressorMode::FET:
                effAttackMs  = std::max (0.02f, cfg.attackMs * 0.25f);
                effReleaseMs = std::max (5.0f,  cfg.releaseMs * 0.65f);
                break;
            case CompressorMode::Limiter:
                effAttackMs  = std::min (cfg.attackMs, 0.35f);
                effReleaseMs = std::max (12.0f, cfg.releaseMs * 0.60f);
                break;
            case CompressorMode::Upward:
                break;
            case CompressorMode::Glue:
                effReleaseMs = std::max (cfg.releaseMs, 30.0f);
                adaptiveRel  = true;
                break;
        }

        const float attCoeff     = comp_dsp::calcTimeCoeff (effAttackMs, sampleRate);
        const float relFastCoeff = comp_dsp::calcTimeCoeff (effReleaseMs, sampleRate);
        const float relSlowCoeff = comp_dsp::calcTimeCoeff (std::max (effReleaseMs * 3.0f, 500.0f), sampleRate);
        const float memAttCoeff  = comp_dsp::calcTimeCoeff (40.0f, sampleRate);
        const float memRelCoeff  = comp_dsp::calcTimeCoeff (420.0f, sampleRate);

        const float targetAutoDb = cfg.autoGain
                                       ? comp_dsp::computeAutoMakeupDb (cfg.mode, cfg.threshDb, cfg.ratio, cfg.kneeDb)
                                       : 0.0f;
        const bool useScHpf  = (cfg.scHpfHz > 22.0f);
        const bool useClip   = (cfg.clip || cfg.mode == CompressorMode::Limiter);

        for (int ch = 0; ch < numCh; ++ch)
            scHpf[ch].setCutoff (cfg.scHpfHz, sampleRate);

        float* chL = buffer.getWritePointer (0);
        float* chR = (numCh > 1) ? buffer.getWritePointer (1) : nullptr;

        float peakMeterGr = 0.0f;
        float peakMeterIn = -90.0f;

        for (int i = 0; i < numSamples; ++i)
        {
            smThresh   += smoothAlpha * (cfg.threshDb - smThresh);
            smRatio    += smoothAlpha * (cfg.ratio    - smRatio);
            smKnee     += smoothAlpha * (cfg.kneeDb   - smKnee);
            smLink     += smoothAlpha * (cfg.link     - smLink);
            smWarmth   += smoothAlpha * (cfg.warmth   - smWarmth);
            smMix      += smoothAlpha * (cfg.mix      - smMix);
            smMakeupDb += smoothAlpha * (cfg.makeupDb - smMakeupDb);
            smAutoDb   += smoothAlpha * (targetAutoDb - smAutoDb);

            const float inL = chL[i];
            const float inR = (chR != nullptr) ? chR[i] : inL;

            const float scL = useScHpf ? scHpf[0].process (inL) : inL;
            const float scR = (numCh > 1) ? (useScHpf ? scHpf[1].process (inR) : inR) : scL;

            const float detL = computeDetectorLevel (0, scL, cfg.mode, cfg.detect);
            const float detR = (numCh > 1) ? computeDetectorLevel (1, scR, cfg.mode, cfg.detect) : detL;

            const float linkedDet = std::max (detL, detR);
            const float effDetL   = detL + smLink * (linkedDet - detL);
            const float effDetR   = detR + smLink * (linkedDet - detR);

            // En stereo totalmente enlazado (caso habitual), calculamos log/exp una sola vez
            const bool fullyLinked = (numCh == 1 || smLink >= 0.999f);

            const float inDbL = comp_dsp::linearToDb (effDetL);
            const float grL   = stepChannelEnvelope (0, inDbL, cfg.mode, adaptiveRel,
                                                     attCoeff, relFastCoeff, relSlowCoeff,
                                                     memAttCoeff, memRelCoeff);

            float inDbR = inDbL;
            float grR   = grL;
            if (! fullyLinked)
            {
                inDbR = comp_dsp::linearToDb (effDetR);
                grR   = stepChannelEnvelope (1, inDbR, cfg.mode, adaptiveRel,
                                             attCoeff, relFastCoeff, relSlowCoeff,
                                             memAttCoeff, memRelCoeff);
            }
            else if (numCh > 1)
            {
                grEnvDb[1]   = grEnvDb[0];
                slowEnvDb[1] = slowEnvDb[0];
            }

            const float totalGainL = comp_dsp::dbToLinear (grL + smMakeupDb + smAutoDb);
            const float totalGainR = fullyLinked ? totalGainL : comp_dsp::dbToLinear (grR + smMakeupDb + smAutoDb);

            float wetL = inL * totalGainL;
            float wetR = inR * totalGainR;

            if (smWarmth > 0.002f || cfg.mode == CompressorMode::Opto || cfg.mode == CompressorMode::FET)
            {
                wetL = applyAnalogWarmth (0, wetL, cfg.mode, smWarmth);
                if (numCh > 1)
                    wetR = applyAnalogWarmth (1, wetR, cfg.mode, smWarmth);
            }

            float outL = inL * (1.0f - smMix) + wetL * smMix;
            float outR = inR * (1.0f - smMix) + wetR * smMix;

            if (useClip)
            {
                outL = comp_dsp::softClipCeiling (outL);
                outR = comp_dsp::softClipCeiling (outR);
            }

            chL[i] = outL;
            if (chR != nullptr)
                chR[i] = outR;

            const float instGr = (std::abs (grL) >= std::abs (grR)) ? grL : grR;
            if (std::abs (instGr) >= std::abs (peakMeterGr))
                peakMeterGr = instGr;

            const float instIn = std::max (inDbL, inDbR);
            if (instIn > peakMeterIn)
                peakMeterIn = instIn;
        }

        grDbAtomic.store (peakMeterGr, std::memory_order_relaxed);
        inDbAtomic.store (peakMeterIn, std::memory_order_relaxed);
    }

private:
    float computeDetectorLevel (int ch, float sc, CompressorMode mode, CompressorDetector detMode) noexcept
    {
        const float absSc = std::abs (sc);
        rmsSq[ch] = comp_dsp::flushDenormal (rmsSq[ch] + rmsAlpha * (sc * sc - rmsSq[ch]));

        if (mode == CompressorMode::Limiter)
            return peakHold[ch].process (absSc);

        if (mode == CompressorMode::Opto)
            return 0.85f * std::sqrt (rmsSq[ch]) + 0.15f * absSc;

        if (mode == CompressorMode::FET)
            return 0.80f * absSc + 0.20f * std::sqrt (rmsSq[ch]);

        switch (detMode)
        {
            case CompressorDetector::Peak:   return absSc;
            case CompressorDetector::RMS:    return std::sqrt (rmsSq[ch]);
            case CompressorDetector::Hybrid: return 0.55f * absSc + 0.45f * std::sqrt (rmsSq[ch]);
        }
        return absSc;
    }

    float stepChannelEnvelope (int ch, float inDb, CompressorMode mode, bool adaptiveRel,
                               float attCoeff, float relFastCoeff, float relSlowCoeff,
                               float memAttCoeff, float memRelCoeff) noexcept
    {
        const float targetGrDb = comp_dsp::computeTargetGrDb (inDb, mode, smThresh, smRatio, smKnee);

        const float memCoeff = (targetGrDb < slowEnvDb[ch]) ? memAttCoeff : memRelCoeff;
        slowEnvDb[ch] = comp_dsp::flushDenormal (slowEnvDb[ch] + memCoeff * (targetGrDb - slowEnvDb[ch]));

        float effRelCoeff = relFastCoeff;
        if (adaptiveRel)
        {
            const float mem = std::clamp (-slowEnvDb[ch] / 12.0f, 0.0f, 1.0f);
            effRelCoeff = relFastCoeff * (1.0f - 0.82f * mem) + relSlowCoeff * (0.82f * mem);
        }

        const float envCoeff = (targetGrDb < grEnvDb[ch]) ? attCoeff : effRelCoeff;
        grEnvDb[ch] = comp_dsp::flushDenormal (grEnvDb[ch] + envCoeff * (targetGrDb - grEnvDb[ch]));
        return grEnvDb[ch];
    }

    float applyAnalogWarmth (int ch, float x, CompressorMode mode, float warmth) noexcept
    {
        float modeBias = 0.0f;
        float asym     = 0.0f;
        if (mode == CompressorMode::Opto)
        {
            modeBias = 0.20f;
            asym     = 0.06f;
        }
        else if (mode == CompressorMode::FET)
        {
            modeBias = 0.30f;
            asym     = 0.09f;
        }
        else if (mode == CompressorMode::Glue)
        {
            modeBias = 0.15f;
            asym     = 0.03f;
        }

        const float amt = std::clamp (warmth + modeBias * (0.4f + 0.6f * warmth), 0.0f, 1.25f);
        if (amt <= 0.002f)
            return x;

        const float drv  = 1.0f + 1.15f * amt;
        const float norm = 1.0f / comp_dsp::fastTanh (drv);
        const float sat  = comp_dsp::fastTanh ((x + asym * amt * x * x) * drv) * norm;

        return (asym > 0.0f) ? dcBlocker[ch].process (sat) : sat;
    }

    CompressorParams::RawParams raw;

    float sampleRate  = 44100.0f;
    float smoothAlpha = 0.002f;
    float rmsAlpha    = 0.002f;

    float smThresh   = -18.0f;
    float smRatio    = 4.0f;
    float smKnee     = 6.0f;
    float smLink     = 1.0f;
    float smWarmth   = 0.15f;
    float smMix      = 1.0f;
    float smMakeupDb = 0.0f;
    float smAutoDb   = 0.0f;

    std::array<comp_dsp::OnePoleHpf, 2> scHpf;
    std::array<comp_dsp::DcBlocker, 2>  dcBlocker;
    std::array<comp_dsp::PeakHold, 2>   peakHold;

    std::array<float, 2> rmsSq     { 0.0f, 0.0f };
    std::array<float, 2> grEnvDb   { 0.0f, 0.0f };
    std::array<float, 2> slowEnvDb { 0.0f, 0.0f };

    std::atomic<float> grDbAtomic { 0.0f };
    std::atomic<float> inDbAtomic { -90.0f };
};