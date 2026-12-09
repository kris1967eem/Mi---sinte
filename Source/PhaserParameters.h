#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <atomic>

// ============================================================================
//  PhaserParameters
//  IDs del APVTS, rangos, modos y lectura de parametros del modulo PHASER.
//  Solo cabecera.
// ============================================================================
enum class PhaserMode : int
{
    Classic = 0,
    BiPhase,
    BarberUp,
    BarberDown,
    Resonant
};
inline constexpr int kNumPhaserModes = 5;

enum class PhaserLfoShape : int
{
    Sine = 0,
    Triangle,
    Rounded,
    ExpSine,
    Drift,
    SampleHold
};
inline constexpr int kNumPhaserShapes = 6;

namespace PhaserParams
{
    // ---- IDs del APVTS (estables) ----
    inline constexpr const char* kOn       = "phaser_on";
    inline constexpr const char* kMode     = "phaser_mode";
    inline constexpr const char* kStages   = "phaser_stages";
    inline constexpr const char* kSync     = "phaser_sync";
    inline constexpr const char* kDiv      = "phaser_div";
    inline constexpr const char* kShape    = "phaser_shape";
    inline constexpr const char* kInvert   = "phaser_invert";

    inline constexpr const char* kRate     = "phaser_rate";
    inline constexpr const char* kDepth    = "phaser_depth";
    inline constexpr const char* kCenter   = "phaser_center";
    inline constexpr const char* kFeedback = "phaser_feedback";
    inline constexpr const char* kSpread   = "phaser_spread";
    inline constexpr const char* kLowCut   = "phaser_locut";
    inline constexpr const char* kWarmth   = "phaser_warmth";
    inline constexpr const char* kMix      = "phaser_mix";
    inline constexpr const char* kOutput   = "phaser_output";

    inline constexpr int kNumDivisions    = 11;
    inline constexpr int kNumStageChoices = 6;   // 2, 4, 6, 8, 10, 12

    inline juce::StringArray getModeNames()
    {
        return { "Classic", "Bi-Phase", "Barber Up", "Barber Down", "Resonant" };
    }

    inline juce::StringArray getStageNames()
    {
        return { "2 Poles", "4 Poles", "6 Poles", "8 Poles", "10 Poles", "12 Poles" };
    }

    inline int stageChoiceToCount (int choiceIdx) noexcept
    {
        return 2 * (std::clamp (choiceIdx, 0, kNumStageChoices - 1) + 1);
    }

    inline juce::StringArray getDivisionNames()
    {
        return { "4/1", "2/1", "1/1", "1/2", "1/4", "1/8", "1/16", "1/4T", "1/8T", "1/4D", "1/8D" };
    }

