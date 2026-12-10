#pragma once

#include "EffectModule.h"
#include "EqEngine.h"

// Adaptador que mete el Equalizer en la cadena de efectos (la cadena puede colocarlo en cualquier posicion).
class EqModule final : public IEffect
{
public:
    explicit EqModule (juce::AudioProcessorValueTreeState& apvts) : engine (apvts) {}

    EffectId getId() const noexcept override { return EffectId::Equalizer; }
    void prepare (double sampleRate, int maxBlockSize) override { engine.prepare (sampleRate, maxBlockSize); }
    void reset() override { engine.reset(); }
    void process (juce::AudioBuffer<float>& buffer, double) noexcept override { engine.process (buffer); }

    EqEngine& getEngine() noexcept { return engine; }

private:
    EqEngine engine;
};
