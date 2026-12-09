#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "DistortionParameters.h"
#include "FxKnob.h"

// ============================================================================
//  DistortionEditorComponent
//  Interfaz de la Distorsion (pestana EFFECTS): interruptor ON, selector de TIPO y de CALIDAD (listas desplegables),
//  boton AUTO GAIN y los controles fijos: DRIVE, BIAS, SHAPE, TIGHT, TONE, MIX y OUTPUT.
//  Debajo: la curva de transferencia en vivo (sigue TIPO, DRIVE, BIAS, SHAPE y BITS) y un panel contextual:
//    Bitcrush  -> BITS y RATE
//    resto     -> nota sobre lo que hace SHAPE en ese tipo (el knob SHAPE se atenua si el tipo no lo usa)
//  Los valores de los knobs se muestran de 0 a 100 (bipolares de -100 a 100; dB y bits en enteros).
//  Todo va enlazado al APVTS (automatizable). Espacio de diseno de 1000 x 330. Solo cabecera.
// ============================================================================
namespace DistortionUI
{
    inline const juce::Colour kOrange { 0xfff08a5d };
    inline const juce::Colour kAmber  { 0xffe9b44c };

    inline const char* getDescription (distortion::Type t) noexcept
    {
        switch (t)
        {
            case distortion::Type::Tube:      return "Asymmetric triode stage. Warm, even harmonics.";
            case distortion::Type::Tape:      return "Tape saturation: treble compression, head bump, soft HF loss.";
            case distortion::Type::SoftClip:  return "Smooth tanh saturation. Classic odd harmonics.";
            case distortion::Type::Overdrive: return "Mid-focused overdrive: tight lows, singing mids and highs.";
            case distortion::Type::Fuzz:      return "Asymmetric exponential fuzz. Negative BIAS gets gated and spitty.";
            case distortion::Type::HardClip:  return "Brick-wall clipper: bright, aggressive, odd harmonics.";
            case distortion::Type::Wavefold:  return "Wavefolder: the signal folds back on itself.";
            case distortion::Type::Rectifier: return "Rectifier: clean, half-wave and full-wave (octave-up) blend.";
            case distortion::Type::Bitcrush:  return "Bit-depth and sample-rate reduction. Aliasing is the sound.";
        }
        return "";
    }

    inline bool usesShape (distortion::Type t) noexcept
    {
        return t == distortion::Type::Tube || t == distortion::Type::Fuzz
            || t == distortion::Type::Wavefold || t == distortion::Type::Rectifier;
    }

    inline const char* getShapeLabel (distortion::Type t) noexcept
    {
        switch (t)
        {
            case distortion::Type::Tube:      return "ASYMMETRY";
            case distortion::Type::Fuzz:      return "ASYMMETRY";
            case distortion::Type::Wavefold:  return "FOLD SHAPE";
            case distortion::Type::Rectifier: return "RECTIFY";
            default:                          break;
        }
        return "SHAPE";
    }

    inline const char* getShapeHelp (distortion::Type t) noexcept
    {
        switch (t)
        {
            case distortion::Type::Tube:      return "ASYMMETRY: how unevenly the two half-cycles clip. More = more even harmonics (warmth).";
            case distortion::Type::Fuzz:      return "ASYMMETRY: height of the negative half-cycle. 0 = symmetric, 100 = very lopsided.";
            case distortion::Type::Wavefold:  return "FOLD SHAPE: 0 = smooth sine fold, 100 = sharp triangle fold. DRIVE sets how many folds.";
            case distortion::Type::Rectifier: return "RECTIFY: 0 = clean, 50 = half-wave, 100 = full-wave (adds an octave up).";
            default:                          break;
        }
        return "This type has no SHAPE control. DRIVE, BIAS, TIGHT and TONE shape the sound.";
    }

    // Curva de transferencia estatica (entrada -1..1 en horizontal, salida normalizada en vertical)
    class TransferDisplay final : public juce::Component
    {
    public:
        explicit TransferDisplay (const DistortionParams::RawParams& rawParams) : raw (rawParams)
        {
            setInterceptsMouseClicks (false, false);
        }

