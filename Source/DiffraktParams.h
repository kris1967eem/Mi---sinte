#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>

namespace diffrakt
{
    inline constexpr int kNumLayers   = 2;
    inline constexpr int kNumSlots    = 4;
    inline constexpr int kNumOscKinds = 5;

    enum OscKind
    {
        OscEmpty = -1,
        OscVA    = 0,
        OscWT    = 1,
        OscFM    = 2,
        OscGRA   = 3,
        OscFRK   = 4
    };

    inline const juce::Colour kWarmWhite    { 0xfffff2dc };
    inline const juce::Colour kWarmGlow     { 0xffffb86b };
    inline const juce::Colour kDarkInactive { 0xff1a1d24 };

    inline juce::StringArray getSlotTypeNames()
    {
        return { "Empty", "VA", "WT", "FM", "GRA", "FRK" };
    }

    inline int slotTypeToOscKind (int choiceIdx) noexcept
    {
        switch (choiceIdx)
        {
            case 1:  return OscVA;
            case 2:  return OscWT;
            case 3:  return OscFM;
            case 4:  return OscGRA;
            case 5:  return OscFRK;
            default: return OscEmpty;
        }
    }

    inline int oscKindToSlotType (int kind) noexcept
    {
        switch (kind)
        {
            case OscVA:  return 1;
            case OscWT:  return 2;
            case OscFM:  return 3;
            case OscGRA: return 4;
            case OscFRK: return 5;
            default:     return 0;
        }
    }

    inline const char* oscKindShortName (int kind) noexcept
    {
        switch (kind)
        {
            case OscVA:  return "VA";
            case OscWT:  return "WT";
            case OscFM:  return "FM";
            case OscGRA: return "GRA";
            case OscFRK: return "FRK";
            default:     return "EMPTY";
        }
    }

    inline juce::StringArray getFilterModeNames()
    {
        return {
            "LP 12", "HP 12", "BP 12", "Notch",
            "LP 24", "HP 24", "Acid",
            "Comb +", "Comb -", "Formants AEIOU", "Phaser",
            "Flanger", "DJ Filter", "Lo-Fi S&H", "Custom"
        };
    }

    inline juce::String unitPrefix (int layer, int slot)
    {
        const int l = juce::jlimit (0, kNumLayers - 1, layer);
        const int s = juce::jlimit (0, kNumSlots - 1, slot);
        return juce::String (l == 0 ? "a_s" : "b_s") + juce::String (s + 1) + "_";
    }

    inline juce::String unitDisplayName (int layer, int slot)
    {
        const int l = juce::jlimit (0, kNumLayers - 1, layer);
        const int s = juce::jlimit (0, kNumSlots - 1, slot);
        return juce::String (l == 0 ? "A" : "B") + " - S" + juce::String (s + 1);
    }

    inline juce::Colour layerAccent (int layer)
    {
        return (layer == 0) ? juce::Colour (0xff98f238) : juce::Colour (0xff9b7dff);
    }

    inline juce::Colour oscAccent (int osc)
    {
        switch (osc)
        {
            case OscEmpty: return juce::Colour (0xff565d6c);
            case OscVA:    return juce::Colour (0xfff5842a);
            case OscWT:    return juce::Colour (0xff36d8e6);
            case OscFM:    return juce::Colour (0xff8be04e);
            case OscGRA:   return juce::Colour (0xffe85ca8);
            case OscFRK:   return juce::Colour (0xff2ee6a6);
            default:       return juce::Colour (0xfff2ba49); // Noise / Sampler
        }
    }

