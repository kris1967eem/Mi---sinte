#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>

namespace klouds
{
    struct Controls
    {
        float pos    = 0.5f;   // 0..1 cabezal de morphing en la linea de tiempo
        int   slices = 12;     // 2..24 numero de porciones sobre la onda
    };

    struct KloudsUnitParamPtrs
    {
        std::atomic<float>* pos    = nullptr;
        std::atomic<float>* slices = nullptr;

        void bind (juce::AudioProcessorValueTreeState& apvts, const juce::String& prefix)
        {
            pos    = apvts.getRawParameterValue (prefix + "kld_pos");
            slices = apvts.getRawParameterValue (prefix + "kld_slices");
        }

        Controls read() const noexcept
        {
            Controls c;
            if (pos    != nullptr) c.pos    = pos->load (std::memory_order_relaxed);
            if (slices != nullptr) c.slices = static_cast<int> (std::round (slices->load (std::memory_order_relaxed)));
            return c;
        }
    };

    inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                               const juce::String& p,
                               const juce::String& label)
    {
        using namespace juce;

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "kld_pos", 1 }, label + " Position",
            NormalisableRange<float> (0.0f, 1.0f), 0.5f));

        layout.add (std::make_unique<AudioParameterInt> (
            ParameterID { p + "kld_slices", 1 }, label + " Slices",
            2, 24, 12));
    }
}
