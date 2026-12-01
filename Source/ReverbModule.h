#pragma once

#include "EffectModule.h"
#include "ReverbEngine.h"

// Adaptador que mete la Reverb en la cadena de efectos (la cadena puede colocarla en cualquier posicion).
class ReverbModule final : public IEffect
{
public:
    explicit ReverbModule (juce::AudioProcessorValueTreeState& apvts) : engine (apvts) {}

    EffectId getId() const noexcept override { return EffectId::Reverb; }
    void prepare (double sampleRate, int maxBlockSize) override { engine.prepare (sampleRate, maxBlockSize); }
    void reset() override { engine.reset(); }
    void process (juce::AudioBuffer<float>& buffer, double) noexcept override { engine.process (buffer); }

    ReverbEngine& getEngine() noexcept { return engine; }

private:
    ReverbEngine engine;
};
