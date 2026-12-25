#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <memory>
#include <vector>

#include "FdnReverb.h"
#include "IReverbAlgorithm.h"
#include "PlateReverb.h"
#include "ReverbDsp.h"
#include "ReverbParameters.h"
#include "SpringReverb.h"
#include "ReverseReverb.h"

// ============================================================================
//  ReverbEngine
//  Gestor del modulo Reverb. Procesa el bus estereo "in place" (lo llama la cadena de efectos).
//
//  Cada bloque:
//    1. Lee los parametros del APVTS (ReverbSettings).
//    2. Pre-delay estereo (un unico par de lineas, comun a todos los algoritmos).
//    3. Procesa SOLO el algoritmo activo (y el anterior mientras dura el crossfade de 20 ms al cambiar).
//    4. Gate Reverb: puerta sobre la cola (Threshold / Hold / Release) controlada por el nivel de la entrada.
//    5. Width (Mid/Side), Output y Dry/Wet con rampas de 20 ms.
//
//  Motores: dos instancias FDN (Room, Hall, Chamber, Cathedral, Ambience, Gate, Shimmer, Clouds; se alternan
//  para poder hacer crossfade entre dos algoritmos FDN), una Plate y una Spring.
//
//  CPU: una unica instancia en el bus global; Reverb Off no procesa nada; con la entrada en silencio y la cola
//  extinguida (< -90 dB) el motor duerme; con Mix = 0 tampoco procesa. Memoria reservada en prepare().
// ============================================================================
class ReverbEngine
{
public:
    explicit ReverbEngine (juce::AudioProcessorValueTreeState& apvtsToUse)
    {
        auto get = [&apvtsToUse] (const char* id)
        {
            auto* p = apvtsToUse.getRawParameterValue (id);
            jassert (p != nullptr);
            return p;
        };

        pOn   = get (ReverbParams::kOn);
        pAlgo = get (ReverbParams::kAlgo);
        pPreDelay = get (ReverbParams::kPreDelay);   pDecay = get (ReverbParams::kDecay);
        pDamping = get (ReverbParams::kDamping);     pDiffusion = get (ReverbParams::kDiffusion);
        pWidth = get (ReverbParams::kWidth);         pMix = get (ReverbParams::kMix);
        pOutput = get (ReverbParams::kOutput);
        pGateThreshold = get (ReverbParams::kGateThreshold);
        pGateHold = get (ReverbParams::kGateHold);
        pGateRelease = get (ReverbParams::kGateRelease);
        pShimSize = get (ReverbParams::kShimSize);   pShimPitch = get (ReverbParams::kShimPitch);
        pShimCutoff = get (ReverbParams::kShimCutoff); pShimReso = get (ReverbParams::kShimReso);
        pGrainSize = get (ReverbParams::kGrainSize);     pGrainDist = get (ReverbParams::kGrainDist);
        pGrainPitch = get (ReverbParams::kGrainPitch);   pGrainPos = get (ReverbParams::kGrainPos);
        pGrainStretch = get (ReverbParams::kGrainStretch); pGrainScatter = get (ReverbParams::kGrainScatter);
        pGrainTail = get (ReverbParams::kGrainTail);     pGrainFreeze = get (ReverbParams::kGrainFreeze);
        pGFiltType = get (ReverbParams::kGFiltType);     pGFiltCutoff = get (ReverbParams::kGFiltCutoff);
        pGFiltReso = get (ReverbParams::kGFiltReso);     pGFiltSat = get (ReverbParams::kGFiltSat);

        engines[kFdnA]   = std::make_unique<FdnReverb>();
        engines[kFdnB]   = std::make_unique<FdnReverb>();
        engines[kPlate]  = std::make_unique<PlateReverb>();
        engines[kSpring] = std::make_unique<SpringReverb>();
        engines[kReverse] = std::make_unique<ReverseReverb>();
    }

