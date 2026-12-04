#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>

#include "../DiffraktParams.h"
#include "FMAlgorithm.h"

namespace fm_ui
{
inline const juce::Colour kFmGreen  { 0xff8be04e };
inline const juce::Colour kFmCyan   { 0xff36d8e6 };
inline const juce::Colour kFmAmber  { 0xfff2ba49 };
inline const juce::Colour kFmOrange { 0xfff5842a };

inline juce::String formatEnvSeconds (float sec)
{
    if (sec >= 1.0f)
        return juce::String (sec, 2) + "s";
    return juce::String (juce::roundToInt (sec * 1000.0f)) + "ms";
}

// ============================================================================
//  FMAlgoDisplay: Representacion grafica de conexiones entre los 4 operadores
// ============================================================================
class FMAlgoDisplay final : public juce::Component
{
public:
    FMAlgoDisplay (juce::AudioProcessorValueTreeState& state,
                   std::function<void (int)> onSelectOpFn)
        : apvts (state), onSelectOp (std::move (onSelectOpFn))
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void setPrefix (const juce::String& newPrefix)
    {
        prefix = newPrefix;
        algoRaw = apvts.getRawParameterValue (prefix + "fm_algo");
        fbRaw   = apvts.getRawParameterValue (prefix + "fm_fb");
        for (int k = 0; k < fm_synth::kNumOperators; ++k)
            opOnRaw[(size_t) k] = apvts.getRawParameterValue (prefix + "op" + juce::String (k + 1) + "_on");
        repaint();
    }

