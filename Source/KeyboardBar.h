#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>
#include <cmath>
#include <functional>
#include "DiffraktParams.h"

// Rueda vertical cilindrica 3D (PB / MW) con estetica DIFFRAKT estilo_3
class PitchModWheel final : public juce::Component
{
public:
    PitchModWheel (const juce::String& nameText, bool springToCenter)
        : label (nameText), isPitch (springToCenter)
    {
        value01 = isPitch ? 0.5f : 0.0f;
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    }

    std::function<void (float)> onValueChanged;

    void setVisualValue (float v01)
    {
        const float clamped = juce::jlimit (0.0f, 1.0f, v01);
        if (std::abs (clamped - value01) > 0.002f)
        {
            value01 = clamped;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        const float w = (float) getWidth();
        const float h = (float) getHeight();

        // LED unico alargado blanco calido encima de cada rueda
        const float ledW = juce::jmin (18.0f, w * 0.72f);
        const float ledH = 4.0f;
        const auto lr = juce::Rectangle<float> ((w - ledW) * 0.5f, 2.0f, ledW, ledH);
        const float normSigned = isPitch ? ((value01 - 0.5f) * 2.0f) : value01;
        const float brightness = isPitch
            ? juce::jlimit (0.08f, 1.0f, normSigned >= 0.0f ? (0.45f + normSigned * 0.55f)
                                                            : (0.45f + normSigned * 0.37f))
            : juce::jlimit (0.18f, 1.0f, 0.18f + value01 * 0.82f);
        const bool active = isPitch ? (std::abs (value01 - 0.5f) > 0.02f) : (value01 > 0.02f);

        g.setColour (diffrakt::kWarmWhite.withAlpha (brightness * 0.24f));
        g.fillRoundedRectangle (lr.expanded (3.0f, 2.2f), 4.0f);
        g.setColour (diffrakt::kWarmWhite.withAlpha (brightness * 0.42f));
        g.fillRoundedRectangle (lr.expanded (1.4f, 1.0f), 2.8f);
        g.setColour (diffrakt::kWarmWhite.withAlpha (brightness));
        g.fillRoundedRectangle (lr, 2.0f);

        // Hueco de la rueda
        const auto slot = juce::Rectangle<float> (3.0f, 9.0f, w - 6.0f, h - 22.0f);
        g.setColour (juce::Colour (0xff0c0e12));
        g.fillRoundedRectangle (slot, 3.5f);
        g.setColour (juce::Colour (0xff050608));
        g.drawRoundedRectangle (slot, 3.5f, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.drawHorizontalLine (juce::roundToInt (slot.getBottom() + 0.5f), slot.getX() + 2.0f, slot.getRight() - 2.0f);

        // Cilindro mate con estria activa
        const auto body = slot.reduced (2.0f, 2.0f);
        const float ridgeY = body.getBottom() - value01 * body.getHeight();
        juce::ColourGradient cyl (juce::Colour (0xff23272e), body.getX(), body.getY(),
                                  juce::Colour (0xff171a20), body.getX(), body.getBottom(), false);
        cyl.addColour (juce::jlimit (0.05, 0.95, (double) ((ridgeY - body.getY()) / body.getHeight())),
                       juce::Colour (0xff5c6576));
        g.setGradientFill (cyl);
        g.fillRoundedRectangle (body, 2.5f);

        const auto notch = juce::Rectangle<float> (body.getX() + 1.0f,
                                                   juce::jlimit (body.getY() + 2.0f, body.getBottom() - 6.0f, ridgeY - 2.5f),
                                                   body.getWidth() - 2.0f, 5.0f);
        g.setColour (juce::Colour (0xff0c0e12));
        g.fillRoundedRectangle (notch, 1.5f);
        g.setColour (diffrakt::kWarmWhite.withAlpha (active ? 0.92f : 0.28f));
        g.drawHorizontalLine (juce::roundToInt (notch.getY()), notch.getX() + 1.0f, notch.getRight() - 1.0f);

        g.setColour (juce::Colour (0xff9aa3b2));
        g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::bold)));
        g.drawText (label, 0, getHeight() - 12, getWidth(), 12, juce::Justification::centred);
    }

    void mouseDown (const juce::MouseEvent& e) override { updateFromMouse (e); }
    void mouseDrag (const juce::MouseEvent& e) override { updateFromMouse (e); }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (isPitch)
        {
            value01 = 0.5f;
            if (onValueChanged)
                onValueChanged (value01);
            repaint();
        }
    }

private:
    void updateFromMouse (const juce::MouseEvent& e)
    {
        const float top = 9.0f;
        const float bottom = (float) getHeight() - 13.0f;
        const float norm = 1.0f - ((float) e.y - top) / juce::jmax (1.0f, bottom - top);
        value01 = juce::jlimit (0.0f, 1.0f, norm);
        if (onValueChanged)
            onValueChanged (value01);
        repaint();
    }

    juce::String label;
    bool isPitch = false;
    float value01 = 0.0f;
};

