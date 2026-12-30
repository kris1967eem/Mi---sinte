#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <cstdint>

/**
    Boton vectorial V3 para los 6 tipos de ruido del panel NOISE.
    - Icono activo:   blanco puro con brillo radial suave.
    - Icono inactivo: gris medio legible con degradado suave en bordes.
    - Etiqueta:       amarillo DIFFRAKT (brillante en activo, atenuado en inactivo).
    Semillas pseudoaleatorias fijas para evitar parpadeos en repaint().
*/
class NoiseTypeButton : public juce::Button
{
public:
    enum class Type
    {
        White = 0,
        Pink,
        Brown,
        Blue,
        Vinyl,
        SandH
    };

    NoiseTypeButton (Type noiseType, const juce::String& labelText)
        : juce::Button (labelText), type (noiseType)
    {
        setClickingTogglesState (false);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void paintButton (juce::Graphics& g,
                      bool shouldDrawButtonAsHighlighted,
                      bool shouldDrawButtonAsDown) override
    {
        const auto bounds = getLocalBounds().toFloat();
        if (bounds.isEmpty())
            return;

        const bool active  = getToggleState();
        const bool hovered = shouldDrawButtonAsHighlighted;
        const bool pressed = shouldDrawButtonAsDown;

        const float w = bounds.getWidth();
        const float h = bounds.getHeight();

        // Icono mas amplio y centrado con buen aire respecto a la etiqueta
        const float iconW = juce::jmin (w * 0.92f, h * 2.18f);
        const float iconH = h * 0.66f;
        const juce::Rectangle<float> iconRect ((w - iconW) * 0.5f, h * 0.03f, iconW, iconH);
        const juce::Rectangle<float> labelRect (0.0f, h * 0.72f, w, h * 0.25f);
        const float px = juce::jmax (0.65f, iconH / 34.0f);

        // Colores: icono blanco/gris, etiqueta siempre amarilla
        const juce::Colour amber (0xfff2ba49);
        const juce::Colour mutedAmber (0xffd89f38);

        const juce::Colour iconCol = active
            ? juce::Colours::white
            : (hovered ? juce::Colour (0xffc9d0da) : juce::Colour (0xff9aa1ad));

        const float iconAlpha = active
            ? (pressed ? 0.92f : 1.00f)
            : (pressed ? 0.86f : (hovered ? 0.78f : 0.62f));

        const juce::Colour textCol = active ? amber : (hovered ? amber : mutedAmber);
        const float textAlpha = active
            ? 1.00f
            : (pressed ? 0.90f : (hovered ? 0.84f : 0.64f));

        // Halo suave detras del icono activo (sin caja gruesa)
        if (active)
        {
            const float cx = iconRect.getCentreX();
            const float cy = iconRect.getCentreY();
            juce::ColourGradient glow (juce::Colours::white.withAlpha (0.11f), cx, cy,
                                       juce::Colours::white.withAlpha (0.00f),
                                       cx + iconW * 0.54f, cy, true);
            g.setGradientFill (glow);
            g.fillEllipse (iconRect.expanded (iconW * 0.08f, iconH * 0.22f));
        }
        else if (hovered)
        {
            g.setColour (amber.withAlpha (0.035f));
            g.fillRoundedRectangle (bounds.reduced (1.5f * px, 0.5f * px), 6.0f * px);
        }

        switch (type)
        {
            case Type::White: drawWhite (g, iconRect, iconCol, iconAlpha, px); break;
            case Type::Pink:  drawPink  (g, iconRect, iconCol, iconAlpha, px); break;
            case Type::Brown: drawBrown (g, iconRect, iconCol, iconAlpha, px); break;
            case Type::Blue:  drawBlue  (g, iconRect, iconCol, iconAlpha, px); break;
            case Type::Vinyl: drawVinyl (g, iconRect, iconCol, iconAlpha, px); break;
            case Type::SandH: drawSandH (g, iconRect, iconCol, iconAlpha, px); break;
            default: break;
        }

        // Etiqueta inferior centrada en amarillo
        const float fontSize = juce::jmax (7.5f, h * 0.205f);
        g.setFont (juce::Font (juce::FontOptions (fontSize, juce::Font::bold)));
        g.setColour (textCol.withAlpha (textAlpha));
        g.drawText (getButtonText(), labelRect, juce::Justification::centred, false);
    }

private:
    Type type;

    static float nextRand01 (uint32_t& state) noexcept
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float> ((state >> 8) & 0x00ffffffu)
               / static_cast<float> (0x01000000u);
    }

