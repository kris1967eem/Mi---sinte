#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>

#include "EqParameters.h"
#include "FxKnob.h"

// ============================================================================
//  EqEditorComponent
//  Interfaz del Equalizer (pestana EFFECTS):
//    - Arriba: interruptor ON, 8 botones de banda (LC LS B1 B2 B3 B4 HS HC) y la pantalla de respuesta en frecuencia.
//      En la pantalla: arrastra un nodo = frecuencia y ganancia, rueda del raton = Q, doble clic = banda ON/OFF.
//    - Abajo: la banda seleccionada con FREQ, GAIN, Q (o SLOPE en los cortes), CHANNEL (Stereo/Mid/Side) y su ON.
//      A la derecha: QUALITY (Standard / High 2x), MIX y OUTPUT.
//  Todo va enlazado al APVTS (automatizable). Espacio de diseno de 1000 x 330. Solo cabecera.
// ============================================================================
namespace EqUI
{
    inline juce::Colour bandColour (int band)
    {
        static const juce::Colour colours[eq::kNumBands] = {
            juce::Colour (0xffc8c8d4), juce::Colour (0xffe9b44c), juce::Colour (0xff5fb0f0), juce::Colour (0xff58d68d),
            juce::Colour (0xfff08a5d), juce::Colour (0xffc58af0), juce::Colour (0xfff06fa0), juce::Colour (0xff9aa0b4)
        };
        return colours[std::clamp (band, 0, eq::kNumBands - 1)];
    }

    // Pantalla de respuesta en frecuencia con nodos editables
    class Display final : public juce::Component
    {
    public:
        std::function<void (int)> onBandSelected;

        Display (juce::AudioProcessorValueTreeState& a, const EqParams::RawParams& r) : apvts (a), raw (r) {}

        void setSelected (int band)
        {
            selected = band;
            repaint();
        }

        void refresh()
        {
            const auto s = raw.read();
            bool changed = false;
            for (int i = 0; i < eq::kNumBands && ! changed; ++i)
            {
                const auto& a = s.bands[(size_t) i];
                const auto& b = last.bands[(size_t) i];
                changed = a.on != b.on || a.freq != b.freq || a.gainDb != b.gainDb || a.q != b.q || a.slope != b.slope;
            }

            if (changed)
            {
                last = s;
                repaint();
            }
        }

