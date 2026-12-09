#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <memory>

#include "FxKnob.h"
#include "PhaserDsp.h"
#include "PhaserParameters.h"

// ============================================================================
//  PhaserEditorComponent
//  Interfaz del Phaser (pestana EFFECTS):
//    - Cabecera: ON, MODE, STAGES (2..12 polos), SYNC + DIV y descripcion.
//    - Fila superior: RATE, DEPTH, CENTER, FEEDBACK, STEREO, MIX, OUTPUT.
//    - Fila inferior: analizador en vivo de respuesta en frecuencia / notches
//      (20 Hz - 20 kHz, L y R) + LFO SHAPE, LOW-CUT, WARMTH e INVERT.
//  Espacio de diseno de 1000 x 330. Solo cabecera.
// ============================================================================
namespace PhaserUI
{
    inline const juce::Colour kPink   { 0xffe0679f };
    inline const juce::Colour kCyan   { 0xff3fd0d4 };
    inline const juce::Colour kAmber  { 0xffe9b44c };
    inline const juce::Colour kOrange { 0xfff08a5d };

    inline const char* getDescription (PhaserMode m) noexcept
    {
        switch (m)
        {
            case PhaserMode::Classic:    return "TPT analog all-pass cascade (2-12 poles) with OTA feedback warmth.";
            case PhaserMode::BiPhase:    return "Dual-core stereo phaser with cross-feedback and offset phase sweep.";
            case PhaserMode::BarberUp:   return "Endless upward Shepard-style phaser sweep with seamless crossfade.";
            case PhaserMode::BarberDown: return "Endless downward Shepard-style phaser sweep with seamless crossfade.";
            case PhaserMode::Resonant:   return "2nd-order SVF all-pass stages for deep, vocal resonant notches.";
        }
        return "";
    }

    inline void setEnabledDimmed (juce::Component& c, bool enabled)
    {
        c.setEnabled (enabled);
        c.setAlpha (enabled ? 1.0f : 0.4f);
    }

    // Visor analitico en tiempo real de la curva de magnitud (notches y picos resonantes)
    class ResponseDisplay final : public juce::Component
    {
    public:
        explicit ResponseDisplay (const PhaserParams::RawParams& rawParams)
            : raw (rawParams)
        {
            setInterceptsMouseClicks (false, false);
        }