        // Repinta solo si algo que afecta a la curva ha cambiado
        void refresh()
        {
            const auto s = raw.read();
            if (s.type != last.type || s.drive != last.drive || s.bias != last.bias
                || s.shape != last.shape || s.bits != last.bits)
            {
                last = s;
                repaint();
            }
        }

        void paint (juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour (juce::Colour (0xff1a1b22));
            g.fillRoundedRectangle (b, 6.0f);
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawRoundedRectangle (b.reduced (0.5f), 6.0f, 1.0f);

            const auto a = b.reduced (12.0f);
            const float cx = a.getCentreX();
            const float cy = a.getCentreY();

            g.setColour (juce::Colours::white.withAlpha (0.10f));
            g.drawLine (a.getX(), cy, a.getRight(), cy, 1.0f);
            g.drawLine (cx, a.getY(), cx, a.getBottom(), 1.0f);

            // Referencia: sin distorsion (diagonal)
            g.setColour (juce::Colours::white.withAlpha (0.16f));
            g.drawLine (a.getX(), a.getBottom(), a.getRight(), a.getY(), 1.0f);

            constexpr int kPoints = 240;
            float ys[kPoints + 1];
            float peak = 1.0f;

            for (int i = 0; i <= kPoints; ++i)
            {
                const float x = -1.0f + 2.0f * (float) i / (float) kPoints;
                ys[i] = distortion::curve (last, x);
                peak = std::max (peak, std::abs (ys[i]));
            }

            juce::Path path;
            for (int i = 0; i <= kPoints; ++i)
            {
                const float px = a.getX() + a.getWidth() * (float) i / (float) kPoints;
                const float py = cy - (ys[i] / peak) * a.getHeight() * 0.5f;

                if (i == 0)
                    path.startNewSubPath (px, py);
                else
                    path.lineTo (px, py);
            }

            g.setColour (kOrange);
            g.strokePath (path, juce::PathStrokeType (2.0f));
        }

    private:
        const DistortionParams::RawParams& raw;
        distortion::Settings last;
    };
}

