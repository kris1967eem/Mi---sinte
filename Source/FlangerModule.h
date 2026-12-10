#pragma once

#include "EffectModule.h"
#include "FlangerEngine.h"

// Adaptador que integra el Flanger en la cadena de efectos EffectChain.
class FlangerModule final : public IEffect
{
public:
    explicit FlangerModule (juce::AudioProcessorValueTreeState& apvts) : engine (apvts) {}

    EffectId getId() const noexcept override { return EffectId::Flanger; }
    void prepare (double sampleRate, int maxBlockSize) override { engine.prepare (sampleRate, maxBlockSize); }
    void reset() override { engine.reset(); }
    void process (juce::AudioBuffer<float>& buffer, double bpm) noexcept override { engine.process (buffer, bpm); }

    FlangerEngine& getEngine() noexcept { return engine; }

private:
    FlangerEngine engine;
};