        void paint (juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour (juce::Colour (0xff1a1b22));
            g.fillRoundedRectangle (b, 6.0f);
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawRoundedRectangle (b.reduced (0.5f), 6.0f, 1.0f);

            const auto p = plotArea();
            g.setFont (juce::Font (juce::FontOptions (10.0f)));

            // Rejilla de frecuencia
            static constexpr float freqLines[] = { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f };
            for (const float f : freqLines)
            {
                const float x = freqToX (f);
                g.setColour (juce::Colours::white.withAlpha (0.07f));
                g.drawLine (x, p.getY(), x, p.getBottom(), 1.0f);

                g.setColour (juce::Colours::white.withAlpha (0.35f));
                const juce::String t = f >= 1000.0f ? juce::String ((int) (f / 1000.0f)) + "k" : juce::String ((int) f);
                g.drawText (t, juce::roundToInt (x) - 18, juce::roundToInt (p.getBottom()) + 1, 36, 12, juce::Justification::centred);
            }

            // Rejilla de ganancia
            for (int db = -24; db <= 24; db += 6)
            {
                const float y = gainToY ((float) db);
                g.setColour (juce::Colours::white.withAlpha (db == 0 ? 0.22f : 0.07f));
                g.drawLine (p.getX(), y, p.getRight(), y, 1.0f);

                if (db != 0 && db % 12 == 0)
                {
                    g.setColour (juce::Colours::white.withAlpha (0.35f));
                    g.drawText ((db > 0 ? "+" : "") + juce::String (db), juce::roundToInt (b.getX()) + 2,
                                juce::roundToInt (y) - 6, 24, 12, juce::Justification::centredRight);
                }
            }

            // Curva de la banda seleccionada (relleno) y curva total
            constexpr int kN = 300;
            const double sr = 48000.0;
            const double zeroY = (double) gainToY (0.0f);

            juce::Path bandPath, totalPath;
            float totalY[kN], bandY[kN], xs[kN];
            for (int i = 0; i < kN; ++i)
            {
                const double f = 20.0 * std::pow (1000.0, (double) i / (double) (kN - 1));
                xs[i] = freqToX ((float) f);
                totalY[i] = gainToY ((float) eq::totalResponseDb (last, f, sr));
                bandY[i] = gainToY ((float) eq::bandResponseDb (selected, last.bands[(size_t) selected], f, sr));
            }

            bandPath.startNewSubPath (xs[0], (float) zeroY);
            for (int i = 0; i < kN; ++i)
                bandPath.lineTo (xs[i], bandY[i]);
            bandPath.lineTo (xs[kN - 1], (float) zeroY);
            bandPath.closeSubPath();
            g.setColour (eqBandColour (selected).withAlpha (0.20f));
            g.fillPath (bandPath);

            for (int i = 0; i < kN; ++i)
            {
                if (i == 0) totalPath.startNewSubPath (xs[i], totalY[i]);
                else        totalPath.lineTo (xs[i], totalY[i]);
            }
            g.setColour (juce::Colours::white.withAlpha (0.92f));
            g.strokePath (totalPath, juce::PathStrokeType (2.0f));

            // Nodos
            for (int i = 0; i < eq::kNumBands; ++i)
            {
                const auto c = nodePosition (i);
                const float r = i == selected ? 8.0f : 6.0f;
                const auto col = eqBandColour (i);
                const bool on = last.bands[(size_t) i].on;

                g.setColour (juce::Colour (0xff1a1b22));
                g.fillEllipse (c.x - r - 1.5f, c.y - r - 1.5f, 2.0f * r + 3.0f, 2.0f * r + 3.0f);
                if (on)
                {
                    g.setColour (col);
                    g.fillEllipse (c.x - r, c.y - r, 2.0f * r, 2.0f * r);
                }
                else
                {
                    g.setColour (col.withAlpha (0.55f));
                    g.drawEllipse (c.x - r, c.y - r, 2.0f * r, 2.0f * r, 1.5f);
                }

                if (i == selected)
                {
                    g.setColour (juce::Colours::white.withAlpha (0.9f));
                    g.drawEllipse (c.x - r - 2.0f, c.y - r - 2.0f, 2.0f * r + 4.0f, 2.0f * r + 4.0f, 1.0f);
                }
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            dragBand = hitTest (e.position);
            if (dragBand < 0)
                return;

            if (onBandSelected)
                onBandSelected (dragBand);

            dragFreq = apvts.getParameter (EqParams::bandId (dragBand, "freq"));
            dragGain = eq::hasGain (eq::bandKind (dragBand)) ? apvts.getParameter (EqParams::bandId (dragBand, "gain")) : nullptr;
            dragOn = apvts.getParameter (EqParams::bandId (dragBand, "on"));

            if (dragFreq != nullptr) dragFreq->beginChangeGesture();
            if (dragGain != nullptr) dragGain->beginChangeGesture();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragBand < 0)
                return;

            if (dragOn != nullptr && dragOn->getValue() < 0.5f)
                dragOn->setValueNotifyingHost (1.0f);

            if (dragFreq != nullptr)
                setReal (dragFreq, xToFreq (e.position.x));

            if (dragGain != nullptr)
                setReal (dragGain, std::round (yToGain (e.position.y) * 10.0f) / 10.0f);
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragFreq != nullptr) dragFreq->endChangeGesture();
            if (dragGain != nullptr) dragGain->endChangeGesture();
            dragBand = -1;
            dragFreq = dragGain = dragOn = nullptr;
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            const int hit = hitTest (e.position);
            if (hit < 0)
                return;

