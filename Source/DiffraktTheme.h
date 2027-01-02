#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace diffrakt
{
    inline constexpr juce::uint32 kBgCanvas     = 0xff16181c;
    inline constexpr juce::uint32 kBgPanel      = 0xff1e2127;
    inline constexpr juce::uint32 kBgInset      = 0xff121418;
    inline constexpr juce::uint32 kBorderSubtle = 0xff323741;
    inline constexpr juce::uint32 kBorderStrong = 0xff464d5b;
    inline constexpr juce::uint32 kAccentAmber  = 0xfff29b38;
    inline constexpr juce::uint32 kAccentGlow   = 0xffffbe6b;
    inline constexpr juce::uint32 kTextPrimary  = 0xffe8ecf2;
    inline constexpr juce::uint32 kTextMuted    = 0xff9aa3b2;
    inline constexpr juce::uint32 kWarmWhite    = 0xfff29b38;

    inline void drawScrew (juce::Graphics& g, float cx, float cy, float r = 3.2f)
    {
        g.setColour (juce::Colour (0xff0c0e11));
        g.fillEllipse (cx - r, cy - r, r * 2.0f, r * 2.0f);
        g.setColour (juce::Colour (0xff4d5463));
        g.drawEllipse (cx - r, cy - r, r * 2.0f, r * 2.0f, 0.8f);
        g.drawLine (cx - r * 0.55f, cy - r * 0.35f, cx + r * 0.55f, cy + r * 0.35f, 0.8f);
    }

    inline void drawHardwarePanel (juce::Graphics& g, juce::Rectangle<float> bounds, float radius = 6.0f)
    {
        juce::ColourGradient grad (juce::Colour (0xff23272e), bounds.getX(), bounds.getY(),
                                   juce::Colour (0xff1a1d23), bounds.getX(), bounds.getBottom(), false);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (bounds, radius);

        g.setColour (juce::Colour (kBorderSubtle));
        g.drawRoundedRectangle (bounds.reduced (0.5f), radius, 1.0f);

        const float inset = 6.5f;
        drawScrew (g, bounds.getX() + inset,     bounds.getY() + inset);
        drawScrew (g, bounds.getRight() - inset, bounds.getY() + inset);
        drawScrew (g, bounds.getX() + inset,     bounds.getBottom() - inset);
        drawScrew (g, bounds.getRight() - inset, bounds.getBottom() - inset);
    }
}

class DiffraktLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    DiffraktLookAndFeel()
    {
        setColour (juce::ResizableWindow::backgroundColourId, juce::Colour (diffrakt::kBgCanvas));
        setColour (juce::ComboBox::backgroundColourId, juce::Colour (diffrakt::kBgInset));
        setColour (juce::ComboBox::outlineColourId,    juce::Colour (diffrakt::kBorderSubtle));
        setColour (juce::ComboBox::textColourId,       juce::Colour (diffrakt::kTextPrimary));
        setColour (juce::ComboBox::arrowColourId,      juce::Colour (diffrakt::kAccentAmber));
        setColour (juce::PopupMenu::backgroundColourId, juce::Colour (diffrakt::kBgPanel));
        setColour (juce::PopupMenu::highlightedBackgroundColourId, juce::Colour (diffrakt::kAccentAmber).withAlpha (0.28f));
        setColour (juce::Label::textColourId,          juce::Colour (diffrakt::kTextPrimary));
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                         float sliderPosProportional, float rotaryStartAngle,
                         float rotaryEndAngle, juce::Slider& slider) override
    {
        const auto bounds = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height).reduced (4.0f);
        const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
        const auto centre = bounds.getCentre();
        const float angle = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);

        const auto accent = slider.findColour (juce::Slider::rotarySliderFillColourId).isTransparent()
                                ? juce::Colour (diffrakt::kAccentAmber)
                                : slider.findColour (juce::Slider::rotarySliderFillColourId);

        // Arco base y valor activo
        juce::Path trackBg, trackVal;
        trackBg.addCentredArc (centre.x, centre.y, radius * 0.92f, radius * 0.92f, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
        g.setColour (juce::Colour (0xff101216));
        g.strokePath (trackBg, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        trackVal.addCentredArc (centre.x, centre.y, radius * 0.92f, radius * 0.92f, 0.0f, rotaryStartAngle, angle, true);
        g.setColour (accent);
        g.strokePath (trackVal, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // Cuerpo de perilla con bisel metálico oscuro
        const float knobR = radius * 0.72f;
        juce::ColourGradient body (juce::Colour (0xff3a404c), centre.x, centre.y - knobR,
                                   juce::Colour (0xff181b20), centre.x, centre.y + knobR, false);
        g.setGradientFill (body);
        g.fillEllipse (centre.x - knobR, centre.y - knobR, knobR * 2.0f, knobR * 2.0f);
        g.setColour (juce::Colour (0xff596173));
        g.drawEllipse (centre.x - knobR, centre.y - knobR, knobR * 2.0f, knobR * 2.0f, 1.0f);

        // Indicador
        juce::Path pointer;
        pointer.addRoundedRectangle (-1.4f, -knobR + 2.0f, 2.8f, knobR * 0.55f, 1.2f);
        pointer.applyTransform (juce::AffineTransform::rotation (angle).translated (centre.x, centre.y));
        g.setColour (juce::Colour (diffrakt::kTextPrimary));
        g.fillPath (pointer);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour&,
                             bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override
    {
        const auto r = button.getLocalBounds().toFloat().reduced (0.5f);
        const bool active = button.getToggleState() || shouldDrawButtonAsDown;
        const auto accent = button.findColour (juce::TextButton::buttonOnColourId).isTransparent()
                                ? juce::Colour (diffrakt::kAccentAmber)
                                : button.findColour (juce::TextButton::buttonOnColourId);

        g.setColour (active ? accent : (shouldDrawButtonAsHighlighted ? juce::Colour (0xff2b303a) : juce::Colour (0xff1c1f25)));
        g.fillRoundedRectangle (r, 4.0f);

        g.setColour (active ? accent.brighter (0.25f) : juce::Colour (diffrakt::kBorderSubtle));
        g.drawRoundedRectangle (r, 4.0f, 1.0f);
    }
};
