#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "DelayParameters.h"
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

    inline juce::StringArray getParameterIds (EffectId effect)
    {
        switch (effect)
        {
            case EffectId::Delay:       return getDelayIds();
            case EffectId::Distortion:
            case EffectId::Equalizer:
            case EffectId::Chorus:
            case EffectId::Phaser:
            case EffectId::Flanger:
            case EffectId::RingMod:
            case EffectId::Reverb:
            case EffectId::Compressor:  break;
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