            if (auto* p = apvts.getParameter (EqParams::bandId (hit, "on")))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->getValue() > 0.5f ? 0.0f : 1.0f);
                p->endChangeGesture();
            }
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
        {
            int band = hitTest (e.position);
            if (band < 0)
                band = selected;

            if (! eq::hasGain (eq::bandKind (band)))
                return;

            if (auto* p = apvts.getParameter (EqParams::bandId (band, "q")))
            {
                const float q = p->convertFrom0to1 (p->getValue());
                p->beginChangeGesture();
                setReal (p, std::clamp (q * std::exp (wheel.deltaY * 2.0f), 0.1f, 18.0f));
                p->endChangeGesture();
            }
        }

    private:
        static juce::Colour eqBandColour (int band) { return EqUI::bandColour (band); }

        juce::Rectangle<float> plotArea() const
        {
            return getLocalBounds().toFloat().withTrimmedLeft (26.0f).withTrimmedRight (10.0f)
                                              .withTrimmedTop (8.0f).withTrimmedBottom (16.0f);
        }

        float freqToX (float f) const
        {
            const auto p = plotArea();
            return p.getX() + p.getWidth() * std::log (std::clamp (f, 20.0f, 20000.0f) / 20.0f) / std::log (1000.0f);
        }

        float xToFreq (float x) const
        {
            const auto p = plotArea();
            const float t = std::clamp ((x - p.getX()) / p.getWidth(), 0.0f, 1.0f);
            return 20.0f * std::pow (1000.0f, t);
        }

        float gainToY (float db) const
        {
            const auto p = plotArea();
            return p.getCentreY() - std::clamp (db, -24.0f, 24.0f) / 24.0f * (p.getHeight() * 0.5f);
        }

        float yToGain (float y) const
        {
            const auto p = plotArea();
            return std::clamp ((p.getCentreY() - y) / (p.getHeight() * 0.5f) * 24.0f, -24.0f, 24.0f);
        }

        juce::Point<float> nodePosition (int band) const
        {
            const auto& s = last.bands[(size_t) band];
            const float y = eq::hasGain (eq::bandKind (band)) ? gainToY (s.gainDb) : gainToY (0.0f);
            return { freqToX (s.freq), y };
        }

        int hitTest (juce::Point<float> pos) const
        {
            int best = -1;
            float bestD = 14.0f * 14.0f;
            for (int i = 0; i < eq::kNumBands; ++i)
            {
                const auto c = nodePosition (i);
                const float d = (c.x - pos.x) * (c.x - pos.x) + (c.y - pos.y) * (c.y - pos.y);
                if (d < bestD || (d == bestD && i == selected))
                {
                    bestD = d;
                    best = i;
                }
            }
            return best;
        }

        static void setReal (juce::RangedAudioParameter* p, float value)
        {
            p->setValueNotifyingHost (p->convertTo0to1 (value));
        }

        juce::AudioProcessorValueTreeState& apvts;
        const EqParams::RawParams& raw;
        eq::Settings last;
        int selected = 2;
        int dragBand = -1;
        juce::RangedAudioParameter* dragFreq = nullptr;
        juce::RangedAudioParameter* dragGain = nullptr;
        juce::RangedAudioParameter* dragOn = nullptr;
    };
}

