#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <memory>

#include "FlangerDsp.h"
#include "FlangerParameters.h"
#include "FxKnob.h"

// ============================================================================
//  FlangerEditorComponent
//  Interfaz del Flanger (pestana EFFECTS):
//    - Cabecera: ON, MODE, SYNC + DIV y descripcion.
//    - Fila superior: RATE, DEPTH, DELAY, FEEDBACK, STEREO, MIX, OUTPUT.
//    - Fila inferior: analizador en vivo del espectro de peine (L/R) +
//      LFO SHAPE, LOW-CUT, HIGH-CUT, WARMTH e INVERT.
//  Espacio de diseno de 1000 x 330. Solo cabecera.
// ============================================================================
namespace FlangerUI
{
    inline const juce::Colour kAmber  { 0xffe9b44c };
    inline const juce::Colour kCyan   { 0xff3fd0d4 };
    inline const juce::Colour kOrange { 0xfff08a5d };

    inline const char* getDescription (FlangerMode m) noexcept
    {
        switch (m)
        {
            case FlangerMode::ThroughZero: return "Classic tape flanger sweeping right through the zero-delay null point.";
            case FlangerMode::AnalogBBD:   return "Exponential BBD clock sweep with warm analog saturation.";
            case FlangerMode::Jet:         return "High-resonance precision comb flanger for aggressive jet sweeps.";
            case FlangerMode::StereoCross: return "Cross-coupled L/R feedback loop for wide rotating comb textures.";
            case FlangerMode::DualTap:     return "Complementary dual-tap comb stage for rich, dense harmonic motion.";
        }
        return "";
    }

    inline void setEnabledDimmed (juce::Component& c, bool enabled)
    {
        c.setEnabled (enabled);
        c.setAlpha (enabled ? 1.0f : 0.4f);
    }

    // Visor analitico en tiempo real de la respuesta de peine (50 Hz - 12 kHz)
    class CombDisplay final : public juce::Component
    {
    public:
        explicit CombDisplay (const FlangerParams::RawParams& rawParams)
            : raw (rawParams)
        {
            setInterceptsMouseClicks (false, false);
        }

        void tick()
        {
            const auto s = raw.read();
            const float rate = s.sync ? FlangerParams::getSyncedRateHz (s.division, 120.0) : s.rateHz;
            visualPhase = flanger_dsp::wrap01 (visualPhase + rate * 0.04f);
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
            const float midY = a.getY() + a.getHeight() * 0.46f;

            g.setColour (juce::Colours::white.withAlpha (0.08f));
            g.drawLine (a.getX(), midY, a.getRight(), midY, 1.0f);

            // Rejilla logaritmica (50 Hz .. 12 kHz -> ratio 240)
            for (float f : { 200.0f, 1000.0f, 5000.0f })
            {
                const float xNorm = std::log (f / 50.0f) / std::log (240.0f);
                const float gx = a.getX() + a.getWidth() * xNorm;
                g.drawLine (gx, a.getY(), gx, a.getBottom(), 1.0f);
            }

            const float drift = 0.5f * std::sin (flanger_dsp::kTwoPi * (visualPhase * 0.37f));
            const float sh    = std::sin (flanger_dsp::kTwoPi * (visualPhase * 1.13f));

            auto drawChannel = [&] (float phaseOffset, juce::Colour col, float strokeW)
            {
                const float lfo01 = flanger_dsp::evalLfo01 (visualPhase + phaseOffset, cached.shape, drift, sh);
                const float dSec  = flanger_dsp::computeDelayMs (cached.mode, cached.delayMs, cached.depth, lfo01) * 0.001f;
                const float drySec = (cached.mode == FlangerMode::ThroughZero) ? (flanger_dsp::kTzDryRefMs * 0.001f) : 0.0f;

                float dSec2 = dSec;
                const bool isDual = (cached.mode == FlangerMode::DualTap);
                if (isDual)
                {
                    const float lfo01B = flanger_dsp::evalLfo01 (visualPhase + phaseOffset + 0.5f, cached.shape, -drift, -sh);
                    dSec2 = flanger_dsp::computeDelayMs (FlangerMode::AnalogBBD, cached.delayMs * 1.45f, cached.depth, lfo01B) * 0.001f;
                }

                const float mix = std::max (0.12f, cached.mix);
                const float fb  = cached.feedback;
                const float pol = cached.invert ? -1.0f : 1.0f;

                constexpr int kPoints = 150;
                juce::Path path;
                for (int i = 0; i <= kPoints; ++i)
                {
                    const float xNorm = static_cast<float> (i) / static_cast<float> (kPoints);
                    const float f     = 50.0f * std::pow (240.0f, xNorm);
                    const float theta = -flanger_dsp::kTwoPi * f * dSec;
                    const std::complex<float> z1 { std::cos (theta), std::sin (theta) };

                    std::complex<float> hWet = z1 / (1.0f - fb * z1);
                    if (isDual)
                    {
                        const float th2 = -flanger_dsp::kTwoPi * f * dSec2;
                        const std::complex<float> z2 { std::cos (th2), std::sin (th2) };
                        hWet = 0.65f * hWet + 0.45f * (z2 / (1.0f - fb * z2));
                    }

                    const float dryTh = -flanger_dsp::kTwoPi * f * drySec;
                    const std::complex<float> zDry { std::cos (dryTh), std::sin (dryTh) };
                    const std::complex<float> hTot = (1.0f - mix) * zDry + mix * pol * hWet;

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

            drawChannel (0.5f * cached.spread, kCyan,  1.6f);
            drawChannel (0.0f,                  kAmber, 2.0f);
        }

    private:
        const FlangerParams::RawParams& raw;
        FlangerParams::Settings cached;
        float visualPhase = 0.0f;
    };
}

// ============================================================================
class FlangerEditorComponent final : public juce::Component, private juce::Timer
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 330;