    static float smoothstep (float t) noexcept
    {
        const float c = juce::jlimit (0.0f, 1.0f, t);
        return c * c * (3.0f - 2.0f * c);
    }

    // Fundido transparente suave en ambos extremos [0..margin] y [1-margin..1]
    static float smoothEdge (float t, float marginLeft, float marginRight) noexcept
    {
        if (t < marginLeft)
            return smoothstep (t / marginLeft);
        if (t > 1.0f - marginRight)
            return smoothstep ((1.0f - t) / marginRight);
        return 1.0f;
    }

    static void drawWhite (juce::Graphics& g, juce::Rectangle<float> r,
                           juce::Colour col, float alpha, float px)
    {
        uint32_t rng = 0x57484954u;
        constexpr int kDots = 430;
        const float w  = r.getWidth();
        const float h  = r.getHeight();
        const float x0 = r.getX();
        const float y0 = r.getY();

        for (int i = 0; i < kDots; ++i)
        {
            const float tx = nextRand01 (rng);
            const float r1 = nextRand01 (rng);
            const float r2 = nextRand01 (rng);
            const float ty = (i % 4 == 0) ? r1 : (0.5f * (r1 + r2));

            const float sz = (0.85f + nextRand01 (rng) * 0.90f) * px;
            const float bright = 0.34f + nextRand01 (rng) * 0.66f;

            // Oscurecimiento degradado suave en los 4 bordes para integracion organica
            const float fadeX = smoothEdge (tx, 0.16f, 0.16f);
            const float fadeY = smoothEdge (ty, 0.22f, 0.22f);
            const float a = alpha * bright * (0.15f + 0.85f * fadeX) * (0.28f + 0.72f * fadeY);

            const float x = x0 + tx * (w - sz);
            const float y = y0 + ty * (h - sz);
            g.setColour (col.withAlpha (a));
            g.fillEllipse (x, y, sz, sz);
        }
    }

    static void drawPink (juce::Graphics& g, juce::Rectangle<float> r,
                          juce::Colour col, float alpha, float px)
    {
        constexpr int kBars = 62;
        const float twoPi = juce::MathConstants<float>::twoPi;
        const float pi    = juce::MathConstants<float>::pi;
        const float x0    = r.getX() + r.getWidth() * 0.02f;
        const float w     = r.getWidth() * 0.96f;
        const float midY  = r.getCentreY();
        const float h     = r.getHeight();
        const float barW  = juce::jmax (0.78f * px, (w / static_cast<float> (kBars)) * 0.44f);

        for (int i = 0; i < kBars; ++i)
        {
            const float t = static_cast<float> (i) / static_cast<float> (kBars - 1);
            const float x = x0 + t * w;
            const float cy = midY + std::sin (t * twoPi * 1.45f + 0.45f) * (h * 0.21f);
            const float env = 0.28f + 0.72f * (0.5f + 0.5f * std::cos (t * twoPi * 1.85f - 1.25f));
            const float taper = 0.48f + 0.52f * std::sin (t * pi);
            const float halfH = h * 0.34f * env * taper;

            // Desvanecido suave a izquierda y mas largo a la derecha (como en la V3)
            const float edgeFade = smoothEdge (t, 0.14f, 0.26f);
            const float barAlpha = alpha * edgeFade * (0.44f + 0.56f * env * taper);

            g.setColour (col.withAlpha (barAlpha));
            g.fillRect (x - barW * 0.5f, cy - halfH, barW, halfH * 2.0f);
        }
    }

