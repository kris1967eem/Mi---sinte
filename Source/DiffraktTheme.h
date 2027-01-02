#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace diffrakt
{
    inline constexpr juce::uint32 kBgCanvas     = 0xff111317;
    inline constexpr juce::uint32 kBgPanel      = 0xff1a1d23;
    inline constexpr juce::uint32 kBgInset      = 0xff0b0d10;
    inline constexpr juce::uint32 kBorderSubtle = 0xff2b303a;
    inline constexpr juce::uint32 kBorderStrong = 0xff464d5b;
    inline constexpr juce::uint32 kAccentAmber  = 0xfff29b38;
    inline constexpr juce::uint32 kAccentGlow   = 0xffffbe6b;
    inline constexpr juce::uint32 kTextPrimary  = 0xffe8ecf2;
    inline constexpr juce::uint32 kTextMuted    = 0xff9aa3b2;
    inline constexpr juce::uint32 kWarmWhite    = 0xfff29b38;

    inline void drawScrew (juce::Graphics& g, float cx, float cy, float r = 3.2f)
    {
        g.setColour (juce::Colour (0xff07080a));
        g.fillEllipse (cx - r - 0.8f, cy - r - 0.8f, (r + 0.8f) * 2.0f, (r + 0.8f) * 2.0f);

        juce::ColourGradient screwGrad (juce::Colour (0xff525866), cx - r, cy - r,
                                        juce::Colour (0xff1a1d24), cx + r, cy + r, false);
        g.setGradientFill (screwGrad);
        g.fillEllipse (cx - r, cy - r, r * 2.0f, r * 2.0f);

        g.setColour (juce::Colour (0xff0a0c0f));
        g.fillEllipse (cx - r * 0.45f, cy - r * 0.45f, r * 0.9f, r * 0.9f);
    }

    inline void drawHardwarePanel (juce::Graphics& g, juce::Rectangle<float> bounds, float radius = 6.5f)
    {
        g.setColour (juce::Colours::black.withAlpha (0.65f));
        g.fillRoundedRectangle (bounds.translated (0.0f, 1.8f).expanded (0.8f), radius + 0.8f);

        juce::ColourGradient grad (juce::Colour (0xff1f2229), bounds.getX(), bounds.getY(),
                                   juce::Colour (0xff14161b), bounds.getX(), bounds.getBottom(), false);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (bounds, radius);

        juce::ColourGradient bevel (juce::Colours::white.withAlpha (0.14f), bounds.getX(), bounds.getY(),
                                    juce::Colour (0xff000000).withAlpha (0.55f), bounds.getX(), bounds.getBottom(), false);
        g.setGradientFill (bevel);
        g.drawRoundedRectangle (bounds.reduced (0.5f), radius, 1.1f);

        const float inset = 7.0f;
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
        const auto bounds  = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height).reduced (3.0f);
        const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
        if (radius <= 2.0f)
            return;

        const auto centre   = bounds.getCentre();
        const float angle   = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);
        const bool enabled  = slider.isEnabled();
        const bool bipolar  = (bool) slider.getProperties().getWithDefault ("bipolarArc", false);

        const auto rawAccent = slider.findColour (juce::Slider::rotarySliderFillColourId).isTransparent()
                                   ? juce::Colour (diffrakt::kAccentAmber)
                                   : slider.findColour (juce::Slider::rotarySliderFillColourId);
        const auto accent = enabled ? rawAccent : rawAccent.withAlpha (0.25f);

        // 1. Canal empotrado para la guía de luz LED
        const float arcR = radius * 0.91f;
        const float strokeW = juce::jmax (2.2f, radius * 0.11f);

        juce::Path channelBg;
        channelBg.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
        g.setColour (juce::Colour (0xff090a0d));
        g.strokePath (channelBg, juce::PathStrokeType (strokeW + 1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        g.setColour (juce::Colour (0xff191c22));
        g.strokePath (channelBg, juce::PathStrokeType (strokeW, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // 2. Arco de progreso LED con triple capa
        const float startA = bipolar ? (rotaryStartAngle + 0.5f * (rotaryEndAngle - rotaryStartAngle)) : rotaryStartAngle;
        if (std::abs (angle - startA) > 0.005f)
        {
            juce::Path trackVal;
            trackVal.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, startA, angle, true);

            if (enabled)
            {
                g.setColour (accent.withAlpha (0.24f));
                g.strokePath (trackVal, juce::PathStrokeType (strokeW * 2.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }

            g.setColour (accent.withAlpha (enabled ? 0.92f : 0.30f));
            g.strokePath (trackVal, juce::PathStrokeType (strokeW, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            if (enabled)
            {
                g.setColour (accent.interpolatedWith (juce::Colours::white, 0.55f).withAlpha (0.95f));
                g.strokePath (trackVal, juce::PathStrokeType (strokeW * 0.38f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
        }

        // 3. Sombras direccionales de estudio
        const float knobR = radius * 0.72f;
        const float offX  = knobR * 0.14f;
        const float offY  = knobR * 0.22f;

        juce::ColourGradient dropShadow (juce::Colours::black.withAlpha (0.68f), centre.x + offX, centre.y + offY,
                                         juce::Colours::transparentBlack, centre.x + offX + knobR * 1.18f, centre.y + offY + knobR * 1.18f, true);
        g.setGradientFill (dropShadow);
        g.fillEllipse (centre.x - knobR * 1.12f + offX, centre.y - knobR * 1.12f + offY, knobR * 2.24f, knobR * 2.24f);

        g.setColour (juce::Colours::black.withAlpha (0.85f));
        g.fillEllipse (centre.x - knobR + offX * 0.35f, centre.y - knobR + offY * 0.45f, knobR * 2.0f, knobR * 2.0f);

        // 4. Cuerpo cilíndrico moleteado
        juce::ColourGradient skirtGrad (juce::Colour (0xff3c414b), centre.x - knobR, centre.y - knobR,
                                        juce::Colour (0xff111317), centre.x + knobR, centre.y + knobR, false);
        g.setGradientFill (skirtGrad);
        g.fillEllipse (centre.x - knobR, centre.y - knobR, knobR * 2.0f, knobR * 2.0f);

        const int numTeeth   = 28;
        const float capR     = knobR * 0.82f;
        const float toothIn  = capR + 0.5f;
        const float toothOut = knobR - 0.5f;

        if (toothOut > toothIn)
        {
            for (int i = 0; i < numTeeth; ++i)
            {
                const float theta = angle + (float) i * (juce::MathConstants<float>::twoPi / (float) numTeeth);
                const float cosT  = std::cos (theta);
                const float sinT  = std::sin (theta);

                g.setColour (juce::Colour (0xff08090c).withAlpha (0.85f));
                g.drawLine (centre.x + cosT * toothIn, centre.y + sinT * toothIn,
                            centre.x + cosT * toothOut, centre.y + sinT * toothOut, 1.1f);

                const float thetaHi = theta + 0.045f;
                g.setColour (juce::Colours::white.withAlpha (0.14f));
                g.drawLine (centre.x + std::cos (thetaHi) * toothIn, centre.y + std::sin (thetaHi) * toothIn,
                            centre.x + std::cos (thetaHi) * toothOut, centre.y + std::sin (thetaHi) * toothOut, 0.8f);
            }
        }
        // 5. Tapa superior de aluminio anodizado con bisel CNC
        juce::ColourGradient capGrad (juce::Colour (0xff2e323b), centre.x - capR, centre.y - capR,
                                      juce::Colour (0xff16181e), centre.x + capR, centre.y + capR, false);
        g.setGradientFill (capGrad);
        g.fillEllipse (centre.x - capR, centre.y - capR, capR * 2.0f, capR * 2.0f);

        juce::ColourGradient chamfer (juce::Colours::white.withAlpha (0.36f), centre.x - capR, centre.y - capR,
                                      juce::Colours::black.withAlpha (0.80f), centre.x + capR, centre.y + capR, false);
        g.setGradientFill (chamfer);
        g.drawEllipse (centre.x - capR, centre.y - capR, capR * 2.0f, capR * 2.0f, 1.2f);

        // 6. Muesca indicadora fresada
        const float ptrW   = juce::jmax (1.8f, knobR * 0.11f);
        const float ptrLen = capR * 0.62f;

        juce::Path groove;
        groove.addRoundedRectangle (-ptrW * 0.72f, -capR + 1.5f, ptrW * 1.44f, ptrLen + 1.0f, ptrW * 0.6f);
        groove.applyTransform (juce::AffineTransform::rotation (angle).translated (centre.x, centre.y));
        g.setColour (juce::Colour (0xff07080a));
        g.fillPath (groove);

        juce::Path pointer;
        pointer.addRoundedRectangle (-ptrW * 0.45f, -capR + 2.0f, ptrW * 0.9f, ptrLen, ptrW * 0.45f);
        pointer.applyTransform (juce::AffineTransform::rotation (angle).translated (centre.x, centre.y));
        const auto ptrCol = enabled ? juce::Colour (diffrakt::kTextPrimary).interpolatedWith (accent, 0.25f)
                                    : juce::Colour (0xff5a6270);
        g.setColour (ptrCol);
        g.fillPath (pointer);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour&,
                             bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override
    {
        const auto r      = button.getLocalBounds().toFloat().reduced (0.5f);
        const bool active = button.getToggleState() || shouldDrawButtonAsDown;
        const auto accent = button.findColour (juce::TextButton::buttonOnColourId).isTransparent()
                                ? juce::Colour (diffrakt::kAccentAmber)
                                : button.findColour (juce::TextButton::buttonOnColourId);

        g.setColour (juce::Colour (0xff08090c));
        g.fillRoundedRectangle (r.expanded (0.5f), 4.5f);

        if (active)
        {
            g.setColour (accent.withAlpha (0.28f));
            g.fillRoundedRectangle (r.expanded (1.5f), 5.5f);

            juce::ColourGradient activeGrad (accent.brighter (0.18f), r.getX(), r.getY(),
                                             accent.darker (0.15f),   r.getX(), r.getBottom(), false);
            g.setGradientFill (activeGrad);
            g.fillRoundedRectangle (r, 4.0f);

            g.setColour (juce::Colours::white.withAlpha (0.45f));
            g.drawRoundedRectangle (r.reduced (0.4f), 4.0f, 0.9f);
        }
        else
        {
            const auto topCol = shouldDrawButtonAsHighlighted ? juce::Colour (0xff2e333e) : juce::Colour (0xff242831);
            const auto botCol = shouldDrawButtonAsHighlighted ? juce::Colour (0xff1c2027) : juce::Colour (0xff16191f);

            juce::ColourGradient offGrad (topCol, r.getX(), r.getY(),
                                          botCol, r.getX(), r.getBottom(), false);
            g.setGradientFill (offGrad);
            g.fillRoundedRectangle (r, 4.0f);

            juce::ColourGradient rim (juce::Colours::white.withAlpha (0.12f), r.getX(), r.getY(),
                                        juce::Colours::black.withAlpha (0.55f), r.getX(), r.getBottom(), false);
            g.setGradientFill (rim);
            g.drawRoundedRectangle (r.reduced (0.4f), 4.0f, 0.9f);
        }
    }
};

