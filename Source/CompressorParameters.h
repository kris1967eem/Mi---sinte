#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <atomic>

// ============================================================================
//  CompressorParameters
//  IDs del APVTS, rangos, modos y lectura de parametros del modulo COMPRESSOR.
//  Solo cabecera.
// ============================================================================
enum class CompressorMode : int
{
    CleanVCA = 0,
    Opto,
    FET,
    Limiter,
    Upward,
    Glue
};
inline constexpr int kNumCompressorModes = 6;

enum class CompressorDetector : int
{
    Hybrid = 0,
    Peak,
    RMS
};
inline constexpr int kNumCompressorDetectors = 3;

namespace CompressorParams
{
    // ---- IDs del APVTS (estables) ----
    inline constexpr const char* kOn       = "comp_on";
    inline constexpr const char* kMode     = "comp_mode";
    inline constexpr const char* kAutoRel  = "comp_autorel";
    inline constexpr const char* kAutoGain = "comp_autogain";
    inline constexpr const char* kDetect   = "comp_detect";
    inline constexpr const char* kClip     = "comp_clip";

    inline constexpr const char* kThresh   = "comp_thresh";
    inline constexpr const char* kRatio    = "comp_ratio";
    inline constexpr const char* kAttack   = "comp_attack";
    inline constexpr const char* kRelease  = "comp_release";
    inline constexpr const char* kKnee     = "comp_knee";
    inline constexpr const char* kScHpf    = "comp_schpf";
    inline constexpr const char* kLink     = "comp_link";
    inline constexpr const char* kWarmth   = "comp_warmth";
    inline constexpr const char* kMix      = "comp_mix";
    inline constexpr const char* kMakeup   = "comp_makeup";

    inline juce::StringArray getModeNames()
    {
        return { "Clean VCA", "Opto Warm", "FET Punch", "Brickwall Lim", "Upward", "Bus Glue" };
    }

    inline juce::StringArray getDetectorNames()
    {
        return { "Hybrid", "Peak", "RMS" };
    }