    inline void drawCornerScrew (juce::Graphics& g, float cx, float cy, float size)
    {
        const float r = size * 0.5f;
        // Soft recessed pocket shadow
        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.fillEllipse (cx - r - 0.6f, cy - r - 0.3f, size + 1.2f, size + 1.2f);

        // Brushed dark metallic screw head
        juce::ColourGradient head (juce::Colour (0xff565d6a), cx - r * 0.65f, cy - r * 0.65f,
                                   juce::Colour (0xff1a1d23), cx + r * 0.70f, cy + r * 0.70f, false);
        g.setGradientFill (head);
        g.fillEllipse (cx - r, cy - r, size, size);

        g.setColour (juce::Colour (0xff0b0c10));
        g.drawEllipse (cx - r, cy - r, size, size, 0.75f);

        // Subtle rim highlight
        g.setColour (juce::Colours::white.withAlpha (0.16f));
        g.drawEllipse (cx - r + 0.6f, cy - r + 0.6f, size - 1.2f, size - 1.2f, 0.55f);

        // Cross/hex slot
        const float sl = r * 0.58f;
        g.setColour (juce::Colour (0xff090a0d).withAlpha (0.85f));
        g.drawLine (cx - sl * 0.7f, cy - sl * 0.7f, cx + sl * 0.7f, cy + sl * 0.7f, juce::jmax (0.8f, size * 0.14f));
        g.drawLine (cx + sl * 0.7f, cy - sl * 0.7f, cx - sl * 0.7f, cy + sl * 0.7f, juce::jmax (0.8f, size * 0.14f));
    }

