#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <cstdint>

/**
    Boton vectorial nítido para los 6 tipos de ruido del panel NOISE.
    - Seleccionado: icono y etiqueta en blanco luminoso con glow sutil.
    - Hover:        gris claro.
    - Inactivo:     gris apagado sin caja pesada alrededor.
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

        // Proporcion fiel a la referencia (icono apaisado centrado + etiqueta debajo)
        const float iconW = juce::jmin (w * 0.88f, h * 2.55f);
        const float iconH = h * 0.64f;
        const juce::Rectangle<float> iconRect ((w - iconW) * 0.5f, h * 0.05f, iconW, iconH);
        const juce::Rectangle<float> labelRect (0.0f, h * 0.70f, w, h * 0.27f);
        const float px = juce::jmax (0.65f, iconH / 29.0f);

        // Paleta: blanco puro al seleccionar, gris medio legible cuando esta inactivo
        const juce::Colour baseCol = active
            ? juce::Colours::white
            : (hovered ? juce::Colour (0xffc8ced8) : juce::Colour (0xff9aa1ad));

        const float iconAlpha = active
            ? (pressed ? 0.92f : 1.00f)
            : (pressed ? 0.86f : (hovered ? 0.80f : 0.68f));

        const float textAlpha = active
            ? 1.00f
            : (pressed ? 0.88f : (hovered ? 0.84f : 0.74f));

        // Halo sutil detras del icono activo (sin caja gruesa)
        if (active)
        {
            const float cx = iconRect.getCentreX();
            const float cy = iconRect.getCentreY();
            juce::ColourGradient glow (juce::Colours::white.withAlpha (0.11f), cx, cy,
                                       juce::Colours::white.withAlpha (0.00f),
                                       cx + iconW * 0.54f, cy, true);
            g.setGradientFill (glow);
            g.fillEllipse (iconRect.expanded (iconW * 0.08f, iconH * 0.26f));
        }
        else if (hovered)
        {
            g.setColour (juce::Colours::white.withAlpha (0.035f));
            g.fillRoundedRectangle (bounds.reduced (1.5f * px, 0.5f * px), 6.0f * px);
        }

        // Ilustracion vectorial del tipo de ruido
        switch (type)
        {
            case Type::White: drawWhite (g, iconRect, baseCol, iconAlpha, px); break;
            case Type::Pink:  drawPink  (g, iconRect, baseCol, iconAlpha, px); break;
            case Type::Brown: drawBrown (g, iconRect, baseCol, iconAlpha, px); break;
            case Type::Blue:  drawBlue  (g, iconRect, baseCol, iconAlpha, px); break;
            case Type::Vinyl: drawVinyl (g, iconRect, baseCol, iconAlpha, px); break;
            case Type::SandH: drawSandH (g, iconRect, baseCol, iconAlpha, px); break;
            default: break;
        }

        // Etiqueta inferior centrada
        const float fontSize = juce::jmax (7.5f, h * 0.245f);
        g.setFont (juce::Font (juce::FontOptions (fontSize, juce::Font::bold)));
        g.setColour (baseCol.withAlpha (textAlpha));
        g.drawText (getButtonText(), labelRect, juce::Justification::centred, false);

        // Micro-indicador inferior discreto solo en el elemento activo
        if (active)
        {
            const float lineW = juce::jmax (14.0f * px, w * 0.18f);
            const float lineH = juce::jmax (1.2f, 1.35f * px);
            const float lineX = (w - lineW) * 0.5f;
            const float lineY = h - lineH - 0.5f;
            g.setColour (juce::Colours::white.withAlpha (0.55f));
            g.fillRoundedRectangle (lineX, lineY, lineW, lineH, lineH * 0.5f);
        }
    }

private:
    Type type;

    static float nextRand01 (uint32_t& state) noexcept
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float> ((state >> 8) & 0x00ffffffu)
               / static_cast<float> (0x01000000u);
    }

    static void drawWhite (juce::Graphics& g, juce::Rectangle<float> r,
                           juce::Colour col, float alpha, float px)
    {
        uint32_t rng = 0x57484954u;
        constexpr int kDots = 380;
        const float w = r.getWidth();
        const float h = r.getHeight();
        const float x0 = r.getX();
        const float y0 = r.getY();

        for (int i = 0; i < kDots; ++i)
        {
            const float tx = nextRand01 (rng);
            const float r1 = nextRand01 (rng);
            const float r2 = nextRand01 (rng);
            const float ty = (i % 3 == 0) ? r1 : (0.5f * (r1 + r2));

            const float sz = (0.85f + nextRand01 (rng) * 0.85f) * px;
            const float bright = 0.36f + nextRand01 (rng) * 0.64f;
            const float x = x0 + tx * (w - sz);
            const float y = y0 + ty * (h - sz);

            g.setColour (col.withAlpha (alpha * bright));
            g.fillEllipse (x, y, sz, sz);
        }
    }

    static void drawPink (juce::Graphics& g, juce::Rectangle<float> r,
                          juce::Colour col, float alpha, float px)
    {
        constexpr int kBars = 56;
        const float twoPi = juce::MathConstants<float>::twoPi;
        const float pi    = juce::MathConstants<float>::pi;
        const float x0    = r.getX() + r.getWidth() * 0.03f;
        const float w     = r.getWidth() * 0.94f;
        const float midY  = r.getCentreY();
        const float h     = r.getHeight();
        const float barW  = juce::jmax (0.8f * px, (w / static_cast<float> (kBars)) * 0.44f);

        for (int i = 0; i < kBars; ++i)
        {
            const float t = static_cast<float> (i) / static_cast<float> (kBars - 1);
            const float x = x0 + t * w;
            const float cy = midY + std::sin (t * twoPi * 1.65f + 0.35f) * (h * 0.22f);
            const float env = 0.30f + 0.70f * (0.5f + 0.5f * std::cos (t * twoPi * 2.0f - 1.15f));
            const float taper = 0.56f + 0.44f * std::sin (t * pi);
            const float halfH = h * 0.33f * env * taper;
            const float barAlpha = alpha * (0.48f + 0.52f * env * taper);

            g.setColour (col.withAlpha (barAlpha));
            g.fillRect (x - barW * 0.5f, cy - halfH, barW, halfH * 2.0f);
        }
    }

    static void drawBrown (juce::Graphics& g, juce::Rectangle<float> r,
                           juce::Colour col, float alpha, float px)
    {
        uint32_t rng = 0x42524f57u;
        constexpr int kSteps = 66;
        const float x0   = r.getX() + r.getWidth() * 0.03f;
        const float w    = r.getWidth() * 0.94f;
        const float midY = r.getCentreY();
        const float h    = r.getHeight();

        juce::Path envFill;
        juce::Path lowerPts;
        juce::Path zigZag;

        for (int i = 0; i <= kSteps; ++i)
        {
            const float t = static_cast<float> (i) / static_cast<float> (kSteps);
            const float x = x0 + t * w;

            // Envolvente organica asimetrica (mas gruesa hacia el tercio izquierdo-central)
            const float d1 = (t - 0.36f) / 0.24f;
            const float d2 = (t - 0.14f) / 0.11f;
            const float envBase = 0.14f + 0.74f * std::exp (-d1 * d1)
                                        + 0.22f * std::exp (-d2 * d2);
            const float jitter = 0.74f + 0.34f * nextRand01 (rng);
            const float amp = juce::jmin (0.48f, envBase * jitter * 0.52f) * h;

            if (i == 0)
            {
                envFill.startNewSubPath (x, midY - amp * 0.76f);
                lowerPts.startNewSubPath (x, midY + amp * 0.76f);
                zigZag.startNewSubPath (x, midY + amp);
            }
            else
            {
                envFill.lineTo (x, midY - amp * 0.76f);
                lowerPts.lineTo (x, midY + amp * 0.76f);
                const float sign = (i % 2 == 0) ? 1.0f : -1.0f;
                const float waveAmp = amp * (0.78f + 0.22f * nextRand01 (rng));
                zigZag.lineTo (x, midY + sign * waveAmp);
            }
        }

        // Cerrar poligono organico superior -> inferior en sentido inverso
        for (int i = kSteps; i >= 0; --i)
        {
            const auto pt = lowerPts.getPointAlongPath (
                lowerPts.getLength() * (static_cast<float> (i) / static_cast<float> (kSteps)));
            envFill.lineTo (pt);
        }
        envFill.closeSubPath();

        g.setColour (col.withAlpha (alpha * 0.28f));
        g.fillPath (envFill);

        g.setColour (col.withAlpha (alpha * 0.86f));
        g.strokePath (zigZag, juce::PathStrokeType (1.15f * px,
                                                    juce::PathStrokeType::curved,
                                                    juce::PathStrokeType::rounded));
    }

    static void drawBlue (juce::Graphics& g, juce::Rectangle<float> r,
                          juce::Colour col, float alpha, float px)
    {
        uint32_t rng = 0x424c5545u;
        constexpr int kStreaks = 28;
        const float x0 = r.getX() + r.getWidth() * 0.03f;
        const float w  = r.getWidth() * 0.94f;
        const float y0 = r.getY() + r.getHeight() * 0.08f;
        const float h  = r.getHeight() * 0.84f;

        for (int i = 0; i < kStreaks; ++i)
        {
            const float rowT = (static_cast<float> (i) + 0.5f) / static_cast<float> (kStreaks);
            const float y = y0 + rowT * h + (nextRand01 (rng) - 0.5f) * 1.6f * px;
            const float len = w * (0.14f + nextRand01 (rng) * 0.28f);
            const float startX = x0 + nextRand01 (rng) * (w - len - 2.0f * px);
            const float endX = startX + len;
            const float bright = 0.48f + nextRand01 (rng) * 0.52f;
            const float thick = (0.72f + nextRand01 (rng) * 0.48f) * px;

            juce::ColourGradient tail (col.withAlpha (0.0f), startX, y,
                                       col.withAlpha (alpha * bright * 0.88f), endX, y, false);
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
        const float maxR = juce::jmin (r.getWidth() * 0.44f, r.getHeight() * 0.90f);
        const float halfPi = juce::MathConstants<float>::halfPi;

        constexpr int kArcs = 5;
        constexpr float kRadii[kArcs]  = { 1.00f, 0.84f, 0.69f, 0.54f, 0.39f };
        constexpr float kAlphas[kArcs] = { 0.98f, 0.78f, 0.58f, 0.40f, 0.24f };
        constexpr float kWidths[kArcs] = { 1.35f, 1.15f, 1.00f, 0.88f, 0.76f };

        for (int i = 0; i < kArcs; ++i)
        {
            const float rad = maxR * kRadii[i];
            juce::Path arc;
            arc.addCentredArc (cx, cy, rad, rad, 0.0f, -halfPi, halfPi, true);

            const float peakA = alpha * kAlphas[i];
            juce::ColourGradient vFade (col.withAlpha (peakA), cx, cy - rad,
                                        col.withAlpha (peakA * 0.22f), cx, cy, false);
            g.setGradientFill (vFade);
            g.strokePath (arc, juce::PathStrokeType (kWidths[i] * px,
                                                     juce::PathStrokeType::curved,
                                                     juce::PathStrokeType::rounded));
        }
    }

    static void drawSandH (juce::Graphics& g, juce::Rectangle<float> r,
                           juce::Colour col, float alpha, float px)
    {
        const float x0 = r.getX() + r.getWidth() * 0.05f;
        const float x1 = r.getX() + r.getWidth() * 0.27f;
        const float x2 = r.getX() + r.getWidth() * 0.49f;
        const float x3 = r.getX() + r.getWidth() * 0.72f;
        const float x4 = r.getX() + r.getWidth() * 0.95f;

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

        juce::ColourGradient fadeIn (col.withAlpha (0.0f), x0, yBot,
                                     col.withAlpha (alpha), x0 + (x1 - x0) * 0.78f, yBot, false);
        g.setGradientFill (fadeIn);
        g.strokePath (steps, juce::PathStrokeType (1.75f * px,
                                                   juce::PathStrokeType::mitered,
                                                   juce::PathStrokeType::rounded));
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoiseTypeButton)
};
