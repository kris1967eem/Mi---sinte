#pragma once

/**
 * DIFFRAKT — ScaleTuningPanel.h
 * -----------------------------------------------------------------------------
 * Componente visual JUCE 8.0.6 (C++17, MSVC /W4) para el slot inferior central
 * de diseno (292, 384, 416, 162), con escalado proporcional limpio.
 * Estilo coherente con las curvas AMP ENV / FILTER / OSC de DIFFRAKT:
 *   - Degradado de fondo #181a1f -> #16181d -> #131519, borde #2d323d, radio 9px.
 *   - 7 teclas blancas redondeadas + 5 teclas negras circulares proporcionales
 *     (diametro = 0.74 * paso_blanca -> CERO solapamiento entre circulos).
 *   - Teclas ON: nucleo aclarado (+18% blanco), grosor 1.9px, halo difuminado
 *     multicapa y degradado vertical interior (32-34% -> 13-14% -> 1%).
 *   - Clic izquierdo: activar/desactivar grado (cambia a Custom).
 *   - Clic derecho: fijar nota raiz (Base).
 *   - Botones independientes SCALE ON/OFF, TUN ON/OFF y OFF (desactiva ambos),
 *     plus LED ambar BYP. (LIMITER y MIDI IN viven fuera, junto a OUTPUT.)
 */

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "GlobalTuning.h"
#include "DiffraktParams.h"
#include <array>
#include <functional>

namespace diffrakt
{

class ScaleTuningPanel final : public juce::Component,
                               private juce::Timer
{
public:
    ScaleTuningPanel (juce::AudioProcessorValueTreeState& apvtsRef,
                      GlobalTuningEngine& tuningEngineRef)
        : apvts (apvtsRef),
          tuningEngine (tuningEngineRef)
    {
        setOpaque (false);

        // --- Botones de cabecera ---
        setupChipButton (scaleOnBtn, "SCALE ON");
        scaleOnBtn.setClickingTogglesState (true);
        scaleOnBtn.onClick = [this]
        {
            updateButtonAppearance();
            repaint();
        };
        addAndMakeVisible (scaleOnBtn);

        setupChipButton (tuningOnBtn, "TUN ON");
        tuningOnBtn.setClickingTogglesState (true);
        tuningOnBtn.onClick = [this]
        {
            updateButtonAppearance();
            repaint();
        };
        addAndMakeVisible (tuningOnBtn);

        setupChipButton (allOffBtn, "OFF");
        allOffBtn.onClick = [this]
        {
            const bool anyOn = scaleOnBtn.getToggleState() || tuningOnBtn.getToggleState();
            if (auto* p = dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter ("scale_on")))
                p->setValueNotifyingHost (anyOn ? 0.0f : 1.0f);
            if (auto* p = dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter ("tuning_on")))
                p->setValueNotifyingHost (anyOn ? 0.0f : 1.0f);
            repaint();
        };
        addAndMakeVisible (allOffBtn);

        // --- Columna izquierda ---
        setupCombo (scaleBox);
        for (size_t i = 0; i < kScalePresets.size(); ++i)
            scaleBox.addItem (kScalePresets[i].name, static_cast<int> (i) + 1);
        scaleBox.onChange = [this]
        {
            const int idx = scaleBox.getSelectedItemIndex();
            if (idx >= 0 && idx < kCustomScaleIndex)
            {
                const uint16_t mask = kScalePresets[static_cast<size_t> (idx)].mask12;
                setParamInt ("scale_mask", static_cast<int> (mask));
                repaint();
            }
        };
        addAndMakeVisible (scaleBox);