    inline void drawBeveledModule (juce::Graphics& g, juce::Rectangle<float> r, float radius,
                                   float screwSize, float screwInset, bool drawScrews = true)
    {
        // Soft outer drop shadow
        g.setColour (juce::Colours::black.withAlpha (0.42f));
        g.fillRoundedRectangle (r.translated (0.0f, 1.5f).expanded (0.5f), radius + 0.5f);

        // Anodized slate plate gradient
        juce::ColourGradient plate (juce::Colour (0xff2b2f37), r.getX(), r.getY(),
                                    juce::Colour (0xff1e2127), r.getX(), r.getBottom(), false);
        plate.addColour (0.48, juce::Colour (0xff23262d));
        g.setGradientFill (plate);
        g.fillRoundedRectangle (r, radius);

        // Crisp dark outer bevel border
        g.setColour (juce::Colour (0xff0a0b0e));
        g.drawRoundedRectangle (r, radius, 1.15f);

        // Subtle inner top highlight bevel
        const auto inner = r.reduced (1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawHorizontalLine (juce::roundToInt (inner.getY()), inner.getX() + radius * 0.6f, inner.getRight() - radius * 0.6f);
        g.setColour (juce::Colours::black.withAlpha (0.30f));
        g.drawHorizontalLine (juce::roundToInt (inner.getBottom() - 0.5f), inner.getX() + radius * 0.6f, inner.getRight() - radius * 0.6f);

        if (drawScrews && screwSize > 2.0f)
        {
            const float x0 = r.getX() + screwInset;
            const float x1 = r.getRight() - screwInset;
            const float y0 = r.getY() + screwInset;
            const float y1 = r.getBottom() - screwInset;
            drawCornerScrew (g, x0, y0, screwSize);
            drawCornerScrew (g, x1, y0, screwSize);
            drawCornerScrew (g, x0, y1, screwSize);
            drawCornerScrew (g, x1, y1, screwSize);
        }
    }

    inline void drawRecessedScreen (juce::Graphics& g, juce::Rectangle<float> bounds, float radius,
                                    juce::Colour borderCol = juce::Colour (0xff090a0d), float borderWidth = 1.15f)
    {
        // Deep recessed dark glass well
        juce::ColourGradient bg (juce::Colour (0xff101216), bounds.getX(), bounds.getY(),
                                 juce::Colour (0xff111317), bounds.getX(), bounds.getBottom(), false);
        bg.addColour (0.50, juce::Colour (0xff15181e));
        g.setGradientFill (bg);
        g.fillRoundedRectangle (bounds, radius);

        // Crisp recessed dark border + subtle lower bevel highlight
        g.setColour (borderCol);
        g.drawRoundedRectangle (bounds, radius, borderWidth);
        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawHorizontalLine (juce::roundToInt (bounds.getBottom() + 0.6f),
                              bounds.getX() + radius * 0.7f, bounds.getRight() - radius * 0.7f);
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
        reloadCustomSkinAssets();
    }

    static juce::File getSkinDirectory()
    {
        auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                       .getChildFile ("DIFFRAKT").getChildFile ("Skin");
        if (! dir.exists())
            dir.createDirectory();
        return dir;
    }

    void reloadCustomSkinAssets()
    {
        const auto dir = getSkinDirectory();
        const auto largeFile = dir.getChildFile ("knob_large.png");
        customLargeKnob = largeFile.existsAsFile() ? juce::ImageFileFormat::loadFrom (largeFile) : juce::Image();
        const auto smallFile = dir.getChildFile ("knob_small.png");
        customSmallKnob = smallFile.existsAsFile() ? juce::ImageFileFormat::loadFrom (smallFile) : juce::Image();
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                           juce::Slider& slider) override
    {
        const float minDim = juce::jmin ((float) width, (float) height);
        const float r = minDim * 0.41f;
        if (r <= 2.0f)
            return;

        const float cx = (float) x + (float) width * 0.5f;
        const float cy = (float) y + (float) height * 0.5f;
        const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);
        const float thick = juce::jmax (3.0f, r * 0.21f);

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

        const bool isLargeKnob = (minDim >= 56.0f);
        const auto& customImg = isLargeKnob ? customLargeKnob : customSmallKnob;
        if (customImg.isValid() && customImg.getWidth() > 0 && customImg.getHeight() > 0)
        {
            const int frameW = customImg.getWidth();
            const int numFrames = (customImg.getHeight() >= frameW * 2) ? (customImg.getHeight() / frameW) : 1;
            const float drawD = r * 2.04f;

            if (numFrames > 1)
            {
                const int frameIdx = juce::jlimit (0, numFrames - 1, juce::roundToInt (sliderPos * (float) (numFrames - 1)));
                g.drawImage (customImg,
                             juce::roundToInt (cx - drawD * 0.5f), juce::roundToInt (cy - drawD * 0.5f),
                             juce::roundToInt (drawD), juce::roundToInt (drawD),
                             0, frameIdx * frameW, frameW, frameW);
            }
            else
            {
                const float scale = drawD / (float) frameW;
                auto tf = juce::AffineTransform::translation (-frameW * 0.5f, -customImg.getHeight() * 0.5f)
                              .scaled (scale)
                              .rotated (angle)
                              .translated (cx, cy);
                g.drawImageTransformed (customImg, tf, false);
            }
            return;
        }

        if (! isLargeKnob)
        {
            const float innerR = r * 0.58f;
            juce::ColourGradient centerGrad (juce::Colour (0xff23262e), cx, cy - innerR,
                                             juce::Colour (0xff101216), cx, cy + innerR, false);
            g.setGradientFill (centerGrad);
            g.fillEllipse (cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);
            g.setColour (juce::Colours::white.withAlpha (0.09f));
            g.drawEllipse (cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f, 0.9f);

            const float dotR = juce::jmax (2.6f, thick * 0.72f);
            const float dx = cx + r * std::cos (angle - juce::MathConstants<float>::halfPi);
            const float dy = cy + r * std::sin (angle - juce::MathConstants<float>::halfPi);
            g.setColour (fillCol.withAlpha (0.38f));
            g.fillEllipse (dx - dotR * 1.6f, dy - dotR * 1.6f, dotR * 3.2f, dotR * 3.2f);
            g.setColour (fillCol.brighter (0.55f));
            g.fillEllipse (dx - dotR, dy - dotR, dotR * 2.0f, dotR * 2.0f);
            return;
        }

        const float outerR = r * 0.78f;
        const float bezelR = r * 0.71f;
        const float faceR  = r * 0.65f;

        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.fillEllipse (cx - outerR, cy - outerR + 1.5f, outerR * 2.0f, outerR * 2.0f);

        juce::ColourGradient knurlGrad (juce::Colour (0xff5c626e), cx - outerR, cy - outerR,
                                        juce::Colour (0xff17191e), cx + outerR, cy + outerR, false);
        g.setGradientFill (knurlGrad);
        g.fillEllipse (cx - outerR, cy - outerR, outerR * 2.0f, outerR * 2.0f);

        constexpr int kTeeth = 36;
        for (int t = 0; t < kTeeth; ++t)
        {
            const float a = (float) t * (juce::MathConstants<float>::twoPi / (float) kTeeth);
            const float cosA = std::cos (a);
            const float sinA = std::sin (a);
            const float lit = 0.5f - 0.5f * std::sin (a + 0.6f);
            g.setColour (juce::Colours::black.withAlpha (0.32f * (1.0f - lit)));
            g.drawLine (cx + bezelR * cosA, cy + bezelR * sinA,
                        cx + outerR * cosA, cy + outerR * sinA, 1.0f);
        }

        g.setColour (juce::Colour (0xff0a0b0e));
        g.fillEllipse (cx - bezelR, cy - bezelR, bezelR * 2.0f, bezelR * 2.0f);

        {
            juce::Graphics::ScopedSaveState state (g);
            juce::Path clipCircle;
            clipCircle.addEllipse (cx - faceR, cy - faceR, faceR * 2.0f, faceR * 2.0f);
            g.reduceClipRegion (clipCircle);

            juce::ColourGradient baseMetal (juce::Colour (0xff484d57), cx - faceR * 0.8f, cy - faceR * 0.8f,
                                            juce::Colour (0xff1c1f25), cx + faceR * 0.8f, cy + faceR * 0.8f, false);
            baseMetal.addColour (0.45, juce::Colour (0xff2b2f37));
            baseMetal.addColour (0.78, juce::Colour (0xff3c414b));
            g.setGradientFill (baseMetal);
            g.fillEllipse (cx - faceR, cy - faceR, faceR * 2.0f, faceR * 2.0f);

            const float lobeAngles[2] = { -0.65f, 2.49f };
            for (float la : lobeAngles)
            {
                juce::Path cone;
                cone.startNewSubPath (cx, cy);
                cone.addArc (cx - faceR * 1.2f, cy - faceR * 1.2f, faceR * 2.4f, faceR * 2.4f,
                             la - 0.42f, la + 0.42f, false);
                cone.closeSubPath();
                g.setColour (juce::Colours::black.withAlpha (0.26f));
                g.fillPath (cone);
            }

            juce::ColourGradient sheen (juce::Colours::white.withAlpha (0.20f), cx - faceR * 0.35f, cy - faceR * 0.45f,
                                        juce::Colours::transparentWhite, cx + faceR * 0.4f, cy + faceR * 0.4f, true);
            g.setGradientFill (sheen);
            g.fillEllipse (cx - faceR, cy - faceR, faceR * 2.0f, faceR * 2.0f);
        }

        g.setColour (juce::Colours::white.withAlpha (0.24f));
        g.drawEllipse (cx - faceR, cy - faceR, faceR * 2.0f, faceR * 2.0f, 0.95f);

        const float dirX = std::cos (angle - juce::MathConstants<float>::halfPi);
        const float dirY = std::sin (angle - juce::MathConstants<float>::halfPi);
        const float sx1 = cx + dirX * (faceR * 0.42f);
        const float sy1 = cy + dirY * (faceR * 0.42f);
        const float sx2 = cx + dirX * (faceR * 0.88f);
        const float sy2 = cy + dirY * (faceR * 0.88f);
        const float slotW = juce::jmax (2.2f, r * 0.085f);

        g.setColour (fillCol.withAlpha (0.28f));
        g.drawLine (sx1, sy1, sx2, sy2, slotW * 2.1f);
        g.setColour (fillCol);
        g.drawLine (sx1, sy1, sx2, sy2, slotW);
        g.setColour (fillCol.brighter (0.55f));
        g.drawLine (sx1, sy1, sx2, sy2, slotW * 0.48f);
    }

