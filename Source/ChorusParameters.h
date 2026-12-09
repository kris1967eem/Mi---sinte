#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <atomic>

// ============================================================================
//  ChorusParameters
//  IDs del APVTS, rangos, modos y lectura de parametros del modulo CHORUS.
//  Solo cabecera.
// ============================================================================
enum class ChorusMode : int
{
    Classic = 0,
    Dimension,
    Ensemble,
    Detune,
    Vibrato
};
inline constexpr int kNumChorusModes = 5;

enum class ChorusLfoShape : int
{
    Sine = 0,
    Triangle,
    Rounded,
    Drift
};
inline constexpr int kNumChorusShapes = 4;

namespace ChorusParams
{
    // ---- IDs del APVTS (estables) ----
    inline constexpr const char* kOn       = "chorus_on";
    inline constexpr const char* kMode     = "chorus_mode";
    inline constexpr const char* kSync     = "chorus_sync";
    inline constexpr const char* kDiv      = "chorus_div";
    inline constexpr const char* kShape    = "chorus_shape";

    inline constexpr const char* kRate     = "chorus_rate";
    inline constexpr const char* kDepth    = "chorus_depth";
    inline constexpr const char* kDelay    = "chorus_delay";
    inline constexpr const char* kFeedback = "chorus_feedback";
    inline constexpr const char* kSpread   = "chorus_spread";
    inline constexpr const char* kLowCut   = "chorus_locut";
    inline constexpr const char* kHighCut  = "chorus_hicut";
    inline constexpr const char* kWarmth   = "chorus_warmth";
    inline constexpr const char* kMix      = "chorus_mix";
    inline constexpr const char* kOutput   = "chorus_output";

    inline constexpr int kNumDivisions = 11;

    inline juce::StringArray getModeNames()
    {
        return { "Classic", "Dimension", "Ensemble", "Detune", "Vibrato" };
    }

    inline juce::StringArray getDivisionNames()
    {
        return { "4/1", "2/1", "1/1", "1/2", "1/4", "1/8", "1/16", "1/4T", "1/8T", "1/4D", "1/8D" };
    }

    inline juce::StringArray getShapeNames()
    {
        return { "Sine", "Triangle", "Rounded", "Drift" };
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
        return std::clamp (static_cast<float> (hz), 0.02f, 20.0f);
    }

    inline void addChorusParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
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

        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kOn, 1 },    "Chorus On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kMode, 1 },  "Chorus Mode",
                                                                  getModeNames(), static_cast<int> (ChorusMode::Classic)));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kSync, 1 },  "Chorus Tempo Sync", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kDiv, 1 },   "Chorus Sync Division",
                                                                  getDivisionNames(), 3)); // 1/2
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kShape, 1 }, "Chorus LFO Shape",
                                                                  getShapeNames(), static_cast<int> (ChorusLfoShape::Sine)));

        addFloat (kRate,     "Chorus Rate",     range (0.05f, 10.0f, 1.2f),     0.65f,    " Hz");
        addFloat (kDepth,    "Chorus Depth",    range (0.0f, 1.0f),             0.45f,    "");
        addFloat (kDelay,    "Chorus Delay",    range (1.0f, 40.0f, 10.0f),     8.0f,     " ms");
        addFloat (kFeedback, "Chorus Feedback", range (-0.90f, 0.90f),          0.0f,     "");
        addFloat (kSpread,   "Chorus Stereo",   range (0.0f, 1.0f),             0.75f,    "");
        addFloat (kLowCut,   "Chorus Low-Cut",  range (20.0f, 1000.0f, 150.0f),  80.0f,    " Hz");
        addFloat (kHighCut,  "Chorus High-Cut", range (1000.0f, 20000.0f, 6000.0f), 16000.0f, " Hz");
        addFloat (kWarmth,   "Chorus Warmth",   range (0.0f, 1.0f),             0.25f,    "");
        addFloat (kMix,      "Chorus Mix",      range (0.0f, 1.0f),             0.45f,    "");
        addFloat (kOutput,   "Chorus Output",   range (-12.0f, 12.0f),          0.0f,     " dB");
    }

    struct Settings
    {
        bool           on       = false;
        ChorusMode     mode     = ChorusMode::Classic;
        bool           sync     = false;
        int            division = 3;
        ChorusLfoShape shape    = ChorusLfoShape::Sine;

        float rateHz   = 0.65f;
        float depth    = 0.45f;
        float delayMs  = 8.0f;
        float feedback = 0.0f;
        float spread   = 0.75f;
        float lowCutHz = 80.0f;
        float highCutHz= 16000.0f;
        float warmth   = 0.25f;
        float mix      = 0.45f;
        float outputDb = 0.0f;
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
            s.mode      = static_cast<ChorusMode> (std::clamp (static_cast<int> (mode->load (std::memory_order_relaxed)), 0, kNumChorusModes - 1));
            s.sync      = sync->load (std::memory_order_relaxed) > 0.5f;
            s.division  = std::clamp (static_cast<int> (div->load (std::memory_order_relaxed)), 0, kNumDivisions - 1);
            s.shape     = static_cast<ChorusLfoShape> (std::clamp (static_cast<int> (shape->load (std::memory_order_relaxed)), 0, kNumChorusShapes - 1));
            s.rateHz    = std::clamp (rate->load (std::memory_order_relaxed), 0.05f, 10.0f);
            s.depth     = std::clamp (depth->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.delayMs   = std::clamp (delay->load (std::memory_order_relaxed), 1.0f, 40.0f);
            s.feedback  = std::clamp (feedback->load (std::memory_order_relaxed), -0.90f, 0.90f);
            s.spread    = std::clamp (spread->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.lowCutHz  = std::clamp (lowCut->load (std::memory_order_relaxed), 20.0f, 1000.0f);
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