    // Reserva toda la memoria. Llamar desde prepareToPlay().
    void prepare (double newSampleRate, int maxBlockSize)
    {
        sampleRate = newSampleRate;
        maxBlock = std::max (maxBlockSize, 1);

        for (auto& e : engines)
            e->prepare (sampleRate, maxBlock);

        for (auto* v : { &dryL, &dryR, &preL, &preR, &wetCurL, &wetCurR, &wetPrevL, &wetPrevR })
            v->assign ((size_t) maxBlock, 0.0f);

        for (auto& d : preDelay)
            d.prepare ((int) std::ceil (sampleRate * 0.26));

        fadeStep = 1.0f / (float) std::max (1, (int) std::lround (0.02 * sampleRate));
        enableSm.reset (sampleRate, 0.02);
        mixSm.reset (sampleRate, 0.02);
        outputSm.reset (sampleRate, 0.02);
        widthSm.reset (sampleRate, 0.02);

        gateAttackStep = 1.0f / std::max (1.0f, (float) (0.001 * sampleRate));
        envRelease = (float) std::exp (-1.0 / (0.005 * sampleRate));
        preCoef = 1.0f - std::exp (-1.0f / (0.05f * (float) sampleRate));

        reset();
    }

    void reset()
    {
        for (auto& e : engines)
            e->reset();
        for (auto& d : preDelay)
            d.reset();

        fading = false;
        fadePosition = 0.0f;
        active = false;
        asleep = false;
        awake = false;
        mixIdle = false;
        silentSamples = 0;
        gateGain = 0.0f;
        gateEnv = 0.0f;
        gateHold = 0;
        activeAlgo = currentAlgo();
        activeSlot = slotFor (activeAlgo, kFdnB);   // empieza en la instancia A
        previousSlot = activeSlot;

        enableSm.setCurrentAndTargetValue (pOn->load() > 0.5f ? 1.0f : 0.0f);
        mixSm.setCurrentAndTargetValue (std::clamp (pMix->load(), 0.0f, 1.0f));
        outputSm.setCurrentAndTargetValue (dbToGain (pOutput->load()));
        widthSm.setCurrentAndTargetValue (std::clamp (pWidth->load(), 0.0f, 1.5f));
        preDelayNow = std::clamp (pPreDelay->load(), 0.0f, 250.0f) * 0.001f * (float) sampleRate;
    }

    bool isIdle() const noexcept { return asleep || mixIdle; }
    bool isCrossfading() const noexcept { return fading; }
    ReverbAlgo getActiveAlgo() const noexcept { return activeAlgo; }
    void setIdleSleepEnabled (bool shouldBeEnabled) noexcept { sleepEnabled = shouldBeEnabled; }

    // Procesa un buffer estereo in place
    void process (juce::AudioBuffer<float>& buffer) noexcept
    {
        if (buffer.getNumChannels() < 2 || dryL.empty())
            return;

        juce::ScopedNoDenormals noDenormals;

        float* left = buffer.getWritePointer (0);
        float* right = buffer.getWritePointer (1);
        const int total = buffer.getNumSamples();

        int pos = 0;
        while (pos < total)
        {
            const int n = std::min (maxBlock, total - pos);
            processSubBlock (left + pos, right + pos, n);
            pos += n;
        }
    }

private:
    static constexpr int kFdnA = 0, kFdnB = 1, kPlate = 2, kSpring = 3, kReverse = 4;
    static constexpr float kSilence = 3.0e-5f;   // -90 dBFS

    static float dbToGain (float db) noexcept { return std::pow (10.0f, db * 0.05f); }

    ReverbAlgo currentAlgo() const noexcept
    {
        return (ReverbAlgo) std::clamp ((int) pAlgo->load(), 0, kNumReverbAlgos - 1);
    }

    // Instancia que corresponde a un algoritmo (las FDN alternan para poder hacer crossfade)
    static int slotFor (ReverbAlgo a, int currentSlot) noexcept
    {
        if (a == ReverbAlgo::Plate)  return kPlate;
        if (a == ReverbAlgo::Spring) return kSpring;
        if (a == ReverbAlgo::Reverse) return kReverse;
        return currentSlot == kFdnA ? kFdnB : kFdnA;
    }