// ============================================================================
class EqEditorComponent final : public juce::Component, private juce::Timer
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 330;

    explicit EqEditorComponent (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts), display (apvts, raw)
    {
        using namespace FxUI;

        onBtn.setButtonText ("ON");
        onBtn.setClickingTogglesState (true);
        onBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        onBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (onBtn);
        onA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, EqParams::kOn, onBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (EqParams::kQuality)))
            qualityBox.addItemList (choice->choices, 1);
        addAndMakeVisible (qualityBox);
        qualityA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, EqParams::kQuality, qualityBox);

        mix.setup (*this, apvts, "MIX", EqParams::kMix, juce::Colour (0xffe9b44c), Display::Unipolar);
        output.setup (*this, apvts, "OUTPUT", EqParams::kOutput, juce::Colour (0xffe9b44c), Display::Integer);

        for (int b = 0; b < eq::kNumBands; ++b)
        {
            auto& ui = bandUI[(size_t) b];
            const auto kind = eq::bandKind (b);
            const auto accent = EqUI::bandColour (b);

            // botones de seleccion de banda
            auto& sel = bandBtn[(size_t) b];
            sel.setButtonText (EqParams::getBandShortName (b));
            sel.setClickingTogglesState (true);
            sel.setRadioGroupId (9101);
            sel.setColour (juce::TextButton::buttonOnColourId, accent.withAlpha (0.85f));
            sel.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff15151b));
            sel.onClick = [this, b] { selectBand (b); };
            addAndMakeVisible (sel);

            // controles de la banda
            ui.freq.setup (*this, apvts, "FREQ", EqParams::bandId (b, "freq").toRawUTF8(), accent, Display::Integer);
            customiseFreq (ui.freq);

            if (eq::hasGain (kind))
            {
                ui.gain.setup (*this, apvts, "GAIN (dB)", EqParams::bandId (b, "gain").toRawUTF8(), accent, Display::Integer);
                customiseGain (ui.gain);
                ui.q.setup (*this, apvts, "Q", EqParams::bandId (b, "q").toRawUTF8(), accent, Display::Integer);
                customiseQ (ui.q);
            }
            else
            {
                if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (EqParams::bandId (b, "slope"))))
                    ui.slope.addItemList (choice->choices, 1);
                addChildComponent (ui.slope);
                ui.slopeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, EqParams::bandId (b, "slope"), ui.slope);
            }

            ui.on.setButtonText ("BAND ON");
            ui.on.setClickingTogglesState (true);
            ui.on.setColour (juce::TextButton::buttonOnColourId, accent.withAlpha (0.9f));
            ui.on.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff15151b));
            addChildComponent (ui.on);
            ui.onA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, EqParams::bandId (b, "on"), ui.on);

            if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (EqParams::bandId (b, "mode"))))
                ui.mode.addItemList (choice->choices, 1);
            addChildComponent (ui.mode);
            ui.modeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, EqParams::bandId (b, "mode"), ui.mode);
        }

        hintLabel.setText ("Drag a node: frequency / gain   |   Wheel: Q   |   Double-click: band on/off",
                           juce::dontSendNotification);
        hintLabel.setJustificationType (juce::Justification::centredLeft);
        hintLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.40f));
        addAndMakeVisible (hintLabel);

        display.onBandSelected = [this] (int b)
        {
            bandBtn[(size_t) b].setToggleState (true, juce::dontSendNotification);
            selectBand (b);
        };
        addAndMakeVisible (display);

        bandBtn[(size_t) selected].setToggleState (true, juce::dontSendNotification);
        selectBand (selected);
    }

    ~EqEditorComponent() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        const juce::Colour title = juce::Colours::white.withAlpha (0.65f);

        g.setColour (title);
        g.setFont (juce::Font (juce::FontOptions (12.5f * s, juce::Font::bold)));
        g.drawText ("EQUALIZER", S (20), S (9), S (68), S (18), juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawHorizontalLine (S (200), 0.0f, (float) getWidth());

        const auto kind = eq::bandKind (selected);
        g.setColour (EqUI::bandColour (selected));
        g.setFont (juce::Font (juce::FontOptions (13.0f * s, juce::Font::bold)));
        g.drawText (juce::String ("BAND ") + juce::String (selected + 1) + "  -  " + EqParams::getBandName (selected),
                    S (20), S (206), S (240), S (20), juce::Justification::left);

        g.setColour (title);
        g.setFont (juce::Font (juce::FontOptions (11.0f * s)));
        g.drawText ("CHANNEL", S (440), S (210), S (120), S (16), juce::Justification::left);
        if (! eq::hasGain (kind))
            g.drawText ("SLOPE", S (580), S (210), S (120), S (16), juce::Justification::left);
        g.drawText ("QUALITY", S (710), S (210), S (90), S (16), juce::Justification::left);
    }

    void resized() override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        onBtn.setBounds (S (96), S (4), S (56), S (26));
        for (int b = 0; b < eq::kNumBands; ++b)
            bandBtn[(size_t) b].setBounds (S (170 + b * 58), S (4), S (52), S (26));

        hintLabel.setFont (juce::Font (juce::FontOptions (11.0f * s)));
        hintLabel.setBounds (S (640), S (6), S (350), S (24));

        display.setBounds (S (20), S (38), S (960), S (158));

        for (auto& ui : bandUI)
        {
            ui.freq.place (150, 206, 80, 96, s);
            ui.gain.place (240, 206, 80, 96, s);
            ui.q.place (330, 206, 80, 96, s);
            ui.on.setBounds (S (20), S (236), S (100), S (28));
            ui.mode.setBounds (S (440), S (232), S (120), S (26));
            ui.slope.setBounds (S (580), S (232), S (120), S (26));
        }

        qualityBox.setBounds (S (710), S (232), S (100), S (26));
        mix.place (820, 206, 80, 96, s);
        output.place (905, 206, 80, 96, s);
    }

    void visibilityChanged() override
    {
        if (isVisible())
        {
            selectBand (selected);
            timerCallback();
            startTimerHz (15);
        }
        else
        {
            stopTimer();
        }
    }

