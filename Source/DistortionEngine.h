#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "DistortionDsp.h"
#include "DistortionParameters.h"

// ============================================================================
//  DistortionEngine
//  Gestor del modulo Distortion. Procesa el bus estereo "in place" (lo llama la cadena de efectos).
//  Cada bloque lee los parametros del APVTS y se los pasa al nucleo (distortion::Processor), que hace todo:
//  tipos, sobremuestreo + ADAA, MIX con el seco alineado, ON/OFF con rampa y crossfade al cambiar tipo o calidad.
//
//  CPU: Distortion Off (o MIX = 0) no procesa nada. Una unica instancia en el bus global. Sin reservas de memoria.
// ============================================================================
class DistortionEngine
{
public:
    explicit DistortionEngine (juce::AudioProcessorValueTreeState& apvts) : raw (apvts) {}

    void prepare (double sampleRate, int /*maxBlockSize*/)
    {
        processor.prepare (sampleRate);
    }

    void reset() { processor.reset(); }

    bool isIdle() const noexcept { return processor.isIdle(); }

    void process (juce::AudioBuffer<float>& buffer) noexcept
    {
        if (buffer.getNumChannels() < 2 || buffer.getNumSamples() <= 0)
            return;

        juce::ScopedNoDenormals noDenormals;

        processor.setSettings (raw.read());
        processor.process (buffer.getWritePointer (0), buffer.getWritePointer (1), buffer.getNumSamples());
    }

private:
    DistortionParams::RawParams raw;
    distortion::Processor processor;
};
