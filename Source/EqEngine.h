#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "EqDsp.h"
#include "EqParameters.h"

// ============================================================================
//  EqEngine
//  Gestor del modulo Equalizer. Procesa el bus estereo "in place" (lo llama la cadena de efectos).
//  Cada bloque lee los parametros del APVTS y se los pasa al nucleo (eq::Processor), que se encarga de todo:
//  suavizado, bandas, Mid/Side, calidad 1x/2x, MIX con el seco alineado y ON/OFF con rampa.
//  CPU: Equalizer Off no procesa nada; una banda a 0 dB tampoco. Una unica instancia en el bus global.
// ============================================================================
class EqEngine
{
public:
    explicit EqEngine (juce::AudioProcessorValueTreeState& apvts) : raw (apvts) {}

    void prepare (double sampleRate, int /*maxBlockSize*/) { processor.prepare (sampleRate); }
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
    EqParams::RawParams raw;
    eq::Processor processor;
};
