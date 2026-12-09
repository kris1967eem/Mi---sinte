#pragma once

#include "EffectModule.h"
#include "PhaserEngine.h"

// Adaptador que integra el Phaser en la cadena de efectos EffectChain.
class PhaserModule final : public IEffect
{
public:
    explicit PhaserModule (juce::AudioProcessorValueTreeState& apvts) : engine (apvts) {}

    EffectId getId() const noexcept override { return EffectId::Phaser; }
    void prepare (double sampleRate, int maxBlockSize) override { engine.prepare (sampleRate, maxBlockSize); }
    void reset() override { engine.reset(); }
    void process (juce::AudioBuffer<float>& buffer, double bpm) noexcept override { engine.process (buffer, bpm); }

    PhaserEngine& getEngine() noexcept { return engine; }

private:
    PhaserEngine engine;
};
