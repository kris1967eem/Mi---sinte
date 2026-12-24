#pragma once

#include "FxKnob.h"
#include "StutterParameters.h"

// Rejilla de pasos.
//  STUTTER: arrastrar dibuja el volumen de cada paso (abajo del todo = silencio).
//  LOOP:    arrastrar en vacio crea un bloque; por el centro se mueve, por los
//           extremos se estira y con doble clic se borra.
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
        const int step = stepAt (e);

        if (! isLoop())
        {
            lastDragStep = step;
            drawLevel (step, levelAt (e));
            return;
        }

        startStep = step;

        if (cellAt (step) == 0)
        {
            drag = Drag::draw;
            from = to = step;
        }
        else
        {
            findBlock (step, from, to);
            const float w = (float) getWidth() / (float) numSteps();
            const float length = w * (float) (to - from + 1);
            const float inside = e.position.x - w * (float) from;
            const float edge = juce::jmin (14.0f, length * 0.3f);

            drag = inside < edge ? Drag::resizeStart
                 : inside > length - edge ? Drag::resizeEnd
                                          : Drag::move;
        }

        // copia del resto de la rejilla, sin el bloque que se esta editando
        for (int i = 0; i < StutterParams::kMaxSteps; ++i)
            base[i] = (drag != Drag::draw && i >= from && i <= to) ? 0 : cellAt (i);

        origFrom = from;
        origTo = to;

        if (drag == Drag::draw)
            placeBlock (from, to);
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
            return;
        }

        int a = origFrom, b = origTo;

        if (drag == Drag::draw)
        {
            a = juce::jmin (startStep, step);
            b = juce::jmax (startStep, step);
        }
        else if (drag == Drag::move)
        {
            const int shift = juce::jlimit (-origFrom, numSteps() - 1 - juce::jmin (origTo, numSteps() - 1), step - startStep);
            a += shift;
            b += shift;
        }
        else if (drag == Drag::resizeStart)
            a = juce::jmin (step, origTo);
        else if (drag == Drag::resizeEnd)
            b = juce::jmax (step, origFrom);
        else
            return;

        if (a != from || b != to)
            placeBlock (a, b);
    }

    void mouseUp (const juce::MouseEvent&) override { drag = Drag::none; }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const int step = stepAt (e);
        if (! isLoop() || cellAt (step) == 0)
            return;

        int a = step, b = step;
        findBlock (step, a, b);
        for (int i = a; i <= b; ++i)
            set (cell[i], 0.0f);
        drag = Drag::none;
        repaint();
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

    void findBlock (int i, int& a, int& b) const
    {
        a = i;
        while (a > 0 && cellAt (a) == 2)
            --a;
        b = i;
        while (b + 1 < StutterParams::kMaxSteps && cellAt (b + 1) == 2)
            ++b;
    }

    void placeBlock (int a, int b)
    {
        from = a;
        to = b;

        for (int i = 0; i < StutterParams::kMaxSteps; ++i)
        {
            int value = base[i];
            if (i >= a && i <= b)
                value = i == a ? 1 : 2;
            else if (i == b + 1 && value == 2)
                value = 1;                      // resto de un bloque partido
            set (cell[i], (float) value);
        }
        repaint();
    }

    juce::RangedAudioParameter* level[StutterParams::kMaxSteps] {};
    juce::RangedAudioParameter* cell[StutterParams::kMaxSteps] {};
    std::atomic<float>* mode = nullptr;
    std::atomic<float>* steps = nullptr;
    enum class Drag { none, draw, move, resizeStart, resizeEnd };
    Drag drag = Drag::none;
    int base[StutterParams::kMaxSteps] {};
    int startStep = 0, lastDragStep = 0, from = 0, to = 0, origFrom = 0, origTo = 0;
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

        stepCount.setup (*this, apvts, "STEPS",  kSteps,  accent, FxUI::Display::Integer);
        gate.setup      (*this, apvts, "GATE",    kGate,    accent, FxUI::Display::Unipolar);
        size.setup      (*this, apvts, "SIZE",    kSize,    accent, FxUI::Display::Integer);
        xfade.setup     (*this, apvts, "XFADE",   kXfade,   accent, FxUI::Display::Unipolar);
        speed.setup     (*this, apvts, "SPEED",   kSpeed,   accent, FxUI::Display::Integer);
        decay.setup     (*this, apvts, "DECAY",   kDecay,   accent, FxUI::Display::Unipolar);
        attack.setup    (*this, apvts, "ATTACK",  kAttack,  accent, FxUI::Display::Unipolar);
        release.setup   (*this, apvts, "RELEASE", kRelease, accent, FxUI::Display::Unipolar);
        smooth.setup    (*this, apvts, "SMOOTH", kSmooth, accent, FxUI::Display::Unipolar);
        mix.setup       (*this, apvts, "MIX",    kMix,    accent, FxUI::Display::Unipolar);

        // SIZE muestra la figura musical; SPEED va de -200 a 200 (%)
        size.slider.textFromValueFunction = [] (double v) { return getSizeNames()[juce::roundToInt (v)]; };
        size.slider.valueFromTextFunction = [] (const juce::String& t)
        {
            return (double) juce::jmax (0, getSizeNames().indexOf (t.trim()));
        };
        size.slider.updateText();
        speed.slider.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)); };
        speed.slider.valueFromTextFunction = [] (const juce::String& t) { return t.getDoubleValue() / 100.0; };
        speed.slider.updateText();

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
        grid.setBounds      (S (20), S (134), S (960), S (184));

        placeKnobs();
    }

private:
    void placeKnobs()
    {
        const bool loop = mode.getSelectedItemIndex() == 1;
        FxUI::Knob* stutterKnobs[] = { &stepCount, &gate, &smooth, &mix };
        FxUI::Knob* loopKnobs[] = { &stepCount, &size, &xfade, &speed, &decay, &attack, &release, &mix };

        const bool isLoop = loop;
        const int n = isLoop ? 8 : 4;
        const int spacing = isLoop ? 83 : 110;
        for (int i = 0; i < n; ++i)
            (isLoop ? loopKnobs[i] : stutterKnobs[i])->place (170 + i * spacing, 4, isLoop ? 80 : 100, 98, scale);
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
        smooth.setShown (! loop);
        for (auto* k : { &size, &xfade, &speed, &decay, &attack, &release })
            k->setShown (loop);
        placeKnobs();
        grid.repaint();
    }

    StutterGrid grid;
    float scale = 1.0f;
    juce::ComboBox mode, step, sync;
    juce::Label modeLabel, stepLabel, syncLabel;
    FxUI::Knob stepCount, gate, smooth, mix, size, xfade, speed, decay, attack, release;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeA, stepA, syncA;
};
