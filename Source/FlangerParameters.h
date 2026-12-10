#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <atomic>

// ============================================================================
//  FlangerParameters
//  IDs del APVTS, rangos, modos y lectura de parametros del modulo FLANGER.
//  Solo cabecera.
// ============================================================================
enum class FlangerMode : int
{
    ThroughZero = 0,
    AnalogBBD,
    Jet,
    StereoCross,
    DualTap
};
inline constexpr int kNumFlangerModes = 5;

enum class FlangerLfoShape : int
{
    Sine = 0,
    Triangle,
    Rounded,
    ExpBBD,
    Drift,
    SampleHold
};
inline constexpr int kNumFlangerShapes = 6;

namespace FlangerParams
{
    // ---- IDs del APVTS (estables) ----
    inline constexpr const char* kOn       = "flanger_on";
    inline constexpr const char* kMode     = "flanger_mode";
    inline constexpr const char* kSync     = "flanger_sync";
    inline constexpr const char* kDiv      = "flanger_div";
    inline constexpr const char* kShape    = "flanger_shape";
    inline constexpr const char* kInvert   = "flanger_invert";

    inline constexpr const char* kRate     = "flanger_rate";
    inline constexpr const char* kDepth    = "flanger_depth";
    inline constexpr const char* kDelay    = "flanger_delay";
    inline constexpr const char* kFeedback = "flanger_feedback";
    inline constexpr const char* kSpread   = "flanger_spread";
    inline constexpr const char* kLowCut   = "flanger_locut";
    inline constexpr const char* kHighCut  = "flanger_hicut";
    inline constexpr const char* kWarmth   = "flanger_warmth";
    inline constexpr const char* kMix      = "flanger_mix";
    inline constexpr const char* kOutput   = "flanger_output";

    inline constexpr int kNumDivisions = 11;

    inline juce::StringArray getModeNames()
    {
        return { "Through-Zero", "Analog BBD", "Jet", "Stereo Cross", "Dual-Tap" };
    }

    inline juce::StringArray getDivisionNames()
    {
        return { "4/1", "2/1", "1/1", "1/2", "1/4", "1/8", "1/16", "1/4T", "1/8T", "1/4D", "1/8D" };
    }

    inline juce::StringArray getShapeNames()
    {
        return { "Sine", "Triangle", "Rounded", "Exp BBD", "Drift", "S&H Smooth" };
    }

    inline double getDivisionBeats (int division) noexcept
    {
        static constexpr double kBeats[kNumDivisions] =
        {
            16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25,
            2.0 / 3.0, 1.0 / 3.0, 1.5, 0.75
        };
        return kBeats[std::clamp (division, 0, kNumDivisions - 1)];
    }

    inline float getSyncedRateHz (int division, double bpm) noexcept
    {
        const double safeBpm = (bpm >= 1.0 && bpm <= 999.0) ? bpm : 120.0;
        const double beats = getDivisionBeats (division);
        const double hz = safeBpm / (60.0 * beats);
        return std::clamp (static_cast<float> (hz), 0.015f, 20.0f);
    }

