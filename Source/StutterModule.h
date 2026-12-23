#pragma once

#include "EffectModule.h"
#include "StutterDsp.h"
#include "StutterParameters.h"

class StutterModule final : public IEffect
{
public:
    explicit StutterModule (juce::AudioProcessorValueTreeState& apvts)
    {
        using namespace StutterParams;
        const char* ids[11] = { kOn, kMode, kRate, kGate, kSmooth, kInterval, kRepeats, kPitch, kDecay, kReverse, kMix };
        for (int i = 0; i < 11; ++i)
            raw[i] = apvts.getRawParameterValue (ids[i]);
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

    void process (juce::AudioBuffer<float>& buffer, double bpm) noexcept override
    {
        const double tempo = (bpm >= 1.0 && bpm <= 999.0) ? bpm : 120.0;
        const int n = buffer.getNumSamples();
        const double beat = hostPlaying ? hostBeat : freeBeat;
        freeBeat = beat + (double) n * tempo / (60.0 * sampleRate);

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
        s.intervalBeats = StutterParams::getIntervalBeats ((int) value (5));
        s.repeats       = (int) value (6);
        s.pitch         = (int) value (7);
        s.decay         = value (8);
        s.reverse       = value (9) > 0.5f;
        s.mix           = value (10);

        if (s.loopMode != lastLoopMode)
            dsp.reset();
        lastLoopMode = s.loopMode;

        dsp.process (buffer.getWritePointer (0), buffer.getWritePointer (1), n, beat, tempo, s);
    }

private:
    StutterDsp dsp;
    std::atomic<float>* raw[11] {};
    double sampleRate = 44100.0, freeBeat = 0.0, hostBeat = 0.0;
    bool hostPlaying = false, lastLoopMode = false;
};
