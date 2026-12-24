#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace StutterParams
{
    inline constexpr const char* kOn       = "stutter_on";
    inline constexpr const char* kMode     = "stutter_mode";
    inline constexpr const char* kGate     = "stutter_gate";
    inline constexpr const char* kSmooth   = "stutter_smooth";
    inline constexpr const char* kStep     = "stutter_step";
    inline constexpr const char* kSteps    = "stutter_steps";
    inline constexpr const char* kSize     = "stutter_size";
    inline constexpr const char* kSpeed    = "stutter_speed";
    inline constexpr const char* kXfade    = "stutter_xfade";
    inline constexpr const char* kDecay    = "stutter_loopdecay";
    inline constexpr const char* kAttack   = "stutter_attack";
    inline constexpr const char* kRelease  = "stutter_release";
    inline constexpr const char* kMix      = "stutter_mix";
    inline constexpr const char* kSync     = "stutter_sync";

    inline juce::StringArray getModeNames()     { return { "STUTTER", "LOOP" }; }
    inline juce::StringArray getSyncNames()     { return { "KEY", "PLAY" }; }
    inline juce::StringArray getRateNames()     { return { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64" }; }
    inline constexpr int kMaxSteps = 64;
    inline juce::String levelId (int i) { return "stutter_lvl" + juce::String (i); }    // STUTTER
    inline juce::String cellId (int i)  { return "stutter_loop" + juce::String (i); }   // LOOP

    // Patrones iniciales
    inline float defaultLevel (int i) noexcept { return i % 4 == 1 ? 0.0f : 1.0f; }
    inline int defaultCell (int i) noexcept    { return i % 16 == 12 ? 1 : (i % 16 > 12 ? 2 : 0); }

    inline juce::StringArray getSizeNames() { return { "1/1", "1/2", "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64" }; }

    inline float getSizeBeats (int i) noexcept
    {
        static constexpr float beats[9] = { 4.0f, 2.0f, 1.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f, 0.0625f };
        return beats[juce::jlimit (0, 8, i)];
    }

    inline float getRateBeats (int i) noexcept
    {
        static constexpr float beats[7] = { 1.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f, 0.0625f };
        return beats[juce::jlimit (0, 6, i)];
    }

    inline void addStutterParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
    {
        using juce::ParameterID;
        const juce::NormalisableRange<float> unit (0.0f, 1.0f);

        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kOn, 1 },       "Stutter On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kMode, 1 },     "Stutter Mode", getModeNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kStep, 1 },     "Stutter Step", getRateNames(), 3));
        layout.add (std::make_unique<juce::AudioParameterInt>    (ParameterID { kSteps, 1 },    "Stutter Steps", 1, kMaxSteps, 16));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kGate, 1 },     "Stutter Gate", unit, 0.8f));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kSmooth, 1 },   "Stutter Smooth", unit, 0.2f));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kSize, 1 },     "Loop Size", getSizeNames(), 5));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kSpeed, 1 },    "Loop Speed", juce::NormalisableRange<float> (-2.0f, 2.0f, 0.01f), 1.0f));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kXfade, 1 },    "Loop XFade", unit, 0.1f));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kDecay, 1 },    "Loop Decay", unit, 1.0f));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kAttack, 1 },   "Loop Attack", unit, 0.0f));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kRelease, 1 },  "Loop Release", unit, 0.0f));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kMix, 1 },      "Stutter Mix", unit, 1.0f));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kSync, 1 },     "Stutter Sync", getSyncNames(), 0));

        for (int i = 0; i < kMaxSteps; ++i)
            layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { levelId (i), 1 },
                        "Stutter Level " + juce::String (i + 1), unit, defaultLevel (i)));
        for (int i = 0; i < kMaxSteps; ++i)
            layout.add (std::make_unique<juce::AudioParameterInt> (ParameterID { cellId (i), 1 },
                        "Stutter Loop " + juce::String (i + 1), 0, 2, defaultCell (i)));
    }
}