        setupCombo (baseBox);
        static constexpr const char* kNoteNames[12] =
            { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        for (int i = 0; i < 12; ++i)
            baseBox.addItem (kNoteNames[i], i + 1);
        baseBox.onChange = [this] { repaint(); };
        addAndMakeVisible (baseBox);

        setupCombo (voicesBox);
        for (size_t i = 0; i < kVoiceModes.size(); ++i)
            voicesBox.addItem (kVoiceModes[i].label, static_cast<int> (i) + 1);
        addAndMakeVisible (voicesBox);

        // --- Columna derecha ---
        setupCombo (tuningBox);
        const auto tNames = getTuningPresetNames();
        for (int i = 0; i < tNames.size(); ++i)
            tuningBox.addItem (tNames[i], i + 1);
        addAndMakeVisible (tuningBox);

        setupStepper (transpMinus, transpPlus,
                      [this] { stepParam ("scale_transpose", -1, -36, 36); },
                      [this] { stepParam ("scale_transpose",  1, -36, 36); });
        setupStepper (rangeMinus, rangePlus,
                      [this] { stepParam ("scale_range", -1, 0, 127); },
                      [this] { stepParam ("scale_range",  1, 0, 127); });
        setupStepper (lowestMinus, lowestPlus,
                      [this] { stepParam ("scale_lowest", -1, 0, 127); },
                      [this] { stepParam ("scale_lowest",  1, 0, 127); });

        setupChipButton (foldBtn, "OFF");
        foldBtn.setClickingTogglesState (true);
        foldBtn.onClick = [this]
        {
            updateButtonAppearance();
            repaint();
        };
        addAndMakeVisible (foldBtn);

        // --- Attachments APVTS ---
        scaleOnAtt  = std::make_unique<ButtonAtt> (apvts, "scale_on",      scaleOnBtn);
        tuningOnAtt = std::make_unique<ButtonAtt> (apvts, "tuning_on",     tuningOnBtn);
        foldAtt     = std::make_unique<ButtonAtt> (apvts, "scale_fold",    foldBtn);
        scaleAtt    = std::make_unique<ComboAtt>  (apvts, "scale_preset",  scaleBox);
        baseAtt     = std::make_unique<ComboAtt>  (apvts, "scale_base",    baseBox);
        voicesAtt   = std::make_unique<ComboAtt>  (apvts, "voice_mode",    voicesBox);
        tuningAtt   = std::make_unique<ComboAtt>  (apvts, "tuning_preset", tuningBox);

        updateButtonAppearance();
        startTimerHz (30);
    }

    ~ScaleTuningPanel() override
    {
        stopTimer();
    }

    void setActiveOscPage (OscPage page) noexcept
    {
        setAccentColour (getOscAccentColour (page));
    }

