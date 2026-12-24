#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <functional>
#include "EffectChain.h"
#include "FxSequencer.h"
#include "EffectParameterRegistry.h"

// Panel del secuenciador (espacio de diseno 1000 x 332), ocupa la zona de detalle de efecto
class FxSequencerPanel final : public juce::Component, private juce::Timer
{
public:
    std::function<void()> onExit;

    FxSequencerPanel (juce::AudioProcessorValueTreeState& state, EffectChain& chainToUse,
                      std::function<juce::Colour (EffectId)> colourFor)
        : apvts (state), chain (chainToUse), sequencer (chainToUse.getSequencer()), colour (std::move (colourFor))
    {
        using namespace FxSeqParams;
        setOpaque (true);

        setupToggle (onBtn, "ON", kOn, onA);
        setupToggle (tailsBtn, "TAILS", kTails, tailsA);
        setupBox (syncBox, StutterParams::getSyncNames(), kSync, syncA);
        setupBox (stepBox, StutterParams::getRateNames(), kStep, stepA);

        setupNumber (lengthSlider);
        lengthA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, kLen, lengthSlider);

        for (int t = 0; t < kTracks; ++t)
        {
            auto& s = trackLength[t];
            setupNumber (s);
            trackA[t] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, trackLenId (t), s);
            // "=" significa que la pista usa la longitud general
            s.textFromValueFunction = [] (double v) { return v < 0.5 ? juce::String ("=") : juce::String (juce::roundToInt (v)); };
            s.updateText();
        }

        clearBtn.setButtonText ("CLEAR");
        clearBtn.onClick = [this]
        {
            for (int t = 0; t < FxSeqParams::kTracks; ++t)
            {
                sequencer.setCells (t, 0);
                for (int lane = 0; lane < FxSeqParams::kLanes; ++lane)
                    sequencer.clearCurve (t, lane);
            }
            repaint();
        };
        addAndMakeVisible (clearBtn);

        for (int lane = 0; lane < kLanes; ++lane)
        {
            targetBox[lane].setTextWhenNothingSelected (lane == 0 ? "A: elegir..." : "B: elegir...");
            targetBox[lane].onChange = [this, lane]
            {
                const int i = targetBox[lane].getSelectedItemIndex();
                if (i >= 0 && i < targetIds.size())
                    sequencer.setTarget (selected, lane, targetIds[i]);
            };
            addAndMakeVisible (targetBox[lane]);

            laneBtn[lane].setButtonText (lane == 0 ? "A" : "B");
            laneBtn[lane].setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xfff28c38));
            laneBtn[lane].onClick = [this, lane] { editLane = lane; updateLaneButtons(); repaint(); };
            addAndMakeVisible (laneBtn[lane]);
        }

        smoothBtn.setButtonText ("SMOOTH");
        smoothBtn.setClickingTogglesState (true);
        smoothBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xfff28c38));
        smoothBtn.onClick = [this] { sequencer.setSmooth (smoothBtn.getToggleState()); };
        addAndMakeVisible (smoothBtn);

        eraseBtn.setButtonText ("BORRAR CURVA");
        eraseBtn.onClick = [this] { sequencer.clearCurve (selected, editLane); repaint(); };
        addAndMakeVisible (eraseBtn);

        selectTrack (6);   // Delay
        updateLaneButtons();

        exitBtn.setButtonText ("EXIT");
        exitBtn.onClick = [this] { if (onExit) onExit(); };
        addAndMakeVisible (exitBtn);
    }

    void visibilityChanged() override
    {
        if (isVisible())
        {
            selectTrack (selected);   // puede haberse cargado otro estado
            startTimerHz (30);
        }
        else
            stopTimer();
    }

    void resized() override
    {
        const float s = scale();
        auto S = [s] (float v) { return juce::roundToInt (v * s); };

        onBtn.setBounds    (S (20), S (6), S (50), S (26));
        syncBox.setBounds  (S (130), S (6), S (80), S (26));
        stepBox.setBounds  (S (270), S (6), S (80), S (26));
        lengthSlider.setBounds (S (420), S (6), S (70), S (26));
        tailsBtn.setBounds (S (520), S (6), S (70), S (26));
        clearBtn.setBounds (S (810), S (6), S (70), S (26));
        exitBtn.setBounds  (S (890), S (6), S (90), S (26));

        const auto order = chain.getOrder();
        for (size_t row = 0; row < order.size(); ++row)
            trackLength[order[row]].setBounds (S (112), S (kRowY + (float) row * kRowH), S (38), S (kRowH - 1.0f));

        for (int lane = 0; lane < kLanes; ++lane)
        {
            laneBtn[lane].setBounds (S (20), S (kLaneY + (float) lane * 26.0f), S (22), S (22));
            targetBox[lane].setBounds (S (46), S (kLaneY + (float) lane * 26.0f), S (104), S (22));
        }
        smoothBtn.setBounds (S (20), S (kLaneY + 54.0f), S (54), S (22));
        eraseBtn.setBounds  (S (78), S (kLaneY + 54.0f), S (72), S (22));
    }

    void paint (juce::Graphics& g) override
    {
        const float s = scale();
        g.fillAll (juce::Colour (0xff101117));

        g.setColour (juce::Colours::white.withAlpha (0.65f));
        g.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
        auto label = [&] (const char* text, float x, float w)
        {
            g.drawText (text, juce::Rectangle<float> (x * s, 6.0f * s, w * s, 26.0f * s), juce::Justification::centredRight);
        };
        label ("SYNC", 80.0f, 44.0f);
        label ("STEP", 220.0f, 44.0f);
        label ("STEPS", 360.0f, 54.0f);

        const auto order = chain.getOrder();
        const int columns = numColumns();
        const float cellW = kGridW * s / (float) columns;

        for (size_t row = 0; row < order.size(); ++row)
        {
            const int t = order[row];
            const auto id = (EffectId) t;
            const float y = (kRowY + (float) row * kRowH) * s;
            const float h = (kRowH - 2.0f) * s;
            const bool on = isEffectOn (t);
            const auto accent = colour (id);

            if (t == selected)
            {
                g.setColour (juce::Colours::white.withAlpha (0.10f));
                g.fillRect (18.0f * s, y, 92.0f * s, h);
            }
            g.setColour (accent.withAlpha (on ? 1.0f : 0.35f));
            g.drawText (EffectInfo::getName (id), juce::Rectangle<float> (20.0f * s, y, 90.0f * s, h),
                        juce::Justification::centredLeft);

            const int length = sequencer.getLength (t);
            const auto mask = sequencer.getCells (t);
            const int playing = sequencer.getPlayStep (t);

            for (int i = 0; i < columns; ++i)
            {
                const float x = kGridX * s + cellW * (float) i;
                const bool inside = i < length;
                g.setColour (juce::Colour (! inside ? 0xff0b0c10 : (i / 4) % 2 == 0 ? 0xff1d2029 : 0xff171920));
                g.fillRect (x + 0.5f, y, cellW - 1.0f, h);

                if (inside && ((mask >> i) & 1u) != 0)
                {
                    // los pasos contiguos se dibujan unidos, como un bloque
                    const bool joined = i + 1 < length && ((mask >> (i + 1)) & 1u) != 0;
                    g.setColour (accent.withAlpha (on ? 0.9f : 0.35f));
                    g.fillRect (x + 1.0f, y + 1.5f * s, joined ? cellW : cellW - 2.0f, h - 3.0f * s);
                }

                if (i == playing)
                {
                    g.setColour (juce::Colours::white.withAlpha (0.35f));
                    g.fillRect (x + 0.5f, y, cellW - 1.0f, h);
                }
            }
        }

        // ---- Carril de curva de la pista seleccionada ----
        const float top = kLaneY * s, height = kLaneH * s;
        const int length = sequencer.getLength (selected);
        const auto accent = colour ((EffectId) selected);
        g.setColour (juce::Colour (0xff0b0c10));
        g.fillRect (kGridX * s, top, kGridW * s, height);

        for (int i = 0; i < length; ++i)
        {
            const float x = kGridX * s + cellW * (float) i;
            g.setColour (juce::Colour ((i / 4) % 2 == 0 ? 0xff1d2029 : 0xff171920));
            g.fillRect (x + 0.5f, top, cellW - 1.0f, height);

            // la otra curva se ve tenue
            for (int lane : { 1 - editLane, editLane })
            {
                const float v = sequencer.getCurve (selected, lane, i);
                if (v < 0.0f)
                    continue;

                const bool active = lane == editLane;
                const float py = top + height - v * (height - 3.0f * s) - 1.5f * s;
                g.setColour (accent.withAlpha (active ? 0.28f : 0.10f));
                g.fillRect (x + 1.0f, py, cellW - 2.0f, top + height - py);
                g.setColour (active ? accent : juce::Colours::white.withAlpha (0.35f));
                g.fillRect (x + 1.0f, py - 1.5f * s, cellW - 2.0f, 3.0f * s);
            }

            if (i == sequencer.getPlayStep (selected))
            {
                g.setColour (juce::Colours::white.withAlpha (0.20f));
                g.fillRect (x + 0.5f, top, cellW - 1.0f, height);
            }
        }
    }

    // Arrastrar pinta; si se empieza sobre un paso encendido, borra
    void mouseDown (const juce::MouseEvent& e) override
    {
        dragTrack = -1;
        const float s = scale();
        const int row = (int) std::floor ((e.position.y / s - kRowY) / kRowH);
        const auto order = chain.getOrder();
        drawingCurve = false;

        if (e.position.y >= kLaneY * s && e.position.x >= kGridX * s)
        {
            drawingCurve = true;
            lastStep = curveStepAt (e);
            drawCurve (lastStep, lastStep, curveValueAt (e));
            return;
        }

        if (row < 0 || row >= (int) order.size())
            return;

        if (e.position.x < kGridX * s)
        {
            selectTrack (order[(size_t) row]);
            return;
        }

        selectTrack (order[(size_t) row]);

        dragTrack = order[(size_t) row];
        lastStep = stepAt (e);
        painting = ((sequencer.getCells (dragTrack) >> lastStep) & 1u) == 0;
        paintRange (lastStep, lastStep);
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (drawingCurve)
            sequencer.storeCurve (selected, editLane);
        drawingCurve = false;
        dragTrack = -1;
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (drawingCurve)
        {
            const int current = curveStepAt (e);
            drawCurve (lastStep, current, curveValueAt (e));
            lastStep = current;
            return;
        }

        if (dragTrack < 0)
            return;

        const int step = stepAt (e);
        paintRange (juce::jmin (lastStep, step), juce::jmax (lastStep, step));
        lastStep = step;
    }

