#pragma once

#include "ChorusEngine.h"
#include "EffectModule.h"

// Adaptador que integra el Chorus en la cadena de efectos EffectChain.
class ChorusModule final : public IEffect
{
public:
    explicit ChorusModule (juce::AudioProcessorValueTreeState& apvts) : engine (apvts) {}

    EffectId getId() const noexcept override { return EffectId::Chorus; }
    void prepare (double sampleRate, int maxBlockSize) override { engine.prepare (sampleRate, maxBlockSize); }
    void reset() override { engine.reset(); }
    void process (juce::AudioBuffer<float>& buffer, double bpm) noexcept override { engine.process (buffer, bpm); }

    ChorusEngine& getEngine() noexcept { return engine; }

private:
    ChorusEngine engine;
};