    int getSliderThumbRadius (juce::Slider& slider) override
    {
        if ((bool) slider.getProperties().getWithDefault ("orbSlider", false))
            return slider.getHeight() / 2;

        return LookAndFeel_V4::getSliderThumbRadius (slider);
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

        const bool isOrb = (bool) slider.getProperties().getWithDefault ("orbSlider", false);
        const auto b = isOrb ? slider.getLocalBounds().toFloat()
                             : juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height);
        const float cy = b.getCentreY();
        const float trackH = isOrb ? juce::jmax (7.0f, b.getHeight() * 0.42f)
                                   : juce::jmax (6.0f, b.getHeight() * 0.40f);
        const float pad = isOrb ? 6.0f : 7.0f;
        const float tx = b.getX() + pad;
        const float tw = juce::jmax (10.0f, b.getWidth() - pad * 2.0f);
        const auto trackRect = juce::Rectangle<float> (tx, cy - trackH * 0.5f, tw, trackH);
        const float trackRad = trackH * 0.5f;

        // Ranura negra pura empotrada (sin barra naranja ni relleno de color)
        juce::ColourGradient grooveGrad (juce::Colour (0xff07080a), trackRect.getX(), trackRect.getY(),
                                         juce::Colour (0xff0f1115), trackRect.getX(), trackRect.getBottom(), false);
        g.setGradientFill (grooveGrad);
        g.fillRoundedRectangle (trackRect, trackRad);

