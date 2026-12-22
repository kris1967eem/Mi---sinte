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
        OscSP  = 4,
        OscFRK = 5,
        OscKLD = 6
    };

    inline juce::StringArray getFilterModeNames()
    {
        return {
            "LP 12", "HP 12", "BP 12", "Notch",
            "LP 24", "HP 24", "Acid",
            "Comb +", "Comb -", "Formants AEIOU", "Phaser",
            "Flanger", "DJ Filter", "Lo-Fi S&H", "Custom"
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
            default:     return juce::Colour (0xfff2ba49); // Noise / Sampler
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
        setColour (juce::PopupMenu::backgroundColourId, juce::Colour (0xff15171b));
        setColour (juce::PopupMenu::textColourId, juce::Colours::white.withAlpha (0.90f));
        setColour (juce::PopupMenu::highlightedBackgroundColourId, juce::Colour (0xff2e333d));
        setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff15171b));
        setColour (juce::ComboBox::outlineColourId, juce::Colour (0xff383c46));
        setColour (juce::ComboBox::textColourId, juce::Colours::white.withAlpha (0.90f));
        setColour (juce::ComboBox::arrowColourId, juce::Colour (0xffb8bec9));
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
        const float thick = juce::jmax (3.0f, r * 0.19f);

        const auto fillCol  = slider.findColour (juce::Slider::rotarySliderFillColourId);
        const auto trackCol = slider.findColour (juce::Slider::rotarySliderOutlineColourId);

        // 1. Sombra exterior y pista del arco
        g.setColour (juce::Colours::black.withAlpha (0.48f));
        g.fillEllipse (cx - r * 0.94f, cy - r * 0.88f, r * 1.88f, r * 1.88f);

        juce::Path bgArc;
        bgArc.addCentredArc (cx, cy, r, r, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
        g.setColour (trackCol);
        g.strokePath (bgArc, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // 2. Arco activo con halo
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
                g.strokePath (valArc, juce::PathStrokeType (thick * 2.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setColour (fillCol.withAlpha (0.34f));
                g.strokePath (valArc, juce::PathStrokeType (thick * 1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setColour (fillCol);
                g.strokePath (valArc, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
            else
            {
                const float tickX = cx + r * std::cos (midAngle - juce::MathConstants<float>::halfPi);
                const float tickY = cy + r * std::sin (midAngle - juce::MathConstants<float>::halfPi);
                g.setColour (fillCol.withAlpha (0.45f));
                g.fillEllipse (tickX - thick * 0.6f, tickY - thick * 0.6f, thick * 1.2f, thick * 1.2f);
            }
        }
        else if (sliderPos > 0.001f)
        {
            juce::Path valArc;
            valArc.addCentredArc (cx, cy, r, r, 0.0f, rotaryStartAngle, angle, true);

            g.setColour (fillCol.withAlpha (0.16f));
            g.strokePath (valArc, juce::PathStrokeType (thick * 2.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (fillCol.withAlpha (0.34f));
            g.strokePath (valArc, juce::PathStrokeType (thick * 1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (fillCol);
            g.strokePath (valArc, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        // 3. Corona exterior dentada (moleteado fino) + bisel oscuro
        const float knurlOuterR = r * 0.81f;
        const float knurlInnerR = r * 0.74f;
        g.setColour (juce::Colour (0xff121418));
        g.fillEllipse (cx - knurlOuterR, cy - knurlOuterR, knurlOuterR * 2.0f, knurlOuterR * 2.0f);

        constexpr int kNumTeeth = 38;
        for (int t = 0; t < kNumTeeth; ++t)
        {
            const float a = (float) t * (juce::MathConstants<float>::twoPi / (float) kNumTeeth);
            const float light = 0.5f + 0.5f * std::cos (a + 0.75f);
            g.setColour (juce::Colour (0xff2b303a).interpolatedWith (juce::Colour (0xff8a93a4), light * 0.85f));
            const float x1 = cx + knurlInnerR * std::cos (a);
            const float y1 = cy + knurlInnerR * std::sin (a);
            const float x2 = cx + knurlOuterR * std::cos (a);
            const float y2 = cy + knurlOuterR * std::sin (a);
            g.drawLine (x1, y1, x2, y2, juce::jmax (1.1f, r * 0.045f));
        }

        // Aro oscuro hundido entre dientes y tapa frontal
        const float grooveR = r * 0.73f;
        g.setColour (juce::Colour (0xff090b0e));
        g.fillEllipse (cx - grooveR, cy - grooveR, grooveR * 2.0f, grooveR * 2.0f);

        // 4. Cara metalica con reflexion conica anisotropica (4 lobulos: luz diagonal, sombra cruzada)
        const float faceR = r * 0.65f;
        constexpr int kSectors = 72;
        const float stepA = juce::MathConstants<float>::twoPi / (float) kSectors;
        for (int s = 0; s < kSectors; ++s)
        {
            const float a0 = (float) s * stepA;
            const float a1 = a0 + stepA + 0.015f;
            const float midA = 0.5f * (a0 + a1);
            // Patron conico de 2 ciclos (brillo en arriba-izq y abajo-der, oscuro en cruz)
            const float lobe = 0.5f + 0.5f * std::cos (2.0f * (midA + 0.65f));
            const float topBias = 0.5f - 0.5f * std::sin (midA);
            const float shade = juce::jlimit (0.0f, 1.0f, lobe * 0.78f + topBias * 0.22f);

            const juce::Colour col = juce::Colour (0xff242830).interpolatedWith (juce::Colour (0xff9aa3b2), shade);
            juce::Path wedge;
            wedge.startNewSubPath (cx, cy);
            wedge.addArc (cx - faceR, cy - faceR, faceR * 2.0f, faceR * 2.0f, a0, a1, false);
            wedge.closeSubPath();
            g.setColour (col);
            g.fillPath (wedge);
        }

        // Sombreado radial suave y filo metalico interior
        juce::ColourGradient centerSpec (juce::Colours::white.withAlpha (0.16f), cx, cy,
                                         juce::Colours::black.withAlpha (0.22f), cx + faceR, cy + faceR, true);
        g.setGradientFill (centerSpec);
        g.fillEllipse (cx - faceR, cy - faceR, faceR * 2.0f, faceR * 2.0f);

        g.setColour (juce::Colours::white.withAlpha (0.26f));
        g.drawEllipse (cx - faceR, cy - faceR, faceR * 2.0f, faceR * 2.0f, 1.0f);

        // 5. Ranura luminosa grabada en el metal (capsula con glow en el color activo)
        const float dirX = std::cos (angle - juce::MathConstants<float>::halfPi);
        const float dirY = std::sin (angle - juce::MathConstants<float>::halfPi);
        const float slotStart = faceR * 0.44f;
        const float slotEnd   = faceR * 0.88f;
        const float sx1 = cx + dirX * slotStart;
        const float sy1 = cy + dirY * slotStart;
        const float sx2 = cx + dirX * slotEnd;
        const float sy2 = cy + dirY * slotEnd;
        const float slotW = juce::jmax (2.2f, r * 0.085f);

        g.setColour (fillCol.withAlpha (0.28f));
        g.drawLine (sx1, sy1, sx2, sy2, slotW * 2.1f);
        g.setColour (fillCol);
        g.drawLine (sx1, sy1, sx2, sy2, slotW);
        g.setColour (fillCol.brighter (0.55f));
        g.drawLine (sx1, sy1, sx2, sy2, slotW * 0.48f);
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
                       int, int, int, int, juce::ComboBox& box) override
    {
        const bool borderless = (bool) box.getProperties().getWithDefault ("borderlessBox", false);
        if (! borderless)
        {
            const auto bounds = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.5f);
            const float corner = 5.0f;

            juce::ColourGradient bg (juce::Colour (0xff1e2127), 0.0f, 0.0f,
                                     juce::Colour (0xff131519), 0.0f, (float) height, false);
            g.setGradientFill (bg);
            g.fillRoundedRectangle (bounds, corner);

            g.setColour (juce::Colour (0xff3a3e48));
            g.drawRoundedRectangle (bounds, corner, 1.0f);
        }

        const float ax = (float) width - 10.0f;
        const float ay = (float) height * 0.5f;
        juce::Path arrow;
        arrow.addTriangle (ax - 3.2f, ay - 2.0f, ax + 3.2f, ay - 2.0f, ax, ay + 2.6f);
        g.setColour (juce::Colours::white.withAlpha (0.82f));
        g.fillPath (arrow);
    }
};

class RoundLedButton final : public juce::Button
{
public:
    explicit RoundLedButton (const juce::String& labelText = {},
                             juce::Colour onCol = juce::Colour (0xfff5842a))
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
                                       : (isOver ? juce::Colour (0xff787d88) : juce::Colour (0xff4e525c));

        if (on)
        {
            g.setColour (ledCol.withAlpha (0.35f));
            g.fillEllipse (cx - d * 0.85f, cy - d * 0.85f, d * 1.7f, d * 1.7f);
        }

        g.setColour (ledCol);
        g.fillEllipse (cx - d * 0.5f, cy - d * 0.5f, d, d);
        if (on)
        {
            g.setColour (juce::Colours::white.withAlpha (0.55f));
            g.fillEllipse (cx - d * 0.22f, cy - d * 0.25f, d * 0.44f, d * 0.44f);
        }

        if (hasText)
        {
            g.setColour (on ? juce::Colours::white.withAlpha (0.95f)
                            : juce::Colours::white.withAlpha (isOver ? 0.85f : 0.62f));
            g.setFont (juce::Font (juce::FontOptions (juce::jmax (9.0f, h * 0.56f), juce::Font::bold)));
            const int tx = juce::roundToInt (cx + d * 0.5f + 4.0f);
            g.drawText (getButtonText(), tx, 0, getWidth() - tx, getHeight(),
                        juce::Justification::centredLeft);
        }
    }

private:
    juce::Colour activeColour;
};

class FlatPillButton final : public juce::Button
{
public:
    explicit FlatPillButton (const juce::String& text = {},
                             juce::Colour activeCol = juce::Colour (0xff1e7bf0),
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
        const auto r = getLocalBounds().toFloat().reduced (1.5f);
        const float corner = juce::jmin (8.0f, r.getHeight() * 0.46f);
        const bool on = getToggleState();

        if (on)
        {
            g.setColour (onColour.withAlpha (0.18f));
            g.fillRoundedRectangle (r.expanded (2.5f), corner + 2.5f);
            g.setColour (onColour.withAlpha (0.32f));
            g.fillRoundedRectangle (r.expanded (1.2f), corner + 1.2f);
        }

        juce::ColourGradient bg (
            on ? onColour.brighter (0.18f) : (isOver ? juce::Colour (0xff272a32) : juce::Colour (0xff1b1d23)),
            0.0f, r.getY(),
            on ? onColour.darker (0.18f) : (isOver ? juce::Colour (0xff1d2026) : juce::Colour (0xff131519)),
            0.0f, r.getBottom(), false);
        g.setGradientFill (bg);
        g.fillRoundedRectangle (r, corner);

        g.setColour (on ? onColour.brighter (0.55f) : juce::Colour (0xff3a3e48));
        g.drawRoundedRectangle (r, corner, 1.0f);

        g.setColour (on ? onTextColour : juce::Colours::white.withAlpha (isOver ? 0.92f : 0.68f));
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (9.0f, r.getHeight() * 0.50f), juce::Font::bold)));
        g.drawText (getButtonText(), getLocalBounds(), juce::Justification::centred);
    }

private:
    juce::Colour onColour;
    juce::Colour onTextColour;
};