        void tick()
        {
            const auto s = raw.read();
            const float rate = s.sync ? PhaserParams::getSyncedRateHz (s.division, 120.0) : s.rateHz;
            visualPhase = phaser_dsp::wrap01 (visualPhase + rate * 0.04f);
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

            const auto a = b.reduced (10.0f);
            const float midY = a.getY() + a.getHeight() * 0.45f;

            // Rejilla logaritmica (100 Hz, 1 kHz, 10 kHz) y linea 0 dB
            g.setColour (juce::Colours::white.withAlpha (0.08f));
            g.drawLine (a.getX(), midY, a.getRight(), midY, 1.0f);
            for (float f : { 100.0f, 1000.0f, 10000.0f })
            {
                const float xNorm = std::log (f / 20.0f) / std::log (1000.0f);
                const float gx = a.getX() + a.getWidth() * xNorm;
                g.drawLine (gx, a.getY(), gx, a.getBottom(), 1.0f);
            }

            const float drift = 0.5f * std::sin (phaser_dsp::kTwoPi * (visualPhase * 0.37f));
            const float sh    = std::sin (phaser_dsp::kTwoPi * (visualPhase * 1.13f));

            auto evalChannelCurve = [&] (float phaseOffset, float centerScale, juce::Colour col, float strokeW)
            {
                float fc = cached.centerHz * centerScale;
                float fc2 = fc;
                bool dualBank = false;
                float hann0 = 1.0f, hann1 = 0.0f;

                if (cached.mode == PhaserMode::BarberUp || cached.mode == PhaserMode::BarberDown)
                {
                    dualBank = true;
                    const bool isDown = (cached.mode == PhaserMode::BarberDown);
                    const float u0Raw = phaser_dsp::wrap01 (visualPhase + phaseOffset);
                    const float u1Raw = phaser_dsp::wrap01 (u0Raw + 0.5f);
                    const float u0 = isDown ? (1.0f - u0Raw) : u0Raw;
                    const float u1 = isDown ? (1.0f - u1Raw) : u1Raw;
                    hann0 = 0.5f * (1.0f - std::cos (phaser_dsp::kTwoPi * u0));
                    hann1 = 0.5f * (1.0f - std::cos (phaser_dsp::kTwoPi * u1));
                    fc  = phaser_dsp::sweepFrequency (cached.centerHz, cached.depth, 2.0f * u0 - 1.0f, 48000.0);
                    fc2 = phaser_dsp::sweepFrequency (cached.centerHz, cached.depth, 2.0f * u1 - 1.0f, 48000.0);
                }
                else
                {
                    const float lfo = phaser_dsp::evalLfo (visualPhase + phaseOffset, cached.shape, drift, sh);
                    fc = phaser_dsp::sweepFrequency (cached.centerHz * centerScale, cached.depth, lfo, 48000.0);
                }

                const float mix = std::max (0.12f, cached.mix);
                const float fb  = cached.feedback * (cached.mode == PhaserMode::Resonant ? 0.85f : 1.0f);
                const float pol = cached.invert ? -1.0f : 1.0f;
                const float q   = 0.75f + 1.35f * std::abs (cached.feedback);

                auto stageTransfer = [&] (float f, float cutHz) -> std::complex<float>
                {
                    const float u = f / cutHz;
                    if (cached.mode == PhaserMode::Resonant)
                    {
                        const float singlePhi = -2.0f * std::atan2 (u / q, 1.0f - u * u);
                        const float totalPhi  = static_cast<float> (std::max (1, cached.stages / 2)) * singlePhi;
                        return { std::cos (totalPhi), std::sin (totalPhi) };
                    }
                    const float singlePhi = -2.0f * std::atan (u);
                    const float totalPhi  = static_cast<float> (cached.stages) * singlePhi;
                    return { std::cos (totalPhi), std::sin (totalPhi) };
                };

                constexpr int kPoints = 128;
                juce::Path path;
                for (int i = 0; i <= kPoints; ++i)
                {
                    const float xNorm = static_cast<float> (i) / static_cast<float> (kPoints);
                    const float f = 20.0f * std::pow (1000.0f, xNorm);

                    std::complex<float> hWet;
                    if (dualBank)
                    {
                        const auto h0 = stageTransfer (f, fc);
                        const auto h1 = stageTransfer (f, fc2);
                        hWet = (h0 / (1.0f - fb * h0)) * hann0 + (h1 / (1.0f - fb * h1)) * hann1;
                    }
                    else
                    {
                        const auto h0 = stageTransfer (f, fc);
                        hWet = h0 / (1.0f - fb * h0);
                    }

                    const std::complex<float> hTot = (1.0f - mix) + mix * pol * hWet;
                    const float mag = std::max (0.04f, std::abs (hTot));
                    const float db  = std::clamp (20.0f * std::log10 (mag), -24.0f, 14.0f);

                    const float px = a.getX() + a.getWidth() * xNorm;
                    const float py = midY - (db / 24.0f) * (a.getHeight() * 0.55f);
                    const float clampedPy = std::clamp (py, a.getY() + 2.0f, a.getBottom() - 2.0f);

                    if (i == 0) path.startNewSubPath (px, clampedPy);
                    else        path.lineTo (px, clampedPy);
                }

                g.setColour (col.withAlpha (cached.on ? 0.92f : 0.35f));
                g.strokePath (path, juce::PathStrokeType (strokeW));
            };

            const float rPhase = (cached.mode == PhaserMode::BiPhase || cached.mode == PhaserMode::BarberUp || cached.mode == PhaserMode::BarberDown)
                                     ? (0.25f * cached.spread)
                                     : (0.5f * cached.spread);
            const float rScale = (cached.mode == PhaserMode::BiPhase) ? (1.0f + 0.14f * cached.spread) : 1.0f;

            evalChannelCurve (rPhase, rScale, kCyan, 1.6f);
            evalChannelCurve (0.0f,   1.0f,   kPink, 2.0f);
        }