        g.setColour (juce::Colour (0xff060709));
        g.drawRoundedRectangle (trackRect, trackRad, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawHorizontalLine (juce::roundToInt (trackRect.getBottom() + 0.5f),
                              trackRect.getX() + trackRad * 0.7f, trackRect.getRight() - trackRad * 0.7f);

        // Deslizador metalico vertical esculpido
        const float px = juce::jlimit (trackRect.getX(), trackRect.getRight(), sliderPos);
        const float thumbW = isOrb ? juce::jmax (9.0f, b.getHeight() * 0.46f)
                                   : juce::jmax (10.0f, b.getHeight() * 0.52f);
        const float thumbH = isOrb ? juce::jmax (14.0f, b.getHeight() * 0.80f)
                                   : juce::jmax (13.0f, b.getHeight() * 0.78f);
        const auto thumbRect = juce::Rectangle<float> (px - thumbW * 0.5f, cy - thumbH * 0.5f, thumbW, thumbH);
        const float thumbRad = juce::jmin (3.2f, thumbW * 0.34f);

        g.setColour (juce::Colours::black.withAlpha (0.58f));
        g.fillRoundedRectangle (thumbRect.translated (0.0f, 1.2f).expanded (0.5f), thumbRad + 0.5f);

        juce::ColourGradient capGrad (juce::Colour (0xff565d6a), thumbRect.getX(), thumbRect.getY(),
                                      juce::Colour (0xff181b21), thumbRect.getX(), thumbRect.getBottom(), false);
        capGrad.addColour (0.48, juce::Colour (0xff2e323b));
        g.setGradientFill (capGrad);
        g.fillRoundedRectangle (thumbRect, thumbRad);

        g.setColour (juce::Colour (0xff090a0d));
        g.drawRoundedRectangle (thumbRect, thumbRad, 0.95f);

        g.setColour (juce::Colours::white.withAlpha (0.22f));
        g.drawHorizontalLine (juce::roundToInt (thumbRect.getY() + 1.0f),
                              thumbRect.getX() + 1.5f, thumbRect.getRight() - 1.5f);

        // Marca central sutil blanca/plateada en el capuchon
        g.setColour (diffrakt::kWarmWhite.withAlpha (0.68f));
        g.drawVerticalLine (juce::roundToInt (px), thumbRect.getY() + 3.0f, thumbRect.getBottom() - 3.0f);
    }

    void drawComboBox (juce::Graphics& g, int width, int height, bool,
                       int, int, int, int, juce::ComboBox& box) override
    {
        const bool borderless = (bool) box.getProperties().getWithDefault ("borderlessBox", false);
        if (! borderless)
        {
            const auto bounds = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.5f);
            const float corner = 4.5f;

            juce::ColourGradient bg (juce::Colour (0xff101216), 0.0f, 0.0f,
                                     juce::Colour (0xff171a21), 0.0f, (float) height, false);
            g.setGradientFill (bg);
            g.fillRoundedRectangle (bounds, corner);

            g.setColour (juce::Colour (0xff343a46));
            g.drawRoundedRectangle (bounds, corner, 1.0f);
            g.setColour (juce::Colours::black.withAlpha (0.45f));
            g.drawHorizontalLine (1, bounds.getX() + corner * 0.6f, bounds.getRight() - corner * 0.6f);
            g.setColour (juce::Colours::white.withAlpha (0.09f));
            g.drawHorizontalLine (height - 1, bounds.getX() + corner * 0.6f, bounds.getRight() - corner * 0.6f);
        }

        const float ax = (float) width - 10.0f;
        const float ay = (float) height * 0.5f;
        juce::Path arrow;
        arrow.addTriangle (ax - 3.2f, ay - 2.0f, ax + 3.2f, ay - 2.0f, ax, ay + 2.6f);
        g.setColour (juce::Colours::white.withAlpha (0.80f));
        g.fillPath (arrow);
    }