    void setSelectedOperator (int opIdx)
    {
        const int clamped = juce::jlimit (0, fm_synth::kNumOperators - 1, opIdx);
        if (selectedOp != clamped)
        {
            selectedOp = clamped;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (juce::Colour (0xff0b0e16));
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (juce::Colour (0xff2a4162));
        g.drawRoundedRectangle (bounds, 6.0f, 1.1f);

        const int algoIdx = (algoRaw != nullptr)
            ? juce::jlimit (0, fm_synth::kNumAlgorithms - 1, (int) algoRaw->load (std::memory_order_relaxed))
            : 0;
        const float fbVal = (fbRaw != nullptr) ? fbRaw->load (std::memory_order_relaxed) : 0.0f;
        const auto& def = fm_synth::getFMAlgorithms()[(size_t) algoIdx];

        const auto area = bounds.reduced (14.0f, 10.0f);
        const float nodeW = juce::jmin (26.0f, area.getWidth() * 0.11f);
        const float nodeH = juce::jmin (21.0f, area.getHeight() * 0.27f);

        auto nodeRect = [&] (int op) -> juce::Rectangle<float>
        {
            const float cx = area.getX() + def.nodeX[op] * area.getWidth();
            const float cy = area.getY() + def.nodeY[op] * area.getHeight();
            return { cx - nodeW * 0.5f, cy - nodeH * 0.5f, nodeW, nodeH };
        };

        // 1. Conexiones entre operadores (moduladores -> destino)
        for (int src = 0; src < fm_synth::kNumOperators; ++src)
        {
            const bool srcOn = opOnRaw[(size_t) src] == nullptr || opOnRaw[(size_t) src]->load (std::memory_order_relaxed) > 0.5f;
            for (int dst = 0; dst < fm_synth::kNumOperators; ++dst)
            {
                if (! def.modulates[src][dst])
                    continue;

                const auto rA = nodeRect (src);
                const auto rB = nodeRect (dst);
                const auto pA = rA.getCentre();
                const auto pB = rB.getCentre();
                const auto delta = pB - pA;
                const float len = delta.getDistanceFromOrigin();
                if (len < 1.0f)
                    continue;

                const auto dir = delta / len;
                const auto startPt = pA + dir * (nodeW * 0.52f);
                const auto endPt   = pB - dir * (nodeW * 0.56f);

                g.setColour (srcOn ? kFmAmber.withAlpha (0.85f) : juce::Colours::white.withAlpha (0.18f));
                g.drawLine (startPt.x, startPt.y, endPt.x, endPt.y, 1.5f);

                const juce::Point<float> perp (-dir.y, dir.x);
                juce::Path head;
                head.addTriangle (endPt,
                                  endPt - dir * 5.0f + perp * 3.0f,
                                  endPt - dir * 5.0f - perp * 3.0f);
                g.fillPath (head);
            }
        }

        // 2. Bucle de realimentacion sobre OP4 (indice 3)
        {
            const auto r4 = nodeRect (3);
            const bool fbActive = fbVal > 0.01f;
            const auto fbCol = fbActive ? kFmOrange : juce::Colours::white.withAlpha (0.28f);
            g.setColour (fbCol);

            juce::Path loop;
            const float lx = r4.getX() - 4.0f;
            const float rx = r4.getRight() + 4.0f;
            const float ty = r4.getY() - 8.0f;
            loop.startNewSubPath (r4.getCentreX() + 4.0f, r4.getY());
            loop.cubicTo (rx, ty, lx, ty, r4.getCentreX() - 4.0f, r4.getY());
            g.strokePath (loop, juce::PathStrokeType (fbActive ? 1.6f : 1.1f));
        }

        // 3. Nodos OP1..OP4 y marcadores de salida (Carriers)
        for (int k = 0; k < fm_synth::kNumOperators; ++k)
        {
            const auto r = nodeRect (k);
            const bool isCar = def.isCarrier[k];
            const bool isOn = opOnRaw[(size_t) k] == nullptr || opOnRaw[(size_t) k]->load (std::memory_order_relaxed) > 0.5f;
            const bool isSel = (k == selectedOp);
            const juce::Colour accent = isCar ? kFmGreen : kFmOrange;

            if (isCar)
            {
                g.setColour (isOn ? kFmCyan.withAlpha (0.85f) : juce::Colours::white.withAlpha (0.2f));
                g.drawLine (r.getCentreX(), r.getBottom(), r.getCentreX(), r.getBottom() + 7.0f, 1.5f);
                g.fillEllipse (r.getCentreX() - 2.0f, r.getBottom() + 5.5f, 4.0f, 4.0f);
            }

            if (isSel)
            {
                g.setColour (accent.withAlpha (0.30f));
                g.fillRoundedRectangle (r.expanded (3.0f), 6.0f);
            }

            g.setColour (isOn ? accent.withAlpha (0.20f) : juce::Colour (0xff12151e));
            g.fillRoundedRectangle (r, 4.5f);

            g.setColour (isSel ? juce::Colours::white : (isOn ? accent : juce::Colours::white.withAlpha (0.25f)));
            g.drawRoundedRectangle (r, 4.5f, isSel ? 1.8f : 1.1f);

            g.setColour (isOn ? juce::Colours::white.withAlpha (0.94f) : juce::Colours::white.withAlpha (0.35f));
            g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
            g.drawText (juce::String (k + 1), r.toNearestInt(), juce::Justification::centred);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const int algoIdx = (algoRaw != nullptr)
            ? juce::jlimit (0, fm_synth::kNumAlgorithms - 1, (int) algoRaw->load (std::memory_order_relaxed))
            : 0;
        const auto& def = fm_synth::getFMAlgorithms()[(size_t) algoIdx];
        const auto area = getLocalBounds().toFloat().reduced (15.0f, 11.0f);
        const float nodeW = juce::jmin (26.0f, area.getWidth() * 0.11f);
        const float nodeH = juce::jmin (21.0f, area.getHeight() * 0.27f);

        for (int k = 0; k < fm_synth::kNumOperators; ++k)
        {
            const float cx = area.getX() + def.nodeX[k] * area.getWidth();
            const float cy = area.getY() + def.nodeY[k] * area.getHeight();
            const juce::Rectangle<float> hit (cx - nodeW * 0.7f, cy - nodeH * 0.7f, nodeW * 1.4f, nodeH * 1.4f);
            if (hit.contains (e.position))
            {
                if (onSelectOp)
                    onSelectOp (k);
                return;
            }
        }
    }

private:
    juce::AudioProcessorValueTreeState& apvts;
    std::function<void (int)> onSelectOp;
    juce::String prefix;

    std::atomic<float>* algoRaw = nullptr;
    std::atomic<float>* fbRaw   = nullptr;
    std::array<std::atomic<float>*, fm_synth::kNumOperators> opOnRaw {};
    int selectedOp = 0;
};

// ============================================================================
//  FMEnvelopeDisplay: Editor grafico interactivo de la envolvente ADSR del operador
// ============================================================================
class FMEnvelopeDisplay final : public juce::Component
{
public:
    explicit FMEnvelopeDisplay (juce::AudioProcessorValueTreeState& state)
        : apvts (state)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void setPrefixAndOperator (const juce::String& newPrefix, int opIdx)
    {
        prefix = newPrefix;
        selectedOp = juce::jlimit (0, fm_synth::kNumOperators - 1, opIdx);
        algoRaw = apvts.getRawParameterValue (prefix + "fm_algo");

        for (int k = 0; k < fm_synth::kNumOperators; ++k)
        {
            const juce::String opP = prefix + "op" + juce::String (k + 1) + "_";
            opOn[(size_t) k] = apvts.getRawParameterValue (opP + "on");
            opA[(size_t) k]  = apvts.getRawParameterValue (opP + "a");
            opD[(size_t) k]  = apvts.getRawParameterValue (opP + "d");
            opS[(size_t) k]  = apvts.getRawParameterValue (opP + "s");
            opR[(size_t) k]  = apvts.getRawParameterValue (opP + "r");
        }

        const juce::String selP = prefix + "op" + juce::String (selectedOp + 1) + "_";
        paramA = apvts.getParameter (selP + "a");
        paramD = apvts.getParameter (selP + "d");
        paramS = apvts.getParameter (selP + "s");
        paramR = apvts.getParameter (selP + "r");
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (juce::Colour (0xff0a0d15));
        g.fillRoundedRectangle (bounds, 5.5f);
        g.setColour (juce::Colour (0xff273d5c));
        g.drawRoundedRectangle (bounds, 5.5f, 1.0f);

        const auto area = bounds.reduced (10.0f, 10.0f);
        const int algoIdx = (algoRaw != nullptr)
            ? juce::jlimit (0, fm_synth::kNumAlgorithms - 1, (int) algoRaw->load (std::memory_order_relaxed))
            : 0;
        const auto& def = fm_synth::getFMAlgorithms()[(size_t) algoIdx];

        // Guia sutil de grid
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.drawHorizontalLine (juce::roundToInt (area.getCentreY()), area.getX(), area.getRight());
        g.drawHorizontalLine (juce::roundToInt (area.getBottom()),  area.getX(), area.getRight());

        auto computePoints = [&] (int opIdx, juce::Point<float>& p0, juce::Point<float>& pA,
                                  juce::Point<float>& pD, juce::Point<float>& pS, juce::Point<float>& pR)
        {
            const juce::String opP = prefix + "op" + juce::String (opIdx + 1) + "_";
            auto* prA = apvts.getParameter (opP + "a");
            auto* prD = apvts.getParameter (opP + "d");
            auto* prS = apvts.getParameter (opP + "s");
            auto* prR = apvts.getParameter (opP + "r");

            const float a01 = prA != nullptr ? prA->getValue() : 0.05f;
            const float d01 = prD != nullptr ? prD->getValue() : 0.30f;
            const float s01 = prS != nullptr ? prS->getValue() : 1.00f;
            const float r01 = prR != nullptr ? prR->getValue() : 0.25f;

            const float x0 = area.getX();
            const float y0 = area.getBottom();
            const float yTop = area.getY() + 6.0f;
            const float h = y0 - yTop;
            const float w = area.getWidth();

            p0 = { x0, y0 };
            pA = { x0 + (0.04f + 0.28f * a01) * w, yTop };
            pD = { pA.x + (0.04f + 0.30f * d01) * w, y0 - s01 * h };
            pS = { pD.x + 0.06f * w, pD.y };
            pR = { pS.x + (0.04f + 0.24f * r01) * w, y0 };
        };

        // Curvas fantasma del resto de operadores activos
        for (int k = 0; k < fm_synth::kNumOperators; ++k)
        {
            if (k == selectedOp)
                continue;
            if (opOn[(size_t) k] != nullptr && opOn[(size_t) k]->load (std::memory_order_relaxed) < 0.5f)
                continue;

            juce::Point<float> p0, pA, pD, pS, pR;
            computePoints (k, p0, pA, pD, pS, pR);

            juce::Path ghost;
            ghost.startNewSubPath (p0);
            ghost.lineTo (pA);
            ghost.quadraticTo (pA.x + (pD.x - pA.x) * 0.28f, pD.y, pD.x, pD.y);
            ghost.lineTo (pS);
            ghost.quadraticTo (pS.x + (pR.x - pS.x) * 0.28f, pR.y, pR.x, pR.y);

            const juce::Colour col = def.isCarrier[k] ? kFmGreen : kFmOrange;
            g.setColour (col.withAlpha (0.22f));
            g.strokePath (ghost, juce::PathStrokeType (1.1f));
        }

        // Curva activa del operador seleccionado
        juce::Point<float> p0, pA, pD, pS, pR;
        computePoints (selectedOp, p0, pA, pD, pS, pR);

        juce::Path curve;
        curve.startNewSubPath (p0);
        curve.lineTo (pA);
        curve.quadraticTo (pA.x + (pD.x - pA.x) * 0.28f, pD.y, pD.x, pD.y);
        curve.lineTo (pS);
        curve.quadraticTo (pS.x + (pR.x - pS.x) * 0.28f, pR.y, pR.x, pR.y);

        juce::Path fill (curve);
        fill.lineTo (p0);
        fill.closeSubPath();

        const juce::Colour accent = def.isCarrier[selectedOp] ? kFmGreen : kFmOrange;
        g.setColour (accent.withAlpha (0.14f));
        g.fillPath (fill);

        g.setColour (accent.withAlpha (0.28f));
        g.strokePath (curve, juce::PathStrokeType (3.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (accent);
        g.strokePath (curve, juce::PathStrokeType (1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // Puntos arrastrables (Attack, Decay/Sustain, Release)
        auto drawHandle = [&] (juce::Point<float> pt, bool active)
        {
            const float r = active ? 4.8f : 3.8f;
            g.setColour (juce::Colour (0xff0a0d15));
            g.fillEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
            g.setColour (active ? juce::Colours::white : accent.brighter (0.4f));
            g.drawEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f, 1.5f);
        };
        drawHandle (pA, dragHandle == Handle::Attack);
        drawHandle (pD, dragHandle == Handle::DecaySustain);
        drawHandle (pR, dragHandle == Handle::Release);

        // Lectura de valores ADSR en la esquina superior derecha
        const float va = (opA[(size_t) selectedOp] != nullptr) ? opA[(size_t) selectedOp]->load() : 0.005f;
        const float vd = (opD[(size_t) selectedOp] != nullptr) ? opD[(size_t) selectedOp]->load() : 0.4f;
        const float vs = (opS[(size_t) selectedOp] != nullptr) ? opS[(size_t) selectedOp]->load() : 1.0f;
        const float vr = (opR[(size_t) selectedOp] != nullptr) ? opR[(size_t) selectedOp]->load() : 0.3f;

        const juce::String info = "OP" + juce::String (selectedOp + 1)
            + "  A:" + formatEnvSeconds (va)
            + "  D:" + formatEnvSeconds (vd)
            + "  S:" + juce::String (juce::roundToInt (vs * 100.0f))
            + "  R:" + formatEnvSeconds (vr);

        g.setColour (juce::Colours::white.withAlpha (0.72f));
        g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
        g.drawText (info, bounds.reduced (8.0f, 3.0f).toNearestInt(), juce::Justification::topRight);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto area = getLocalBounds().toFloat().reduced (11.0f, 11.0f);
        const float w = area.getWidth();
        const float h = area.getBottom() - (area.getY() + 6.0f);

        const float a01 = paramA != nullptr ? paramA->getValue() : 0.05f;
        const float d01 = paramD != nullptr ? paramD->getValue() : 0.30f;
        const float s01 = paramS != nullptr ? paramS->getValue() : 1.00f;
        const float r01 = paramR != nullptr ? paramR->getValue() : 0.25f;

        const juce::Point<float> pA { area.getX() + (0.04f + 0.28f * a01) * w, area.getY() + 6.0f };
        const juce::Point<float> pD { pA.x + (0.04f + 0.30f * d01) * w, area.getBottom() - s01 * h };
        const juce::Point<float> pS { pD.x + 0.06f * w, pD.y };
        const juce::Point<float> pR { pS.x + (0.04f + 0.24f * r01) * w, area.getBottom() };

        const float dA = e.position.getDistanceFrom (pA);
        const float dD = e.position.getDistanceFrom (pD);
        const float dR = e.position.getDistanceFrom (pR);

        dragHandle = Handle::Attack;
        float best = dA;
        if (dD < best) { best = dD; dragHandle = Handle::DecaySustain; }
        if (dR < best) { dragHandle = Handle::Release; }

        if (dragHandle == Handle::Attack && paramA != nullptr)
            paramA->beginChangeGesture();
        else if (dragHandle == Handle::DecaySustain)
        {
            if (paramD != nullptr) paramD->beginChangeGesture();
            if (paramS != nullptr) paramS->beginChangeGesture();
        }
        else if (dragHandle == Handle::Release && paramR != nullptr)
        {
            paramR->beginChangeGesture();
        }

        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragHandle == Handle::None)
            return;

        const auto area = getLocalBounds().toFloat().reduced (11.0f, 11.0f);
        const float w = std::max (1.0f, area.getWidth());
        const float yTop = area.getY() + 6.0f;
        const float h = std::max (1.0f, area.getBottom() - yTop);

        if (dragHandle == Handle::Attack && paramA != nullptr)
        {
            const float a01 = std::clamp ((e.position.x - area.getX() - 0.04f * w) / (0.28f * w), 0.0f, 1.0f);
            paramA->setValueNotifyingHost (a01);
        }
        else if (dragHandle == Handle::DecaySustain)
        {
            const float a01 = paramA != nullptr ? paramA->getValue() : 0.05f;
            const float pAx = area.getX() + (0.04f + 0.28f * a01) * w;
            if (paramD != nullptr)
            {
                const float d01 = std::clamp ((e.position.x - pAx - 0.04f * w) / (0.30f * w), 0.0f, 1.0f);
                paramD->setValueNotifyingHost (d01);
            }
            if (paramS != nullptr)
            {
                const float s01 = std::clamp ((area.getBottom() - e.position.y) / h, 0.0f, 1.0f);
                paramS->setValueNotifyingHost (s01);
            }
        }
        else if (dragHandle == Handle::Release && paramR != nullptr)
        {
            const float a01 = paramA != nullptr ? paramA->getValue() : 0.05f;
            const float d01 = paramD != nullptr ? paramD->getValue() : 0.30f;
            const float pSx = area.getX() + (0.04f + 0.28f * a01 + 0.04f + 0.30f * d01 + 0.06f) * w;
            const float r01 = std::clamp ((e.position.x - pSx - 0.04f * w) / (0.24f * w), 0.0f, 1.0f);
            paramR->setValueNotifyingHost (r01);
        }

        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragHandle == Handle::Attack && paramA != nullptr)
            paramA->endChangeGesture();
        else if (dragHandle == Handle::DecaySustain)
        {
            if (paramD != nullptr) paramD->endChangeGesture();
            if (paramS != nullptr) paramS->endChangeGesture();
        }
        else if (dragHandle == Handle::Release && paramR != nullptr)
        {
            paramR->endChangeGesture();
        }
        dragHandle = Handle::None;
        repaint();
    }

private:
    enum class Handle { None, Attack, DecaySustain, Release };

    juce::AudioProcessorValueTreeState& apvts;
    juce::String prefix;
    int selectedOp = 0;

    std::atomic<float>* algoRaw = nullptr;
    std::array<std::atomic<float>*, fm_synth::kNumOperators> opOn {}, opA {}, opD {}, opS {}, opR {};
    juce::RangedAudioParameter *paramA = nullptr, *paramD = nullptr, *paramS = nullptr, *paramR = nullptr;
    Handle dragHandle = Handle::None;
};

// ============================================================================
//  FMOperatorRow: Fila compacta para cada uno de los 4 operadores (OP 1..4)
// ============================================================================
class FMOperatorRow final : public juce::Component
{
public:
    FMOperatorRow (juce::AudioProcessorValueTreeState& state, int opIndex,
                   std::function<void (int)> onSelectFn)
        : apvts (state), index (opIndex), onSelect (std::move (onSelectFn))
    {
        addAndMakeVisible (onLed);

        fixBtn.setClickingTogglesState (true);
        addAndMakeVisible (fixBtn);

        auto setupMiniKnob = [&] (juce::Slider& s, juce::Label& title, juce::Label& val,
                                  const juce::String& titleTxt, juce::Colour accent)
        {
            s.setSliderStyle (juce::Slider::RotaryVerticalDrag);
            s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            s.setColour (juce::Slider::rotarySliderFillColourId, accent);
            s.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
            s.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
            s.onDragStart = [this] { if (onSelect) onSelect (index); };
            addAndMakeVisible (s);

            title.setText (titleTxt, juce::dontSendNotification);
            title.setJustificationType (juce::Justification::centredLeft);
            title.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.58f));
            title.setInterceptsMouseClicks (false, false);
            addAndMakeVisible (title);

            val.setJustificationType (juce::Justification::centredLeft);
            val.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.92f));
            val.setInterceptsMouseClicks (false, false);
            addAndMakeVisible (val);
        };

