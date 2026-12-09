#pragma once

#include "DistortionEngine.h"
#include "EffectModule.h"

// Adaptador que mete la Distorsion en la cadena de efectos (la cadena puede colocarla en cualquier posicion).
class DistortionModule final : public IEffect
{
public:
    explicit DistortionModule (juce::AudioProcessorValueTreeState& apvts) : engine (apvts) {}

    EffectId getId() const noexcept override { return EffectId::Distortion; }
    void prepare (double sampleRate, int maxBlockSize) override { engine.prepare (sampleRate, maxBlockSize); }
    void reset() override { engine.reset(); }
    void process (juce::AudioBuffer<float>& buffer, double) noexcept override { engine.process (buffer); }

    DistortionEngine& getEngine() noexcept { return engine; }

private:
    DistortionEngine engine;
};