private:
    struct BandUI
    {
        FxUI::Knob freq, gain, q;
        juce::TextButton on;
        juce::ComboBox mode, slope;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeA, slopeA;
    };

    static void customiseFreq (FxUI::Knob& k)
    {
        k.slider.textFromValueFunction = [] (double v)
        {
            return v >= 1000.0 ? juce::String (v / 1000.0, v < 10000.0 ? 2 : 1) + "k" : juce::String (juce::roundToInt (v));
        };
        k.slider.valueFromTextFunction = [] (const juce::String& t)
        {
            const auto text = t.trim();
            const double v = text.getDoubleValue();
            return text.endsWithIgnoreCase ("k") ? v * 1000.0 : v;
        };
        k.slider.updateText();
    }

    static void customiseGain (FxUI::Knob& k)
    {
        k.slider.textFromValueFunction = [] (double v) { return (v > 0.04 ? "+" : "") + juce::String (v, 1); };
        k.slider.valueFromTextFunction = [] (const juce::String& t) { return t.getDoubleValue(); };
        k.slider.updateText();
    }

    static void customiseQ (FxUI::Knob& k)
    {
        k.slider.textFromValueFunction = [] (double v) { return juce::String (v, 2); };
        k.slider.valueFromTextFunction = [] (const juce::String& t) { return t.getDoubleValue(); };
        k.slider.updateText();
    }

    void selectBand (int band)
    {
        selected = std::clamp (band, 0, eq::kNumBands - 1);
        const bool gainKind = eq::hasGain (eq::bandKind (selected));

        for (int b = 0; b < eq::kNumBands; ++b)
        {
            auto& ui = bandUI[(size_t) b];
            const bool isSel = b == selected;
            const bool gk = eq::hasGain (eq::bandKind (b));

            ui.freq.setShown (isSel);
            ui.gain.setShown (isSel && gk);
            ui.q.setShown (isSel && gk);
            ui.slope.setVisible (isSel && ! gk);
            ui.on.setVisible (isSel);
            ui.mode.setVisible (isSel);
        }

        juce::ignoreUnused (gainKind);
        display.setSelected (selected);
        repaint();
    }

    void timerCallback() override
    {
        if (! isShowing())
            return;

        display.refresh();

        const auto s = raw.read();
        int mask = 0;
        for (int b = 0; b < eq::kNumBands; ++b)
            if (s.bands[(size_t) b].on)
                mask |= 1 << b;

        if (mask != cachedOnMask)
        {
            cachedOnMask = mask;
            for (int b = 0; b < eq::kNumBands; ++b)
                bandBtn[(size_t) b].setColour (juce::TextButton::textColourOffId,
                                               EqUI::bandColour (b).withAlpha ((mask >> b) & 1 ? 1.0f : 0.35f));
            repaint();
        }
    }

    EqParams::RawParams raw;
    EqUI::Display display;

    juce::TextButton onBtn;
    juce::ComboBox qualityBox;
    juce::Label hintLabel;
    FxUI::Knob mix, output;
    std::array<juce::TextButton, eq::kNumBands> bandBtn;
    std::array<BandUI, eq::kNumBands> bandUI;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> qualityA;

    int selected = 2;
    int cachedOnMask = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EqEditorComponent)
};
