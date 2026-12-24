#pragma once

#include "EffectModule.h"
#include "StutterDsp.h"
#include "StutterParameters.h"

class StutterModule final : public IEffect
{
public:
    explicit StutterModule (juce::AudioProcessorValueTreeState& state) : apvts (state)
    {
        using namespace StutterParams;
        const char* ids[11] = { kOn, kMode, kRate, kGate, kSmooth, kStep, kSteps, kPitch, kDecay, kReverse, kMix };
        for (int i = 0; i < 11; ++i)
            raw[i] = apvts.getRawParameterValue (ids[i]);
        for (int i = 0; i < kMaxSteps; ++i)
        {
            levelRaw[i] = apvts.getRawParameterValue (levelId (i));
            cellRaw[i]  = apvts.getRawParameterValue (cellId (i));
        }
    }

    EffectId getId() const noexcept override { return EffectId::Stutter; }
    void prepare (double sr, int) override { sampleRate = sr; dsp.prepare (sr); freeBeat = 0.0; }
    void reset() override { dsp.reset(); }

    // Posicion del proyecto al inicio del bloque (hilo de audio)
    void setTransport (double ppq, bool playing) noexcept
    {
        hostBeat = ppq;
        hostPlaying = playing;
    }

    // Muestra del bloque en la que entra la primera tecla (-1 si no hay)
    void setKeyTrigger (int sample) noexcept { keyTrigger = sample; }

    void process (juce::AudioBuffer<float>& buffer, double bpm) noexcept override
    {
        const double tempo = (bpm >= 1.0 && bpm <= 999.0) ? bpm : 120.0;
        const int n = buffer.getNumSamples();
        const double beatInc = tempo / (60.0 * sampleRate);
        const bool keySync = apvts.getRawParameterValue (StutterParams::kSync)->load (std::memory_order_relaxed) < 0.5f;
        const int trigger = juce::jlimit (-1, n - 1, keyTrigger);
        keyTrigger = -1;

        // PLAY: posicion de Ableton. KEY: cuenta propia desde la ultima pulsacion
        const double beat = (! keySync && hostPlaying) ? hostBeat : freeBeat;
        freeBeat = (keySync && trigger >= 0) ? (double) (n - trigger) * beatInc
                                             : beat + (double) n * beatInc;

        auto value = [this] (int i) { return raw[i]->load (std::memory_order_relaxed); };

        if (value (0) <= 0.5f)
        {
            dsp.reset();
            return;
        }

        StutterDsp::Settings s;
        s.loopMode      = value (1) > 0.5f;
        s.sliceBeats    = StutterParams::getRateBeats ((int) value (2));
        s.gate          = value (3);
        s.smooth        = value (4);
        s.stepBeats     = StutterParams::getRateBeats ((int) value (5));
        s.steps         = (int) value (6);
        for (int i = 0; i < StutterParams::kMaxSteps; ++i)
        {
            s.level[(size_t) i] = levelRaw[i]->load (std::memory_order_relaxed);
            s.cell[(size_t) i]  = (int) std::lround (cellRaw[i]->load (std::memory_order_relaxed));
        }
        s.pitch         = (int) value (7);
        s.decay         = value (8);
        s.reverse       = value (9) > 0.5f;
        s.mix           = value (10);

        if (s.loopMode != lastLoopMode)
            dsp.reset();
        lastLoopMode = s.loopMode;

        auto* left = buffer.getWritePointer (0);
        auto* right = buffer.getWritePointer (1);

        if (keySync && trigger >= 0)
        {
            dsp.process (left, right, trigger, beat, tempo, s);
            dsp.restart();
            dsp.process (left + trigger, right + trigger, n - trigger, 0.0, tempo, s);
        }
        else
        {
            dsp.process (left, right, n, beat, tempo, s);
        }
    }

private:
    juce::AudioProcessorValueTreeState& apvts;
    StutterDsp dsp;
    int keyTrigger = -1;
    std::atomic<float>* raw[11] {};
    std::atomic<float>* levelRaw[StutterParams::kMaxSteps] {};
    std::atomic<float>* cellRaw[StutterParams::kMaxSteps] {};
    double sampleRate = 44100.0, freeBeat = 0.0, hostBeat = 0.0;
    bool hostPlaying = false, lastLoopMode = false;
};