    static void drawBrown (juce::Graphics& g, juce::Rectangle<float> r,
                           juce::Colour col, float alpha, float px)
    {
        uint32_t rng = 0x42524f57u;
        constexpr int kSteps = 68;
        const float x0   = r.getX() + r.getWidth() * 0.02f;
        const float w    = r.getWidth() * 0.96f;
        const float midY = r.getCentreY();
        const float h    = r.getHeight();
        const float segW = w / static_cast<float> (kSteps);

        float prevX = x0;
        float prevY = midY;

        for (int i = 0; i <= kSteps; ++i)
        {
            const float t = static_cast<float> (i) / static_cast<float> (kSteps);
            const float x = x0 + t * w;

            // Envolvente organica asimetrica
            const float d1 = (t - 0.36f) / 0.24f;
            const float d2 = (t - 0.14f) / 0.12f;
            const float envBase = 0.13f + 0.75f * std::exp (-d1 * d1)
                                        + 0.20f * std::exp (-d2 * d2);
            const float jitter = 0.74f + 0.34f * nextRand01 (rng);
            const float amp = juce::jmin (0.46f, envBase * jitter * 0.52f) * h;

            // Fundido suave en extremos izquierdo y derecho
            const float edgeFade = smoothEdge (t, 0.15f, 0.18f);

            // Cuerpo translucido por franjas para respetar el degradado transparente
            const float bodyH = amp * 1.56f;
            g.setColour (col.withAlpha (alpha * 0.24f * edgeFade));
            g.fillRect (x - segW * 0.52f, midY - bodyH * 0.5f, segW * 1.04f, bodyH);

            const float sign = (i % 2 == 0) ? 1.0f : -1.0f;
            const float waveY = (i == 0) ? midY : (midY + sign * amp * (0.80f + 0.20f * nextRand01 (rng)));

            if (i > 0)
            {
                g.setColour (col.withAlpha (alpha * 0.88f * edgeFade));
                g.drawLine (prevX, prevY, x, waveY, 1.15f * px);
            }

            prevX = x;
            prevY = waveY;
        }
    }

    static void drawBlue (juce::Graphics& g, juce::Rectangle<float> r,
                          juce::Colour col, float alpha, float px)
    {
        uint32_t rng = 0x424c5545u;
        constexpr int kStreaks = 28;
        const float x0 = r.getX() + r.getWidth() * 0.02f;
        const float w  = r.getWidth() * 0.96f;
        const float y0 = r.getY() + r.getHeight() * 0.08f;
        const float h  = r.getHeight() * 0.84f;

        for (int i = 0; i < kStreaks; ++i)
        {
            const float rowT = (static_cast<float> (i) + 0.5f) / static_cast<float> (kStreaks);
            const float y = y0 + rowT * h + (nextRand01 (rng) - 0.5f) * 1.6f * px;
            const float len = w * (0.16f + nextRand01 (rng) * 0.30f);
            const float startX = x0 + nextRand01 (rng) * (w - len - 2.0f * px);
            const float endX = startX + len;
            const float bright = 0.48f + nextRand01 (rng) * 0.52f;
            const float thick = (0.72f + nextRand01 (rng) * 0.48f) * px;

            juce::ColourGradient tail (col.withAlpha (0.0f), startX, y,
                                       col.withAlpha (alpha * bright * 0.90f), endX, y, false);
            g.setGradientFill (tail);
            g.fillRect (startX, y - thick * 0.5f, len, thick);

            const float headD = thick * 1.85f;
            g.setColour (col.withAlpha (alpha * juce::jmin (1.0f, bright + 0.16f)));
            g.fillEllipse (endX - headD * 0.5f, y - headD * 0.5f, headD, headD);
        }
    }

