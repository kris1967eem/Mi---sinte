#pragma once

#include <atomic>

#include "CompressorEngine.h"
#include "EffectModule.h"

// ============================================================================
//  CompressorModule
//  Adaptador del CompressorEngine a la interfaz comun IEffect de EffectChain.
//  Solo cabecera.
// ============================================================================
class CompressorModule final : public IEffect
{
public:
    explicit CompressorModule (juce::AudioProcessorValueTreeState& apvts)
        : engine (apvts)
    {
    }

    EffectId getId() const noexcept override { return EffectId::Compressor; }

    void prepare (double sampleRate, int maxBlockSize) override
    {
        engine.prepare (sampleRate, maxBlockSize);
    }

    void reset() override { engine.reset(); }

    void process (juce::AudioBuffer<float>& buffer, double bpm) noexcept override
    {
        engine.process (buffer, bpm);
    }

    const std::atomic<float>* getGainReductionPtr() const noexcept { return engine.getGainReductionPtr(); }
    const std::atomic<float>* getInputLevelPtr() const noexcept    { return engine.getInputLevelPtr(); }

private:
    CompressorEngine engine;
};