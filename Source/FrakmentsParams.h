#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>

namespace frakments
{
    struct FrakmentsUnitParamPtrs
    {
        std::atomic<float>* pos     = nullptr;
        std::atomic<float>* envScan = nullptr;
        std::atomic<float>* envTime = nullptr;
        std::atomic<float>* decay   = nullptr;
        std::atomic<float>* width   = nullptr;

        void bind (juce::AudioProcessorValueTreeState& apvts, const juce::String& prefix)
        {
            pos     = apvts.getRawParameterValue (prefix + "frk_pos");
            envScan = apvts.getRawParameterValue (prefix + "frk_escan");
            envTime = apvts.getRawParameterValue (prefix + "frk_etime");
            decay   = apvts.getRawParameterValue (prefix + "frk_decay");
            width   = apvts.getRawParameterValue (prefix + "frk_width");
        }
    };

    inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                               const juce::String& p,
                               const juce::String& label)
    {
        using namespace juce;
        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_pos", 1 }, label + " Timeline Pos",
            NormalisableRange<float> (0.0f, 1.0f), 0.5f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_escan", 1 }, label + " Env Scan",
            NormalisableRange<float> (-1.0f, 1.0f), 0.0f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_etime", 1 }, label + " Env Time",
            NormalisableRange<float> (0.05f, 20.0f, 0.0f, 0.35f), 4.0f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_decay", 1 }, label + " Grain Decay",
            NormalisableRange<float> (0.01f, 3.0f, 0.0f, 0.40f), 0.45f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_width", 1 }, label + " Stereo Width",
            NormalisableRange<float> (0.0f, 1.0f), 0.50f));
    }
}
