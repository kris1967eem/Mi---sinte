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
            default:       return juce::Colour (0xfff2ba49);
        }
    }

    inline void drawCornerScrew (juce::Graphics& g, float cx, float cy, float size)
    {
        const float r = size * 0.5f;
        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.fillEllipse (cx - r - 0.6f, cy - r - 0.3f, size + 1.2f, size + 1.2f);

        juce::ColourGradient head (juce::Colour (0xff565d6a), cx - r * 0.65f, cy - r * 0.65f,
                                   juce::Colour (0xff1a1d23), cx + r * 0.70f, cy + r * 0.70f, false);
        g.setGradientFill (head);
        g.fillEllipse (cx - r, cy - r, size, size);

        g.setColour (juce::Colour (0xff0b0c10));
        g.drawEllipse (cx - r, cy - r, size, size, 0.75f);

        g.setColour (juce::Colours::white.withAlpha (0.16f));
        g.drawEllipse (cx - r + 0.6f, cy - r + 0.6f, size - 1.2f, size - 1.2f, 0.55f);

        const float sl = r * 0.58f;
        g.setColour (juce::Colour (0xff090a0d).withAlpha (0.85f));
        g.drawLine (cx - sl * 0.7f, cy - sl * 0.7f, cx + sl * 0.7f, cy + sl * 0.7f, juce::jmax (0.8f, size * 0.14f));
        g.drawLine (cx + sl * 0.7f, cy - sl * 0.7f, cx - sl * 0.7f, cy + sl * 0.7f, juce::jmax (0.8f, size * 0.14f));
    }

    inline void drawBeveledModule (juce::Graphics& g, juce::Rectangle<float> r, float radius,
                                   float screwSize, float screwInset, bool drawScrews = true)
    {
        g.setColour (juce::Colours::black.withAlpha (0.42f));
        g.fillRoundedRectangle (r.translated (0.0f, 1.5f).expanded (0.5f), radius + 0.5f);

        juce::ColourGradient plate (juce::Colour (0xff2b2f37), r.getX(), r.getY(),
                                    juce::Colour (0xff1e2127), r.getX(), r.getBottom(), false);
        plate.addColour (0.48, juce::Colour (0xff23262d));
        g.setGradientFill (plate);
        g.fillRoundedRectangle (r, radius);

        g.setColour (juce::Colour (0xff0a0b0e));
        g.drawRoundedRectangle (r, radius, 1.15f);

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
        juce::ColourGradient bg (juce::Colour (0xff101216), bounds.getX(), bounds.getY(),
                                 juce::Colour (0xff111317), bounds.getX(), bounds.getBottom(), false);
        bg.addColour (0.50, juce::Colour (0xff15181e));
        g.setGradientFill (bg);
        g.fillRoundedRectangle (bounds, radius);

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
        const float r = minDim * 0.40f;
        if (r <= 2.0f)
            return;

        const float cx = (float) x + (float) width * 0.5f;
        const float cy = (float) y + (float) height * 0.48f;
        const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);
        const float thick = juce::jmax (3.0f, r * 0.16f);
        const bool enabled = slider.isEnabled();

        const auto rawFill = slider.findColour (juce::Slider::rotarySliderFillColourId);
        const auto fillCol = enabled ? rawFill : rawFill.withAlpha (0.25f);

        const float outerR = r * 0.77f;
        const float bezelR = r * 0.68f;
        const float faceR  = r * 0.64f;
        const bool isLargeKnob = (minDim >= 56.0f);

        // 1. Sombra profunda proyectada sobre el panel (hacia las 5 en punto)
        if (isLargeKnob)
        {
            for (int s = 10; s >= 1; --s)
            {
                const float t  = (float) s / 10.0f;
                const float sx = cx + outerR * 0.16f * t;
                const float sy = cy + outerR * 0.44f * t;
                const float sr = outerR * (0.98f + 0.16f * t);
                g.setColour (juce::Colours::black.withAlpha (0.14f * (1.15f - t * 0.65f)));
                g.fillEllipse (sx - sr, sy - sr, sr * 2.0f, sr * 2.0f);
            }
        }

        // 2. Anillo inactivo: surco oscuro + color de acento apagado debajo
        juce::Path channelBg;
        channelBg.addCentredArc (cx, cy, r, r, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
        g.setColour (juce::Colour (0xff07080b).withAlpha (0.85f));
        g.strokePath (channelBg, juce::PathStrokeType (thick + 1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (fillCol.withMultipliedBrightness (0.36f).withAlpha (0.55f));
        g.strokePath (channelBg, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // 3. Arco LED activo con difusión gradual de 6 capas (sin cortes duros)
        auto drawLedArc = [&] (float a0, float a1)
        {
            juce::Path valArc;
            valArc.addCentredArc (cx, cy, r, r, 0.0f, a0, a1, true);

            if (enabled)
            {
                for (int gl = 5; gl >= 1; --gl)
                {
                    const float gt = (float) gl / 5.0f;
                    g.setColour (fillCol.withAlpha (0.045f * (1.25f - gt * 0.5f)));
                    g.strokePath (valArc, juce::PathStrokeType (thick * (1.3f + 2.5f * gt),
                                  juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                }
            }

            g.setColour (fillCol.withAlpha (enabled ? 0.95f : 0.30f));
            g.strokePath (valArc, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            if (enabled)
            {
                g.setColour (fillCol.interpolatedWith (juce::Colours::white, 0.58f));
                g.strokePath (valArc, juce::PathStrokeType (thick * 0.46f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
        };

        const bool bipolarArc = (bool) slider.getProperties().getWithDefault ("bipolarArc", false);
        if (bipolarArc)
        {
            const float midAngle = 0.5f * (rotaryStartAngle + rotaryEndAngle);
            if (std::abs (angle - midAngle) > 0.01f)
                drawLedArc (juce::jmin (midAngle, angle), juce::jmax (midAngle, angle));
        }
        else if (sliderPos > 0.001f)
        {
            drawLedArc (rotaryStartAngle, angle);
        }

        if (! isLargeKnob)
        {
            const float innerR = r * 0.62f;
            g.setColour (juce::Colours::black.withAlpha (0.80f));
            g.fillEllipse (cx - innerR + 1.2f, cy - innerR + 2.4f, innerR * 2.0f, innerR * 2.0f);
            juce::ColourGradient centerGrad (juce::Colour (0xff2e323b), cx - innerR, cy - innerR,
                                             juce::Colour (0xff0e1014), cx + innerR, cy + innerR, false);
            g.setGradientFill (centerGrad);
            g.fillEllipse (cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);
            const float dotR = juce::jmax (2.4f, thick * 0.68f);
            const float dx = cx + r * std::cos (angle - juce::MathConstants<float>::halfPi);
            const float dy = cy + r * std::sin (angle - juce::MathConstants<float>::halfPi);
            g.setColour (fillCol.brighter (0.55f));
            g.fillEllipse (dx - dotR, dy - dotR, dotR * 2.0f, dotR * 2.0f);
            return;
        }

        // 4. Cuerpo cilíndrico oscuro con estrías moleteadas
        juce::ColourGradient skirtGrad (juce::Colour (0xff242830), cx - outerR * 0.7f, cy - outerR * 0.8f,
                                        juce::Colour (0xff08090c), cx + outerR * 0.7f, cy + outerR * 0.8f, false);
        g.setGradientFill (skirtGrad);
        g.fillEllipse (cx - outerR, cy - outerR, outerR * 2.0f, outerR * 2.0f);

        constexpr int kTeeth = 32;
        for (int t = 0; t < kTeeth; ++t)
        {
            const float a = angle + (float) t * (juce::MathConstants<float>::twoPi / (float) kTeeth);
            const float cosA = std::cos (a);
            const float sinA = std::sin (a);
            g.setColour (juce::Colour (0xff040507).withAlpha (0.90f));
            g.drawLine (cx + bezelR * cosA, cy + bezelR * sinA,
                        cx + outerR * cosA, cy + outerR * sinA, 1.3f);
            g.setColour (juce::Colours::white.withAlpha (0.14f));
            g.drawLine (cx + bezelR * std::cos (a + 0.045f), cy + bezelR * std::sin (a + 0.045f),
                        cx + outerR * std::cos (a + 0.045f), cy + outerR * std::sin (a + 0.045f), 0.75f);
        }


        // 5. Garganta negra y tapa metálica oscura torneada
        g.setColour (juce::Colour (0xff050608));
        g.fillEllipse (cx - bezelR, cy - bezelR, bezelR * 2.0f, bezelR * 2.0f);

        {
            juce::Graphics::ScopedSaveState state (g);
            juce::Path clipCircle;
            clipCircle.addEllipse (cx - faceR, cy - faceR, faceR * 2.0f, faceR * 2.0f);
            g.reduceClipRegion (clipCircle);

            // Metal grafito oscuro
            juce::ColourGradient baseMetal (juce::Colour (0xff262931), cx - faceR, cy - faceR,
                                            juce::Colour (0xff0e1014), cx + faceR, cy + faceR, false);
            g.setGradientFill (baseMetal);
            g.fillEllipse (cx - faceR, cy - faceR, faceR * 2.0f, faceR * 2.0f);

            // Haces cónicos de luz especular (eje 10:30 -> 4:30)
            const float lightAngles[2] = { -0.78f, 2.36f };
            for (int idx = 0; idx < 2; ++idx)
            {
                const float la = lightAngles[idx];
                const float peakAlpha = (idx == 0) ? 0.34f : 0.22f;
                juce::Path specularCone;
                specularCone.startNewSubPath (cx, cy);
                specularCone.addArc (cx - faceR * 1.3f, cy - faceR * 1.3f, faceR * 2.6f, faceR * 2.6f,
                                     la - 0.36f, la + 0.36f, false);
                specularCone.closeSubPath();

                juce::ColourGradient specGrad (juce::Colours::white.withAlpha (0.03f), cx, cy,
                                               juce::Colours::white.withAlpha (peakAlpha),
                                               cx + std::cos (la - juce::MathConstants<float>::halfPi) * faceR,
                                               cy + std::sin (la - juce::MathConstants<float>::halfPi) * faceR, false);
                g.setGradientFill (specGrad);
                g.fillPath (specularCone);
            }

            // Conos de sombra profunda
            const float darkAngles[2] = { 0.78f, 3.92f };
            for (float da : darkAngles)
            {
                juce::Path shadowCone;
                shadowCone.startNewSubPath (cx, cy);
                shadowCone.addArc (cx - faceR * 1.3f, cy - faceR * 1.3f, faceR * 2.6f, faceR * 2.6f,
                                     da - 0.48f, da + 0.48f, false);
                shadowCone.closeSubPath();
                g.setColour (juce::Colours::black.withAlpha (0.44f));
                g.fillPath (shadowCone);
            }
        }

        // 6. Bisel plateado con brillo intenso entre las 10 y las 11 en punto
        juce::ColourGradient chamfer (juce::Colours::white.withAlpha (0.85f), cx - faceR * 0.72f, cy - faceR * 0.72f,
                                      juce::Colour (0xff121419), cx + faceR * 0.72f, cy + faceR * 0.72f, false);
        chamfer.addColour (0.35, juce::Colours::white.withAlpha (0.24f));
        g.setGradientFill (chamfer);
        g.drawEllipse (cx - faceR, cy - faceR, faceR * 2.0f, faceR * 2.0f, 1.45f);

        // Destello localizado entre las 10 y las 11 en punto en el borde exterior y la tapa
        {
            juce::Path rimHighlight;
            rimHighlight.addCentredArc (cx, cy, outerR - 0.5f, outerR - 0.5f, 0.0f, -1.15f, -0.35f, true);
            g.setColour (juce::Colours::white.withAlpha (0.42f));
            g.strokePath (rimHighlight, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            juce::Path capHighlight;
            capHighlight.addCentredArc (cx, cy, faceR, faceR, 0.0f, -1.15f, -0.35f, true);
            g.setColour (juce::Colours::white.withAlpha (0.72f));
            g.strokePath (capHighlight, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        // 7. Puntero luminoso amarillo/ámbar con halo difuso (igual que el anillo)
        const float dirX = std::cos (angle - juce::MathConstants<float>::halfPi);
        const float dirY = std::sin (angle - juce::MathConstants<float>::halfPi);
        const float sx1 = cx + dirX * (faceR * 0.28f);
        const float sy1 = cy + dirY * (faceR * 0.28f);
        const float sx2 = cx + dirX * (faceR * 0.90f);
        const float sy2 = cy + dirY * (faceR * 0.90f);
        const float slotW = juce::jmax (2.2f, r * 0.088f);

        if (enabled)
        {
            g.setColour (fillCol.withAlpha (0.16f));
            g.drawLine (sx1, sy1, sx2, sy2, slotW * 2.8f);
            g.setColour (fillCol.withAlpha (0.34f));
            g.drawLine (sx1, sy1, sx2, sy2, slotW * 1.8f);
        }
        g.setColour (fillCol.withAlpha (enabled ? 0.96f : 0.35f));
        g.drawLine (sx1, sy1, sx2, sy2, slotW);
        if (enabled)
        {
            g.setColour (fillCol.interpolatedWith (juce::Colours::white, 0.55f));
            g.drawLine (sx1, sy1, sx2, sy2, slotW * 0.45f);
        }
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

        juce::ColourGradient grooveGrad (juce::Colour (0xff07080a), trackRect.getX(), trackRect.getY(),
                                         juce::Colour (0xff0f1115), trackRect.getX(), trackRect.getBottom(), false);
        g.setGradientFill (grooveGrad);
        g.fillRoundedRectangle (trackRect, trackRad);

        g.setColour (juce::Colour (0xff060709));
        g.drawRoundedRectangle (trackRect, trackRad, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawHorizontalLine (juce::roundToInt (trackRect.getBottom() + 0.5f),
                              trackRect.getX() + trackRad * 0.7f, trackRect.getRight() - trackRad * 0.7f);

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

        g.setColour (on ? onColour : (isOver ? juce::Colour (0xff14161b) : juce::Colour (0xff0e1014)));
        g.drawRoundedRectangle (r, corner, 1.0f);

        if (! on)
        {
            g.setColour (juce::Colours::white.withAlpha (0.11f));
            g.drawHorizontalLine (juce::roundToInt (r.getY() + 1.0f),
                                  r.getX() + corner * 0.55f, r.getRight() - corner * 0.55f);
        }

        if (! on && (bool) getProperties().getWithDefault ("selected", false))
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



