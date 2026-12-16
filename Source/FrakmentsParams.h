#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>

namespace frakments
{
    struct Controls
    {
        float pos      = 0.5f;
        float straight = 0.0f;
        float detail   = 1.0f;
        float noise    = 0.0f;
        float organic  = 0.5f;
        float spread   = 0.35f;
        float fmAmt    = 0.0f;
        float fmRatio  = 1.0f;
    };

    struct FrakmentsUnitParamPtrs
    {
        std::atomic<float>* pos      = nullptr;
        std::atomic<float>* straight = nullptr;
        std::atomic<float>* detail   = nullptr;
        std::atomic<float>* noise    = nullptr;
        std::atomic<float>* organic  = nullptr;
        std::atomic<float>* spread   = nullptr;
        std::atomic<float>* fmAmt    = nullptr;
        std::atomic<float>* fmRatio  = nullptr;

        void bind (juce::AudioProcessorValueTreeState& apvts, const juce::String& prefix)
        {
            pos      = apvts.getRawParameterValue (prefix + "frk_pos");
            straight = apvts.getRawParameterValue (prefix + "frk_straight");
            detail   = apvts.getRawParameterValue (prefix + "frk_detail");
            noise    = apvts.getRawParameterValue (prefix + "frk_noise");
            organic  = apvts.getRawParameterValue (prefix + "frk_organic");
            spread   = apvts.getRawParameterValue (prefix + "frk_spread");
            fmAmt    = apvts.getRawParameterValue (prefix + "frk_fmamt");
            fmRatio  = apvts.getRawParameterValue (prefix + "frk_fmratio");
        }

        Controls read() const noexcept
        {
            Controls c;
            if (pos      != nullptr) c.pos      = pos->load (std::memory_order_relaxed);
            if (straight != nullptr) c.straight = straight->load (std::memory_order_relaxed);
            if (detail   != nullptr) c.detail   = detail->load (std::memory_order_relaxed);
            if (noise    != nullptr) c.noise    = noise->load (std::memory_order_relaxed);
            if (organic  != nullptr) c.organic  = organic->load (std::memory_order_relaxed);
            if (spread   != nullptr) c.spread   = spread->load (std::memory_order_relaxed);
            if (fmAmt    != nullptr) c.fmAmt    = fmAmt->load (std::memory_order_relaxed);
            if (fmRatio  != nullptr) c.fmRatio  = fmRatio->load (std::memory_order_relaxed);
            return c;
        }
    };

    inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                               const juce::String& p,
                               const juce::String& label)
    {
        using namespace juce;

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_pos", 1 }, label + " Position",
            NormalisableRange<float> (0.0f, 1.0f), 0.5f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_straight", 1 }, label + " Straighten",
            NormalisableRange<float> (0.0f, 1.0f), 0.0f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_detail", 1 }, label + " Detail",
            NormalisableRange<float> (0.0f, 1.0f), 1.0f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_noise", 1 }, label + " Noise",
            NormalisableRange<float> (0.0f, 1.0f), 0.0f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_organic", 1 }, label + " Organic",
            NormalisableRange<float> (0.0f, 1.0f), 0.5f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_spread", 1 }, label + " Spread",
            NormalisableRange<float> (0.0f, 1.0f), 0.35f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_fmamt", 1 }, label + " FM Amount",
            NormalisableRange<float> (0.0f, 1.0f), 0.0f));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { p + "frk_fmratio", 1 }, label + " FM Ratio",
            NormalisableRange<float> (0.25f, 12.0f, 0.0f, 0.45f), 1.0f));
    }
}
