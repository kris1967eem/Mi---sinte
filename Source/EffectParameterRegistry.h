#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "DelayParameters.h"
#include "ReverbParameters.h"
#include "EffectModule.h"

namespace EffectParams
{
    inline juce::StringArray getDelayIds()
    {
        juce::StringArray ids;

        // Parametros que no son float
        for (auto* id : { DelayParams::kOn, DelayParams::kMode, DelayParams::kLink,
                          DelayParams::kSyncL, DelayParams::kSyncR, DelayParams::kDivL, DelayParams::kDivR,
                          DelayParams::kModifierL, DelayParams::kModifierR,
                          DelayParams::kPingPongMonoSum, DelayParams::kFilterMode })
            ids.add (id);

        // Todos los float (los modulables, incluido kReversePitch)
        for (int i = 0; i < kNumDelayModTargets; ++i)
            ids.add (DelayParams::kDelayFloatParams[i].id);

        return ids;
    }

    inline juce::StringArray getReverbIds()
    {
        juce::StringArray ids;
        for (auto* id : { ReverbParams::kOn, ReverbParams::kAlgo, ReverbParams::kPreDelay, ReverbParams::kDecay,
                          ReverbParams::kDamping, ReverbParams::kDiffusion, ReverbParams::kWidth, ReverbParams::kMix,
                          ReverbParams::kOutput, ReverbParams::kGateThreshold, ReverbParams::kGateHold,
                          ReverbParams::kGateRelease, ReverbParams::kShimSize, ReverbParams::kShimPitch,
                          ReverbParams::kShimCutoff, ReverbParams::kShimReso,
                          ReverbParams::kGrainSize, ReverbParams::kGrainDist, ReverbParams::kGrainPitch,
                          ReverbParams::kGrainPos, ReverbParams::kGrainStretch, ReverbParams::kGrainScatter,
                          ReverbParams::kGrainTail, ReverbParams::kGrainFreeze, ReverbParams::kGFiltType,
                          ReverbParams::kGFiltCutoff, ReverbParams::kGFiltReso, ReverbParams::kGFiltSat })
            ids.add (id);
        return ids;
    }

    inline juce::StringArray getParameterIds (EffectId effect)
    {
        switch (effect)
        {
            case EffectId::Delay:       return getDelayIds();
            case EffectId::Reverb:      return getReverbIds();
            case EffectId::Distortion:
            case EffectId::Equalizer:
            case EffectId::Chorus:
            case EffectId::Phaser:
            case EffectId::Flanger:
            case EffectId::RingMod:
            case EffectId::Compressor:  break;   // aun no implementados: sin parametros
        }

        return {};
    }

    inline juce::StringArray getAllEffectParameterIds()
    {
        juce::StringArray all;
        for (int i = 0; i < kNumEffects; ++i)
            all.addArray (getParameterIds ((EffectId) i));
        return all;
    }
}
