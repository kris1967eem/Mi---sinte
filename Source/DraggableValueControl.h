#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>

class DraggableValueControl final : public juce::Component, private juce::Timer
{
public:
    enum class Format { Percent, Bipolar, Decibels, Discrete };

    DraggableValueControl()
    {
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
        startTimerHz (24);
    }

    void setup (juce::AudioProcessorValueTreeState& state, const juce::String& titleText,
                const juce::String& paramID, Format fmt, juce::Colour col)
    {
        apvts = &state;
        title = titleText;
        format = fmt;
        accent = col;
        rebind (paramID);
    }

    void rebind (const juce::String& paramID)
    {
        if (apvts == nullptr) return;
        param = apvts->getParameter (paramID);
        rawVal = apvts->getRawParameterValue (paramID);
        lastShown = -99999.0f;
        repaint();
    }

    void setAccentColour (juce::Colour col)
    {
        if (accent != col) { accent = col; repaint(); }
    }

    void paint (juce::Graphics& g) override
    {
        const float w = (float) getWidth();
        const float h = (float) getHeight();
        if (w <= 4.0f || h <= 4.0f) return;

        const float alpha = isEnabled() ? 1.0f : 0.35f;
        g.setColour (juce::Colours::white.withAlpha (0.72f * alpha));
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (9.0f, h * 0.25f), juce::Font::bold)));
        g.drawText (title, 0, 0, getWidth(), juce::roundToInt (h * 0.44f), juce::Justification::centred, false);

        const float wellY = h * 0.44f;
        const float wellH = juce::jmax (10.0f, h * 0.54f);
        const auto well = juce::Rectangle<float> (1.0f, wellY, w - 2.0f, wellH).reduced (0.5f, 0.0f);
        juce::ColourGradient wg (juce::Colour (0xff111317), well.getX(), well.getY(),
                                 juce::Colour (0xff16191f), well.getX(), well.getBottom(), false);
        g.setGradientFill (wg);
        g.fillRoundedRectangle (well, 3.5f);
        g.setColour (juce::Colour (0xff0c0d10));
        g.drawRoundedRectangle (well, 3.5f, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.drawHorizontalLine (juce::roundToInt (well.getBottom() + 0.5f), well.getX() + 2.5f, well.getRight() - 2.5f);

        g.setColour ((isDragging ? accent.brighter (0.3f) : juce::Colours::white.withAlpha (0.94f)).withAlpha (alpha));
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (10.5f, h * 0.33f), juce::Font::bold)));
        g.drawText (formatCurrentValue(), well.toNearestInt(), juce::Justification::centred, false);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! isEnabled() || param == nullptr) return;
        isDragging = true;
        dragStartY = e.position.y;
        dragStartNorm = param->getValue();
        param->beginChangeGesture();
        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! isDragging || param == nullptr) return;
        const float sens = e.mods.isShiftDown() ? 450.0f : 150.0f;
        const float delta = (dragStartY - e.position.y) / sens;
        param->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, dragStartNorm + delta));
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (isDragging && param != nullptr)
            param->endChangeGesture();
        isDragging = false;
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (! isEnabled() || param == nullptr) return;
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->getDefaultValue());
        param->endChangeGesture();
        repaint();
    }

private:
    juce::String formatCurrentValue() const
    {
        if (param == nullptr || rawVal == nullptr) return "0";
        const float norm = param->getValue();
        const float raw  = rawVal->load();
        if (format == Format::Discrete)
            return juce::String (juce::roundToInt (raw));
        if (format == Format::Decibels)
            return juce::String (juce::roundToInt (raw)) + " dB";
        if (format == Format::Bipolar)
        {
            const int pct = juce::roundToInt ((norm * 2.0f - 1.0f) * 100.0f);
            return juce::String (pct == 0 ? 0 : pct);
        }
        return juce::String (juce::roundToInt (norm * 100.0f));
    }

    void timerCallback() override
    {
        if (rawVal == nullptr) return;
        const float v = rawVal->load();
        if (std::abs (v - lastShown) > 1.0e-4f)
        {
            lastShown = v;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState* apvts = nullptr;
    juce::RangedAudioParameter* param = nullptr;
    std::atomic<float>* rawVal = nullptr;
    juce::String title;
    Format format = Format::Percent;
    juce::Colour accent { 0xfff5842a };
    bool isDragging = false;
    float dragStartY = 0.0f, dragStartNorm = 0.0f, lastShown = -99999.0f;
};