    ReverbSettings readSettings() const noexcept
    {
        ReverbSettings s;
        s.algo       = currentAlgo();
        s.preDelayMs = std::clamp (pPreDelay->load(), 0.0f, 250.0f);
        s.decayNorm  = std::clamp (pDecay->load(), 0.0f, 1.0f);
        s.damping    = std::clamp (pDamping->load(), 0.0f, 1.0f);
        s.diffusion  = std::clamp (pDiffusion->load(), 0.0f, 1.0f);
        s.width      = std::clamp (pWidth->load(), 0.0f, 1.5f);
        s.mix        = std::clamp (pMix->load(), 0.0f, 1.0f);
        s.outputDb   = std::clamp (pOutput->load(), -12.0f, 12.0f);
        s.gateThresholdDb = std::clamp (pGateThreshold->load(), -60.0f, 0.0f);
        s.gateHoldMs      = std::clamp (pGateHold->load(), 0.0f, 500.0f);
        s.gateReleaseMs   = std::clamp (pGateRelease->load(), 5.0f, 1000.0f);
        s.shimSize   = std::clamp (pShimSize->load(), 0.0f, 1.0f);
        s.shimPitch  = std::clamp (pShimPitch->load(), -24.0f, 24.0f);
        s.shimCutoff = std::clamp (pShimCutoff->load(), 200.0f, 20000.0f);
        s.shimReso   = std::clamp (pShimReso->load(), 0.0f, 1.0f);
        s.grainSizeMs   = std::clamp (pGrainSize->load(), 10.0f, 1000.0f);
        s.grainDistance = std::clamp (pGrainDist->load(), 0.0f, 1.0f);
        s.grainPitch    = std::clamp (pGrainPitch->load(), -24.0f, 24.0f);
        s.grainPosition = std::clamp (pGrainPos->load(), 0.0f, 1.0f);
        s.grainStretch  = std::clamp (pGrainStretch->load(), 0.0f, 1.0f);
        s.grainScatter  = std::clamp (pGrainScatter->load(), 0.0f, 1.0f);
        s.grainTail     = std::clamp (pGrainTail->load(), 0.0f, 1.0f);
        s.grainFreeze   = pGrainFreeze->load() > 0.5f;
        s.gfType   = std::clamp ((int) pGFiltType->load(), 0, ReverbParams::kNumGrainFilters - 1);
        s.gfCutoff = std::clamp (pGFiltCutoff->load(), 40.0f, 20000.0f);
        s.gfReso   = std::clamp (pGFiltReso->load(), 0.0f, 1.0f);
        s.gfSat    = std::clamp (pGFiltSat->load(), 0.0f, 1.0f);
        return s;
    }

    void sleepAll() noexcept
    {
        for (auto& e : engines)
            e->reset();
        for (auto& d : preDelay)
            d.reset();

        fading = false;
        awake = false;
    }