    inline juce::StringArray getShapeNames()
    {
        return { "Sine", "Triangle", "Rounded", "Exp Sine", "Drift", "S&H Smooth" };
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

    inline void addPhaserParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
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

        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kOn, 1 },     "Phaser On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kMode, 1 },   "Phaser Mode",
                                                                  getModeNames(), static_cast<int> (PhaserMode::Classic)));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kStages, 1 }, "Phaser Poles",
                                                                  getStageNames(), 2)); // 6 Poles
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kSync, 1 },   "Phaser Tempo Sync", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kDiv, 1 },    "Phaser Sync Division",
                                                                  getDivisionNames(), 3)); // 1/2
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kShape, 1 },  "Phaser LFO Shape",
                                                                  getShapeNames(), static_cast<int> (PhaserLfoShape::Triangle)));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kInvert, 1 }, "Phaser Invert Polarity", false));

        addFloat (kRate,     "Phaser Rate",     range (0.02f, 12.0f, 0.9f),    0.45f,  " Hz");
        addFloat (kDepth,    "Phaser Depth",    range (0.0f, 1.0f),            0.65f,  "");
        addFloat (kCenter,   "Phaser Center",   range (80.0f, 6000.0f, 700.0f), 750.0f, " Hz");
        addFloat (kFeedback, "Phaser Feedback", range (-0.95f, 0.95f),         0.45f,  "");
        addFloat (kSpread,   "Phaser Stereo",   range (0.0f, 1.0f),            0.65f,  "");
        addFloat (kLowCut,   "Phaser Low-Cut",  range (20.0f, 800.0f, 120.0f), 60.0f,  " Hz");
        addFloat (kWarmth,   "Phaser Warmth",   range (0.0f, 1.0f),            0.25f,  "");
        addFloat (kMix,      "Phaser Mix",      range (0.0f, 1.0f),            0.50f,  "");
        addFloat (kOutput,   "Phaser Output",   range (-12.0f, 12.0f),         0.0f,   " dB");
    }

    struct Settings
    {
        bool           on       = false;
        PhaserMode     mode     = PhaserMode::Classic;
        int            stages   = 6;
        bool           sync     = false;
        int            division = 3;
        PhaserLfoShape shape    = PhaserLfoShape::Triangle;
        bool           invert   = false;

        float rateHz   = 0.45f;
        float depth    = 0.65f;
        float centerHz = 750.0f;
        float feedback = 0.45f;
        float spread   = 0.65f;
        float lowCutHz = 60.0f;
        float warmth   = 0.25f;
        float mix      = 0.50f;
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
            stages   = get (kStages);
            sync     = get (kSync);
            div      = get (kDiv);
            shape    = get (kShape);
            invert   = get (kInvert);
            rate     = get (kRate);
            depth    = get (kDepth);
            center   = get (kCenter);
            feedback = get (kFeedback);
            spread   = get (kSpread);
            lowCut   = get (kLowCut);
            warmth   = get (kWarmth);
            mix      = get (kMix);
            output   = get (kOutput);
        }

        Settings read() const noexcept
        {
            Settings s;
            s.on       = on->load (std::memory_order_relaxed) > 0.5f;
            s.mode     = static_cast<PhaserMode> (std::clamp (static_cast<int> (mode->load (std::memory_order_relaxed)), 0, kNumPhaserModes - 1));
            s.stages   = stageChoiceToCount (static_cast<int> (stages->load (std::memory_order_relaxed)));
            s.sync     = sync->load (std::memory_order_relaxed) > 0.5f;
            s.division = std::clamp (static_cast<int> (div->load (std::memory_order_relaxed)), 0, kNumDivisions - 1);
            s.shape    = static_cast<PhaserLfoShape> (std::clamp (static_cast<int> (shape->load (std::memory_order_relaxed)), 0, kNumPhaserShapes - 1));
            s.invert   = invert->load (std::memory_order_relaxed) > 0.5f;
            s.rateHz   = std::clamp (rate->load (std::memory_order_relaxed), 0.02f, 12.0f);
            s.depth    = std::clamp (depth->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.centerHz = std::clamp (center->load (std::memory_order_relaxed), 80.0f, 6000.0f);
            s.feedback = std::clamp (feedback->load (std::memory_order_relaxed), -0.95f, 0.95f);
            s.spread   = std::clamp (spread->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.lowCutHz = std::clamp (lowCut->load (std::memory_order_relaxed), 20.0f, 800.0f);
            s.warmth   = std::clamp (warmth->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.mix      = std::clamp (mix->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.outputDb = std::clamp (output->load (std::memory_order_relaxed), -12.0f, 12.0f);
            return s;
        }

        std::atomic<float>* on       = nullptr;
        std::atomic<float>* mode     = nullptr;
        std::atomic<float>* stages   = nullptr;
        std::atomic<float>* sync     = nullptr;
        std::atomic<float>* div      = nullptr;
        std::atomic<float>* shape    = nullptr;
        std::atomic<float>* invert   = nullptr;
        std::atomic<float>* rate     = nullptr;
        std::atomic<float>* depth    = nullptr;
        std::atomic<float>* center   = nullptr;
        std::atomic<float>* feedback = nullptr;
        std::atomic<float>* spread   = nullptr;
        std::atomic<float>* lowCut   = nullptr;
        std::atomic<float>* warmth   = nullptr;
        std::atomic<float>* mix      = nullptr;
        std::atomic<float>* output   = nullptr;
    };
}