        setupMiniKnob (freqKnob,  freqTitle,  freqVal,  "COARSE", kFmCyan);
        setupMiniKnob (fineKnob,  fineTitle,  fineVal,  "FINE",   kFmAmber);
        setupMiniKnob (levelKnob, levelTitle, levelVal, "LEVEL",  kFmGreen);
    }

    void setUnitPrefix (const juce::String& newPrefix)
    {
        unitPrefix = newPrefix;
        opPrefix = unitPrefix + "op" + juce::String (index + 1) + "_";

        onAttach.reset();
        fixAttach.reset();
        freqAttach.reset();
        fineAttach.reset();
        levelAttach.reset();

        onRaw      = apvts.getRawParameterValue (opPrefix + "on");
        fixRaw     = apvts.getRawParameterValue (opPrefix + "fix");
        coarseRaw  = apvts.getRawParameterValue (opPrefix + "coarse");
        fixFreqRaw = apvts.getRawParameterValue (opPrefix + "fixfreq");
        fineRaw    = apvts.getRawParameterValue (opPrefix + "fine");
        levelRaw   = apvts.getRawParameterValue (opPrefix + "level");

        onAttach  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, opPrefix + "on",  onLed);
        fixAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, opPrefix + "fix", fixBtn);

        fineAttach  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, opPrefix + "fine",  fineKnob);
        levelAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, opPrefix + "level", levelKnob);
        fineKnob.setDoubleClickReturnValue (true, 0.0);

        cachedFix = ! (fixRaw != nullptr && fixRaw->load() > 0.5f); // fuerza enlace inicial
        refresh (isCarrier);
    }

    void setSelected (bool sel)
    {
        if (selected != sel)
        {
            selected = sel;
            repaint();
        }
    }

    void refresh (bool carrierRole)
    {
        const bool fix = (fixRaw != nullptr) && (fixRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool on  = (onRaw != nullptr)  && (onRaw->load (std::memory_order_relaxed) > 0.5f);

        if (fix != cachedFix)
        {
            cachedFix = fix;
            freqAttach.reset();
            if (fix)
            {
                freqAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, opPrefix + "fixfreq", freqKnob);
                freqKnob.setDoubleClickReturnValue (true, 440.0);
                freqTitle.setText ("FREQ", juce::dontSendNotification);
                freqKnob.setColour (juce::Slider::rotarySliderFillColourId, kFmAmber);
            }
            else
            {
                freqAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, opPrefix + "coarse", freqKnob);
                freqKnob.setDoubleClickReturnValue (true, 1.0);
                freqTitle.setText ("COARSE", juce::dontSendNotification);
                freqKnob.setColour (juce::Slider::rotarySliderFillColourId, kFmCyan);
            }
        }

        if (carrierRole != isCarrier)
        {
            isCarrier = carrierRole;
            const auto lvlCol = isCarrier ? kFmGreen : kFmOrange;
            levelKnob.setColour (juce::Slider::rotarySliderFillColourId, lvlCol);
            levelKnob.setColour (juce::Slider::thumbColourId, lvlCol.brighter (0.5f));
            repaint();
        }

        if (on != cachedOn)
        {
            cachedOn = on;
            const float alpha = on ? 1.0f : 0.42f;
            fixBtn.setAlpha (alpha);
            freqKnob.setAlpha (alpha);
            fineKnob.setAlpha (alpha);
            levelKnob.setAlpha (alpha);
            freqTitle.setAlpha (alpha);
            freqVal.setAlpha (alpha);
            fineTitle.setAlpha (alpha);
            fineVal.setAlpha (alpha);
            levelTitle.setAlpha (alpha);
            levelVal.setAlpha (alpha);
            repaint();
        }

        const float fVal = fix
            ? (fixFreqRaw != nullptr ? fixFreqRaw->load (std::memory_order_relaxed) : 440.0f)
            : (coarseRaw != nullptr  ? coarseRaw->load (std::memory_order_relaxed) : 1.0f);
        const float fnVal = fineRaw != nullptr ? fineRaw->load (std::memory_order_relaxed) : 0.0f;
        const float lvVal = levelRaw != nullptr ? levelRaw->load (std::memory_order_relaxed) : 0.0f;

        if (fVal != lastFreqVal || fix != lastFmtFix)
        {
            lastFreqVal = fVal;
            lastFmtFix = fix;
            freqVal.setText (fm_synth::formatCoarseOrHz (fix, fVal), juce::dontSendNotification);
        }

        if (fnVal != lastFineVal)
        {
            lastFineVal = fnVal;
            fineVal.setText (fm_synth::formatFineCents (fnVal), juce::dontSendNotification);
        }

        if (lvVal != lastLevelVal)
        {
            lastLevelVal = lvVal;
            levelVal.setText (juce::String (juce::roundToInt (lvVal * 100.0f)), juce::dontSendNotification);
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
        const auto roleCol = isCarrier ? kFmGreen : kFmOrange;

        g.setColour (selected ? juce::Colour (0xff182133) : juce::Colour (0xff0e131e));
        g.fillRoundedRectangle (bounds, 5.0f);

        g.setColour (selected ? roleCol.withAlpha (0.85f) : juce::Colour (0xff233147));
        g.drawRoundedRectangle (bounds, 5.0f, selected ? 1.5f : 1.0f);

        const float s = (float) getWidth() / 360.0f;
        auto S = [s] (float v) { return juce::roundToInt (v * s); };

        // Nombre OP1..OP4 e insignia C / M
        const float alpha = cachedOn ? 0.92f : 0.38f;
        g.setColour (juce::Colours::white.withAlpha (alpha));
        g.setFont (juce::Font (juce::FontOptions (10.5f * s, juce::Font::bold)));
        g.drawText ("OP" + juce::String (index + 1), S (20.0f), S (5.0f), S (32.0f), S (16.0f), juce::Justification::centredLeft);

        const auto badge = juce::Rectangle<float> (21.0f * s, 23.0f * s, 24.0f * s, 13.0f * s);
        g.setColour (roleCol.withAlpha (cachedOn ? 0.22f : 0.08f));
        g.fillRoundedRectangle (badge, 3.0f);
        g.setColour (roleCol.withAlpha (cachedOn ? 0.90f : 0.35f));
        g.drawRoundedRectangle (badge, 3.0f, 0.9f);
        g.setFont (juce::Font (juce::FontOptions (8.5f * s, juce::Font::bold)));
        g.drawText (isCarrier ? "CAR" : "MOD", badge.toNearestInt(), juce::Justification::centred);
    }

    void resized() override
    {
        const float s = (float) getWidth() / 360.0f;
        auto S = [s] (float v) { return juce::roundToInt (v * s); };

        onLed.setBounds (S (4.0f), S (13.0f), S (14.0f), S (16.0f));
        fixBtn.setBounds (S (55.0f), S (11.0f), S (32.0f), S (20.0f));

        auto placeMini = [&] (juce::Slider& k, juce::Label& t, juce::Label& v, float x, float textW)
        {
            k.setBounds (S (x), S (4.0f), S (34.0f), S (34.0f));
            t.setFont (juce::Font (juce::FontOptions (8.5f * s, juce::Font::bold)));
            v.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
            t.setBounds (S (x + 35.0f), S (5.0f),  S (textW), S (13.0f));
            v.setBounds (S (x + 35.0f), S (19.0f), S (textW), S (17.0f));
        };

        placeMini (freqKnob,  freqTitle,  freqVal,  93.0f,  52.0f);
        placeMini (fineKnob,  fineTitle,  fineVal,  183.0f, 46.0f);
        placeMini (levelKnob, levelTitle, levelVal, 267.0f, 52.0f);
    }

    void mouseDown (const juce::MouseEvent&) override
    {
        if (onSelect)
            onSelect (index);
    }