    inline void addCompressorParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
    {
        using juce::ParameterID;
        auto range = [] (float lo, float hi, float centre = 0.0f)
        {
            juce::NormalisableRange<float> r (lo, hi);
            if (centre > lo && centre < hi)
                r.setSkewForCentre (centre);
            return r;
        };
        auto addFloat = [&layout] (const char* id, const char* name, juce::NormalisableRange<float> r, float def, const char* label)
        {
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                ParameterID { id, 1 }, name, r, def,
                juce::AudioParameterFloatAttributes().withLabel (label)));
        };

        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kOn, 1 },       "Comp On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kMode, 1 },     "Comp Mode",
                                                                  getModeNames(), static_cast<int> (CompressorMode::CleanVCA)));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kAutoRel, 1 },  "Comp Auto Release", false));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kAutoGain, 1 }, "Comp Auto Gain", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kDetect, 1 },   "Comp Detector",
                                                                  getDetectorNames(), static_cast<int> (CompressorDetector::Hybrid)));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kClip, 1 },     "Comp Soft Clip", false));

        addFloat (kThresh,  "Comp Threshold", range (-48.0f, 0.0f),            -18.0f, " dB");
        addFloat (kRatio,   "Comp Ratio",     range (1.0f, 20.0f, 4.0f),       4.0f,   ":1");
        addFloat (kAttack,  "Comp Attack",    range (0.05f, 150.0f, 10.0f),    10.0f,  " ms");
        addFloat (kRelease, "Comp Release",   range (5.0f, 1500.0f, 120.0f),   120.0f, " ms");
        addFloat (kKnee,    "Comp Knee",      range (0.0f, 24.0f),             6.0f,   " dB");
        addFloat (kScHpf,   "Comp SC HPF",    range (20.0f, 500.0f, 90.0f),    40.0f,  " Hz");
        addFloat (kLink,    "Comp Link",      range (0.0f, 1.0f),              1.0f,   "");
        addFloat (kWarmth,  "Comp Warmth",    range (0.0f, 1.0f),              0.15f,  "");
        addFloat (kMix,     "Comp Mix",       range (0.0f, 1.0f),              1.0f,   "");
        addFloat (kMakeup,  "Comp Makeup",    range (-12.0f, 24.0f),           0.0f,   " dB");
    }

    struct Settings
    {
        bool               on       = false;
        CompressorMode     mode     = CompressorMode::CleanVCA;
        bool               autoRel  = false;
        bool               autoGain = false;
        CompressorDetector detect   = CompressorDetector::Hybrid;
        bool               clip     = false;

        float threshDb  = -18.0f;
        float ratio     = 4.0f;
        float attackMs  = 10.0f;
        float releaseMs = 120.0f;
        float kneeDb    = 6.0f;
        float scHpfHz   = 40.0f;
        float link      = 1.0f;
        float warmth    = 0.15f;
        float mix       = 1.0f;
        float makeupDb  = 0.0f;
    };

    struct RawParams
    {
        explicit RawParams (juce::AudioProcessorValueTreeState& apvts)
        {
            auto get = [&apvts] (const char* id)
            {
                auto* p = apvts.getRawParameterValue (id);
                jassert (p != nullptr);
                return p;
            };

            on       = get (kOn);
            mode     = get (kMode);
            autoRel  = get (kAutoRel);
            autoGain = get (kAutoGain);
            detect   = get (kDetect);
            clip     = get (kClip);
            thresh   = get (kThresh);
            ratio    = get (kRatio);
            attack   = get (kAttack);
            release  = get (kRelease);
            knee     = get (kKnee);
            scHpf    = get (kScHpf);
            link     = get (kLink);
            warmth   = get (kWarmth);
            mix      = get (kMix);
            makeup   = get (kMakeup);
        }

        Settings read() const noexcept
        {
            Settings s;
            s.on        = on->load (std::memory_order_relaxed) > 0.5f;
            s.mode      = static_cast<CompressorMode> (std::clamp (static_cast<int> (mode->load (std::memory_order_relaxed)), 0, kNumCompressorModes - 1));
            s.autoRel   = autoRel->load (std::memory_order_relaxed) > 0.5f;
            s.autoGain  = autoGain->load (std::memory_order_relaxed) > 0.5f;
            s.detect    = static_cast<CompressorDetector> (std::clamp (static_cast<int> (detect->load (std::memory_order_relaxed)), 0, kNumCompressorDetectors - 1));
            s.clip      = clip->load (std::memory_order_relaxed) > 0.5f;
            s.threshDb  = std::clamp (thresh->load (std::memory_order_relaxed), -48.0f, 0.0f);
            s.ratio     = std::clamp (ratio->load (std::memory_order_relaxed), 1.0f, 20.0f);
            s.attackMs  = std::clamp (attack->load (std::memory_order_relaxed), 0.05f, 150.0f);
            s.releaseMs = std::clamp (release->load (std::memory_order_relaxed), 5.0f, 1500.0f);
            s.kneeDb    = std::clamp (knee->load (std::memory_order_relaxed), 0.0f, 24.0f);
            s.scHpfHz   = std::clamp (scHpf->load (std::memory_order_relaxed), 20.0f, 500.0f);
            s.link      = std::clamp (link->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.warmth    = std::clamp (warmth->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.mix       = std::clamp (mix->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.makeupDb  = std::clamp (makeup->load (std::memory_order_relaxed), -12.0f, 24.0f);
            return s;
        }

        std::atomic<float>* on       = nullptr;
        std::atomic<float>* mode     = nullptr;
        std::atomic<float>* autoRel  = nullptr;
        std::atomic<float>* autoGain = nullptr;
        std::atomic<float>* detect   = nullptr;
        std::atomic<float>* clip     = nullptr;
        std::atomic<float>* thresh   = nullptr;
        std::atomic<float>* ratio    = nullptr;
        std::atomic<float>* attack   = nullptr;
        std::atomic<float>* release  = nullptr;
        std::atomic<float>* knee     = nullptr;
        std::atomic<float>* scHpf    = nullptr;
        std::atomic<float>* link     = nullptr;
        std::atomic<float>* warmth   = nullptr;
        std::atomic<float>* mix      = nullptr;
        std::atomic<float>* makeup   = nullptr;
    };
}