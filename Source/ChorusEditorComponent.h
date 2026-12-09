#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "ChorusDsp.h"
#include "ChorusParameters.h"
#include "FxKnob.h"

// ============================================================================
//  ChorusEditorComponent
//  Interfaz del Chorus (pestana EFFECTS):
//    - Cabecera: ON, selector de modo, SYNC + division ritmica y descripcion.
//    - Fila superior: RATE, DEPTH, DELAY, FEEDBACK, STEREO, MIX, OUTPUT.
//    - Fila inferior: visor animado de modulacion (L/R/fases) + LFO SHAPE,
//      LOW-CUT, HIGH-CUT y WARMTH.
//  Espacio de diseno de 1000 x 330. Solo cabecera.
// ============================================================================
namespace ChorusUI
{
    inline const juce::Colour kGreen  { 0xff8be04e };
    inline const juce::Colour kCyan   { 0xff3fd0d4 };
    inline const juce::Colour kAmber  { 0xffe9b44c };
    inline const juce::Colour kOrange { 0xfff08a5d };

    inline const char* getDescription (ChorusMode m) noexcept
    {
        switch (m)
        {
            case ChorusMode::Classic:   return "Dual-phase BBD analog chorus. Warm, lush stereo movement.";
            case ChorusMode::Dimension: return "Studio spatial enhancer: wide stereo image with minimal pitch wobble.";
            case ChorusMode::Ensemble:  return "3-phase Tri-Chorus (0/120/240 deg) for thick strings and synth pads.";
            case ChorusMode::Detune:    return "Micro-pitch stereo doubler: widens basses and leads without LFO swirl.";
            case ChorusMode::Vibrato:   return "Stereo pitch vibrato / tape warble. 100% Mix gives pure pitch modulation.";
        }
        return "";
    }

    inline void setEnabledDimmed (juce::Component& c, bool enabled)
    {
        c.setEnabled (enabled);
        c.setAlpha (enabled ? 1.0f : 0.4f);
    }

    // Visor animado de las curvas de modulacion L/R del Chorus
    class ModulationDisplay final : public juce::Component
    {
    public:
        explicit ModulationDisplay (const ChorusParams::RawParams& rawParams)
            : raw (rawParams)
        {
            setInterceptsMouseClicks (false, false);
        }

        void tick()
        {
            const auto s = raw.read();
            const float rate = s.sync ? ChorusParams::getSyncedRateHz (s.division, 120.0) : s.rateHz;
            // Avanza fase visual suavemente (~15 Hz de refresco)
            visualPhase = chorus_dsp::wrap01 (visualPhase + rate * 0.04f);
            cached = s;
            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour (juce::Colour (0xff1a1b22));
            g.fillRoundedRectangle (b, 6.0f);
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawRoundedRectangle (b.reduced (0.5f), 6.0f, 1.0f);

            const auto a = b.reduced (12.0f);
            const float cy = a.getCentreY();

            g.setColour (juce::Colours::white.withAlpha (0.10f));
            g.drawLine (a.getX(), cy, a.getRight(), cy, 1.0f);

            if (cached.mode == ChorusMode::Detune)
            {
                // Barras simetricas de micro-detune L (-cents) y R (+cents)
                const float amt = cached.depth * (0.25f + 0.75f * cached.spread);
                const float halfH = a.getHeight() * 0.42f * amt;
                const float barW  = a.getWidth() * 0.32f;

                g.setColour (kGreen.withAlpha (cached.on ? 0.85f : 0.35f));
                g.fillRoundedRectangle (a.getX() + a.getWidth() * 0.12f, cy, barW, std::max (2.0f, halfH), 3.0f);

                g.setColour (kCyan.withAlpha (cached.on ? 0.85f : 0.35f));
                g.fillRoundedRectangle (a.getRight() - a.getWidth() * 0.12f - barW, cy - std::max (2.0f, halfH), barW, std::max (2.0f, halfH), 3.0f);

                g.setColour (juce::Colours::white.withAlpha (0.55f));
                g.setFont (juce::Font (juce::FontOptions (11.0f)));
                const float cents = 28.0f * amt;
                g.drawText ("L -" + juce::String (cents, 1) + " ct", a.toNearestInt(), juce::Justification::bottomLeft);
                g.drawText ("R +" + juce::String (cents, 1) + " ct", a.toNearestInt(), juce::Justification::topRight);
                return;
            }

            constexpr int kPoints = 140;
            const float amp = a.getHeight() * 0.40f * std::max (0.06f, cached.depth);
            const float alpha = cached.on ? 0.95f : 0.35f;

            auto drawWave = [&] (float phaseOffset, juce::Colour col, float strokeW)
            {
                juce::Path path;
                for (int i = 0; i <= kPoints; ++i)
                {
                    const float norm = static_cast<float> (i) / static_cast<float> (kPoints);
                    const float ph   = visualPhase + norm + phaseOffset;
                    const float drift = 0.5f * std::sin (chorus_dsp::kTwoPi * (ph * 0.37f));
                    const float yVal = chorus_dsp::evalLfo (ph, cached.shape, drift);

                    const float px = a.getX() + a.getWidth() * norm;
                    const float py = cy - yVal * amp;

                    if (i == 0) path.startNewSubPath (px, py);
                    else        path.lineTo (px, py);
                }
                g.setColour (col.withAlpha (alpha));
                g.strokePath (path, juce::PathStrokeType (strokeW));
            };

            if (cached.mode == ChorusMode::Ensemble)
            {
                drawWave (0.0f,         kGreen, 2.0f);
                drawWave (0.3333333f,   kCyan,  1.8f);
                drawWave (0.6666667f,   kAmber, 1.6f);
            }
            else if (cached.mode == ChorusMode::Dimension)
            {
                drawWave (0.0f,                        kGreen, 2.0f);
                drawWave (0.5f * cached.spread,        kCyan,  2.0f);
                drawWave (0.5f,                        kGreen.withAlpha (0.45f), 1.3f);
                drawWave (0.5f + 0.5f * cached.spread, kCyan.withAlpha (0.45f),  1.3f);
            }
            else
            {
                const float rOff = (cached.mode == ChorusMode::Vibrato ? 0.25f : 0.5f) * cached.spread;
                drawWave (0.0f, kGreen, 2.0f);
                drawWave (rOff, kCyan,  2.0f);
            }
        }