private:
    juce::AudioProcessorValueTreeState& apvts;
    int index = 0;
    std::function<void (int)> onSelect;

    juce::String unitPrefix, opPrefix;
    bool selected = false;
    bool isCarrier = false;
    bool cachedFix = false, cachedOn = true, lastFmtFix = false;
    float lastFreqVal = -9999.0f, lastFineVal = -9999.0f, lastLevelVal = -9999.0f;

    RoundLedButton onLed { "", kFmOrange };
    FlatPillButton fixBtn { "FIX", kFmCyan, juce::Colour (0xff0b181c) };
    juce::Slider freqKnob, fineKnob, levelKnob;
    juce::Label  freqTitle, freqVal, fineTitle, fineVal, levelTitle, levelVal;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onAttach, fixAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> freqAttach, fineAttach, levelAttach;

    std::atomic<float> *onRaw = nullptr, *fixRaw = nullptr, *coarseRaw = nullptr;
    std::atomic<float> *fixFreqRaw = nullptr, *fineRaw = nullptr, *levelRaw = nullptr;
};

// ============================================================================
//  FMAlgoPanel: Panel izquierdo cuando FM esta activo (selector de algoritmo,
//  diagrama de rutas y knob de Feedback)
// ============================================================================
class FMAlgoPanel final : public juce::Component
{
public:
    FMAlgoPanel (juce::AudioProcessorValueTreeState& state,
                 std::function<void (int)> onSelectOpFn)
        : apvts (state), algoDisplay (state, std::move (onSelectOpFn))
    {
        addAndMakeVisible (prevBtn);
        addAndMakeVisible (algoBox);
        addAndMakeVisible (nextBtn);
        addAndMakeVisible (carLabel);
        addAndMakeVisible (algoDisplay);

        prevBtn.onClick = [this] { stepAlgo (-1); };
        nextBtn.onClick = [this] { stepAlgo (+1); };

        carLabel.setJustificationType (juce::Justification::centredRight);
        carLabel.setColour (juce::Label::textColourId, kFmCyan.withAlpha (0.85f));

        fbTitle.setText ("FEEDBACK", juce::dontSendNotification);
        fbTitle.setJustificationType (juce::Justification::centred);
        fbTitle.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.74f));
        addAndMakeVisible (fbTitle);

        fbKnob.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        fbKnob.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 68, 16);
        fbKnob.setColour (juce::Slider::rotarySliderFillColourId, kFmOrange);
        fbKnob.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
        fbKnob.setColour (juce::Slider::thumbColourId, kFmOrange.brighter (0.5f));
        fbKnob.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        fbKnob.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.85f));
        addAndMakeVisible (fbKnob);

        hintLabel.setText ("OP4 SELF-FB\nCLICK NODE\nTO EDIT OP", juce::dontSendNotification);
        hintLabel.setJustificationType (juce::Justification::centred);
        hintLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.42f));
        addAndMakeVisible (hintLabel);
    }

    void setUnitPrefix (const juce::String& newPrefix)
    {
        unitPrefix = newPrefix;
        algoBox.clear (juce::dontSendNotification);
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (unitPrefix + "fm_algo")))
            algoBox.addItemList (choice->choices, 1);

        algoAttach.reset();
        algoAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, unitPrefix + "fm_algo", algoBox);
        algoParam = apvts.getParameter (unitPrefix + "fm_algo");
        algoRaw   = apvts.getRawParameterValue (unitPrefix + "fm_algo");

        fbAttach.reset();
        fbAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, unitPrefix + "fm_fb", fbKnob);
        fbKnob.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)); };
        fbKnob.valueFromTextFunction = [] (const juce::String& t) { return juce::jlimit (0.0, 100.0, t.getDoubleValue()) * 0.01; };
        fbKnob.updateText();

        algoDisplay.setPrefix (unitPrefix);
        refresh();
    }

    void setSelectedOperator (int opIdx) { algoDisplay.setSelectedOperator (opIdx); }

    void refresh()
    {
        const int idx = (algoRaw != nullptr)
            ? juce::jlimit (0, fm_synth::kNumAlgorithms - 1, (int) algoRaw->load (std::memory_order_relaxed))
            : 0;
        if (idx != lastAlgo)
        {
            lastAlgo = idx;
            carLabel.setText (fm_synth::getFMAlgorithms()[(size_t) idx].shortDesc, juce::dontSendNotification);
        }
        algoDisplay.repaint();
    }

    void resized() override
    {
        const float s = (float) getWidth() / 304.0f;
        auto S = [s] (float v) { return juce::roundToInt (v * s); };

        prevBtn.setBounds  (S (2.0f),   S (2.0f), S (24.0f),  S (22.0f));
        algoBox.setBounds  (S (28.0f),  S (2.0f), S (150.0f), S (22.0f));
        nextBtn.setBounds  (S (180.0f), S (2.0f), S (24.0f),  S (22.0f));
        carLabel.setFont   (juce::Font (juce::FontOptions (10.5f * s, juce::Font::bold)));
        carLabel.setBounds (S (206.0f), S (2.0f), S (94.0f),  S (22.0f));

        algoDisplay.setBounds (S (2.0f), S (28.0f), S (300.0f), S (96.0f));

        fbTitle.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
        fbTitle.setBounds (S (18.0f), S (130.0f), S (78.0f), S (16.0f));
        fbKnob.setTextBoxStyle (juce::Slider::TextBoxBelow, false, S (68.0f), S (16.0f));
        fbKnob.setBounds (S (18.0f), S (146.0f), S (78.0f), S (76.0f));

        hintLabel.setFont (juce::Font (juce::FontOptions (9.5f * s, juce::Font::bold)));
        hintLabel.setBounds (S (106.0f), S (144.0f), S (104.0f), S (66.0f));
    }