// Teclado DIFFRAKT estilo_3: capsulas redondeadas abajo + pads circulares arriba,
// iluminados en ambar calido al pulsar.
class DiffraktKeyboard final : public juce::Component,
                               private juce::MidiKeyboardState::Listener,
                               private juce::Timer
{
public:
    explicit DiffraktKeyboard (juce::MidiKeyboardState& stateToUse)
        : state (stateToUse)
    {
        state.addListener (this);
        startTimerHz (30);
    }

    ~DiffraktKeyboard() override
    {
        state.removeListener (this);
    }

    void setAccentColour (juce::Colour col) noexcept
    {
        if (accent != col)
        {
            accent = col;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (juce::Colour (0xff13151a));
        g.fillRoundedRectangle (bounds, 5.0f);
        g.setColour (juce::Colour (0xff090a0d));
        g.drawRoundedRectangle (bounds, 5.0f, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.drawHorizontalLine (juce::roundToInt (bounds.getBottom() + 0.5f), bounds.getX() + 4.0f, bounds.getRight() - 4.0f);

        const float padX = 6.0f;
        const float padY = 5.0f;
        const float innerX = bounds.getX() + padX;
        const float innerY = bounds.getY() + padY;
        const float innerW = bounds.getWidth() - padX * 2.0f;
        const float innerH = bounds.getHeight() - padY * 2.0f;
        const float whiteW = innerW / (float) kNumWhiteKeys;

        const float blackDiam = juce::jmin (whiteW * 0.78f, innerH * 0.34f);
        const float blackY = innerY + 1.0f;
        const float whiteY = blackY + blackDiam + 5.0f;
        const float whiteH = innerY + innerH - whiteY;

        // 1. Teclas blancas: capsulas verticales redondeadas
        int wIdx = 0;
        for (int note = kMinNote; note <= kMaxNote; ++note)
        {
            if (isBlackKey (note))
                continue;

            const float kx = innerX + (float) wIdx * whiteW;
            const auto kr = juce::Rectangle<float> (kx + 1.6f, whiteY, whiteW - 3.2f, whiteH);
            const float rad = juce::jmin (kr.getWidth() * 0.48f, 10.0f);
            const bool down = state.isNoteOn (1, note) || isAnyChannelOn (note);

            if (down)
            {
                g.setColour (accent.withAlpha (0.16f));
                g.fillRoundedRectangle (kr.expanded (4.0f), rad + 4.0f);
                g.setColour (accent.withAlpha (0.30f));
                g.fillRoundedRectangle (kr.expanded (2.0f), rad + 2.0f);

                juce::ColourGradient base (juce::Colour (0xff3c414d), kr.getX(), kr.getY(),
                                           juce::Colour (0xff2b2f38), kr.getX(), kr.getBottom(), false);
                g.setGradientFill (base);
                g.fillRoundedRectangle (kr, rad);

                juce::ColourGradient lit (accent.withAlpha (0.62f), kr.getX(), kr.getY(),
                                          accent.withAlpha (0.04f), kr.getX(), kr.getBottom(), false);
                lit.addColour (0.48, accent.withAlpha (0.28f));
                g.setGradientFill (lit);
                g.fillRoundedRectangle (kr, rad);

                g.setColour (accent);
                g.drawRoundedRectangle (kr, rad, 1.2f);
            }
            else
            {
                juce::ColourGradient dark (juce::Colour (0xff3c414d), kr.getX(), kr.getY(),
                                           juce::Colour (0xff2b2f38), kr.getX(), kr.getBottom(), false);
                g.setGradientFill (dark);
                g.fillRoundedRectangle (kr, rad);
                g.setColour (juce::Colour (0xff4d5463).withAlpha (0.55f));
                g.drawRoundedRectangle (kr, rad, 0.8f);
            }

            ++wIdx;
        }

        // 2. Teclas negras: pads circulares en fila superior
        wIdx = 0;
        for (int note = kMinNote; note <= kMaxNote; ++note)
        {
            if (! isBlackKey (note))
            {
                ++wIdx;
                continue;
            }

            const float cx = innerX + (float) wIdx * whiteW;
            const auto br = juce::Rectangle<float> (cx - blackDiam * 0.5f, blackY, blackDiam, blackDiam);
            const bool down = state.isNoteOn (1, note) || isAnyChannelOn (note);

            if (down)
            {
                g.setColour (accent.withAlpha (0.16f));
                g.fillEllipse (br.expanded (4.0f));
                g.setColour (accent.withAlpha (0.30f));
                g.fillEllipse (br.expanded (2.0f));

                juce::ColourGradient lit (accent.withAlpha (0.96f), br.getX(), br.getY(),
                                          accent.withAlpha (0.72f), br.getX(), br.getBottom(), false);
                g.setGradientFill (lit);
                g.fillEllipse (br);

                g.setColour (accent);
                g.drawEllipse (br, 1.0f);
            }
            else
            {
                juce::ColourGradient dark (juce::Colour (0xff343944), br.getX(), br.getY(),
                                           juce::Colour (0xff20232b), br.getX(), br.getBottom(), false);
                g.setGradientFill (dark);
                g.fillEllipse (br);
                g.setColour (juce::Colour (0xff4b5260).withAlpha (0.65f));
                g.drawEllipse (br, 0.8f);
            }
        }
    }

    void mouseDown (const juce::MouseEvent& e) override { handleMouseNote (e); }
    void mouseDrag (const juce::MouseEvent& e) override { handleMouseNote (e); }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (mouseNote >= 0)
        {
            state.noteOff (1, mouseNote, 0.8f);
            mouseNote = -1;
        }
    }

private:
    static constexpr int kMinNote = 24;
    static constexpr int kMaxNote = 84;
    static constexpr int kNumWhiteKeys = 36;

    static bool isBlackKey (int midiNote)
    {
        const int m = midiNote % 12;
        return m == 1 || m == 3 || m == 6 || m == 8 || m == 10;
    }

    bool isAnyChannelOn (int note) const
    {
        for (int ch = 2; ch <= 16; ++ch)
            if (state.isNoteOn (ch, note))
                return true;
        return false;
    }

    int hitTestNote (juce::Point<float> pt) const
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        const float innerX = bounds.getX() + 6.0f;
        const float innerY = bounds.getY() + 5.0f;
        const float innerW = bounds.getWidth() - 12.0f;
        const float innerH = bounds.getHeight() - 10.0f;
        if (! juce::Rectangle<float> (innerX, innerY, innerW, innerH).contains (pt))
            return -1;

        const float whiteW = innerW / (float) kNumWhiteKeys;
        const float blackDiam = juce::jmin (whiteW * 0.78f, innerH * 0.34f);
        const float blackY = innerY + 1.0f;

        if (pt.y <= blackY + blackDiam + 3.0f)
        {
            int wIdx = 0;
            for (int note = kMinNote; note <= kMaxNote; ++note)
            {
                if (! isBlackKey (note))
                {
                    ++wIdx;
                    continue;
                }
                const float cx = innerX + (float) wIdx * whiteW;
                if (std::abs (pt.x - cx) <= blackDiam * 0.56f)
                    return note;
            }
        }

        const int targetWhite = juce::jlimit (0, kNumWhiteKeys - 1, (int) std::floor ((pt.x - innerX) / whiteW));
        int wIdx = 0;
        for (int note = kMinNote; note <= kMaxNote; ++note)
        {
            if (isBlackKey (note))
                continue;
            if (wIdx == targetWhite)
                return note;
            ++wIdx;
        }
        return -1;
    }

    void handleMouseNote (const juce::MouseEvent& e)
    {
        const int n = hitTestNote (e.position);
        if (n != mouseNote)
        {
            if (mouseNote >= 0)
                state.noteOff (1, mouseNote, 0.8f);
            mouseNote = n;
            if (mouseNote >= 0)
                state.noteOn (1, mouseNote, 0.85f);
        }
    }

    void handleNoteOn (juce::MidiKeyboardState*, int, int, float) override { dirty = true; }
    void handleNoteOff (juce::MidiKeyboardState*, int, int, float) override { dirty = true; }

    void timerCallback() override
    {
        if (dirty.exchange (false))
            repaint();
    }

    juce::MidiKeyboardState& state;
    juce::Colour accent { 0xfff5842a };
    int mouseNote = -1;
    std::atomic<bool> dirty { false };
};

class KeyboardBar final : public juce::Component
{
public:
    explicit KeyboardBar (juce::MidiKeyboardState& kbState)
        : pbWheel ("PB", true), mwWheel ("MW", false), keyboard (kbState)
    {
        addAndMakeVisible (pbWheel);
        addAndMakeVisible (mwWheel);
        addAndMakeVisible (keyboard);
    }

    void setAccentColour (juce::Colour col) noexcept
    {
        keyboard.setAccentColour (col);
    }

    PitchModWheel pbWheel;
    PitchModWheel mwWheel;
    DiffraktKeyboard keyboard;

    void resized() override
    {
        const float s = (float) getWidth() / 1000.0f;
        auto S = [s] (float v) { return juce::roundToInt (v * s); };

        const int pad = S (8.0f);
        const int ww = S (26.0f);
        pbWheel.setBounds (pad, 2, ww, getHeight() - 4);
        mwWheel.setBounds (pad + ww + S (4.0f), 2, ww, getHeight() - 4);
        const int kx = pad + ww * 2 + S (12.0f);
        keyboard.setBounds (kx, 2, getWidth() - kx - pad, getHeight() - 4);
    }
};
