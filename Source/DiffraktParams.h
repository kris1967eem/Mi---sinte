#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>

namespace diffrakt
{
    inline constexpr int kNumLayers = 2;       // 0 = Capa A, 1 = Capa B
    inline constexpr int kNumOscKinds = 4;     // 0 = VA, 1 = WT, 2 = FM, 3 = GRA

    enum OscKind
    {
        OscVA  = 0,
        OscWT  = 1,
        OscFM  = 2,
        OscGRA = 3
    };

    inline juce::String unitPrefix (int layer, int osc)
    {
        const char* lStr = (layer == 0) ? "a_" : "b_";
        const char* oStr = "va_";
        switch (osc)
        {
            case OscWT:  oStr = "wt_";  break;
            case OscFM:  oStr = "fm_";  break;
            case OscGRA: oStr = "gra_"; break;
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
            default:     oStr = "VA";  break;
        }
        return juce::String (lStr) + " · " + oStr;
    }

    inline juce::Colour layerAccent (int layer)
    {
        return (layer == 0) ? juce::Colour (0xff3fd0d4) : juce::Colour (0xff9b7dff);
    }

    inline juce::Colour oscAccent (int osc)
    {
        switch (osc)
        {
            case OscVA:  return juce::Colour (0xffe9843a);
            case OscWT:  return juce::Colour (0xff3fd0d4);
            case OscFM:  return juce::Colour (0xff8be04e);
            case OscGRA: return juce::Colour (0xffe0679f);
            default:     return juce::Colour (0xff3fd0d4);
        }
    }
}

struct WtDisplayState
{
    std::atomic<float> pos { 0.0f };
    std::atomic<float> warp { 0.0f };
    std::atomic<int>   activeVoices { 0 };
};

