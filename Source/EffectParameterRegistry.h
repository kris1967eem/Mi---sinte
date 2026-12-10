#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "ChorusParameters.h"
#include "DelayParameters.h"
#include "DistortionParameters.h"
#include "FlangerParameters.h"
#include "PhaserParameters.h"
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

    inline juce::StringArray getDistortionIds()
    {
        return { DistortionParams::kOn, DistortionParams::kType, DistortionParams::kQuality, DistortionParams::kAuto,
                 DistortionParams::kDrive, DistortionParams::kBias, DistortionParams::kShape, DistortionParams::kTight,
                 DistortionParams::kTone, DistortionParams::kMix, DistortionParams::kOutput,
                 DistortionParams::kBits, DistortionParams::kRate };
    }

    inline juce::StringArray getChorusIds()
    {
        return { ChorusParams::kOn, ChorusParams::kMode, ChorusParams::kSync, ChorusParams::kDiv,
                 ChorusParams::kShape, ChorusParams::kRate, ChorusParams::kDepth, ChorusParams::kDelay,
                 ChorusParams::kFeedback, ChorusParams::kSpread, ChorusParams::kLowCut, ChorusParams::kHighCut,
                 ChorusParams::kWarmth, ChorusParams::kMix, ChorusParams::kOutput };
    }

    inline juce::StringArray getPhaserIds()
    {
        return { PhaserParams::kOn, PhaserParams::kMode, PhaserParams::kStages, PhaserParams::kSync,
                 PhaserParams::kDiv, PhaserParams::kShape, PhaserParams::kInvert, PhaserParams::kRate,
                 PhaserParams::kDepth, PhaserParams::kCenter, PhaserParams::kFeedback, PhaserParams::kSpread,
                 PhaserParams::kLowCut, PhaserParams::kWarmth, PhaserParams::kMix, PhaserParams::kOutput };
    }

    inline juce::StringArray getFlangerIds()
    {
        return { FlangerParams::kOn, FlangerParams::kMode, FlangerParams::kSync, FlangerParams::kDiv,
                 FlangerParams::kShape, FlangerParams::kInvert, FlangerParams::kRate, FlangerParams::kDepth,
                 FlangerParams::kDelay, FlangerParams::kFeedback, FlangerParams::kSpread, FlangerParams::kLowCut,
                 FlangerParams::kHighCut, FlangerParams::kWarmth, FlangerParams::kMix, FlangerParams::kOutput };
    }

    inline juce::StringArray getParameterIds (EffectId effect)
    {
        switch (effect)
        {
            case EffectId::Delay:       return getDelayIds();
            case EffectId::Reverb:      return getReverbIds();
            case EffectId::Distortion:  return getDistortionIds();
            case EffectId::Chorus:      return getChorusIds();
            case EffectId::Phaser:      return getPhaserIds();
            case EffectId::Flanger:     return getFlangerIds();
            case EffectId::Equalizer:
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