    void processSubBlock (float* left, float* right, int n) noexcept
    {
        const bool on = pOn->load() > 0.5f;
        enableSm.setTargetValue (on ? 1.0f : 0.0f);

        // Apagado del todo: no se procesa nada (y se vacian las colas una sola vez)
        if (! on && ! enableSm.isSmoothing() && enableSm.getCurrentValue() <= 0.0f)
        {
            if (active)
            {
                sleepAll();
                active = false;
            }

            asleep = false;
            mixIdle = false;
            silentSamples = 0;
            return;
        }

        const auto settings = readSettings();

        mixSm.setTargetValue (settings.mix);

        float inputPeak = 0.0f;
        for (int i = 0; i < n; ++i)
            inputPeak = std::max (inputPeak, std::max (std::abs (left[i]), std::abs (right[i])));

        // MIX a 0 ya estabilizado: no hay nada que oir de la reverb -> no se procesa
        const bool mixOff = settings.mix < 0.0001f && ! mixSm.isSmoothing() && mixSm.getCurrentValue() < 0.0001f;
        mixIdle = mixOff;

        if (mixOff)
        {
            if (awake)
                sleepAll();

            if (settings.algo != activeAlgo)
                active = false;     // al volver a sonar empieza el algoritmo nuevo desde cero

            silentSamples = 0;
            return;
        }

        // Dormido: sin entrada nueva no hay nada que procesar
        if (asleep)
        {
            if (inputPeak < kSilence)
            {
                if (settings.algo != activeAlgo)
                    active = false;

                for (int i = 0; i < n; ++i)
                {
                    const float amount = mixSm.getNextValue() * enableSm.getNextValue();
                    left[i]  *= (1.0f - amount);
                    right[i] *= (1.0f - amount);
                }
                return;
            }

            asleep = false;
            silentSamples = 0;
        }

        if (! active)
        {
            beginAlgorithm (settings.algo);
            active = true;
        }
        else if (! fading && settings.algo != activeAlgo)
        {
            // Crossfade de 20 ms: el algoritmo nuevo arranca desde silencio en otra instancia;
            // el anterior conserva sus parametros hasta que termine el fundido
            previousSlot = activeSlot;
            oldSettings = lastSettings;
            beginAlgorithm (settings.algo);
            fading = true;
            fadePosition = 0.0f;
        }

        awake = true;

        engines[(size_t) activeSlot]->setParameters (settings);
        if (fading)
            engines[(size_t) previousSlot]->setParameters (oldSettings);

        lastSettings = settings;

        // ---- Pre-delay estereo ----
        std::copy (left, left + n, dryL.begin());
        std::copy (right, right + n, dryR.begin());

        const float preTarget = settings.preDelayMs * 0.001f * (float) sampleRate;
        for (int i = 0; i < n; ++i)
        {
            preDelayNow += preCoef * (preTarget - preDelayNow);

            preDelay[0].write (dryL[(size_t) i]);
            preDelay[1].write (dryR[(size_t) i]);

            if (preDelayNow < 2.0f)
            {
                preL[(size_t) i] = dryL[(size_t) i];
                preR[(size_t) i] = dryR[(size_t) i];
            }
            else
            {
                preL[(size_t) i] = preDelay[0].readFrac (preDelayNow);
                preR[(size_t) i] = preDelay[1].readFrac (preDelayNow);
            }
        }

        engines[(size_t) activeSlot]->process (preL.data(), preR.data(), wetCurL.data(), wetCurR.data(), n);
        if (fading)
            engines[(size_t) previousSlot]->process (preL.data(), preR.data(), wetPrevL.data(), wetPrevR.data(), n);

        // ---- Gate Reverb: la puerta se abre con la entrada y corta la cola al cerrarse ----
        const bool gateActive = (activeAlgo == ReverbAlgo::Gate);
        const float gateThreshold = std::pow (10.0f, settings.gateThresholdDb * 0.05f);
        const int gateHoldSamples = (int) std::lround (settings.gateHoldMs * 0.001f * (float) sampleRate);
        const float gateReleaseStep = 1.0f / std::max (1.0f, settings.gateReleaseMs * 0.001f * (float) sampleRate);

        outputSm.setTargetValue (dbToGain (settings.outputDb));

        widthSm.setTargetValue (std::clamp (settings.width, 0.0f, 1.5f));

        bool fadeFinished = false;
        float wetPeak = 0.0f;

        for (int i = 0; i < n; ++i)
        {
            float wl = wetCurL[(size_t) i];
            float wr = wetCurR[(size_t) i];

            if (fading)
            {
                const float gNew = std::sin (1.5707963f * fadePosition);
                const float gOld = std::cos (1.5707963f * fadePosition);
                wl = gNew * wl + gOld * wetPrevL[(size_t) i];
                wr = gNew * wr + gOld * wetPrevR[(size_t) i];

                fadePosition += fadeStep;
                if (fadePosition >= 1.0f)
                {
                    fading = false;
                    fadeFinished = true;
                }
            }

            // Puerta (sobre el nivel de la entrada, antes del pre-delay)
            if (gateActive)
            {
                const float level = std::max (std::abs (dryL[(size_t) i]), std::abs (dryR[(size_t) i]));
                gateEnv = std::max (level, gateEnv * envRelease);

                bool open = false;
                if (gateEnv > gateThreshold)
                {
                    gateHold = gateHoldSamples;
                    open = true;
                }
                else if (gateHold > 0)
                {
                    --gateHold;
                    open = true;
                }

                if (open)
                    gateGain = std::min (1.0f, gateGain + gateAttackStep);
                else
                    gateGain = std::max (0.0f, gateGain - gateReleaseStep);

                wl *= gateGain;
                wr *= gateGain;
            }

            // Width (Mid/Side) y Output sobre la senal humeda
            const float width = widthSm.getNextValue();
            const float outGain = outputSm.getNextValue();
            const float mid = 0.5f * (wl + wr);
            const float side = 0.5f * (wl - wr) * width;
            wl = (mid + side) * outGain;
            wr = (mid - side) * outGain;

            wetPeak = std::max (wetPeak, std::max (std::abs (wl), std::abs (wr)));

            const float amount = mixSm.getNextValue() * enableSm.getNextValue();
            left[i]  = dryL[(size_t) i] * (1.0f - amount) + wl * amount;
            right[i] = dryR[(size_t) i] * (1.0f - amount) + wr * amount;
        }

        if (fadeFinished)
            engines[(size_t) previousSlot]->reset();

        // Dormir en silencio: entrada y cola por debajo de -90 dB durante mas de 1 s + pre-delay
        if (sleepEnabled && ! fading && inputPeak < kSilence && wetPeak < kSilence)
        {
            silentSamples += n;
            const double windowSeconds = 1.0 + (double) settings.preDelayMs * 0.001;

            if ((double) silentSamples >= windowSeconds * sampleRate)
            {
                sleepAll();
                asleep = true;
                silentSamples = 0;
            }
        }
        else
        {
            silentSamples = 0;
        }
    }