    private:
        const ChorusParams::RawParams& raw;
        ChorusParams::Settings cached;
        float visualPhase = 0.0f;
    };
}

// ============================================================================
class ChorusEditorComponent final : public juce::Component, private juce::Timer
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 330;

    explicit ChorusEditorComponent (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts), display (raw)
    {
        using namespace FxUI;
        using namespace ChorusUI;

        rawMode = apvts.getRawParameterValue (ChorusParams::kMode);
        rawSync = apvts.getRawParameterValue (ChorusParams::kSync);

        onBtn.setButtonText ("ON");
        onBtn.setClickingTogglesState (true);
        onBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        onBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (onBtn);
        onA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, ChorusParams::kOn, onBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (ChorusParams::kMode)))
            modeBox.addItemList (choice->choices, 1);
        addAndMakeVisible (modeBox);
        modeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, ChorusParams::kMode, modeBox);

        syncBtn.setButtonText ("SYNC");
        syncBtn.setClickingTogglesState (true);
        syncBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        syncBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (syncBtn);
        syncA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, ChorusParams::kSync, syncBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (ChorusParams::kDiv)))
            divBox.addItemList (choice->choices, 1);
        addAndMakeVisible (divBox);
        divA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, ChorusParams::kDiv, divBox);

        rate    .setup (*this, apvts, "RATE",     ChorusParams::kRate,     kGreen, Display::Unipolar);
        depth   .setup (*this, apvts, "DEPTH",    ChorusParams::kDepth,    kGreen, Display::Unipolar);
        delay   .setup (*this, apvts, "DELAY",    ChorusParams::kDelay,    kGreen, Display::Unipolar);
        feedback.setup (*this, apvts, "FEEDBACK", ChorusParams::kFeedback, kGreen, Display::Bipolar);
        feedback.slider.setDoubleClickReturnValue (true, 0.0);
        spread  .setup (*this, apvts, "STEREO",   ChorusParams::kSpread,   kGreen, Display::Unipolar);
        mix     .setup (*this, apvts, "MIX",      ChorusParams::kMix,      kAmber, Display::Unipolar);
        output  .setup (*this, apvts, "OUTPUT",   ChorusParams::kOutput,   kAmber, Display::Integer);

        shapeLabel.setText ("LFO SHAPE", juce::dontSendNotification);
        shapeLabel.setJustificationType (juce::Justification::centredLeft);
        shapeLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (shapeLabel);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (ChorusParams::kShape)))
            shapeBox.addItemList (choice->choices, 1);
        addAndMakeVisible (shapeBox);
        shapeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, ChorusParams::kShape, shapeBox);

        lowCut .setup (*this, apvts, "LOW-CUT",  ChorusParams::kLowCut,  kCyan,  Display::Unipolar);
        highCut.setup (*this, apvts, "HIGH-CUT", ChorusParams::kHighCut, kCyan,  Display::Unipolar);
        warmth .setup (*this, apvts, "WARMTH",   ChorusParams::kWarmth,  kGreen, Display::Unipolar);

        descriptionLabel.setJustificationType (juce::Justification::centredLeft);
        descriptionLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.45f));
        addAndMakeVisible (descriptionLabel);

        addAndMakeVisible (display);
    }

    ~ChorusEditorComponent() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        const float s = static_cast<float> (getWidth()) / static_cast<float> (kDesignW);
        auto S = [s] (int v) { return juce::roundToInt (static_cast<float> (v) * s); };

        const juce::Colour title = juce::Colours::white.withAlpha (0.65f);

        g.setColour (title);
        g.setFont (juce::Font (juce::FontOptions (12.5f * s, juce::Font::bold)));
        g.drawText ("CHORUS", S (20), S (9), S (60), S (18), juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawHorizontalLine (S (176), 0.0f, static_cast<float> (getWidth()));

        g.setColour (title);
        g.drawText ("MODULATION", S (20), S (182), S (200), S (18), juce::Justification::left);
        g.drawText ("TONE & CHARACTER", S (390), S (182), S (300), S (18), juce::Justification::left);
    }

    void resized() override
    {
        const float s = static_cast<float> (getWidth()) / static_cast<float> (kDesignW);
        auto S = [s] (int v) { return juce::roundToInt (static_cast<float> (v) * s); };

        onBtn  .setBounds (S (88),  S (4), S (56),  S (26));
        modeBox.setBounds (S (160), S (4), S (150), S (26));
        syncBtn.setBounds (S (320), S (4), S (60),  S (26));
        divBox .setBounds (S (388), S (4), S (86),  S (26));

        descriptionLabel.setFont (juce::Font (juce::FontOptions (11.5f * s)));
        descriptionLabel.setBounds (S (490), S (6), S (490), S (24));

        rate    .place (20,  44, 80, 96, s);
        depth   .place (110, 44, 80, 96, s);
        delay   .place (200, 44, 80, 96, s);
        feedback.place (290, 44, 80, 96, s);
        spread  .place (380, 44, 80, 96, s);
        mix     .place (520, 44, 80, 96, s);
        output  .place (610, 44, 80, 96, s);

        display.setBounds (S (20), S (204), S (330), S (118));

        shapeLabel.setFont (juce::Font (juce::FontOptions (13.0f * s)));
        shapeLabel.setBounds (S (390), S (204), S (118), S (22));
        shapeBox.setBounds (S (390), S (242), S (118), S (26));

        lowCut .place (530, 204, 80, 96, s);
        highCut.place (620, 204, 80, 96, s);
        warmth .place (710, 204, 80, 96, s);
    }

    void visibilityChanged() override
    {
        if (isVisible())
        {
            cacheValid = false;
            timerCallback();
            startTimerHz (15);
        }
        else
        {
            stopTimer();
        }
    }