    explicit FlangerEditorComponent (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts), display (raw)
    {
        using namespace FxUI;
        using namespace FlangerUI;

        rawMode = apvts.getRawParameterValue (FlangerParams::kMode);
        rawSync = apvts.getRawParameterValue (FlangerParams::kSync);

        onBtn.setButtonText ("ON");
        onBtn.setClickingTogglesState (true);
        onBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        onBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (onBtn);
        onA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, FlangerParams::kOn, onBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (FlangerParams::kMode)))
            modeBox.addItemList (choice->choices, 1);
        addAndMakeVisible (modeBox);
        modeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, FlangerParams::kMode, modeBox);

        syncBtn.setButtonText ("SYNC");
        syncBtn.setClickingTogglesState (true);
        syncBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        syncBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (syncBtn);
        syncA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, FlangerParams::kSync, syncBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (FlangerParams::kDiv)))
            divBox.addItemList (choice->choices, 1);
        addAndMakeVisible (divBox);
        divA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, FlangerParams::kDiv, divBox);

        rate    .setup (*this, apvts, "RATE",     FlangerParams::kRate,     kAmber,  Display::Unipolar);
        depth   .setup (*this, apvts, "DEPTH",    FlangerParams::kDepth,    kAmber,  Display::Unipolar);
        delay   .setup (*this, apvts, "DELAY",    FlangerParams::kDelay,    kAmber,  Display::Unipolar);
        feedback.setup (*this, apvts, "FEEDBACK", FlangerParams::kFeedback, kAmber,  Display::Bipolar);
        feedback.slider.setDoubleClickReturnValue (true, 0.0);
        spread  .setup (*this, apvts, "STEREO",   FlangerParams::kSpread,   kAmber,  Display::Unipolar);
        mix     .setup (*this, apvts, "MIX",      FlangerParams::kMix,      kAmber,  Display::Unipolar);
        output  .setup (*this, apvts, "OUTPUT",   FlangerParams::kOutput,   kOrange, Display::Integer);

        shapeLabel.setText ("LFO SHAPE", juce::dontSendNotification);
        shapeLabel.setJustificationType (juce::Justification::centredLeft);
        shapeLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (shapeLabel);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (FlangerParams::kShape)))
            shapeBox.addItemList (choice->choices, 1);
        addAndMakeVisible (shapeBox);
        shapeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, FlangerParams::kShape, shapeBox);

        lowCut .setup (*this, apvts, "LOW-CUT",  FlangerParams::kLowCut,  kCyan,   Display::Unipolar);
        highCut.setup (*this, apvts, "HIGH-CUT", FlangerParams::kHighCut, kCyan,   Display::Unipolar);
        warmth .setup (*this, apvts, "WARMTH",   FlangerParams::kWarmth,  kOrange, Display::Unipolar);

        invertBtn.setButtonText ("INVERT");
        invertBtn.setClickingTogglesState (true);
        invertBtn.setColour (juce::TextButton::buttonOnColourId, kAmber);
        invertBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (invertBtn);
        invertA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, FlangerParams::kInvert, invertBtn);

        descriptionLabel.setJustificationType (juce::Justification::centredLeft);
        descriptionLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.45f));
        addAndMakeVisible (descriptionLabel);

        addAndMakeVisible (display);
    }

    ~FlangerEditorComponent() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        const float s = static_cast<float> (getWidth()) / static_cast<float> (kDesignW);
        auto S = [s] (int v) { return juce::roundToInt (static_cast<float> (v) * s); };

        const juce::Colour title = juce::Colours::white.withAlpha (0.65f);

        g.setColour (title);
        g.setFont (juce::Font (juce::FontOptions (12.5f * s, juce::Font::bold)));
        g.drawText ("FLANGER", S (20), S (9), S (64), S (18), juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawHorizontalLine (S (176), 0.0f, static_cast<float> (getWidth()));

        g.setColour (title);
        g.drawText ("COMB SPECTRUM", S (20), S (182), S (200), S (18), juce::Justification::left);
        g.drawText ("MODULATION & TONE", S (390), S (182), S (300), S (18), juce::Justification::left);
    }

    void resized() override
    {
        const float s = static_cast<float> (getWidth()) / static_cast<float> (kDesignW);
        auto S = [s] (int v) { return juce::roundToInt (static_cast<float> (v) * s); };

        onBtn  .setBounds (S (88),  S (4), S (56),  S (26));
        modeBox.setBounds (S (156), S (4), S (148), S (26));
        syncBtn.setBounds (S (314), S (4), S (58),  S (26));
        divBox .setBounds (S (378), S (4), S (84),  S (26));

        descriptionLabel.setFont (juce::Font (juce::FontOptions (11.5f * s)));
        descriptionLabel.setBounds (S (474), S (6), S (506), S (24));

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
        invertBtn.setBounds (S (812), S (242), S (92), S (26));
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

        const int  mode = std::clamp (static_cast<int> (rawMode->load (std::memory_order_relaxed)), 0, kNumFlangerModes - 1);
        const bool sync = rawSync->load (std::memory_order_relaxed) > 0.5f;

        if (cacheValid && mode == cachedMode && sync == cachedSync)
            return;

        const bool modeChanged = (! cacheValid) || (mode != cachedMode);

        cacheValid = true;
        cachedMode = mode;
        cachedSync = sync;

        rate.setActive (! sync);
        FlangerUI::setEnabledDimmed (divBox, sync);

        if (modeChanged)
        {
            descriptionLabel.setText (FlangerUI::getDescription (static_cast<FlangerMode> (mode)), juce::dontSendNotification);
            repaint();
        }
    }

    FlangerParams::RawParams raw;
    FlangerUI::CombDisplay display;

    FxUI::Knob rate, depth, delay, feedback, spread, mix, output, lowCut, highCut, warmth;
    juce::TextButton onBtn, syncBtn, invertBtn;
    juce::ComboBox modeBox, divBox, shapeBox;
    juce::Label shapeLabel, descriptionLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA, syncA, invertA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeA, divA, shapeA;

    std::atomic<float>* rawMode = nullptr;
    std::atomic<float>* rawSync = nullptr;

    int cachedMode  = -1;
    bool cachedSync = false;
    bool cacheValid = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FlangerEditorComponent)
};