    void setAccentColour (juce::Colour next) noexcept
    {
        if (next != accentColour_)
        {
            accentColour_ = next;
            updateButtonAppearance();
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const float sc = scaleFactor();
        auto S = [sc] (float v) { return v * sc; };
        auto SI = [sc] (float v) { return juce::roundToInt (v * sc); };

        // Modulo biselado con tornillos en las 4 esquinas
        diffrakt::drawBeveledModule (g, bounds.reduced (0.5f), S (9.0f), S (6.2f), S (9.5f), true);

        // Titulo corregido "VOICES, SCALE & TUNING" (despeja tornillo sup-izq)
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (7.5f, S (10.5f)), juce::Font::bold)));
        g.setColour (juce::Colour (0xffe6eaf2));
        g.drawText ("VOICES,", SI (18.0f), SI (5.0f), SI (46.0f), SI (16.0f), juce::Justification::centredLeft, false);
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (7.0f, S (10.0f)), juce::Font::plain)));
        g.setColour (juce::Colour (0xff9aa3b4));
        g.drawText ("SCALE & TUNING", SI (63.0f), SI (5.0f), SI (106.0f), SI (16.0f), juce::Justification::centredLeft, false);

        // LED BYP
        const float bypD = juce::jmax (4.5f, S (7.0f));
        const auto bypRect = juce::Rectangle<float> (bounds.getRight() - S (39.0f), S (9.5f), bypD, bypD);
        if (bypassLit_)
        {
            g.setColour (juce::Colour (0x88f5a623));
            g.fillEllipse (bypRect.expanded (S (2.5f)));
            g.setColour (juce::Colour (0xfff5a623));
        }
        else
        {
            g.setColour (juce::Colour (0xff292e39));
        }
        g.fillEllipse (bypRect);

        g.setFont (juce::Font (juce::FontOptions (juce::jmax (6.5f, S (8.0f)), juce::Font::bold)));
        g.setColour (bypassLit_ ? juce::Colour (0xfff5a623) : juce::Colour (0xff6c7688));
        g.drawText ("BYP", juce::roundToInt (bounds.getRight() - S (30.0f)), SI (5.0f), SI (24.0f), SI (16.0f),
                    juce::Justification::centredLeft, false);

        // Etiquetas de columna
        drawMicroLabel (g, leftColX_,  SI (28.0f),  leftColW_,  "SCALE", sc);
        drawMicroLabel (g, leftColX_,  SI (71.0f),  leftColW_,  "BASE", sc);
        drawMicroLabel (g, leftColX_,  SI (114.0f), leftColW_,  "MAX VOICES", sc);

        drawMicroLabel (g, rightColX_, SI (28.0f),  rightColW_, "MICRO TUNING", sc);
        drawMicroLabel (g, transpRect_.getX(), transpRect_.getY() - SI (12.0f), transpRect_.getWidth(), "TRANSPOSE", sc);
        drawMicroLabel (g, rangeRect_.getX(),  rangeRect_.getY()  - SI (12.0f), rangeRect_.getWidth(),  "RANGE", sc);
        drawMicroLabel (g, lowestRect_.getX(), lowestRect_.getY() - SI (12.0f), lowestRect_.getWidth(), "LOWEST", sc);
        drawMicroLabel (g, foldBtn.getX(),     foldBtn.getY()     - SI (12.0f), foldBtn.getWidth(),     "FOLD", sc);

        // Cajas de valor para Transpose, Range, Lowest
        const int transpVal = getParamInt ("scale_transpose", 0);
        const int rangeVal  = getParamInt ("scale_range", 127);
        const int lowestVal = getParamInt ("scale_lowest", 0);

        const juce::String transpTxt = (transpVal > 0 ? "+" : "") + juce::String (transpVal);
        drawStepperFrame (g, transpRect_, transpTxt, sc);
        drawStepperFrame (g, rangeRect_,  juce::String (rangeVal), sc);
        drawStepperFrame (g, lowestRect_, midiNoteToLabel (lowestVal), sc);

        // Teclado interactivo de 1 octava (7 blancas redondeadas + 5 negras circulares)
        paintScaleKeyboard (g, sc);
    }

    void resized() override
    {
        const int w = getWidth();
        const float sc = scaleFactor();
        auto SI = [sc] (float v) { return juce::roundToInt (v * sc); };

        // Botones cabecera (sin LIMITER ni MIDI IN: viven fuera junto a OUTPUT)
        int hdrRight = w - SI (44.0f);
        allOffBtn.setBounds (hdrRight - SI (29.0f), SI (5.0f), SI (27.0f), SI (16.5f));
        hdrRight -= SI (33.0f);
        tuningOnBtn.setBounds (hdrRight - SI (49.0f), SI (5.0f), SI (47.0f), SI (16.5f));
        hdrRight -= SI (53.0f);
        scaleOnBtn.setBounds (hdrRight - SI (56.0f), SI (5.0f), SI (54.0f), SI (16.5f));

        // Tres columnas proporcionales (deja maxima amplitud al teclado central)
        leftColX_  = SI (10.0f);
        leftColW_  = juce::jmax (SI (96.0f),  juce::roundToInt (static_cast<float> (w) * 0.255f));
        rightColW_ = juce::jmax (SI (100.0f), juce::roundToInt (static_cast<float> (w) * 0.262f));
        rightColX_ = w - SI (10.0f) - rightColW_;

        const int ctrlH = juce::jmax (16, SI (24.0f));
        scaleBox.setBounds  (leftColX_, SI (40.0f),  leftColW_, ctrlH);
        baseBox.setBounds   (leftColX_, SI (83.0f),  leftColW_, ctrlH);
        voicesBox.setBounds (leftColX_, SI (126.0f), leftColW_, ctrlH);

        tuningBox.setBounds (rightColX_, SI (40.0f), rightColW_, ctrlH);

        const int halfGap = juce::jmax (3, SI (5.0f));
        const int cellW = (rightColW_ - halfGap) / 2;
        transpRect_ = { rightColX_, SI (83.0f), cellW, ctrlH };
        rangeRect_  = { rightColX_ + cellW + halfGap, SI (83.0f), cellW, ctrlH };
        lowestRect_ = { rightColX_, SI (126.0f), cellW, ctrlH };
        foldBtn.setBounds (rightColX_ + cellW + halfGap, SI (126.0f), cellW, ctrlH);

        placeStepperButtons (transpRect_, transpMinus, transpPlus, sc);
        placeStepperButtons (rangeRect_,  rangeMinus,  rangePlus,  sc);
        placeStepperButtons (lowestRect_, lowestMinus, lowestPlus, sc);

        // Area del teclado de 1 octava
        const int kbLeft  = leftColX_ + leftColW_ + SI (8.0f);
        const int kbRight = rightColX_ - SI (8.0f);
        keyboardArea_ = juce::Rectangle<float> (
            static_cast<float> (kbLeft),
            static_cast<float> (SI (34.0f)),
            static_cast<float> (juce::jmax (60, kbRight - kbLeft)),
            static_cast<float> (juce::jmax (60, getHeight() - SI (48.0f)))
        );
        computeKeyGeometries (sc);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto pos = e.position;
        int hitPc = -1;

        for (size_t i = 0; i < 5; ++i)
        {
            if (blackRects_[i].contains (pos))
            {
                hitPc = kBlackPcs[i];
                break;
            }
        }
        if (hitPc < 0)
        {
            for (size_t i = 0; i < 7; ++i)
            {
                if (whiteRects_[i].contains (pos))
                {
                    hitPc = kWhitePcs[i];
                    break;
                }
            }
        }

        if (hitPc < 0)
            return;

        if (e.mods.isRightButtonDown())
        {
            setParamInt ("scale_base", hitPc);
        }
        else
        {
            const int base = getParamInt ("scale_base", 0);
            const int relPc = positiveMod12 (hitPc - base);
            const int curMask = getParamInt ("scale_mask", 4095);
            const int nextMask = curMask ^ (1 << relPc);
            setParamInt ("scale_mask", nextMask);
            setParamInt ("scale_preset", kCustomScaleIndex);
        }
        repaint();
    }