private:
    void stepAlgo (int delta)
    {
        if (algoParam == nullptr || algoRaw == nullptr)
            return;
        const int cur = (int) algoRaw->load();
        const int next = (cur + delta + fm_synth::kNumAlgorithms) % fm_synth::kNumAlgorithms;
        algoParam->beginChangeGesture();
        algoParam->setValueNotifyingHost (algoParam->convertTo0to1 (static_cast<float> (next)));
        algoParam->endChangeGesture();
    }

    juce::AudioProcessorValueTreeState& apvts;
    juce::String unitPrefix;

    FlatPillButton prevBtn { "<" }, nextBtn { ">" };
    juce::ComboBox algoBox;
    juce::Label carLabel, fbTitle, hintLabel;
    juce::Slider fbKnob;
    FMAlgoDisplay algoDisplay;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> algoAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> fbAttach;
    juce::RangedAudioParameter* algoParam = nullptr;
    std::atomic<float>* algoRaw = nullptr;
    int lastAlgo = -1;
};

// ============================================================================
//  FMOperatorsPanel: Panel central con editor grafico de envolvente + 4 operadores
// ============================================================================
class FMOperatorsPanel final : public juce::Component
{
public:
    FMOperatorsPanel (juce::AudioProcessorValueTreeState& state,
                      std::function<void (int)> onSelectOpFn)
        : apvts (state), envDisplay (state), onSelectOp (std::move (onSelectOpFn))
    {
        addAndMakeVisible (envDisplay);
        for (int k = 0; k < fm_synth::kNumOperators; ++k)
        {
            rows[(size_t) k] = std::make_unique<FMOperatorRow> (state, k, [this] (int idx)
            {
                setSelectedOperator (idx);
                if (onSelectOp)
                    onSelectOp (idx);
            });
            addAndMakeVisible (*rows[(size_t) k]);
        }
        setSelectedOperator (0);
    }

