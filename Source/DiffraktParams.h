#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>

namespace diffrakt
{
    inline constexpr int kNumLayers = 2;
    inline constexpr int kNumOscKinds = 7;

    enum OscKind
    {
        OscVA  = 0,
        OscWT  = 1,
        OscFM  = 2,
        OscGRA = 3,
        OscSP  = 4,  // espectral
        OscFRK = 5,  // FRAKMENTS (nube espectral estilo Abyss)
        OscKLD = 6   // KLOUDS (porciones granulares estereo + ruido afinado)
    };

    inline juce::StringArray getFilterModeNames()
    {
        return {
            "LP 12", "HP 12", "BP 12", "Notch",
            "LP 24", "HP 24", "Acid",
            "Comb +", "Comb -", "Formants AEIOU", "Phaser",
            "Flanger", "DJ Filter", "Lo-Fi S&H"
        };
    }

    inline juce::String unitPrefix (int layer, int osc)
    {
        const char* lStr = (layer == 0) ? "a_" : "b_";
        const char* oStr = "va_";
        switch (osc)
        {
            case OscWT:  oStr = "wt_";  break;
            case OscFM:  oStr = "fm_";  break;
            case OscGRA: oStr = "gra_"; break;
            case OscSP:  oStr = "sp_";  break;
            case OscFRK: oStr = "frk_"; break;
            case OscKLD: oStr = "kld_"; break;
            default:     oStr = "va_";  break;
        }
        return juce::String (lStr) + oStr;
    }

    inline juce::String unitDisplayName (int layer, int osc)
    {
        const char* lStr = (layer == 0) ? "A" : "B";
        const char* oStr = "VA";
        switch (osc)
        {
            case OscWT:  oStr = "WT";  break;
            case OscFM:  oStr = "FM";  break;
            case OscGRA: oStr = "GRA"; break;
            case OscSP:  oStr = "SP";  break;
            case OscFRK: oStr = "FRK"; break;
            case OscKLD: oStr = "KLD"; break;
            default:     oStr = "VA";  break;
        }
        return juce::String (lStr) + " · " + oStr;
    }

    inline juce::Colour layerAccent (int layer)
    {
        return (layer == 0) ? juce::Colour (0xff98f238) : juce::Colour (0xff9b7dff);
    }

    inline juce::Colour oscAccent (int osc)
    {
        switch (osc)
        {
            case OscVA:  return juce::Colour (0xfff5842a);
            case OscWT:  return juce::Colour (0xff36d8e6);
            case OscFM:  return juce::Colour (0xff8be04e);
            case OscGRA: return juce::Colour (0xffe85ca8);
            case OscSP:  return juce::Colour (0xffb48cff);
            case OscFRK: return juce::Colour (0xff2ee6a6);
            case OscKLD: return juce::Colour (0xff38bdf8);
            default:     return juce::Colour (0xff36d8e6);
        }
    }
}

struct WtDisplayState
{
    std::atomic<float> pos { 0.0f };
    std::atomic<float> warp { 0.0f };
    std::atomic<int>   activeVoices { 0 };
};

class DiffraktLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    DiffraktLookAndFeel()
    {
        setColour (juce::PopupMenu::backgroundColourId, juce::Colour (0xff121723));
        setColour (juce::PopupMenu::textColourId, juce::Colours::white.withAlpha (0.90f));
        setColour (juce::PopupMenu::highlightedBackgroundColourId, juce::Colour (0xff1d66b8));
        setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff121622));
        setColour (juce::ComboBox::outlineColourId, juce::Colour (0xff2b476e));
        setColour (juce::ComboBox::textColourId, juce::Colours::white.withAlpha (0.90f));
        setColour (juce::ComboBox::arrowColourId, juce::Colour (0xff6ec6ff));
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                           juce::Slider& slider) override
    {
        const float r = juce::jmin ((float) width, (float) height) * 0.41f;
        if (r <= 2.0f)
            return;

        const float cx = (float) x + (float) width * 0.5f;
        const float cy = (float) y + (float) height * 0.5f;
        const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);
        const float thick = juce::jmax (3.4f, r * 0.24f);

        const auto fillCol  = slider.findColour (juce::Slider::rotarySliderFillColourId);
        const auto trackCol = slider.findColour (juce::Slider::rotarySliderOutlineColourId);

        juce::Path bgArc;
        bgArc.addCentredArc (cx, cy, r, r, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
        g.setColour (trackCol);
        g.strokePath (bgArc, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        const bool bipolarArc = (bool) slider.getProperties().getWithDefault ("bipolarArc", false);
        if (bipolarArc)
        {
            const float midAngle = 0.5f * (rotaryStartAngle + rotaryEndAngle);
            if (std::abs (angle - midAngle) > 0.01f)
            {
                juce::Path valArc;
                valArc.addCentredArc (cx, cy, r, r, 0.0f,
                                      juce::jmin (midAngle, angle),
                                      juce::jmax (midAngle, angle), true);

                g.setColour (fillCol.withAlpha (0.16f));
                g.strokePath (valArc, juce::PathStrokeType (thick * 2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setColour (fillCol.withAlpha (0.35f));
                g.strokePath (valArc, juce::PathStrokeType (thick * 1.45f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setColour (fillCol);
                g.strokePath (valArc, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
            else
            {
                const float tickX = cx + r * std::cos (midAngle - juce::MathConstants<float>::halfPi);
                const float tickY = cy + r * std::sin (midAngle - juce::MathConstants<float>::halfPi);
                g.setColour (fillCol.withAlpha (0.45f));
                g.fillEllipse (tickX - thick * 0.65f, tickY - thick * 0.65f, thick * 1.3f, thick * 1.3f);
            }
        }
        else if (sliderPos > 0.001f)
        {
            juce::Path valArc;
            valArc.addCentredArc (cx, cy, r, r, 0.0f, rotaryStartAngle, angle, true);

            g.setColour (fillCol.withAlpha (0.16f));
            g.strokePath (valArc, juce::PathStrokeType (thick * 2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (fillCol.withAlpha (0.35f));
            g.strokePath (valArc, juce::PathStrokeType (thick * 1.45f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (fillCol);
            g.strokePath (valArc, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        const float innerR = r * 0.58f;
        juce::ColourGradient centerGrad (juce::Colour (0xff1a2030), cx, cy - innerR,
                                         juce::Colour (0xff0b0e16), cx, cy + innerR, false);
        g.setGradientFill (centerGrad);
        g.fillEllipse (cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawEllipse (cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f, 0.9f);

        const float dotR = juce::jmax (3.0f, thick * 0.78f);
        const float dx = cx + r * std::cos (angle - juce::MathConstants<float>::halfPi);
        const float dy = cy + r * std::sin (angle - juce::MathConstants<float>::halfPi);
        g.setColour (fillCol.withAlpha (0.38f));
        g.fillEllipse (dx - dotR * 1.6f, dy - dotR * 1.6f, dotR * 3.2f, dotR * 3.2f);
        g.setColour (fillCol.brighter (0.55f));
        g.fillEllipse (dx - dotR, dy - dotR, dotR * 2.0f, dotR * 2.0f);
    }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float, float,
                           juce::Slider::SliderStyle style, juce::Slider& slider) override
    {
        if (style != juce::Slider::LinearHorizontal)
        {
            LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos, 0.0f, 0.0f, style, slider);
            return;
        }

        const float cy = (float) y + (float) height * 0.5f;
        const float trackH = juce::jmax (5.0f, (float) height * 0.36f);
        const float pad = trackH * 0.8f;
        const float tx = (float) x + pad;
        const float tw = juce::jmax (8.0f, (float) width - pad * 2.0f);
        const auto trackRect = juce::Rectangle<float> (tx, cy - trackH * 0.5f, tw, trackH);

        const auto fillCol = slider.findColour (juce::Slider::trackColourId);

        g.setColour (juce::Colour (0xff070910));
        g.fillRoundedRectangle (trackRect, trackH * 0.5f);
        g.setColour (juce::Colour (0xff23314a));
        g.drawRoundedRectangle (trackRect, trackH * 0.5f, 0.9f);

        const float px = juce::jlimit (trackRect.getX(), trackRect.getRight(), sliderPos);
        const float orbR = juce::jmax (4.8f, trackH * 0.88f);

        g.setColour (fillCol.withAlpha (0.28f));
        g.fillEllipse (px - orbR * 1.8f, cy - orbR * 1.8f, orbR * 3.6f, orbR * 3.6f);
        g.setColour (fillCol);
        g.fillEllipse (px - orbR, cy - orbR, orbR * 2.0f, orbR * 2.0f);
        g.setColour (juce::Colours::white.withAlpha (0.88f));
        g.fillEllipse (px - orbR * 0.45f, cy - orbR * 0.45f, orbR * 0.9f, orbR * 0.9f);
    }

    void drawComboBox (juce::Graphics& g, int width, int height, bool,
                       int, int, int, int, juce::ComboBox&) override
    {
        const auto bounds = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.5f);
        const float corner = 5.0f;

        juce::ColourGradient bg (juce::Colour (0xff191f2e), 0.0f, 0.0f,