    static void drawVinyl (juce::Graphics& g, juce::Rectangle<float> r,
                           juce::Colour col, float alpha, float px)
    {
        const float cx = r.getCentreX();
        const float cy = r.getBottom() - 0.8f * px;
        const float maxR = juce::jmin (r.getWidth() * 0.44f, r.getHeight() * 0.92f);
        const float halfPi = juce::MathConstants<float>::halfPi;

        constexpr int kArcs = 5;
        constexpr float kRadii[kArcs]  = { 1.00f, 0.84f, 0.69f, 0.54f, 0.39f };
        constexpr float kAlphas[kArcs] = { 0.98f, 0.78f, 0.58f, 0.42f, 0.28f };
        constexpr float kWidths[kArcs] = { 1.40f, 1.18f, 1.02f, 0.90f, 0.78f };

        for (int i = 0; i < kArcs; ++i)
        {
            const float rad = maxR * kRadii[i];
            juce::Path arc;
            arc.addCentredArc (cx, cy, rad, rad, 0.0f, -halfPi, halfPi, true);

            const float peakA = alpha * kAlphas[i];
            juce::ColourGradient vFade (col.withAlpha (peakA), cx, cy - rad,
                                        col.withAlpha (peakA * 0.12f), cx, cy, false);
            g.setGradientFill (vFade);
            g.strokePath (arc, juce::PathStrokeType (kWidths[i] * px,
                                                     juce::PathStrokeType::curved,
                                                     juce::PathStrokeType::rounded));
        }
    }

    static void drawSandH (juce::Graphics& g, juce::Rectangle<float> r,
                           juce::Colour col, float alpha, float px)
    {
        const float x0 = r.getX() + r.getWidth() * 0.03f;
        const float x1 = r.getX() + r.getWidth() * 0.27f;
        const float x2 = r.getX() + r.getWidth() * 0.49f;
        const float x3 = r.getX() + r.getWidth() * 0.72f;
        const float x4 = r.getX() + r.getWidth() * 0.97f;

        const float yTop = r.getY() + r.getHeight() * 0.14f;
        const float yMid = r.getY() + r.getHeight() * 0.49f;
        const float yBot = r.getY() + r.getHeight() * 0.84f;

        juce::Path steps;
        steps.startNewSubPath (x0, yBot);
        steps.lineTo (x1, yBot);
        steps.lineTo (x1, yTop);
        steps.lineTo (x2, yTop);
        steps.lineTo (x2, yMid);
        steps.lineTo (x3, yMid);
        steps.lineTo (x3, yBot);
        steps.lineTo (x4, yBot);

        // Fade-in izquierdo y fade-out derecho suaves
        juce::ColourGradient fadeLR (col.withAlpha (0.0f), x0, yBot,
                                     col.withAlpha (0.0f), x4, yBot, false);
        fadeLR.addColour (0.19, col.withAlpha (alpha));
        fadeLR.addColour (0.81, col.withAlpha (alpha));
        g.setGradientFill (fadeLR);
        g.strokePath (steps, juce::PathStrokeType (1.85f * px,
                                                   juce::PathStrokeType::mitered,
                                                   juce::PathStrokeType::rounded));
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoiseTypeButton)
};

