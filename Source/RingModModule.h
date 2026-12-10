#pragma once

#include "EffectModule.h"
#include "RingModEngine.h"

// Adaptador que integra el Ring Modulator en la cadena de efectos EffectChain.
class RingModModule final : public IEffect
{
public:
    explicit RingModModule (juce::AudioProcessorValueTreeState& apvts) : engine (apvts) {}

    EffectId getId() const noexcept override { return EffectId::RingMod; }
    void prepare (double sampleRate, int maxBlockSize) override { engine.prepare (sampleRate, maxBlockSize); }
    void reset() override { engine.reset(); }
    void process (juce::AudioBuffer<float>& buffer, double bpm) noexcept override { engine.process (buffer, bpm); }

    void setLastNotePtr (const std::atomic<float>* notePtr) noexcept { engine.setLastNotePtr (notePtr); }
    RingModEngine& getEngine() noexcept { return engine; }

private:
    RingModEngine engine;
};