    // Elige la instancia del algoritmo y la deja lista (vacia) para empezar
    void beginAlgorithm (ReverbAlgo algo) noexcept
    {
        activeAlgo = algo;
        activeSlot = slotFor (algo, activeSlot);
        engines[(size_t) activeSlot]->setAlgorithm (algo);
        engines[(size_t) activeSlot]->reset();
    }

    // Parametros del APVTS
    std::atomic<float> *pOn = nullptr, *pAlgo = nullptr;
    std::atomic<float> *pPreDelay = nullptr, *pDecay = nullptr, *pDamping = nullptr, *pDiffusion = nullptr;
    std::atomic<float> *pWidth = nullptr, *pMix = nullptr, *pOutput = nullptr;
    std::atomic<float> *pGateThreshold = nullptr, *pGateHold = nullptr, *pGateRelease = nullptr;
    std::atomic<float> *pShimSize = nullptr, *pShimPitch = nullptr, *pShimCutoff = nullptr, *pShimReso = nullptr;
    std::atomic<float> *pGrainSize = nullptr, *pGrainDist = nullptr, *pGrainPitch = nullptr, *pGrainPos = nullptr;
    std::atomic<float> *pGrainStretch = nullptr, *pGrainScatter = nullptr, *pGrainTail = nullptr, *pGrainFreeze = nullptr;
    std::atomic<float> *pGFiltType = nullptr, *pGFiltCutoff = nullptr, *pGFiltReso = nullptr, *pGFiltSat = nullptr;

    std::array<std::unique_ptr<IReverbAlgorithm>, 5> engines;
    ReverbDsp::Delay preDelay[2];
    std::vector<float> dryL, dryR, preL, preR, wetCurL, wetCurR, wetPrevL, wetPrevR;

    using Smoothed = juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>;
    Smoothed enableSm, mixSm, outputSm, widthSm;

    double sampleRate = 44100.0;
    int maxBlock = 512;

    ReverbSettings lastSettings, oldSettings;
    ReverbAlgo activeAlgo = ReverbAlgo::Hall;
    int activeSlot = kFdnA, previousSlot = kFdnA;
    bool active = false, asleep = false, awake = false, mixIdle = false, sleepEnabled = true, fading = false;
    std::int64_t silentSamples = 0;
    float fadePosition = 0.0f, fadeStep = 0.001f;

    float preDelayNow = 0.0f, preCoef = 0.001f;
    float gateGain = 0.0f, gateEnv = 0.0f, gateAttackStep = 0.02f, envRelease = 0.99f;
    int gateHold = 0;
};
