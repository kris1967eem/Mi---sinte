#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "CompressorParameters.h"
#include "StutterParameters.h"
#include "DelayParameters.h"
#include "DistortionParameters.h"
#include "EqParameters.h"
#include "ReverbParameters.h"
#include "RingModParameters.h"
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

    inline juce::StringArray getEqIds() { return EqParams::getAllIds(); }

    inline juce::StringArray getRingModIds()
    {
        return { RingModParams::kOn, RingModParams::kMode, RingModParams::kSync, RingModParams::kDiv,
                 RingModParams::kKeyTrack, RingModParams::kWave, RingModParams::kInvert,
                 RingModParams::kFreq, RingModParams::kRatio, RingModParams::kDepth,
                 RingModParams::kCharacter, RingModParams::kSpread, RingModParams::kLowCut,
                 RingModParams::kHighCut, RingModParams::kMix, RingModParams::kOutput };
    }

    inline juce::StringArray getStutterIds()
    {
        using namespace StutterParams;
        juce::StringArray ids { kOn, kMode, kGate, kSmooth, kStep, kSteps, kSize, kSpeed, kXfade, kDecay, kAttack, kRelease, kMix, kSync };
        for (int i = 0; i < kMaxSteps; ++i)
        {
            ids.add (levelId (i));
            ids.add (cellId (i));
        }
        return ids;
    }

    inline juce::StringArray getCompressorIds()
    {
        return { CompressorParams::kOn, CompressorParams::kMode, CompressorParams::kAutoRel,
                 CompressorParams::kAutoGain, CompressorParams::kDetect, CompressorParams::kClip,
                 CompressorParams::kThresh, CompressorParams::kRatio, CompressorParams::kAttack,
                 CompressorParams::kRelease, CompressorParams::kKnee, CompressorParams::kScHpf,
                 CompressorParams::kLink, CompressorParams::kWarmth, CompressorParams::kMix,
                 CompressorParams::kMakeup };
    }

    inline juce::StringArray getParameterIds (EffectId effect)
    {
        switch (effect)
        {
            case EffectId::Delay:       return getDelayIds();
            case EffectId::Reverb:      return getReverbIds();
            case EffectId::Distortion:  return getDistortionIds();
            case EffectId::Equalizer:   return getEqIds();
            case EffectId::RingMod:     return getRingModIds();
            case EffectId::Compressor:  return getCompressorIds();
            case EffectId::Stutter:     return getStutterIds();
            case EffectId::Chorus:
            case EffectId::Phaser:
            case EffectId::Flanger:     break;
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