    inline void addFlangerParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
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

        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kOn, 1 },     "Flanger On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kMode, 1 },   "Flanger Mode",
                                                                  getModeNames(), static_cast<int> (FlangerMode::AnalogBBD)));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kSync, 1 },   "Flanger Tempo Sync", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kDiv, 1 },    "Flanger Sync Division",
                                                                  getDivisionNames(), 3)); // 1/2
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kShape, 1 },  "Flanger LFO Shape",
                                                                  getShapeNames(), static_cast<int> (FlangerLfoShape::ExpBBD)));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kInvert, 1 }, "Flanger Invert Polarity", false));

        addFloat (kRate,     "Flanger Rate",     range (0.02f, 12.0f, 0.8f),     0.35f,    " Hz");
        addFloat (kDepth,    "Flanger Depth",    range (0.0f, 1.0f),             0.65f,    "");
        addFloat (kDelay,    "Flanger Delay",    range (0.3f, 15.0f, 3.0f),      2.5f,     " ms");
        addFloat (kFeedback, "Flanger Feedback", range (-0.95f, 0.95f),          0.55f,    "");
        addFloat (kSpread,   "Flanger Stereo",   range (0.0f, 1.0f),             0.50f,    "");
        addFloat (kLowCut,   "Flanger Low-Cut",  range (20.0f, 800.0f, 120.0f),  60.0f,    " Hz");
        addFloat (kHighCut,  "Flanger High-Cut", range (1000.0f, 20000.0f, 6000.0f), 14000.0f, " Hz");
        addFloat (kWarmth,   "Flanger Warmth",   range (0.0f, 1.0f),             0.25f,    "");
        addFloat (kMix,      "Flanger Mix",      range (0.0f, 1.0f),             0.50f,    "");
        addFloat (kOutput,   "Flanger Output",   range (-12.0f, 12.0f),          0.0f,     " dB");
    }

    struct Settings
    {
        bool            on       = false;
        FlangerMode     mode     = FlangerMode::AnalogBBD;
        bool            sync     = false;
        int             division = 3;
        FlangerLfoShape shape    = FlangerLfoShape::ExpBBD;
        bool            invert   = false;

        float rateHz    = 0.35f;
        float depth     = 0.65f;
        float delayMs   = 2.5f;
        float feedback  = 0.55f;
        float spread    = 0.50f;
        float lowCutHz  = 60.0f;
        float highCutHz = 14000.0f;
        float warmth    = 0.25f;
        float mix       = 0.50f;
        float outputDb  = 0.0f;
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
            sync     = get (kSync);
            div      = get (kDiv);
            shape    = get (kShape);
            invert   = get (kInvert);
            rate     = get (kRate);
            depth    = get (kDepth);
            delay    = get (kDelay);
            feedback = get (kFeedback);
            spread   = get (kSpread);
            lowCut   = get (kLowCut);
            highCut  = get (kHighCut);
            warmth   = get (kWarmth);
            mix      = get (kMix);
            output   = get (kOutput);
        }

        Settings read() const noexcept
        {
            Settings s;
            s.on        = on->load (std::memory_order_relaxed) > 0.5f;
            s.mode      = static_cast<FlangerMode> (std::clamp (static_cast<int> (mode->load (std::memory_order_relaxed)), 0, kNumFlangerModes - 1));
            s.sync      = sync->load (std::memory_order_relaxed) > 0.5f;
            s.division  = std::clamp (static_cast<int> (div->load (std::memory_order_relaxed)), 0, kNumDivisions - 1);
            s.shape     = static_cast<FlangerLfoShape> (std::clamp (static_cast<int> (shape->load (std::memory_order_relaxed)), 0, kNumFlangerShapes - 1));
            s.invert    = invert->load (std::memory_order_relaxed) > 0.5f;
            s.rateHz    = std::clamp (rate->load (std::memory_order_relaxed), 0.02f, 12.0f);
            s.depth     = std::clamp (depth->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.delayMs   = std::clamp (delay->load (std::memory_order_relaxed), 0.3f, 15.0f);
            s.feedback  = std::clamp (feedback->load (std::memory_order_relaxed), -0.95f, 0.95f);
            s.spread    = std::clamp (spread->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.lowCutHz  = std::clamp (lowCut->load (std::memory_order_relaxed), 20.0f, 800.0f);
            s.highCutHz = std::clamp (highCut->load (std::memory_order_relaxed), 1000.0f, 20000.0f);
            s.warmth    = std::clamp (warmth->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.mix       = std::clamp (mix->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.outputDb  = std::clamp (output->load (std::memory_order_relaxed), -12.0f, 12.0f);
            return s;
        }

        std::atomic<float>* on       = nullptr;
        std::atomic<float>* mode     = nullptr;
        std::atomic<float>* sync     = nullptr;
        std::atomic<float>* div      = nullptr;
        std::atomic<float>* shape    = nullptr;
        std::atomic<float>* invert   = nullptr;
        std::atomic<float>* rate     = nullptr;
        std::atomic<float>* depth    = nullptr;
        std::atomic<float>* delay    = nullptr;
        std::atomic<float>* feedback = nullptr;
        std::atomic<float>* spread   = nullptr;
        std::atomic<float>* lowCut   = nullptr;
        std::atomic<float>* highCut  = nullptr;
        std::atomic<float>* warmth   = nullptr;
        std::atomic<float>* mix      = nullptr;
        std::atomic<float>* output   = nullptr;
    };
}