// ============================================================================
class DistortionEditorComponent final : public juce::Component, private juce::Timer
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 330;

    explicit DistortionEditorComponent (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts), display (raw)
    {
        using namespace FxUI;
        using namespace DistortionUI;

        rawType = apvts.getRawParameterValue (DistortionParams::kType);

        onBtn.setButtonText ("ON");
        onBtn.setClickingTogglesState (true);
        onBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        onBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (onBtn);
        onA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, DistortionParams::kOn, onBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (DistortionParams::kType)))
            typeBox.addItemList (choice->choices, 1);
        addAndMakeVisible (typeBox);
        typeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, DistortionParams::kType, typeBox);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (DistortionParams::kQuality)))
            qualityBox.addItemList (choice->choices, 1);
        addAndMakeVisible (qualityBox);
        qualityA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, DistortionParams::kQuality, qualityBox);

        autoBtn.setButtonText ("AUTO GAIN");
        autoBtn.setClickingTogglesState (true);
        autoBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        autoBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (autoBtn);
        autoA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, DistortionParams::kAuto, autoBtn);

        drive .setup (*this, apvts, "DRIVE",  DistortionParams::kDrive,  kOrange, Display::Unipolar);
        bias  .setup (*this, apvts, "BIAS",   DistortionParams::kBias,   kOrange, Display::Bipolar);
        shape .setup (*this, apvts, "SHAPE",  DistortionParams::kShape,  kOrange, Display::Unipolar);
        tight .setup (*this, apvts, "TIGHT",  DistortionParams::kTight,  kOrange, Display::Unipolar);
        tone  .setup (*this, apvts, "TONE",   DistortionParams::kTone,   kOrange, Display::Bipolar);
        mix   .setup (*this, apvts, "MIX",    DistortionParams::kMix,    kAmber,  Display::Unipolar);
        output.setup (*this, apvts, "OUTPUT", DistortionParams::kOutput, kAmber,  Display::Integer);
        bits  .setup (*this, apvts, "BITS",   DistortionParams::kBits,   kOrange, Display::Integer);
        rate  .setup (*this, apvts, "RATE",   DistortionParams::kRate,   kOrange, Display::Unipolar);

        descriptionLabel.setJustificationType (juce::Justification::centredLeft);
        descriptionLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.45f));
        addAndMakeVisible (descriptionLabel);

        hintLabel.setJustificationType (juce::Justification::topLeft);
        hintLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.45f));
        addAndMakeVisible (hintLabel);

        addAndMakeVisible (display);

        bits.setShown (false);
        rate.setShown (false);
    }

    ~DistortionEditorComponent() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        const juce::Colour title = juce::Colours::white.withAlpha (0.65f);

        g.setColour (title);
        g.setFont (juce::Font (juce::FontOptions (12.5f * s, juce::Font::bold)));
        g.drawText ("DISTORTION", S (20), S (9), S (66), S (18), juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawHorizontalLine (S (176), 0.0f, (float) getWidth());

        g.setColour (title);
        g.drawText ("TRANSFER CURVE", S (20), S (182), S (200), S (18), juce::Justification::left);

        const bool crush = cachedType == (int) distortion::Type::Bitcrush;
        g.drawText (crush ? "BITCRUSH SETTINGS" : "SHAPE CONTROL", S (390), S (182), S (300), S (18), juce::Justification::left);
    }

    void resized() override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        onBtn.setBounds (S (88), S (4), S (56), S (26));
        typeBox.setBounds (S (160), S (4), S (170), S (26));
        qualityBox.setBounds (S (340), S (4), S (130), S (26));
        autoBtn.setBounds (S (480), S (4), S (92), S (26));

        descriptionLabel.setFont (juce::Font (juce::FontOptions (11.5f * s)));
        descriptionLabel.setBounds (S (590), S (6), S (390), S (24));

        drive .place (20,  44, 80, 96, s);
        bias  .place (110, 44, 80, 96, s);
        shape .place (200, 44, 80, 96, s);
        tight .place (290, 44, 80, 96, s);
        tone  .place (380, 44, 80, 96, s);
        mix   .place (520, 44, 80, 96, s);
        output.place (610, 44, 80, 96, s);

        display.setBounds (S (20), S (204), S (330), S (118));

        bits.place (390, 204, 80, 96, s);
        rate.place (480, 204, 80, 96, s);

        hintLabel.setFont (juce::Font (juce::FontOptions (12.5f * s)));
        hintLabel.setBounds (S (390), S (206), S (590), S (70));
    }

    void visibilityChanged() override
    {
        if (isVisible())
        {
            cachedType = -1;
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

        display.refresh();

        const int t = juce::jlimit (0, distortion::kNumTypes - 1, (int) rawType->load());
        if (t == cachedType)
            return;

        cachedType = t;
        const auto type = (distortion::Type) t;
        const bool crush = type == distortion::Type::Bitcrush;

        bits.setShown (crush);
        rate.setShown (crush);
        hintLabel.setVisible (! crush);

        shape.setActive (DistortionUI::usesShape (type));
        shape.label.setText (DistortionUI::getShapeLabel (type), juce::dontSendNotification);

        descriptionLabel.setText (DistortionUI::getDescription (type), juce::dontSendNotification);
        hintLabel.setText (DistortionUI::getShapeHelp (type), juce::dontSendNotification);
        repaint();
    }

    DistortionParams::RawParams raw;
    DistortionUI::TransferDisplay display;

    FxUI::Knob drive, bias, shape, tight, tone, mix, output, bits, rate;
    juce::TextButton onBtn, autoBtn;
    juce::ComboBox typeBox, qualityBox;
    juce::Label descriptionLabel, hintLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA, autoA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> typeA, qualityA;

    std::atomic<float>* rawType = nullptr;
    int cachedType = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DistortionEditorComponent)
};