    void setUnitPrefix (const juce::String& newPrefix)
    {
        unitPrefix = newPrefix;
        algoRaw = apvts.getRawParameterValue (unitPrefix + "fm_algo");
        for (auto& r : rows)
            r->setUnitPrefix (unitPrefix);
        envDisplay.setPrefixAndOperator (unitPrefix, selectedOp);
        refresh();
    }

    void setSelectedOperator (int opIdx)
    {
        selectedOp = juce::jlimit (0, fm_synth::kNumOperators - 1, opIdx);
        for (int k = 0; k < fm_synth::kNumOperators; ++k)
            rows[(size_t) k]->setSelected (k == selectedOp);
        if (unitPrefix.isNotEmpty())
            envDisplay.setPrefixAndOperator (unitPrefix, selectedOp);
    }

    int getSelectedOperator() const noexcept { return selectedOp; }

    void refresh()
    {
        const int algoIdx = (algoRaw != nullptr)
            ? juce::jlimit (0, fm_synth::kNumAlgorithms - 1, (int) algoRaw->load (std::memory_order_relaxed))
            : 0;
        const auto& def = fm_synth::getFMAlgorithms()[(size_t) algoIdx];
        for (int k = 0; k < fm_synth::kNumOperators; ++k)
            rows[(size_t) k]->refresh (def.isCarrier[k]);
        envDisplay.repaint();
    }

    void resized() override
    {
        const float s = (float) getWidth() / 360.0f;
        auto S = [s] (float v) { return juce::roundToInt (v * s); };

        envDisplay.setBounds (0, 0, getWidth(), S (74.0f));
        for (int k = 0; k < fm_synth::kNumOperators; ++k)
            rows[(size_t) k]->setBounds (0, S (78.0f + (float) k * 46.0f), getWidth(), S (43.0f));
    }

private:
    juce::AudioProcessorValueTreeState& apvts;
    juce::String unitPrefix;
    int selectedOp = 0;
    std::atomic<float>* algoRaw = nullptr;

    FMEnvelopeDisplay envDisplay;
    std::array<std::unique_ptr<FMOperatorRow>, fm_synth::kNumOperators> rows;
    std::function<void (int)> onSelectOp;
};
} // namespace fm_ui
