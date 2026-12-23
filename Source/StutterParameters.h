#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace StutterParams
{
    inline constexpr const char* kOn       = "stutter_on";
    inline constexpr const char* kMode     = "stutter_mode";
    inline constexpr const char* kRate     = "stutter_rate";
    inline constexpr const char* kGate     = "stutter_gate";
    inline constexpr const char* kSmooth   = "stutter_smooth";
    inline constexpr const char* kInterval = "stutter_interval";
    inline constexpr const char* kRepeats  = "stutter_repeats";
    inline constexpr const char* kPitch    = "stutter_pitch";
    inline constexpr const char* kDecay    = "stutter_decay";
    inline constexpr const char* kReverse  = "stutter_reverse";
    inline constexpr const char* kMix      = "stutter_mix";

    inline juce::StringArray getModeNames()     { return { "STUTTER", "LOOP" }; }
    inline juce::StringArray getRateNames()     { return { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64" }; }
    inline juce::StringArray getIntervalNames() { return { "1/4", "1/2", "1 BAR", "2 BARS" }; }

    inline float getRateBeats (int i) noexcept
    {
        static constexpr float beats[7] = { 1.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f, 0.0625f };
        return beats[juce::jlimit (0, 6, i)];
    }

    inline float getIntervalBeats (int i) noexcept
    {
        static constexpr float beats[4] = { 1.0f, 2.0f, 4.0f, 8.0f };
        return beats[juce::jlimit (0, 3, i)];
    }

    inline void addStutterParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
    {
        using juce::ParameterID;
        const juce::NormalisableRange<float> unit (0.0f, 1.0f);

        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kOn, 1 },       "Stutter On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kMode, 1 },     "Stutter Mode", getModeNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kRate, 1 },     "Stutter Rate", getRateNames(), 3));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kGate, 1 },     "Stutter Gate", unit, 0.5f));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kSmooth, 1 },   "Stutter Smooth", unit, 0.2f));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kInterval, 1 }, "Stutter Interval", getIntervalNames(), 2));
        layout.add (std::make_unique<juce::AudioParameterInt>    (ParameterID { kRepeats, 1 },  "Stutter Repeats", 1, 32, 8));
        layout.add (std::make_unique<juce::AudioParameterInt>    (ParameterID { kPitch, 1 },    "Stutter Pitch", -12, 12, 0));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kDecay, 1 },    "Stutter Decay", unit, 0.0f));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kReverse, 1 },  "Stutter Reverse", false));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kMix, 1 },      "Stutter Mix", unit, 1.0f));
    }
}
