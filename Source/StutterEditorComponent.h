#pragma once

#include "FxKnob.h"
#include "StutterParameters.h"

// Rejilla de pasos.
//  STUTTER: arrastrar dibuja el volumen de cada paso (abajo del todo = silencio).
//  LOOP:    arrastrar crea un bloque con su duracion; un clic sobre un bloque lo borra.
class StutterGrid final : public juce::Component, private juce::Timer
{
public:
    explicit StutterGrid (juce::AudioProcessorValueTreeState& apvts)
    {
        for (int i = 0; i < StutterParams::kMaxSteps; ++i)
        {
            level[i] = apvts.getParameter (StutterParams::levelId (i));
            cell[i]  = apvts.getParameter (StutterParams::cellId (i));
        }
        mode  = apvts.getRawParameterValue (StutterParams::kMode);
        steps = apvts.getRawParameterValue (StutterParams::kSteps);
        startTimerHz (30);
    }

    void paint (juce::Graphics& g) override
    {
        const auto accent = juce::Colour (0xffff5c6c);
        const int n = numSteps();
        const float w = (float) getWidth() / (float) n;
        const float h = (float) getHeight();

        g.fillAll (juce::Colour (0xff0d0e12));

        for (int i = 0; i < n; ++i)
        {
            const float x = w * (float) i;
            g.setColour (juce::Colour ((i / 4) % 2 == 0 ? 0xff181a21 : 0xff13151b));
            g.fillRect (x + 0.5f, 0.0f, w - 1.0f, h);
        }

        if (! isLoop())
        {
            for (int i = 0; i < n; ++i)
            {
                const float v = level[i]->getValue();
                if (v > 0.001f)
                {
                    g.setColour (accent.withAlpha (0.85f));
                    g.fillRect (w * (float) i + 1.5f, h - v * h, juce::jmax (1.0f, w - 3.0f), v * h);
                }
            }
        }
        else
        {
            for (int i = 0; i < n;)
            {
                if (cellAt (i) == 0)
                {
                    ++i;
                    continue;
                }
                int end = i + 1;
                while (end < n && cellAt (end) == 2)
                    ++end;

                const juce::Rectangle<float> block (w * (float) i + 1.0f, h * 0.2f, w * (float) (end - i) - 2.0f, h * 0.6f);
                g.setColour (accent.withAlpha (0.85f));
                g.fillRoundedRectangle (block, 4.0f);
                g.setColour (juce::Colours::white.withAlpha (0.8f));
                g.drawRoundedRectangle (block, 4.0f, 1.0f);
                i = end;
            }
        }

        g.setColour (juce::Colour (0xff3a3e48));
        g.drawRect (getLocalBounds());
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        startStep = lastDragStep = stepAt (e);
        dragged = false;

        if (! isLoop())
            drawLevel (startStep, levelAt (e));
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        const int step = stepAt (e);

        if (! isLoop())
        {
            // rellena tambien los pasos saltados al arrastrar deprisa
            const int dir = step >= lastDragStep ? 1 : -1;
            for (int i = lastDragStep; i != step; i += dir)
                drawLevel (i, levelAt (e));
            drawLevel (step, levelAt (e));
            lastDragStep = step;
        }
        else if (step != startStep || dragged)
        {
            dragged = true;
            makeBlock (juce::jmin (startStep, step), juce::jmax (startStep, step));
        }
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        lastFrom = -1;
        if (! isLoop() || dragged)
            return;

        if (cellAt (startStep) != 0)
            eraseBlock (startStep);
        else
            makeBlock (startStep, startStep);
    }

private:
    void timerCallback() override
    {
        if (isShowing())
            repaint();
    }

    bool isLoop() const { return mode->load() > 0.5f; }
    int numSteps() const { return juce::jlimit (1, StutterParams::kMaxSteps, (int) steps->load()); }
    int cellAt (int i) const { return juce::roundToInt (cell[i]->convertFrom0to1 (cell[i]->getValue())); }

    int stepAt (const juce::MouseEvent& e) const
    {
        return juce::jlimit (0, numSteps() - 1, (int) (e.position.x * (float) numSteps() / (float) juce::jmax (1, getWidth())));
    }

    float levelAt (const juce::MouseEvent& e) const
    {
        const float v = 1.0f - e.position.y / (float) juce::jmax (1, getHeight());
        return v < 0.08f ? 0.0f : juce::jlimit (0.0f, 1.0f, v > 0.93f ? 1.0f : v);
    }

    static void set (juce::RangedAudioParameter* p, float value)
    {
        const float norm = p->convertTo0to1 (value);
        if (juce::approximatelyEqual (norm, p->getValue()))
            return;
        p->beginChangeGesture();
        p->setValueNotifyingHost (norm);
        p->endChangeGesture();
    }

    void drawLevel (int i, float v)
    {
        set (level[i], v);
        repaint();
    }

    void eraseBlock (int i)
    {
        while (i > 0 && cellAt (i) == 2)
            --i;
        set (cell[i], 0.0f);
        for (++i; i < StutterParams::kMaxSteps && cellAt (i) == 2; ++i)
            set (cell[i], 0.0f);
        repaint();
    }

    void makeBlock (int from, int to)
    {
        if (from != lastFrom || to != lastTo)
        {
            // si se acorta durante el arrastre, limpia el bloque anterior
            if (lastFrom >= 0)
                for (int i = lastFrom; i <= lastTo; ++i)
                    set (cell[i], 0.0f);
        }

        for (int i = from; i <= to; ++i)
            set (cell[i], i == from ? 1.0f : 2.0f);

        if (to + 1 < StutterParams::kMaxSteps && cellAt (to + 1) == 2)
            set (cell[to + 1], 1.0f);

        lastFrom = dragged ? from : -1;
        lastTo = to;
        repaint();
    }

