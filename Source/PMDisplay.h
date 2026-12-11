#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "PMParams.h"

// Visor del oscilador de modelado fisico: forma del resonador, punto de excitacion
// y espectro aproximado de sus parciales.
class PMDisplay : public juce::Component, private juce::Timer
{
public:
    explicit PMDisplay (juce::AudioProcessorValueTreeState& state) : apvts (state)
    {
        setInterceptsMouseClicks (false, false);
        startTimerHz (20);
    }

    void setUnitPrefix (const juce::String& prefix)
    {
        ptrs.bind (apvts, prefix);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        const auto accent = juce::Colour (0xffffd24a);

        g.setColour (juce::Colour (0xff0f1119));
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (juce::Colour (0xff2e3447));
        g.drawRoundedRectangle (bounds, 6.0f, 1.2f);

        if (ptrs.model == nullptr)
            return;

        const auto prm = ptrs.read();
        auto area = bounds.reduced (10.0f, 8.0f);
        auto top = area.removeFromTop (area.getHeight() * 0.48f);

        // --- Forma del resonador ---
        g.setColour (juce::Colours::white.withAlpha (0.75f));
        const float cy = top.getCentreY();
        const float h = top.getHeight() * 0.36f;

        if (prm.model == pm::ModelString)
        {
            juce::Path s;
            s.startNewSubPath (top.getX(), cy);
            s.lineTo (top.getX() + top.getWidth() * (0.03f + 0.47f * prm.position), cy - h);
            s.lineTo (top.getRight(), cy);
            g.strokePath (s, juce::PathStrokeType (1.5f));
        }
        else if (prm.model == pm::ModelTube)
        {
            g.drawLine (top.getX(), cy - h, top.getRight(), cy - h, 1.5f);
            g.drawLine (top.getX(), cy + h, top.getRight(), cy + h, 1.5f);
            g.drawLine (top.getX(), cy - h, top.getX(), cy + h, 1.5f);
        }
        else if (prm.model == pm::ModelBar)
            g.drawRoundedRectangle (top.getX(), cy - h * 0.5f, top.getWidth(), h, 3.0f, 1.5f);
        else if (prm.model == pm::ModelMembrane)
            g.drawEllipse (top.getCentreX() - h * 2.4f, cy - h, h * 4.8f, h * 2.0f, 1.5f);
        else if (prm.model == pm::ModelPlate)
            g.drawRect (top.getCentreX() - h * 2.4f, cy - h, h * 4.8f, h * 2.0f, 1.5f);
        else if (pm::isMallet (prm.model))
        {
            // lamina con su tubo resonador
            g.drawRoundedRectangle (top.getX(), cy - h, top.getWidth(), h * 0.7f, 3.0f, 1.5f);
            if (prm.model != pm::ModelGlockenspiel)
                g.drawRect (top.getCentreX() - 9.0f, cy, 18.0f, h * 1.25f, 1.5f);
        }
        else
        {
            juce::Path b;
            const float cx = top.getCentreX();
            b.startNewSubPath (cx - h * 1.5f, cy + h);
            b.cubicTo (cx - h * 0.7f, cy + h * 0.3f, cx - h, cy - h, cx, cy - h);
            b.cubicTo (cx + h, cy - h, cx + h * 0.7f, cy + h * 0.3f, cx + h * 1.5f, cy + h);
            b.closeSubPath();
            g.strokePath (b, juce::PathStrokeType (1.5f));
        }

        const float px = top.getX() + top.getWidth() * (0.03f + 0.47f * prm.position);
        g.setColour (accent);
        g.fillEllipse (px - 3.5f, cy - h - 3.5f, 7.0f, 7.0f);

        // --- Parciales ---
        g.setColour (accent.withAlpha (0.85f));
        const bool modal = prm.model >= pm::ModelBar;

        const int count = pm::modeCount (prm.model);

        for (int m = 0; m < count; ++m)
        {
            float ratio, amp;
            if (modal)
            {
                ratio = pm::stretchedRatio (pm::modeRatios (prm.model)[m], prm.stiffness);
                amp = pm::modeWeight (m, prm.position);
                if (pm::isMallet (prm.model))
                    amp *= pm::malletSpec (prm.model).amp[m];
            }
            else
            {
                const int n = prm.model == pm::ModelTube ? 2 * m + 1 : m + 1;
                ratio = pm::stretchedRatio ((float) n, prm.stiffness);
                amp = pm::modeWeight (m, prm.position);
            }

            amp /= 1.0f + prm.damping * juce::jmax (0.0f, ratio - 1.0f) * 0.4f;
            const float x = area.getX() + area.getWidth() * juce::jlimit (0.0f, 1.0f, std::log2 (juce::jmax (0.5f, ratio) * 2.0f) / 9.0f);
            g.fillRect (x, area.getBottom() - area.getHeight() * amp, 2.0f, area.getHeight() * amp);
        }
    }

private:
    void timerCallback() override
    {
        if (! isVisible() || ptrs.model == nullptr)
            return;

        const auto p = ptrs.read();
        const float key = (float) p.model * 1000.0f + p.position * 7.0f + p.damping * 13.0f + p.stiffness * 29.0f;
        if (key != lastKey)
        {
            lastKey = key;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    pm::UnitParamPtrs ptrs;
    float lastKey = -1.0f;
};