private:
    static constexpr int kLanes = FxSeqParams::kLanes;
    static constexpr float kLaneY = 240.0f, kLaneH = 88.0f;
    static constexpr float kRowY = 38.0f, kRowH = 20.0f, kGridX = 156.0f, kGridW = 824.0f;

    float scale() const { return (float) getWidth() / 1000.0f; }

    int numColumns() const
    {
        int columns = 1;
        for (int t = 0; t < FxSeqParams::kTracks; ++t)
            columns = juce::jmax (columns, sequencer.getLength (t));
        return columns;
    }

    int stepAt (const juce::MouseEvent& e) const
    {
        const float s = scale();
        const int i = (int) std::floor ((e.position.x - kGridX * s) / (kGridW * s / (float) numColumns()));
        return juce::jlimit (0, sequencer.getLength (dragTrack) - 1, i);
    }

    void paintRange (int a, int b)
    {
        auto mask = sequencer.getCells (dragTrack);
        for (int i = a; i <= b; ++i)
        {
            const auto bit = std::uint64_t (1) << i;
            mask = painting ? (mask | bit) : (mask & ~bit);
        }
        sequencer.setCells (dragTrack, mask);
        repaint();
    }

    int curveStepAt (const juce::MouseEvent& e) const
    {
        const float s = scale();
        const int i = (int) std::floor ((e.position.x - kGridX * s) / (kGridW * s / (float) numColumns()));
        return juce::jlimit (0, sequencer.getLength (selected) - 1, i);
    }

    float curveValueAt (const juce::MouseEvent& e) const
    {
        return juce::jlimit (0.0f, 1.0f, 1.0f - (e.position.y / scale() - kLaneY) / kLaneH);
    }

    void drawCurve (int a, int b, float v)
    {
        for (int i = juce::jmin (a, b); i <= juce::jmax (a, b); ++i)
            sequencer.setCurve (selected, editLane, i, v);
        repaint();
    }

    // Rellena los desplegables con los parametros del efecto de la pista
    void selectTrack (int t)
    {
        selected = t;
        targetIds.clear();
        juce::StringArray names;

        for (const auto& id : EffectParams::getParameterIds ((EffectId) t))
        {
            // fuera el boton de encendido y las casillas de las rejillas de STUTTER
            if (id.endsWith ("_on") || id.startsWith ("stutter_lvl")
                || (id.startsWith ("stutter_loop") && id != StutterParams::kDecay))
                continue;

            if (auto* p = apvts.getParameter (id))
            {
                targetIds.add (id);
                names.add (p->getName (40));
            }
        }

        for (int lane = 0; lane < kLanes; ++lane)
        {
            targetBox[lane].clear (juce::dontSendNotification);
            targetBox[lane].addItemList (names, 1);
            const int index = targetIds.indexOf (sequencer.getTarget (t, lane));
            if (index >= 0)
                targetBox[lane].setSelectedItemIndex (index, juce::dontSendNotification);
        }

        smoothBtn.setToggleState (sequencer.getSmooth(), juce::dontSendNotification);
        repaint();
    }

    void updateLaneButtons()
    {
        for (int lane = 0; lane < kLanes; ++lane)
            laneBtn[lane].setToggleState (lane == editLane, juce::dontSendNotification);
    }

    bool isEffectOn (int t) const
    {
        static const char* const ids[FxSeqParams::kTracks] = {
            DistortionParams::kOn, EqParams::kOn, ChorusParams::kOn, PhaserParams::kOn, FlangerParams::kOn,
            RingModParams::kOn, DelayParams::kOn, ReverbParams::kOn, CompressorParams::kOn, StutterParams::kOn };
        return apvts.getRawParameterValue (ids[t])->load() > 0.5f;
    }

    void setupToggle (juce::TextButton& b, const char* text, const char* id,
                      std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>& a)
    {
        b.setButtonText (text);
        b.setClickingTogglesState (true);
        b.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xfff28c38));
        addAndMakeVisible (b);
        a = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, id, b);
    }

    void setupBox (juce::ComboBox& box, const juce::StringArray& items, const char* id,
                   std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>& a)
    {
        box.addItemList (items, 1);
        addAndMakeVisible (box);
        a = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, id, box);
    }

    // Numero que se cambia arrastrando o con doble clic para escribirlo
    void setupNumber (juce::Slider& s)
    {
        s.setSliderStyle (juce::Slider::LinearBarVertical);
        s.setColour (juce::Slider::trackColourId, juce::Colour (0xff2b2f3a));
        s.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white);
        addAndMakeVisible (s);
    }

    void timerCallback() override
    {
        resized();   // el orden de la cadena puede haber cambiado
        repaint();
    }

    juce::AudioProcessorValueTreeState& apvts;
    EffectChain& chain;
    FxSequencer& sequencer;
    std::function<juce::Colour (EffectId)> colour;

    juce::TextButton onBtn, tailsBtn, clearBtn, exitBtn;
    juce::ComboBox syncBox, stepBox;
    juce::ComboBox targetBox[FxSeqParams::kLanes];
    juce::TextButton laneBtn[FxSeqParams::kLanes], smoothBtn, eraseBtn;
    juce::StringArray targetIds;
    int selected = 6, editLane = 0;
    bool drawingCurve = false;
    juce::Slider lengthSlider, trackLength[FxSeqParams::kTracks];
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA, tailsA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> syncA, stepA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> lengthA, trackA[FxSeqParams::kTracks];
    int dragTrack = -1, lastStep = 0;
    bool painting = true;
};