private:
    using ButtonAtt = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using ComboAtt  = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    static constexpr std::array<int, 7> kWhitePcs { 0, 2, 4, 5, 7, 9, 11 };
    static constexpr std::array<int, 5> kBlackPcs { 1, 3, 6, 8, 10 };
    static constexpr std::array<int, 5> kBlackSlots { 1, 2, 4, 5, 6 };

    float scaleFactor() const noexcept
    {
        return juce::jmax (0.4f, static_cast<float> (getWidth()) / 416.0f);
    }

    void timerCallback() override
    {
        bool dirty = false;

        if (tuningEngine.consumeBypassPulse())
        {
            bypassHoldTicks_ = 12; // ~400ms
            if (! bypassLit_) { bypassLit_ = true; dirty = true; }
        }
        else if (bypassHoldTicks_ > 0)
        {
            --bypassHoldTicks_;
            if (bypassHoldTicks_ == 0 && bypassLit_)
            {
                bypassLit_ = false;
                dirty = true;
            }
        }

        const uint16_t nextMask = tuningEngine.getActivePitchClassMask();
        if (nextMask != pressedPcMask_)
        {
            pressedPcMask_ = nextMask;
            dirty = true;
        }

        updateButtonAppearance();

        if (dirty)
            repaint();
    }

    void computeKeyGeometries (float sc)
    {
        const float gap = 4.0f * sc;
        const float totalW = keyboardArea_.getWidth();
        const float pitch = totalW / 7.0f;
        const float whiteW = juce::jmax (6.0f, pitch - gap);
        // Diametro proporcional = 0.74 * paso_blanca -> garantiza aire limpio entre C#-D# y F#-G#-A#
        const float blackD = juce::jmin (26.0f * sc, pitch * 0.74f);
        const float blackY = keyboardArea_.getY() + 6.0f * sc;
        const float whiteY = blackY + blackD + 6.0f * sc;
        const float whiteH = juce::jmax (24.0f, keyboardArea_.getBottom() - whiteY);

        for (size_t i = 0; i < 7; ++i)
        {
            const float x = keyboardArea_.getX() + static_cast<float> (i) * pitch + gap * 0.5f;
            whiteRects_[i] = { x, whiteY, whiteW, whiteH };
        }

        for (size_t i = 0; i < 5; ++i)
        {
            const float cx = keyboardArea_.getX() + static_cast<float> (kBlackSlots[i]) * pitch;
            blackRects_[i] = { cx - blackD * 0.5f, blackY, blackD, blackD };
        }
    }

    void paintScaleKeyboard (juce::Graphics& g, float sc) const
    {
        const bool scaleOn = getParamBool ("scale_on", false);
        const int base = getParamInt ("scale_base", 0);
        const uint16_t mask = static_cast<uint16_t> (getParamInt ("scale_mask", 4095));

        const float alphaDim = scaleOn ? 1.0f : 0.62f;

        auto drawKey = [&] (const juce::Rectangle<float>& r, int pc, bool isBlack)
        {
            const int rel = positiveMod12 (pc - base);
            const bool active = ((mask >> rel) & 1u) != 0u;
            const bool isRoot = (pc == base);
            const bool pressed = ((pressedPcMask_ >> positiveMod12 (pc)) & 1u) != 0u;

            const float corner = isBlack ? (r.getHeight() * 0.5f) : (5.0f * sc);

            if (! scaleOn || (! active && ! pressed))
            {
                juce::ColourGradient skin (juce::Colour (0xff252931), r.getX(), r.getY(),
                                           juce::Colour (0xff1a1d23), r.getX(), r.getBottom(), false);
                g.setGradientFill (skin);
                g.fillRoundedRectangle (r, corner);
                g.setColour (juce::Colour (0xff4a5260).withAlpha (alphaDim));
                g.drawRoundedRectangle (r, corner, juce::jmax (0.9f, 1.15f * sc));
            }
            else
            {
                // Nucleo aclarado (+18% blanco) igual que las curvas AMP ENV / FILTER / OSC
                const juce::Colour core = accentColour_.interpolatedWith (
                    juce::Colours::white, pressed ? 0.34f : 0.18f);

                // Degradado vertical interior (32-34% -> 13-14% -> 1%)
                const float topA = pressed ? 0.58f : (isBlack ? 0.34f : 0.32f);
                const float midA = pressed ? 0.28f : (isBlack ? 0.14f : 0.13f);
                const float botA = pressed ? 0.10f : 0.01f;
                juce::ColourGradient fill (accentColour_.withAlpha (topA), r.getX(), r.getY(),
                                           accentColour_.withAlpha (botA), r.getX(), r.getBottom(), false);
                fill.addColour (0.48, accentColour_.withAlpha (midA));
                g.setGradientFill (fill);
                g.fillRoundedRectangle (r, corner);

                // Halo difuminado multicapa (sin cruzar circulos adyacentes)
                g.setColour (accentColour_.withAlpha (pressed ? 0.24f : 0.14f));
                g.drawRoundedRectangle (r.expanded (2.1f * sc), corner + 2.1f * sc, juce::jmax (1.5f, 3.2f * sc));
                g.setColour (accentColour_.withAlpha (pressed ? 0.42f : 0.28f));
                g.drawRoundedRectangle (r.expanded (0.9f * sc), corner + 0.9f * sc, juce::jmax (1.1f, 2.0f * sc));

                // Trazo central nitido (~1.9 px)
                g.setColour (core);
                g.drawRoundedRectangle (r, corner, juce::jmax (1.1f, 1.9f * sc));
            }

            if (isRoot)
            {
                const float dotD = juce::jmax (3.2f, 4.6f * sc);
                const float cx = r.getCentreX();
                const float cy = isBlack ? r.getCentreY() : (r.getBottom() - 7.5f * sc);
                if (scaleOn)
                {
                    g.setColour (accentColour_.withAlpha (0.45f));
                    g.fillEllipse (cx - dotD * 0.85f, cy - dotD * 0.85f, dotD * 1.7f, dotD * 1.7f);
                    g.setColour (accentColour_.interpolatedWith (juce::Colours::white, 0.3f));
                }
                else
                {
                    g.setColour (juce::Colour (0xff9aa4b6).withAlpha (alphaDim));
                }
                g.fillEllipse (cx - dotD * 0.5f, cy - dotD * 0.5f, dotD, dotD);
            }
        };

        for (size_t i = 0; i < 5; ++i)
            drawKey (blackRects_[i], kBlackPcs[i], true);

        for (size_t i = 0; i < 7; ++i)
            drawKey (whiteRects_[i], kWhitePcs[i], false);
    }

    static void drawMicroLabel (juce::Graphics& g, int x, int y, int w, const char* text, float sc)
    {
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (6.5f, 8.2f * sc), juce::Font::bold)));
        g.setColour (juce::Colour (0xff8d96a8));
        g.drawText (text, x, y, w, juce::jmax (8, juce::roundToInt (11.0f * sc)),
                    juce::Justification::centredLeft, false);
    }

    static void drawStepperFrame (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& value, float sc)
    {
        const auto rf = r.toFloat();
        g.setColour (juce::Colour (0xff101216));
        g.fillRoundedRectangle (rf, 4.0f * sc);
        g.setColour (juce::Colour (0xff090a0d));
        g.drawRoundedRectangle (rf.reduced (0.5f), 4.0f * sc, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.drawHorizontalLine (juce::roundToInt (rf.getBottom() + 0.5f), rf.getX() + 3.0f * sc, rf.getRight() - 3.0f * sc);
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (7.5f, 10.0f * sc), juce::Font::plain)));
        g.setColour (juce::Colour (0xffe6eaf2));
        g.drawText (value, r.reduced (juce::roundToInt (13.0f * sc), 0), juce::Justification::centred, false);
    }

    static void setupChipButton (juce::TextButton& b, const juce::String& label)
    {
        b.setButtonText (label);
        b.setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff101217));
        b.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff202632));
        b.setColour (juce::TextButton::textColourOffId,  juce::Colour (0xff7e889b));
        b.setColour (juce::TextButton::textColourOnId,   juce::Colour (0xffe6eaf2));
    }

    static void setupCombo (juce::ComboBox& c)
    {
        c.setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff0f1116));
        c.setColour (juce::ComboBox::outlineColourId,    juce::Colour (0xff2c313d));
        c.setColour (juce::ComboBox::textColourId,       juce::Colour (0xffe6eaf2));
        c.setColour (juce::ComboBox::arrowColourId,      juce::Colour (0xff8d96a8));
    }

    void setupStepper (juce::TextButton& minusBtn,
                       juce::TextButton& plusBtn,
                       std::function<void()> onMinus,
                       std::function<void()> onPlus)
    {
        minusBtn.setButtonText (juce::CharPointer_UTF8 ("\xe2\x88\x92")); // −
        plusBtn.setButtonText ("+");
        for (auto* b : { &minusBtn, &plusBtn })
        {
            b->setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
            b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0x22ffffff));
            b->setColour (juce::TextButton::textColourOffId, juce::Colour (0xff8d96a8));
            b->setColour (juce::TextButton::textColourOnId, juce::Colours::white);
            addAndMakeVisible (*b);
        }
        minusBtn.onClick = std::move (onMinus);
        plusBtn.onClick  = std::move (onPlus);
    }

    static void placeStepperButtons (juce::Rectangle<int> r, juce::TextButton& minusBtn, juce::TextButton& plusBtn, float sc)
    {
        const int bw = juce::jmax (10, juce::roundToInt (14.0f * sc));
        minusBtn.setBounds (r.getX() + 1,      r.getY() + 1, bw, r.getHeight() - 2);
        plusBtn.setBounds  (r.getRight() - bw - 1, r.getY() + 1, bw, r.getHeight() - 2);
    }

    void updateButtonAppearance()
    {
        const bool sclOn = getParamBool ("scale_on", false);
        const bool tunOn = getParamBool ("tuning_on", false);
        const bool fldOn = getParamBool ("scale_fold", false);

        scaleOnBtn.setButtonText  (sclOn ? "SCALE ON" : "SCALE OFF");
        tuningOnBtn.setButtonText (tunOn ? "TUN ON"   : "TUN OFF");
        foldBtn.setButtonText     (fldOn ? "ON"       : "OFF");

        scaleBox.setEnabled  (sclOn);
        tuningBox.setEnabled (tunOn);

        auto styleToggle = [this] (juce::TextButton& b)
        {
            b.setColour (juce::TextButton::buttonOnColourId, accentColour_.withAlpha (0.16f));
            b.setColour (juce::TextButton::textColourOnId,   accentColour_);
            b.setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff101217));
            b.setColour (juce::TextButton::textColourOffId,  juce::Colour (0xff727c8f));
        };

        styleToggle (scaleOnBtn);
        styleToggle (tuningOnBtn);
        styleToggle (foldBtn);

        const bool anyOn = sclOn || tunOn;
        allOffBtn.setColour (juce::TextButton::buttonColourId,
                             anyOn ? juce::Colour (0xff101217) : juce::Colour (0xff252a35));
        allOffBtn.setColour (juce::TextButton::textColourOffId,
                             anyOn ? juce::Colour (0xff8d96a8) : juce::Colour (0xffe6eaf2));
    }

    bool getParamBool (const char* id, bool fallback) const noexcept
    {
        if (auto* raw = apvts.getRawParameterValue (id))
            return raw->load() > 0.5f;
        return fallback;
    }

    int getParamInt (const char* id, int fallback) const noexcept
    {
        if (auto* raw = apvts.getRawParameterValue (id))
            return static_cast<int> (std::lround (raw->load()));
        return fallback;
    }

    void setParamInt (const char* id, int value)
    {
        if (auto* p = apvts.getParameter (id))
            p->setValueNotifyingHost (p->convertTo0to1 (static_cast<float> (value)));
    }

    void stepParam (const char* id, int delta, int minV, int maxV)
    {
        setParamInt (id, juce::jlimit (minV, maxV, getParamInt (id, minV) + delta));
        repaint();
    }

    juce::AudioProcessorValueTreeState& apvts;
    GlobalTuningEngine& tuningEngine;
    juce::Colour accentColour_ { 0xfff5842a };

    juce::TextButton scaleOnBtn, tuningOnBtn, allOffBtn, foldBtn;
    juce::TextButton transpMinus, transpPlus, rangeMinus, rangePlus, lowestMinus, lowestPlus;
    juce::ComboBox scaleBox, baseBox, voicesBox, tuningBox;

    std::unique_ptr<ButtonAtt> scaleOnAtt, tuningOnAtt, foldAtt;
    std::unique_ptr<ComboAtt>  scaleAtt, baseAtt, voicesAtt, tuningAtt;

    int leftColX_ = 10, leftColW_ = 104, rightColX_ = 300, rightColW_ = 106;
    juce::Rectangle<int> transpRect_, rangeRect_, lowestRect_;
    juce::Rectangle<float> keyboardArea_;
    std::array<juce::Rectangle<float>, 7> whiteRects_ {};
    std::array<juce::Rectangle<float>, 5> blackRects_ {};

    bool bypassLit_ = false;
    int bypassHoldTicks_ = 0;
    uint16_t pressedPcMask_ = 0u;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ScaleTuningPanel)
};

} // namespace diffrakt
