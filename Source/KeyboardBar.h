#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <functional>

// Rueda vertical de Pitch Bend o Mod Wheel estilo DIFFRAKT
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

        // LED superior indicador de actividad
        const bool active = isPitch ? (std::abs (value01 - 0.5f) > 0.02f) : (value01 > 0.02f);
        g.setColour (active ? juce::Colour (0xff5ef07a) : juce::Colour (0xff2b4735));
        g.fillRoundedRectangle (w * 0.25f, 1.0f, w * 0.5f, 3.5f, 1.5f);

        const auto slot = juce::Rectangle<float> (2.0f, 7.0f, w - 4.0f, h - 19.0f);
        g.setColour (juce::Colour (0xff0e1017));
        g.fillRoundedRectangle (slot, 3.0f);
        g.setColour (juce::Colour (0xff2d3344));
        g.drawRoundedRectangle (slot, 3.0f, 1.0f);

        // Marcador movil dentro de la rueda
        const float thumbH = 7.0f;
        const float ty = slot.getBottom() - thumbH - value01 * (slot.getHeight() - thumbH);
        const auto thumb = juce::Rectangle<float> (slot.getX() + 1.5f, ty, slot.getWidth() - 3.0f, thumbH);
        g.setColour (juce::Colour (0xff49536b));
        g.fillRoundedRectangle (thumb, 2.0f);
        g.setColour (active ? juce::Colour (0xff6ef78e) : juce::Colours::white.withAlpha (0.45f));
        g.drawHorizontalLine (juce::roundToInt (thumb.getCentreY()), thumb.getX() + 2.0f, thumb.getRight() - 2.0f);

        g.setColour (juce::Colours::white.withAlpha (0.55f));
        g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::bold)));
        g.drawText (label, 0, getHeight() - 11, getWidth(), 11, juce::Justification::centred);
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
        const float top = 7.0f;
        const float bottom = (float) getHeight() - 12.0f;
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

// Teclado de 5 octavas (C1..C6 = notas 24..84) estilo DIFFRAKT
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

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (juce::Colour (0xff0e1017));
        g.fillRoundedRectangle (bounds, 5.0f);

        const float innerX = bounds.getX() + 3.0f;
        const float innerY = bounds.getY() + 3.0f;
        const float innerW = bounds.getWidth() - 6.0f;
        const float innerH = bounds.getHeight() - 6.0f;
        const float whiteW = innerW / (float) kNumWhiteKeys;

        auto keyGlow = [] (int note) -> juce::Colour
        {
            const float hue = std::fmod ((float) (note - kMinNote) * 0.038f, 1.0f);
            return juce::Colour::fromHSV (hue, 0.72f, 0.96f, 1.0f);
        };

        // Teclas blancas
        int wIdx = 0;
        for (int note = kMinNote; note <= kMaxNote; ++note)
        {
            if (isBlackKey (note))
                continue;

            const float kx = innerX + (float) wIdx * whiteW;
            const auto kr = juce::Rectangle<float> (kx + 0.8f, innerY, whiteW - 1.6f, innerH);
            const bool down = state.isNoteOn (1, note) || isAnyChannelOn (note);

            if (down)
            {
                const auto col = keyGlow (note);
                g.setColour (col.withAlpha (0.85f));
                g.fillRoundedRectangle (kr, 3.0f);
                g.setColour (col.brighter (0.4f));
                g.drawRoundedRectangle (kr, 3.0f, 1.0f);
            }
            else
            {
                g.setColour (juce::Colour (0xff262a37));
                g.fillRoundedRectangle (kr, 3.0f);
                g.setColour (juce::Colour (0xff363c4f));
                g.drawRoundedRectangle (kr, 3.0f, 0.8f);
            }

            if ((note % 12) == 0)
            {
                g.setColour (juce::Colours::white.withAlpha (down ? 0.85f : 0.25f));
                g.setFont (juce::Font (juce::FontOptions (8.0f)));
                g.drawText ("C" + juce::String (note / 12 - 1), kr.reduced (1.0f, 2.0f).toNearestInt(),
                            juce::Justification::centredBottom);
            }

            ++wIdx;
        }

        // Teclas negras
        wIdx = 0;
        for (int note = kMinNote; note <= kMaxNote; ++note)
        {
            if (! isBlackKey (note))
            {
                ++wIdx;
                continue;
            }

            const float bw = whiteW * 0.66f;
            const float bh = innerH * 0.58f;
            const float bx = innerX + (float) wIdx * whiteW - bw * 0.5f;
            const auto kr = juce::Rectangle<float> (bx, innerY, bw, bh);
            const bool down = state.isNoteOn (1, note) || isAnyChannelOn (note);

            if (down)
            {
                const auto col = keyGlow (note);
                g.setColour (col);
                g.fillRoundedRectangle (kr, 2.5f);
            }
            else
            {
                g.setColour (juce::Colour (0xff12141c));
                g.fillRoundedRectangle (kr, 2.5f);
                g.setColour (juce::Colour (0xff2a2f40));
                g.drawRoundedRectangle (kr, 2.5f, 0.8f);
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
    static constexpr int kMinNote = 24; // C1
    static constexpr int kMaxNote = 84; // C6 (5 octavas)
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
        const auto bounds = getLocalBounds().toFloat().reduced (4.0f);
        if (! bounds.contains (pt))
            return -1;

        const float whiteW = bounds.getWidth() / (float) kNumWhiteKeys;
        const float relX = pt.x - bounds.getX();
        const float relY = pt.y - bounds.getY();

        if (relY < bounds.getHeight() * 0.58f)
        {
            int wIdx = 0;
            for (int note = kMinNote; note <= kMaxNote; ++note)
            {
                if (! isBlackKey (note))
                {
                    ++wIdx;
                    continue;
                }
                const float bw = whiteW * 0.66f;
                const float bx = (float) wIdx * whiteW - bw * 0.5f;
                if (relX >= bx && relX <= bx + bw)
                    return note;
            }
        }

        const int targetWhite = juce::jlimit (0, kNumWhiteKeys - 1, (int) std::floor (relX / whiteW));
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
    int mouseNote = -1;
    std::atomic<bool> dirty { false };
};

// Barra inferior completa: PB + MW + Teclado 5 octavas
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
