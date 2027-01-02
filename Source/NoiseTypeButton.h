#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <cstdint>

class NoiseTypeButton : public juce::Button
{
public:
    enum class Type { White = 0, Pink, Brown, Blue, Vinyl, SandH };

    NoiseTypeButton (Type noiseType, const juce::String& labelText)
        : juce::Button (labelText), type (noiseType)
    {
        setClickingTogglesState (false);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void setAccentColour (juce::Colour newAccent)
    {
        if (accent != newAccent) { accent = newAccent; repaint(); }
    }

    void paintButton (juce::Graphics& g, bool hovered, bool pressed) override
    {
        const auto bounds = getLocalBounds().toFloat();
        if (bounds.isEmpty()) return;

        const bool active = getToggleState();
        const float w = bounds.getWidth(), h = bounds.getHeight();
        const float iconW = juce::jmin (w * 0.92f, h * 2.18f), iconH = h * 0.66f;
        const juce::Rectangle<float> iconRect ((w - iconW) * 0.5f, h * 0.03f, iconW, iconH);
        const juce::Rectangle<float> labelRect (0.0f, h * 0.72f, w, h * 0.25f);
        const float px = juce::jmax (0.65f, iconH / 34.0f);

        const juce::Colour iconCol = active ? juce::Colours::white
                                              : (hovered ? juce::Colour (0xffc9d0da) : juce::Colour (0xff9aa1ad));
        const float iconAlpha = active ? (pressed ? 0.92f : 1.0f) : (pressed ? 0.86f : (hovered ? 0.78f : 0.62f));
        const juce::Colour textCol = active ? accent : (hovered ? accent : accent.darker (0.22f));
        const float textAlpha = active ? 1.0f : (pressed ? 0.90f : (hovered ? 0.84f : 0.64f));

        if (active)
        {
            juce::ColourGradient glow (accent.withAlpha (0.14f), iconRect.getCentreX(), iconRect.getCentreY(),
                                       accent.withAlpha (0.0f), iconRect.getRight(), iconRect.getCentreY(), true);
            g.setGradientFill (glow);
            g.fillEllipse (iconRect.expanded (iconW * 0.08f, iconH * 0.22f));
        }
        else if (hovered)
        {
            g.setColour (accent.withAlpha (0.04f));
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
        }

        g.setFont (juce::Font (juce::FontOptions (juce::jmax (7.5f, h * 0.205f), juce::Font::bold)));
        g.setColour (textCol.withAlpha (textAlpha));
        g.drawText (getButtonText(), labelRect, juce::Justification::centred, false);
    }

private:
    Type type;
    juce::Colour accent { 0xfff2ba49 };

    static float nextRand01 (uint32_t& s) noexcept { s = s * 1664525u + 1013904223u; return float ((s >> 8) & 0x00ffffffu) / float (0x01000000u); }
    static float smoothstep (float t) noexcept { const float c = juce::jlimit (0.0f, 1.0f, t); return c * c * (3.0f - 2.0f * c); }
    static float smoothEdge (float t, float l, float r) noexcept { return t < l ? smoothstep (t / l) : (t > 1.0f - r ? smoothstep ((1.0f - t) / r) : 1.0f); }

    static void drawWhite (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour col, float alpha, float px)
    {
        uint32_t rng = 0x57484954u;
        for (int i = 0; i < 430; ++i)
        {
            const float tx = nextRand01 (rng), r1 = nextRand01 (rng), r2 = nextRand01 (rng);
            const float ty = (i % 4 == 0) ? r1 : 0.5f * (r1 + r2);
            const float sz = (0.85f + nextRand01 (rng) * 0.90f) * px;
            const float a = alpha * (0.34f + nextRand01 (rng) * 0.66f) * (0.15f + 0.85f * smoothEdge (tx, 0.16f, 0.16f)) * (0.28f + 0.72f * smoothEdge (ty, 0.22f, 0.22f));
            g.setColour (col.withAlpha (a));
            g.fillEllipse (r.getX() + tx * (r.getWidth() - sz), r.getY() + ty * (r.getHeight() - sz), sz, sz);
        }
    }
    static void drawPink (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour col, float alpha, float px)
    {
        const float barW = juce::jmax (0.78f * px, (r.getWidth() * 0.96f / 61.0f) * 0.44f);
        for (int i = 0; i < 62; ++i)
        {
            const float t = float (i) / 61.0f, x = r.getX() + r.getWidth() * 0.02f + t * r.getWidth() * 0.96f;
            const float cy = r.getCentreY() + std::sin (t * juce::MathConstants<float>::twoPi * 1.45f + 0.45f) * r.getHeight() * 0.21f;
            const float env = (0.28f + 0.72f * (0.5f + 0.5f * std::cos (t * juce::MathConstants<float>::twoPi * 1.85f - 1.25f))) * (0.48f + 0.52f * std::sin (t * juce::MathConstants<float>::pi));
            const float hh = r.getHeight() * 0.34f * env;
            g.setColour (col.withAlpha (alpha * smoothEdge (t, 0.14f, 0.26f) * (0.44f + 0.56f * env)));
            g.fillRect (x - barW * 0.5f, cy - hh, barW, hh * 2.0f);
        }
    }
    static void drawBrown (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour col, float alpha, float px)
    {
        uint32_t rng = 0x42524f57u;
        const float segW = r.getWidth() * 0.96f / 68.0f, midY = r.getCentreY();
        float prevX = r.getX() + r.getWidth() * 0.02f, prevY = midY;
        for (int i = 0; i <= 68; ++i)
        {
            const float t = float (i) / 68.0f, x = r.getX() + r.getWidth() * 0.02f + t * r.getWidth() * 0.96f;
            const float d1 = (t - 0.36f) / 0.24f, d2 = (t - 0.14f) / 0.12f;
            const float amp = juce::jmin (0.46f, (0.13f + 0.75f * std::exp (-d1 * d1) + 0.20f * std::exp (-d2 * d2)) * (0.74f + 0.34f * nextRand01 (rng)) * 0.52f) * r.getHeight();
            const float fade = alpha * smoothEdge (t, 0.15f, 0.18f);
            g.setColour (col.withAlpha (fade * 0.24f));
            g.fillRect (x - segW * 0.52f, midY - amp * 0.78f, segW * 1.04f, amp * 1.56f);
            const float wy = i == 0 ? midY : midY + (i % 2 == 0 ? 1.0f : -1.0f) * amp * (0.80f + 0.20f * nextRand01 (rng));
            if (i > 0) { g.setColour (col.withAlpha (fade * 0.88f)); g.drawLine (prevX, prevY, x, wy, 1.15f * px); }
            prevX = x; prevY = wy;
        }
    }
    static void drawBlue (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour col, float alpha, float px)
    {
        uint32_t rng = 0x424c5545u;
        for (int i = 0; i < 28; ++i)
        {
            const float y = r.getY() + r.getHeight() * 0.08f + ((float (i) + 0.5f) / 28.0f) * r.getHeight() * 0.84f + (nextRand01 (rng) - 0.5f) * 1.6f * px;
            const float len = r.getWidth() * 0.96f * (0.16f + nextRand01 (rng) * 0.30f);
            const float sx = r.getX() + r.getWidth() * 0.02f + nextRand01 (rng) * (r.getWidth() * 0.96f - len - 2.0f * px);
            const float thick = (0.72f + nextRand01 (rng) * 0.48f) * px, bright = 0.48f + nextRand01 (rng) * 0.52f;
            juce::ColourGradient tail (col.withAlpha (0.0f), sx, y, col.withAlpha (alpha * bright * 0.90f), sx + len, y, false);
            g.setGradientFill (tail);
            g.fillRect (sx, y - thick * 0.5f, len, thick);
            g.setColour (col.withAlpha (alpha * juce::jmin (1.0f, bright + 0.16f)));
            g.fillEllipse (sx + len - thick * 0.925f, y - thick * 0.925f, thick * 1.85f, thick * 1.85f);
        }
    }
    static void drawVinyl (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour col, float alpha, float px)
    {
        const float cx = r.getCentreX(), cy = r.getBottom() - 0.8f * px, maxR = juce::jmin (r.getWidth() * 0.44f, r.getHeight() * 0.92f);
        constexpr float kRadii[5] = { 1.0f, 0.84f, 0.69f, 0.54f, 0.39f }, kAlphas[5] = { 0.98f, 0.78f, 0.58f, 0.42f, 0.28f }, kWidths[5] = { 1.40f, 1.18f, 1.02f, 0.90f, 0.78f };
        for (int i = 0; i < 5; ++i)
        {
            const float rad = maxR * kRadii[i];
            juce::Path arc; arc.addCentredArc (cx, cy, rad, rad, 0.0f, -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi, true);
            juce::ColourGradient fade (col.withAlpha (alpha * kAlphas[i]), cx, cy - rad, col.withAlpha (alpha * kAlphas[i] * 0.12f), cx, cy, false);
            g.setGradientFill (fade);
            g.strokePath (arc, juce::PathStrokeType (kWidths[i] * px, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
    }
    static void drawSandH (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour col, float alpha, float px)
    {
        const float x0 = r.getX() + r.getWidth() * 0.03f, w = r.getWidth() * 0.94f, yTop = r.getY() + r.getHeight() * 0.14f, yMid = r.getY() + r.getHeight() * 0.49f, yBot = r.getY() + r.getHeight() * 0.84f;
        juce::Path p; p.startNewSubPath (x0, yBot); p.lineTo (x0 + w * 0.25f, yBot); p.lineTo (x0 + w * 0.25f, yTop); p.lineTo (x0 + w * 0.49f, yTop); p.lineTo (x0 + w * 0.49f, yMid); p.lineTo (x0 + w * 0.73f, yMid); p.lineTo (x0 + w * 0.73f, yBot); p.lineTo (x0 + w, yBot);
        juce::ColourGradient fade (col.withAlpha (0.0f), x0, yBot, col.withAlpha (0.0f), x0 + w, yBot, false);
        fade.addColour (0.19, col.withAlpha (alpha)); fade.addColour (0.81, col.withAlpha (alpha));
        g.setGradientFill (fade);
        g.strokePath (p, juce::PathStrokeType (1.85f * px, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
    }
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoiseTypeButton)
};

class NoiseValueLookAndFeel : public juce::LookAndFeel_V4
{
public:
    void setAccentColour (juce::Colour newAccent) noexcept { accent = newAccent; }
    juce::Slider::SliderLayout getSliderLayout (juce::Slider& slider) override { return { slider.getLocalBounds(), slider.getLocalBounds() }; }
    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float, float, float, juce::Slider& slider) override
    {
        if (slider.isEnabled() && slider.isMouseOverOrDragging())
        {
            g.setColour (accent.withAlpha (slider.isMouseButtonDown() ? 0.14f : 0.08f));
            g.fillRoundedRectangle (juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height).reduced (14.0f, 1.0f), 4.0f);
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
    juce::Font getLabelFont (juce::Label& label) override { return juce::Font (juce::FontOptions (juce::jmax (9.5f, float (label.getHeight()) * 0.66f), juce::Font::bold)); }
private:
    juce::Colour accent { 0xfff2ba49 };
};