private:
    void timerCallback() override
    {
        if (! isShowing())
            return;

        display.tick();

        const int  mode = std::clamp (static_cast<int> (rawMode->load (std::memory_order_relaxed)), 0, kNumChorusModes - 1);
        const bool sync = rawSync->load (std::memory_order_relaxed) > 0.5f;

        if (cacheValid && mode == cachedMode && sync == cachedSync)
            return;

        const bool modeChanged = (! cacheValid) || (mode != cachedMode);

        cacheValid = true;
        cachedMode = mode;
        cachedSync = sync;

        const auto m = static_cast<ChorusMode> (mode);
        const bool isDetune = (m == ChorusMode::Detune);

        rate.setActive (! sync);
        ChorusUI::setEnabledDimmed (divBox, sync);
        ChorusUI::setEnabledDimmed (shapeBox, ! isDetune);
        ChorusUI::setEnabledDimmed (shapeLabel, ! isDetune);

        if (modeChanged)
        {
            descriptionLabel.setText (ChorusUI::getDescription (m), juce::dontSendNotification);
            repaint();
        }
    }

    ChorusParams::RawParams raw;
    ChorusUI::ModulationDisplay display;

    FxUI::Knob rate, depth, delay, feedback, spread, mix, output, lowCut, highCut, warmth;
    juce::TextButton onBtn, syncBtn;
    juce::ComboBox modeBox, divBox, shapeBox;
    juce::Label shapeLabel, descriptionLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA, syncA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeA, divA, shapeA;

    std::atomic<float>* rawMode = nullptr;
    std::atomic<float>* rawSync = nullptr;

    int cachedMode  = -1;
    bool cachedSync = false;
    bool cacheValid = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChorusEditorComponent)
};