    juce::RangedAudioParameter* level[StutterParams::kMaxSteps] {};
    juce::RangedAudioParameter* cell[StutterParams::kMaxSteps] {};
    std::atomic<float>* mode = nullptr;
    std::atomic<float>* steps = nullptr;
    int startStep = 0, lastDragStep = 0, lastFrom = -1, lastTo = -1;
    bool dragged = false;
};

// Panel de detalle del efecto STUTTER (espacio de diseno 1000 x 332)
class StutterEditorComponent final : public juce::Component
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 332;

    explicit StutterEditorComponent (juce::AudioProcessorValueTreeState& apvts) : grid (apvts)
    {
        using namespace StutterParams;
        const auto accent = juce::Colour (0xffff5c6c);

        setupBox (apvts, mode, modeLabel, "MODE", kMode, getModeNames(), modeA);
        setupBox (apvts, step, stepLabel, "STEP", kStep, getRateNames(), stepA);
        setupBox (apvts, sync, syncLabel, "SYNC", kSync, getSyncNames(), syncA);

        reverse.setButtonText ("REVERSE");
        reverse.setClickingTogglesState (true);
        reverse.setColour (juce::TextButton::buttonOnColourId, accent);
        addChildComponent (reverse);
        reverseA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, kReverse, reverse);

        stepCount.setup (*this, apvts, "STEPS",  kSteps,  accent, FxUI::Display::Integer);
        rate.setup      (*this, apvts, "RATE",   kRate,   accent, FxUI::Display::Integer);
        gate.setup      (*this, apvts, "GATE",   kGate,   accent, FxUI::Display::Unipolar);
        pitch.setup     (*this, apvts, "PITCH",  kPitch,  accent, FxUI::Display::Integer);
        decay.setup     (*this, apvts, "DECAY",  kDecay,  accent, FxUI::Display::Unipolar);
        smooth.setup    (*this, apvts, "SMOOTH", kSmooth, accent, FxUI::Display::Unipolar);
        mix.setup       (*this, apvts, "MIX",    kMix,    accent, FxUI::Display::Unipolar);

        // RATE muestra la figura musical en lugar de un numero
        rate.slider.textFromValueFunction = [] (double v) { return getRateNames()[juce::roundToInt (v)]; };
        rate.slider.valueFromTextFunction = [] (const juce::String& t)
        {
            return (double) juce::jmax (0, getRateNames().indexOf (t.trim()));
        };
        rate.slider.updateText();

        addAndMakeVisible (grid);
        mode.onChange = [this] { updateMode(); };
        updateMode();
    }

    void resized() override
    {
        scale = (float) getWidth() / (float) kDesignW;
        auto S = [this] (int v) { return juce::roundToInt ((float) v * scale); };

        modeLabel.setFont (juce::Font (juce::FontOptions (12.0f * scale)));
        stepLabel.setFont (juce::Font (juce::FontOptions (12.0f * scale)));
        modeLabel.setBounds (S (20), S (6), S (130), S (16));
        mode.setBounds      (S (20), S (24), S (130), S (26));
        stepLabel.setBounds (S (20), S (56), S (130), S (16));
        step.setBounds      (S (20), S (74), S (130), S (26));
        syncLabel.setFont (juce::Font (juce::FontOptions (12.0f * scale)));
        syncLabel.setBounds (S (850), S (6), S (120), S (16));
        sync.setBounds      (S (850), S (24), S (120), S (26));
        reverse.setBounds   (S (850), S (74), S (120), S (26));
        grid.setBounds      (S (20), S (134), S (960), S (184));

        placeKnobs();
    }

private:
    void placeKnobs()
    {
        const bool loop = mode.getSelectedItemIndex() == 1;
        FxUI::Knob* stutterKnobs[] = { &stepCount, &gate, &smooth, &mix };
        FxUI::Knob* loopKnobs[] = { &stepCount, &rate, &pitch, &decay, &smooth, &mix };

        const int n = loop ? 6 : 4;
        for (int i = 0; i < n; ++i)
            (loop ? loopKnobs[i] : stutterKnobs[i])->place (180 + i * 110, 4, 100, 98, scale);
    }

    void setupBox (juce::AudioProcessorValueTreeState& apvts, juce::ComboBox& box, juce::Label& label,
                   const juce::String& text, const char* id, const juce::StringArray& items,
                   std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>& attach)
    {
        label.setText (text, juce::dontSendNotification);
        label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (label);
        box.addItemList (items, 1);
        addAndMakeVisible (box);
        attach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, id, box);
    }

    // Cada modo muestra solo sus controles
    void updateMode()
    {
        const bool loop = mode.getSelectedItemIndex() == 1;
        gate.setShown (! loop);
        rate.setShown (loop);
        pitch.setShown (loop);
        decay.setShown (loop);
        reverse.setVisible (loop);
        placeKnobs();
        grid.repaint();
    }

    StutterGrid grid;
    float scale = 1.0f;
    juce::ComboBox mode, step, sync;
    juce::Label modeLabel, stepLabel, syncLabel;
    juce::TextButton reverse;
    FxUI::Knob stepCount, rate, gate, pitch, decay, smooth, mix;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeA, stepA, syncA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> reverseA;
};
