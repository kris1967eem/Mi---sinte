#pragma once

#include "ReverbParameters.h"

// Interfaz comun de los motores de reverb. Cada motor produce SOLO la senal humeda (100 % wet),
// ya sin pre-delay (lo aplica el ReverbEngine) y sin Width/Output/Mix (tambien los aplica el motor).
class IReverbAlgorithm
{
public:
    virtual ~IReverbAlgorithm() = default;

    virtual void prepare (double sampleRate, int maxBlockSize) = 0;   // reserva toda la memoria
    virtual void reset() = 0;                                         // vacia las colas
    virtual void setAlgorithm (ReverbAlgo) {}                          // solo el motor FDN lo usa
    virtual void setParameters (const ReverbSettings& settings) = 0;
    virtual void process (const float* inL, const float* inR, float* outL, float* outR, int numSamples) noexcept = 0;
};