private:
    juce::Image customLargeKnob;
    juce::Image customSmallKnob;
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

    void setActiveColour (juce::Colour col)
    {
        if (activeColour != col)
        {
            activeColour = col;
            repaint();
        }
    }

    void setGlowColour (juce::Colour col)
    {
        glowColour = col;
        hasCustomGlow = true;
        repaint();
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
                                       : (isOver ? juce::Colour (0xff787d88) : juce::Colour (0xff424752));
        const juce::Colour halo = hasCustomGlow ? glowColour : ledCol;

        if (on)
        {
            g.setColour (halo.withAlpha (0.38f));
            g.fillEllipse (cx - d * 0.88f, cy - d * 0.88f, d * 1.76f, d * 1.76f);
        }

        g.setColour (ledCol);
        g.fillEllipse (cx - d * 0.5f, cy - d * 0.5f, d, d);
        if (on)
        {
            g.setColour (juce::Colours::white.withAlpha (0.65f));
            g.fillEllipse (cx - d * 0.22f, cy - d * 0.25f, d * 0.44f, d * 0.44f);
        }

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
    juce::Colour glowColour { 0xffffb86b };
    bool hasCustomGlow = false;
};

class FlatPillButton final : public juce::Button
{
public:
    explicit FlatPillButton (const juce::String& text = {},
                             juce::Colour activeCol = diffrakt::kWarmWhite,
                             juce::Colour activeTxt = juce::Colour (0xff12141a))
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

    void setGlowColour (juce::Colour col)
    {
        glowColour = col;
        hasCustomGlow = true;
        repaint();
    }

    void setFontScale (float scale)
    {
        fontScale = juce::jlimit (0.32f, 0.72f, scale);
        repaint();
    }

    void paintButton (juce::Graphics& g, bool isOver, bool) override
    {
        const auto r = getLocalBounds().toFloat().reduced (1.5f);
        const float corner = juce::jmin (8.0f, r.getHeight() * 0.46f);
        const bool on = getToggleState();
        const juce::Colour halo = hasCustomGlow ? glowColour : onColour;

        if (on)
        {
            g.setColour (halo.withAlpha (0.16f));
            g.fillRoundedRectangle (r.expanded (3.0f), corner + 3.0f);
            g.setColour (halo.withAlpha (0.34f));
            g.fillRoundedRectangle (r.expanded (1.3f), corner + 1.3f);
        }

        juce::ColourGradient bg (
            on ? onColour.brighter (0.16f) : (isOver ? juce::Colour (0xff3a3f49) : juce::Colour (0xff32363f)),
            0.0f, r.getY(),
            on ? onColour.darker (0.10f) : (isOver ? juce::Colour (0xff23262d) : juce::Colour (0xff1d2026)),
            0.0f, r.getBottom(), false);
        if (! on)
            bg.addColour (0.48, isOver ? juce::Colour (0xff2b2f38) : juce::Colour (0xff24272e));
        g.setGradientFill (bg);
        g.fillRoundedRectangle (r, corner);

        g.setColour (on ? halo.brighter (0.38f) : (isOver ? juce::Colour (0xff14161b) : juce::Colour (0xff0e1014)));
        g.drawRoundedRectangle (r, corner, 1.0f);

        if (! on)
        {
            g.setColour (juce::Colours::white.withAlpha (0.11f));
            g.drawHorizontalLine (juce::roundToInt (r.getY() + 1.0f),
                                  r.getX() + corner * 0.55f, r.getRight() - corner * 0.55f);
        }

        if ((bool) getProperties().getWithDefault ("selected", false))
        {
            g.setColour (juce::Colours::white.withAlpha (0.95f));
            g.drawRoundedRectangle (r.reduced (0.6f), corner, 1.6f);
        }

        g.setColour (on ? onTextColour : juce::Colours::white.withAlpha (isOver ? 0.94f : 0.72f));
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (8.5f, r.getHeight() * fontScale), juce::Font::bold)));
        g.drawText (getButtonText(), getLocalBounds(), juce::Justification::centred);
    }

private:
    juce::Colour onColour;
    juce::Colour onTextColour;
    juce::Colour glowColour { 0xffffb86b };
    bool hasCustomGlow = false;
    float fontScale = 0.50f;
};