/**
    Estilo limpio sin knob para LOWPASS / HIGHPASS / WIDTH / RATE en NOISE V3.
    Muestra unicamente el numero en blanco centrado (arrastre vertical nativo JUCE).
*/
class NoiseValueLookAndFeel : public juce::LookAndFeel_V4
{
public:
    juce::Slider::SliderLayout getSliderLayout (juce::Slider& slider) override
    {
        juce::Slider::SliderLayout layout;
        layout.sliderBounds  = slider.getLocalBounds();
        layout.textBoxBounds = slider.getLocalBounds();
        return layout;
    }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           juce::Slider::SliderStyle style, juce::Slider& slider) override
    {
        juce::ignoreUnused (sliderPos, minSliderPos, maxSliderPos, style);
        if (slider.isEnabled() && slider.isMouseOverOrDragging())
        {
            const auto r = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height)
                               .reduced (14.0f, 1.0f);
            g.setColour (juce::Colour (0xfff2ba49).withAlpha (slider.isMouseButtonDown() ? 0.14f : 0.08f));
            g.fillRoundedRectangle (r, 4.0f);
        }
    }

    juce::Label* createSliderTextBox (juce::Slider& slider) override
    {
        auto* l = juce::LookAndFeel_V4::createSliderTextBox (slider);
        l->setJustificationType (juce::Justification::centred);
        l->setBorderSize (juce::BorderSize<int> (0));
        l->setInterceptsMouseClicks (false, false);
        return l;
    }

    juce::Font getLabelFont (juce::Label& label) override
    {
        const float fontH = juce::jmax (9.5f, static_cast<float> (label.getHeight()) * 0.66f);
        return juce::Font (juce::FontOptions (fontH, juce::Font::bold));
    }
};

/**
    Estilo luminoso amarillo DIFFRAKT para los sliders VOL y PAN del panel NOISE V3.
    Solo se aplica mientras NOISE esta visible; el resto de osciladores conservan su aspecto.
*/
class NoiseOrbLookAndFeel : public juce::LookAndFeel_V4
{
public:
    void drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           juce::Slider::SliderStyle style, juce::Slider& slider) override
    {
        juce::ignoreUnused (minSliderPos, maxSliderPos, style);

        const auto area = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height);
        const float cy = area.getCentreY();
        const float trackH = juce::jlimit (6.0f, 11.0f, area.getHeight() * 0.40f);
        const auto track = juce::Rectangle<float> (area.getX() + 1.0f, cy - trackH * 0.5f,
                                                   area.getWidth() - 2.0f, trackH);
        const float rad = trackH * 0.5f;

        // Carril oscuro hundido con borde fino
        g.setColour (juce::Colour (0xff0c0d11));
        g.fillRoundedRectangle (track, rad);
        g.setColour (juce::Colour (0xff313540));
        g.drawRoundedRectangle (track, rad, 1.0f);

        // Posicion de la esfera luminosa
        const float thumbR = juce::jlimit (5.0f, 8.2f, area.getHeight() * 0.30f);
        const float tx = juce::jlimit (track.getX() + thumbR, track.getRight() - thumbR, sliderPos);
        const float hoverBoost = slider.isMouseOverOrDragging() ? 0.14f : 0.0f;
        const juce::Colour amber (0xfff2ba49);

        // Halo exterior e interior (limitado al alto para evitar recortes)
        const float outerGlowR = juce::jmin (area.getHeight() * 0.49f, thumbR * 2.1f);
        juce::ColourGradient outerGlow (amber.withAlpha (0.48f + hoverBoost), tx, cy,
                                        amber.withAlpha (0.00f), tx + outerGlowR, cy, true);
        outerGlow.addColour (0.48, amber.withAlpha (0.20f + hoverBoost * 0.5f));
        g.setGradientFill (outerGlow);
        g.fillEllipse (tx - outerGlowR, cy - outerGlowR, outerGlowR * 2.0f, outerGlowR * 2.0f);

        // Esfera ambar brillante con nucleo calido
        juce::ColourGradient orb (juce::Colour (0xffffeaa8), tx - thumbR * 0.22f, cy - thumbR * 0.22f,
                                  juce::Colour (0xffd59226), tx + thumbR * 0.85f, cy + thumbR * 0.85f, true);
        orb.addColour (0.58, amber);
        g.setGradientFill (orb);
        g.fillEllipse (tx - thumbR, cy - thumbR, thumbR * 2.0f, thumbR * 2.0f);

        g.setColour (juce::Colour (0xffffe599).withAlpha (0.72f));
        g.drawEllipse (tx - thumbR, cy - thumbR, thumbR * 2.0f, thumbR * 2.0f, 0.9f);
    }
};