    private:
        const PhaserParams::RawParams& raw;
        PhaserParams::Settings cached;
        float visualPhase = 0.0f;
    };
}

// ============================================================================
class PhaserEditorComponent final : public juce::Component, private juce::Timer
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 330;

    explicit PhaserEditorComponent (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts), display (raw)
    {
        using namespace FxUI;
        using namespace PhaserUI;

        rawMode = apvts.getRawParameterValue (PhaserParams::kMode);
        rawSync = apvts.getRawParameterValue (PhaserParams::kSync);

        onBtn.setButtonText ("ON");
        onBtn.setClickingTogglesState (true);
        onBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        onBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (onBtn);
        onA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, PhaserParams::kOn, onBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (PhaserParams::kMode)))
            modeBox.addItemList (choice->choices, 1);
        addAndMakeVisible (modeBox);
        modeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, PhaserParams::kMode, modeBox);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (PhaserParams::kStages)))
            stagesBox.addItemList (choice->choices, 1);
        addAndMakeVisible (stagesBox);
        stagesA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, PhaserParams::kStages, stagesBox);

        syncBtn.setButtonText ("SYNC");
        syncBtn.setClickingTogglesState (true);
        syncBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        syncBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (syncBtn);
        syncA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, PhaserParams::kSync, syncBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (PhaserParams::kDiv)))
            divBox.addItemList (choice->choices, 1);
        addAndMakeVisible (divBox);
        divA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, PhaserParams::kDiv, divBox);

        rate    .setup (*this, apvts, "RATE",     PhaserParams::kRate,     kPink,  Display::Unipolar);
        depth   .setup (*this, apvts, "DEPTH",    PhaserParams::kDepth,    kPink,  Display::Unipolar);
        center  .setup (*this, apvts, "CENTER",   PhaserParams::kCenter,   kPink,  Display::Unipolar);
        feedback.setup (*this, apvts, "FEEDBACK", PhaserParams::kFeedback, kPink,  Display::Bipolar);
        feedback.slider.setDoubleClickReturnValue (true, 0.0);
        spread  .setup (*this, apvts, "STEREO",   PhaserParams::kSpread,   kPink,  Display::Unipolar);
        mix     .setup (*this, apvts, "MIX",      PhaserParams::kMix,      kAmber, Display::Unipolar);
        output  .setup (*this, apvts, "OUTPUT",   PhaserParams::kOutput,   kAmber, Display::Integer);

        shapeLabel.setText ("LFO SHAPE", juce::dontSendNotification);
        shapeLabel.setJustificationType (juce::Justification::centredLeft);
        shapeLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (shapeLabel);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (PhaserParams::kShape)))
            shapeBox.addItemList (choice->choices, 1);
        addAndMakeVisible (shapeBox);
        shapeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, PhaserParams::kShape, shapeBox);

        lowCut.setup (*this, apvts, "LOW-CUT", PhaserParams::kLowCut, kCyan,   Display::Unipolar);
        warmth.setup (*this, apvts, "WARMTH",  PhaserParams::kWarmth, kOrange, Display::Unipolar);

        invertBtn.setButtonText ("INVERT");
        invertBtn.setClickingTogglesState (true);
        invertBtn.setColour (juce::TextButton::buttonOnColourId, kPink);
        invertBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a0a12));
        addAndMakeVisible (invertBtn);
        invertA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, PhaserParams::kInvert, invertBtn);

        descriptionLabel.setJustificationType (juce::Justification::centredLeft);
        descriptionLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.45f));
        addAndMakeVisible (descriptionLabel);

        addAndMakeVisible (display);
    }

    ~PhaserEditorComponent() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        const float s = static_cast<float> (getWidth()) / static_cast<float> (kDesignW);
        auto S = [s] (int v) { return juce::roundToInt (static_cast<float> (v) * s); };

        const juce::Colour title = juce::Colours::white.withAlpha (0.65f);

        g.setColour (title);
        g.setFont (juce::Font (juce::FontOptions (12.5f * s, juce::Font::bold)));
        g.drawText ("PHASER", S (20), S (9), S (60), S (18), juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawHorizontalLine (S (176), 0.0f, static_cast<float> (getWidth()));

        g.setColour (title);
        g.drawText ("NOTCH RESPONSE", S (20), S (182), S (200), S (18), juce::Justification::left);
        g.drawText ("MODULATION & TONE", S (390), S (182), S (300), S (18), juce::Justification::left);
    }

    void resized() override
    {
        const float s = static_cast<float> (getWidth()) / static_cast<float> (kDesignW);
        auto S = [s] (int v) { return juce::roundToInt (static_cast<float> (v) * s); };

        onBtn    .setBounds (S (88),  S (4), S (54),  S (26));
        modeBox  .setBounds (S (154), S (4), S (142), S (26));
        stagesBox.setBounds (S (304), S (4), S (98),  S (26));
        syncBtn  .setBounds (S (410), S (4), S (56),  S (26));
        divBox   .setBounds (S (472), S (4), S (82),  S (26));

        descriptionLabel.setFont (juce::Font (juce::FontOptions (11.5f * s)));
        descriptionLabel.setBounds (S (566), S (6), S (414), S (24));

        rate    .place (20,  44, 80, 96, s);
        depth   .place (110, 44, 80, 96, s);
        center  .place (200, 44, 80, 96, s);
        feedback.place (290, 44, 80, 96, s);
        spread  .place (380, 44, 80, 96, s);
        mix     .place (520, 44, 80, 96, s);
        output  .place (610, 44, 80, 96, s);

        display.setBounds (S (20), S (204), S (330), S (118));

        shapeLabel.setFont (juce::Font (juce::FontOptions (13.0f * s)));
        shapeLabel.setBounds (S (390), S (204), S (118), S (22));
        shapeBox.setBounds (S (390), S (242), S (118), S (26));

        lowCut.place (530, 204, 80, 96, s);
        warmth.place (620, 204, 80, 96, s);
        invertBtn.setBounds (S (722), S (242), S (92), S (26));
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

        const int  mode = std::clamp (static_cast<int> (rawMode->load (std::memory_order_relaxed)), 0, kNumPhaserModes - 1);
        const bool sync = rawSync->load (std::memory_order_relaxed) > 0.5f;

        if (cacheValid && mode == cachedMode && sync == cachedSync)
            return;

        const bool modeChanged = (! cacheValid) || (mode != cachedMode);

        cacheValid = true;
        cachedMode = mode;
        cachedSync = sync;

        const auto m = static_cast<PhaserMode> (mode);
        const bool isBarber = (m == PhaserMode::BarberUp || m == PhaserMode::BarberDown);

        rate.setActive (! sync);
        PhaserUI::setEnabledDimmed (divBox, sync);
        PhaserUI::setEnabledDimmed (shapeBox, ! isBarber);
        PhaserUI::setEnabledDimmed (shapeLabel, ! isBarber);

        if (modeChanged)
        {
            descriptionLabel.setText (PhaserUI::getDescription (m), juce::dontSendNotification);
            repaint();
        }
    }

    PhaserParams::RawParams raw;
    PhaserUI::ResponseDisplay display;

    FxUI::Knob rate, depth, center, feedback, spread, mix, output, lowCut, warmth;
    juce::TextButton onBtn, syncBtn, invertBtn;
    juce::ComboBox modeBox, stagesBox, divBox, shapeBox;
    juce::Label shapeLabel, descriptionLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA, syncA, invertA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeA, stagesA, divA, shapeA;

    std::atomic<float>* rawMode = nullptr;
    std::atomic<float>* rawSync = nullptr;

    int cachedMode  = -1;
    bool cachedSync = false;
    bool cacheValid = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PhaserEditorComponent)
};
