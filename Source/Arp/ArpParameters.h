#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "ArpTypes.h"

namespace arp_core
{
    inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
    {
        using namespace juce;

        const auto engineChoices = getEngineModeNames();
        const auto modeChoices   = getPlayModeNames();
        const auto divChoices    = getRateDivNames();
        const auto feelChoices   = getRateFeelNames();

        for (int i = 0; i < kNumArps; ++i)
        {
            const String n (i + 1);
            const String p = arpPrefix (i);
            const String lbl = "ARP " + n + " ";

            auto group = std::make_unique<AudioProcessorParameterGroup> (
                "arp_grp_" + n, "ARP " + n, "|");

            group->addChild (std::make_unique<AudioParameterBool>   (ParameterID { p + "on", 1 },        lbl + "On",        true));
            group->addChild (std::make_unique<AudioParameterChoice> (ParameterID { p + "engine", 1 },    lbl + "Engine",    engineChoices, 0));
            group->addChild (std::make_unique<AudioParameterChoice> (ParameterID { p + "mode", 1 },      lbl + "Mode",      modeChoices, 0));
            group->addChild (std::make_unique<AudioParameterInt>    (ParameterID { p + "steps", 1 },     lbl + "Steps",     1, kMaxSteps, 16));
            group->addChild (std::make_unique<AudioParameterInt>    (ParameterID { p + "octave", 1 },    lbl + "Octave",    1, 4, 1));
            group->addChild (std::make_unique<AudioParameterBool>   (ParameterID { p + "sync", 1 },      lbl + "Sync",      true));
            group->addChild (std::make_unique<AudioParameterChoice> (ParameterID { p + "rate_div", 1 },  lbl + "Rate Div",  divChoices, 3)); // 1/16
            group->addChild (std::make_unique<AudioParameterChoice> (ParameterID { p + "rate_feel", 1 }, lbl + "Rate Feel", feelChoices, 0));
            group->addChild (std::make_unique<AudioParameterFloat>  (ParameterID { p + "free_hz", 1 },   lbl + "Free Rate",
                                                                     NormalisableRange<float> (0.25f, 40.0f, 0.0f, 0.35f), 8.0f));
            group->addChild (std::make_unique<AudioParameterFloat>  (ParameterID { p + "length", 1 },    lbl + "Length",
                                                                     NormalisableRange<float> (0.05f, 1.50f, 0.01f), 0.75f));
            group->addChild (std::make_unique<AudioParameterFloat>  (ParameterID { p + "swing", 1 },     lbl + "Swing",
                                                                     NormalisableRange<float> (0.0f, 0.75f, 0.01f), 0.0f));
            group->addChild (std::make_unique<AudioParameterFloat>  (ParameterID { p + "slide", 1 },     lbl + "Slide",
                                                                     NormalisableRange<float> (0.0f, 500.0f, 0.0f, 0.35f), 0.0f));
            group->addChild (std::make_unique<AudioParameterBool>   (ParameterID { p + "latch", 1 },     lbl + "Latch",     false));
            group->addChild (std::make_unique<AudioParameterInt>    (ParameterID { p + "slot", 1 },      lbl + "Slot",      1, kNumPatternSlots, 1));

            layout.add (std::move (group));
        }
    }

    struct ArpParamPtrs
    {
        std::atomic<float>* on       = nullptr;
        std::atomic<float>* engine   = nullptr;
        std::atomic<float>* mode     = nullptr;
        std::atomic<float>* steps    = nullptr;
        std::atomic<float>* octave   = nullptr;
        std::atomic<float>* sync     = nullptr;
        std::atomic<float>* rateDiv  = nullptr;
        std::atomic<float>* rateFeel = nullptr;
        std::atomic<float>* freeHz   = nullptr;
        std::atomic<float>* length   = nullptr;
        std::atomic<float>* swing    = nullptr;
        std::atomic<float>* slideMs  = nullptr;
        std::atomic<float>* latch    = nullptr;
        std::atomic<float>* slot     = nullptr;

        void bind (juce::AudioProcessorValueTreeState& apvts, int arpIdx)
        {
            const auto p = arpPrefix (arpIdx);
            on       = apvts.getRawParameterValue (p + "on");
            engine   = apvts.getRawParameterValue (p + "engine");
            mode     = apvts.getRawParameterValue (p + "mode");
            steps    = apvts.getRawParameterValue (p + "steps");
            octave   = apvts.getRawParameterValue (p + "octave");
            sync     = apvts.getRawParameterValue (p + "sync");
            rateDiv  = apvts.getRawParameterValue (p + "rate_div");
            rateFeel = apvts.getRawParameterValue (p + "rate_feel");
            freeHz   = apvts.getRawParameterValue (p + "free_hz");
            length   = apvts.getRawParameterValue (p + "length");
            swing    = apvts.getRawParameterValue (p + "swing");
            slideMs  = apvts.getRawParameterValue (p + "slide");
            latch    = apvts.getRawParameterValue (p + "latch");
            slot     = apvts.getRawParameterValue (p + "slot");
        }
    };
}