// Estetica oscura y luminosa estilo DIFFRAKT
class DiffraktLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    DiffraktLookAndFeel()
    {
        setColour (juce::PopupMenu::backgroundColourId, juce::Colour (0xff171922));
        setColour (juce::PopupMenu::textColourId, juce::Colours::white.withAlpha (0.88f));
        setColour (juce::PopupMenu::highlightedBackgroundColourId, juce::Colour (0xff2a4a70));
        setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff1a1d27));
        setColour (juce::ComboBox::outlineColourId, juce::Colour (0xff343a4d));
        setColour (juce::ComboBox::textColourId, juce::Colours::white.withAlpha (0.88f));
        setColour (juce::ComboBox::arrowColourId, juce::Colour (0xff78a8dc));
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                           juce::Slider& slider) override
    {
        const float r = juce::jmin ((float) width, (float) height) * 0.42f;
        if (r <= 2.0f)
            return;

        const float cx = (float) x + (float) width * 0.5f;
        const float cy = (float) y + (float) height * 0.5f;
        const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);
        const float thick = juce::jmax (2.5f, r * 0.19f);

        const auto fillCol = slider.findColour (juce::Slider::rotarySliderFillColourId);
        const auto trackCol = slider.findColour (juce::Slider::rotarySliderOutlineColourId);
        const auto thumbCol = slider.findColour (juce::Slider::thumbColourId);

        juce::Path bgArc;
        bgArc.addCentredArc (cx, cy, r, r, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
        g.setColour (trackCol);
        g.strokePath (bgArc, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        if (sliderPos > 0.001f)
        {
            juce::Path valArc;
            valArc.addCentredArc (cx, cy, r, r, 0.0f, rotaryStartAngle, angle, true);
            g.setColour (fillCol.withAlpha (0.22f));
            g.strokePath (valArc, juce::PathStrokeType (thick * 1.9f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (fillCol);
            g.strokePath (valArc, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        // Centro sutil oscuro y punto indicador brillante
        const float innerR = r * 0.62f;
        g.setColour (juce::Colour (0xff14161f));
        g.fillEllipse (cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);

        const float dotR = juce::jmax (2.4f, thick * 0.72f);
        const float dx = cx + r * std::cos (angle - juce::MathConstants<float>::halfPi);
        const float dy = cy + r * std::sin (angle - juce::MathConstants<float>::halfPi);
        g.setColour (thumbCol);
        g.fillEllipse (dx - dotR, dy - dotR, dotR * 2.0f, dotR * 2.0f);
    }

    void drawComboBox (juce::Graphics& g, int width, int height, bool,
                       int, int, int, int, juce::ComboBox& box) override
    {
        const auto bounds = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.5f);
        const float corner = 4.5f;

        g.setColour (box.findColour (juce::ComboBox::backgroundColourId));
        g.fillRoundedRectangle (bounds, corner);
        g.setColour (box.findColour (juce::ComboBox::outlineColourId));
        g.drawRoundedRectangle (bounds, corner, 1.0f);

        const float ax = (float) width - 13.0f;
        const float ay = (float) height * 0.5f;
        juce::Path arrow;
        arrow.addTriangle (ax - 3.5f, ay - 2.0f, ax + 3.5f, ay - 2.0f, ax, ay + 2.8f);
        g.setColour (box.findColour (juce::ComboBox::arrowColourId));
        g.fillPath (arrow);
    }
};

// Boton LED redondo pequeno (gris apagado / naranja encendido)
class RoundLedButton final : public juce::Button
{
public:
    explicit RoundLedButton (const juce::String& labelText = {},
                             juce::Colour onCol = juce::Colour (0xffe9843a))
        : juce::Button (labelText), activeColour (onCol)
    {
        setClickingTogglesState (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void paintButton (juce::Graphics& g, bool isOver, bool) override
    {
        const float w = (float) getWidth();
        const float h = (float) getHeight();
        const float d = juce::jmin (h * 0.68f, 10.5f);
        const float cy = h * 0.5f;
        const bool hasText = getButtonText().isNotEmpty();
        const float cx = hasText ? (d * 0.5f + 1.0f) : (w * 0.5f);

        const bool on = getToggleState();
        const juce::Colour ledCol = on ? activeColour
                                       : (isOver ? juce::Colour (0xff727888) : juce::Colour (0xff4e5362));

        if (on)
        {
            g.setColour (ledCol.withAlpha (0.30f));
            g.fillEllipse (cx - d * 0.78f, cy - d * 0.78f, d * 1.56f, d * 1.56f);
        }

        g.setColour (ledCol);
        g.fillEllipse (cx - d * 0.5f, cy - d * 0.5f, d, d);

        if (hasText)
        {
            g.setColour (on ? juce::Colours::white.withAlpha (0.95f)
                            : juce::Colours::white.withAlpha (isOver ? 0.85f : 0.60f));
            g.setFont (juce::Font (juce::FontOptions (juce::jmax (9.0f, h * 0.56f), juce::Font::bold)));
            const int tx = juce::roundToInt (cx + d * 0.5f + 4.0f);
            g.drawText (getButtonText(), tx, 0, getWidth() - tx, getHeight(),
                        juce::Justification::centredLeft);
        }
    }

private:
    juce::Colour activeColour;
};

// Boton plano estilo pildora luminosa DIFFRAKT
class FlatPillButton final : public juce::Button
{
public:
    explicit FlatPillButton (const juce::String& text = {},
                             juce::Colour activeCol = juce::Colour (0xff2b7de9),
                             juce::Colour activeTxt = juce::Colours::white)
        : juce::Button (text), onColour (activeCol), onTextColour (activeTxt)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void setOnColour (juce::Colour col, juce::Colour txt)
    {
        onColour = col;
        onTextColour = txt;
        repaint();
    }

    void paintButton (juce::Graphics& g, bool isOver, bool) override
    {
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        const float corner = juce::jmin (6.0f, r.getHeight() * 0.45f);
        const bool on = getToggleState();

        if (on)
        {
            g.setColour (onColour.withAlpha (0.24f));
            g.fillRoundedRectangle (r.expanded (1.0f), corner + 1.0f);
        }

        g.setColour (on ? onColour
                        : (isOver ? juce::Colour (0xff292d3c) : juce::Colour (0xff1d202b)));
        g.fillRoundedRectangle (r, corner);

        g.setColour (on ? onColour.brighter (0.35f) : juce::Colour (0xff313649));
        g.drawRoundedRectangle (r, corner, 1.0f);

        g.setColour (on ? onTextColour : juce::Colours::white.withAlpha (isOver ? 0.90f : 0.65f));
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (9.0f, r.getHeight() * 0.52f), juce::Font::bold)));
        g.drawText (getButtonText(), getLocalBounds(), juce::Justification::centred);
    }

private:
    juce::Colour onColour;
    juce::Colour onTextColour;
};
