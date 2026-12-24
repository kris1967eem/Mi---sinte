#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <functional>
#include "EffectChain.h"
#include "FxSequencer.h"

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
                sequencer.setCells (t, 0);
            repaint();
        };
        addAndMakeVisible (clearBtn);

        exitBtn.setButtonText ("EXIT");
        exitBtn.onClick = [this] { if (onExit) onExit(); };
        addAndMakeVisible (exitBtn);
    }

    void visibilityChanged() override
    {
        if (isVisible())
            startTimerHz (30);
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
            trackLength[order[row]].setBounds (S (112), S (kRowY + (float) row * kRowH + 3.0f), S (38), S (kRowH - 6.0f));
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
            const float h = (kRowH - 3.0f) * s;
            const bool on = isEffectOn (t);
            const auto accent = colour (id);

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
                    g.fillRect (x + 1.0f, y + 2.0f * s, joined ? cellW : cellW - 2.0f, h - 4.0f * s);
                }

                if (i == playing)
                {
                    g.setColour (juce::Colours::white.withAlpha (0.35f));
                    g.fillRect (x + 0.5f, y, cellW - 1.0f, h);
                }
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

        if (e.position.x < kGridX * s || row < 0 || row >= (int) order.size())
            return;

        dragTrack = order[(size_t) row];
        lastStep = stepAt (e);
        painting = ((sequencer.getCells (dragTrack) >> lastStep) & 1u) == 0;
        paintRange (lastStep, lastStep);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragTrack < 0)
            return;

        const int step = stepAt (e);
        paintRange (juce::jmin (lastStep, step), juce::jmax (lastStep, step));
        lastStep = step;
    }

private:
    static constexpr float kRowY = 40.0f, kRowH = 29.0f, kGridX = 156.0f, kGridW = 824.0f;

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
    juce::Slider lengthSlider, trackLength[FxSeqParams::kTracks];
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA, tailsA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> syncA, stepA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> lengthA, trackA[FxSeqParams::kTracks];
    int dragTrack = -1, lastStep = 0;
    bool painting = true;
};
