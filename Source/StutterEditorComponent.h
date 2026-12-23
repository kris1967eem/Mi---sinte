#pragma once

#include "FxKnob.h"
#include "StutterParameters.h"

// Panel de detalle del efecto STUTTER (espacio de diseno 1000 x 332)
class StutterEditorComponent final : public juce::Component
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 332;

    explicit StutterEditorComponent (juce::AudioProcessorValueTreeState& apvts)
    {
        using namespace StutterParams;
        const auto accent = juce::Colour (0xffff5c6c);

        setupBox (apvts, mode, modeLabel, "MODE", kMode, getModeNames(), modeA);
        setupBox (apvts, rate, rateLabel, "RATE / SLICE", kRate, getRateNames(), rateA);
        setupBox (apvts, interval, intervalLabel, "INTERVAL", kInterval, getIntervalNames(), intervalA);

        reverse.setButtonText ("REVERSE");
        reverse.setClickingTogglesState (true);
        reverse.setColour (juce::TextButton::buttonOnColourId, accent);
        addAndMakeVisible (reverse);
        reverseA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, kReverse, reverse);

        gate.setup    (*this, apvts, "GATE",    kGate,    accent, FxUI::Display::Unipolar);
        repeats.setup (*this, apvts, "REPEATS", kRepeats, accent, FxUI::Display::Integer);
        pitch.setup   (*this, apvts, "PITCH",   kPitch,   accent, FxUI::Display::Integer);
        decay.setup   (*this, apvts, "DECAY",   kDecay,   accent, FxUI::Display::Unipolar);
        smooth.setup  (*this, apvts, "SMOOTH",  kSmooth,  accent, FxUI::Display::Unipolar);
        mix.setup     (*this, apvts, "MIX",     kMix,     accent, FxUI::Display::Unipolar);

        mode.onChange = [this] { updateMode(); };
        updateMode();
    }

    void resized() override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        auto placeBox = [&] (juce::ComboBox& box, juce::Label& label, int x)
        {
            label.setFont (juce::Font (juce::FontOptions (13.0f * s)));
            label.setBounds (S (x), S (20), S (150), S (20));
            box.setBounds (S (x), S (44), S (150), S (28));
        };
        placeBox (mode, modeLabel, 40);
        placeBox (rate, rateLabel, 220);
        placeBox (interval, intervalLabel, 400);
        reverse.setBounds (S (580), S (44), S (120), S (28));

        FxUI::Knob* knobs[6] = { &gate, &repeats, &pitch, &decay, &smooth, &mix };
        for (int i = 0; i < 6; ++i)
            knobs[i]->place (40 + i * 155, 120, 120, 120, s);
    }

private:
    void setupBox (juce::AudioProcessorValueTreeState& apvts, juce::ComboBox& box, juce::Label& label,
                   const juce::String& text, const char* id, const juce::StringArray& items,
                   std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>& attach)
    {
        label.setText (text, juce::dontSendNotification);
        label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (label);
        box.addItemList (items, 1);
        addAndMakeVisible (box);
        attach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, id, box);
    }

    // Atenua los controles que no se usan en el modo actual
    void updateMode()
    {
        const bool loop = mode.getSelectedItemIndex() == 1;
        gate.setActive (! loop);
        repeats.setActive (loop);
        pitch.setActive (loop);
        decay.setActive (loop);
        interval.setEnabled (loop);
        reverse.setEnabled (loop);
    }

    juce::ComboBox mode, rate, interval;
    juce::Label modeLabel, rateLabel, intervalLabel;
    juce::TextButton reverse;
    FxUI::Knob gate, repeats, pitch, decay, smooth, mix;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeA, rateA, intervalA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> reverseA;
};
