#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include "DiffraktParams.h"
#include "Wavetable/WTData.h"
#include "Wavetable/WTOscillator.h"

class WaveformDisplay : public juce::Component,
                        public juce::FileDragAndDropTarget,
                        private juce::Timer
{
public:
    WaveformDisplay (juce::AudioProcessorValueTreeState& state,
                     std::function<const WtDisplayState& (int)> wtDispFn,
                     std::function<std::shared_ptr<const wavetable::WavetableData> (int)> wtGetterFn,
                     std::function<void (int, const juce::File&)> onFileDropFn)
        : apvts (state),
          getWtDisp (std::move (wtDispFn)),
          getWavetable (std::move (wtGetterFn)),
          onFileDrop (std::move (onFileDropFn))
    {
        setActiveUnit (0, diffrakt::OscVA);
        startTimerHz (30);
    }

    void setActiveUnit (int layer, int osc)
    {
        activeLayer = juce::jlimit (0, diffrakt::kNumLayers - 1, layer);
        activeOsc   = juce::jlimit (0, diffrakt::kNumOscKinds - 1, osc);
        const auto p = diffrakt::unitPrefix (activeLayer, activeOsc);

        onRaw         = apvts.getRawParameterValue (p + "on");
        waveParam     = apvts.getParameter (p + "wave");
        waveRaw       = apvts.getRawParameterValue (p + "wave");
        pwRaw         = apvts.getRawParameterValue (p + "pw");
        syncRaw       = apvts.getRawParameterValue (p + "oscsync");
        freqRaw       = apvts.getRawParameterValue (p + "syncfreq");

        wtPosRaw      = apvts.getRawParameterValue (p + "wtPos");
        wtInterpRaw   = apvts.getRawParameterValue (p + "wtInterp");
        wtMorphRaw    = apvts.getRawParameterValue (p + "wtMorphMode");
        wtWarpModeRaw = apvts.getRawParameterValue (p + "wtWarpMode");
        wtWarpAmtRaw  = apvts.getRawParameterValue (p + "wtWarpAmt");

        lastOsc = -1;
        setMouseCursor (activeOsc == diffrakt::OscVA ? juce::MouseCursor::PointingHandCursor
                                                     : juce::MouseCursor::NormalCursor);
        repaint();
    }

    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        if (files.isEmpty())
            return false;

        const juce::File f (files[0]);
        const auto ext = f.getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac";
    }

    void fileDragEnter (const juce::StringArray&, int, int) override { dragHover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override             { dragHover = false; repaint(); }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        dragHover = false;
        if (! files.isEmpty() && onFileDrop)
            onFileDrop (activeLayer, juce::File (files[0]));
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);

        g.setColour (juce::Colour (0xff0f1119));
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (dragHover ? juce::Colour (0xff3fd0d4) : juce::Colour (0xff2e3447));
        g.drawRoundedRectangle (bounds, 6.0f, dragHover ? 2.2f : 1.2f);

        const auto wt = getWavetable ? getWavetable (activeLayer) : nullptr;
        const bool isWt = (activeOsc == diffrakt::OscWT) && (wt != nullptr);
        const bool oscEnabled = (onRaw != nullptr) && (onRaw->load (std::memory_order_relaxed) > 0.5f);

        const auto area = bounds.reduced (12.0f, 14.0f);
        const float cy = area.getCentreY();
        const float amp = area.getHeight() * 0.48f;

        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawHorizontalLine ((int) cy, area.getX(), area.getRight());

        if (activeOsc != diffrakt::OscVA && activeOsc != diffrakt::OscWT)
        {
            g.setColour (diffrakt::oscAccent (activeOsc).withAlpha (0.65f));
            g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
            g.drawText ("FASE 2: MOTOR EN DESARROLLO", bounds.toNearestInt(), juce::Justification::centred);
            return;
        }

        juce::Path p;
        const int steps = juce::jmax (8, (int) area.getWidth());

        if (isWt)
        {
            const auto& disp = getWtDisp (activeLayer);
            const bool hasVoice = disp.activeVoices.load (std::memory_order_relaxed) > 0;
            const float pos01 = hasVoice ? std::clamp (disp.pos.load (std::memory_order_relaxed), 0.0f, 1.0f)
                                         : ((wtPosRaw != nullptr) ? std::clamp (wtPosRaw->load(), 0.0f, 1.0f) : 0.0f);
            const float wAmt = hasVoice ? std::clamp (disp.warp.load (std::memory_order_relaxed), 0.0f, 1.0f)
                                        : ((wtWarpAmtRaw != nullptr) ? wtWarpAmtRaw->load() : 0.0f);
            const bool spectral = (wtMorphRaw != nullptr) && (wtMorphRaw->load() > 0.5f);
            const int wMode = (wtWarpModeRaw != nullptr) ? (int) wtWarpModeRaw->load() : 0;
            drawWavetable3D (g, area, *wt, pos01, wMode, wAmt, spectral, oscEnabled);
        }
        else if (waveRaw != nullptr && pwRaw != nullptr && syncRaw != nullptr && freqRaw != nullptr)
        {
            const int type = (int) waveRaw->load();
            const float pw = pwRaw->load();
            const bool sync = syncRaw->load() > 0.5f;
            const float ratio = std::exp2 (freqRaw->load() / 12.0f);

            for (int i = 0; i <= steps; ++i)
            {
                const float m = juce::jmin ((float) i / (float) steps, 0.99999f);
                float ph = m;
                if (sync)
                {
                    ph = m * ratio;
                    ph -= std::floor (ph);
                }

                const float x = area.getX() + area.getWidth() * ((float) i / (float) steps);
                const float y = cy - shape (type, ph, pw) * amp;

                if (i == 0) p.startNewSubPath (x, y);
                else        p.lineTo (x, y);
            }

            p.lineTo (area.getRight(), cy - shape (type, 0.0f, pw) * amp);
        }

        const juce::PathStrokeType glow (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        const juce::PathStrokeType line (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        const auto waveColour = isWt ? juce::Colour (0xff3fd0d4) : juce::Colours::white;
        const float dim = oscEnabled ? 1.0f : 0.25f;
        g.setColour (waveColour.withAlpha (0.18f * dim));
        g.strokePath (p, glow);
        g.setColour (waveColour.withAlpha (0.95f * dim));
        g.strokePath (p, line);

        if (! oscEnabled)
        {
            g.setColour (juce::Colours::white.withAlpha (0.45f));
            g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
            g.drawText ("OFF", bounds.reduced (8.0f, 5.0f).toNearestInt(), juce::Justification::topRight);
        }

        if (dragHover)
        {
            g.setColour (juce::Colour (0xff0f1119).withAlpha (0.82f));
            g.fillRoundedRectangle (bounds.reduced (2.0f), 5.0f);
            g.setColour (juce::Colour (0xff3fd0d4));
            g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
            g.drawText ("DROP WAVETABLE", bounds.toNearestInt(), juce::Justification::centred);
        }
    }

    void mouseDown (const juce::MouseEvent&) override
    {
        if (activeOsc == diffrakt::OscVA)
            showMenu();
    }

private:
    static float shape (int type, float ph, float pw)
    {
        switch (type)
        {
            case 0:  return std::sin (ph * juce::MathConstants<float>::twoPi);
            case 1:  return ph < 0.25f ? 4.0f * ph : (ph < 0.75f ? 2.0f - 4.0f * ph : 4.0f * ph - 4.0f);
            case 2:  return 2.0f * ph - 1.0f;
            default: return ph < pw ? 1.0f : -1.0f;
        }
    }

    // Visualizador 3D: cada linea representa un frame de la wavetable.
    // Solo lee los datos de audio; no modifica ni procesa el sonido.
    void drawWavetable3D (juce::Graphics& g, juce::Rectangle<float> area,
                          const wavetable::WavetableData& wt, float position,
                          int warpMode, float warpAmount, bool spectral, bool enabled)
    {
        constexpr int kRows = 34;
        constexpr int kPoints = 112;
        constexpr int N = wavetable::WavetableData::kSamples;

        const float depthX = juce::jmin (area.getWidth() * 0.075f, 22.0f);
        const float depthY = juce::jmin (area.getHeight() * 0.19f, 18.0f);
        const float left = area.getX() + 2.0f;
        const float top = area.getY() + 2.0f;
        const float width = juce::jmax (20.0f, area.getWidth() - depthX - 4.0f);
        const float height = juce::jmax (18.0f, area.getHeight() - depthY - 5.0f);
        const float amplitude = height * 0.30f;
        const float phase = static_cast<float> (juce::Time::getMillisecondCounterHiRes() * 0.00055);
        const float scan = std::fmod (phase, 1.0f);

        // Plano de referencia y rejilla en perspectiva.
        juce::Path floor;
        floor.startNewSubPath (left, top + height * 0.52f);
        floor.lineTo (left + width, top + height * 0.52f);
        floor.lineTo (left + width + depthX, top + height * 0.52f + depthY);
        floor.lineTo (left + depthX, top + height * 0.52f + depthY);
        floor.closeSubPath();
        g.setColour (juce::Colour (0xff263342).withAlpha (0.28f));
        g.strokePath (floor, juce::PathStrokeType (0.7f));

        for (int grid = 0; grid <= 4; ++grid)
        {
            const float x = left + width * (float) grid / 4.0f;
            juce::Path line;
            line.startNewSubPath (x, top + height * 0.52f);
            line.lineTo (x + depthX, top + height * 0.52f + depthY);
            g.setColour (juce::Colour (0xff607386).withAlpha (0.22f));
            g.strokePath (line, juce::PathStrokeType (0.55f));
        }

        const float framePosition = std::clamp (position, 0.0f, 1.0f)
                                    * (float) (wavetable::WavetableData::kFrames - 1);
        const int selectedFrame = juce::jlimit (0, wavetable::WavetableData::kFrames - 1,
                                                juce::roundToInt (framePosition));

        // Las lineas posteriores se dibujan primero para crear profundidad.
        for (int row = kRows - 1; row >= 0; --row)
        {
            const float z = (float) row / (float) (kRows - 1);
            const int frame = juce::jlimit (0, wavetable::WavetableData::kFrames - 1,
                                            juce::roundToInt (z * (float) (wavetable::WavetableData::kFrames - 1)));
            const float* samples = spectral ? wt.spectralFrame (frame, 0) : wt.frame (frame, 0);
            const float xOffset = depthX * z;
            const float yOffset = depthY * z;
            const float rowAlpha = (0.16f + 0.68f * (1.0f - z)) * (enabled ? 1.0f : 0.28f);
            const bool selected = (frame == selectedFrame);

            juce::Path wave;
            for (int i = 0; i <= kPoints; ++i)
            {
                const float p0 = (float) i / (float) kPoints;
                const float p = wavetable::WTOscillator::warpPhase (p0, warpMode, warpAmount);
                const float sampleIndex = p * (float) N;
                const int index0 = ((int) sampleIndex) & (N - 1);
                const int index1 = (index0 + 1) & (N - 1);
                const float fraction = sampleIndex - std::floor (sampleIndex);
                const float value = samples[index0] + (samples[index1] - samples[index0]) * fraction;

                // Leve ondulacion luminosa de la superficie, puramente visual.
                const float x = left + width * p0 + xOffset;
                const float y = top + height * 0.52f + yOffset - value * amplitude;
                if (i == 0) wave.startNewSubPath (x, y);
                else        wave.lineTo (x, y);
            }

            const float pulseDistance = std::abs (z - scan);
            const float pulseAlpha = std::max (0.0f, 1.0f - pulseDistance * 8.0f);
            const juce::Colour base (0xff35d5e4);
            g.setColour (base.withAlpha (juce::jlimit (0.0f, 1.0f, rowAlpha * (selected ? 1.0f : 0.52f)
                                                                       + pulseAlpha * 0.20f)));
            g.strokePath (wave, juce::PathStrokeType (selected ? 1.8f : 0.85f,
                                                       juce::PathStrokeType::curved,
                                                       juce::PathStrokeType::rounded));
        }

        // Una linea vertical recorre la superficie para dar sensacion de movimiento.
        const float scanX = left + width * scan;
        juce::Path scanLine;
        scanLine.startNewSubPath (scanX, top + height * 0.10f);
        scanLine.lineTo (scanX + depthX, top + height * 0.10f + depthY);
        g.setColour (juce::Colour (0xff8df7ff).withAlpha (enabled ? 0.55f : 0.16f));
        g.strokePath (scanLine, juce::PathStrokeType (1.0f));

        g.setColour (juce::Colour (0xff8b9aaa).withAlpha (0.72f));
        g.setFont (juce::Font (juce::FontOptions (8.5f)));
        g.drawText ("WT 3D", juce::Rectangle<int> ((int) left + 2, (int) top + 1, 44, 12),
                    juce::Justification::topLeft, false);
        g.drawText (juce::String (selectedFrame + 1) + " / " + juce::String (wavetable::WavetableData::kFrames),
                    juce::Rectangle<int> ((int) (left + width - 58.0f), (int) top + 1, 58, 12),
                    juce::Justification::topRight, false);
    }

    void showMenu()
    {
        if (waveRaw == nullptr)
            return;

        const int current = (int) waveRaw->load();
        juce::PopupMenu menu;
        menu.addItem (1, "SINE",     true, current == 0);
        menu.addItem (2, "TRIANGLE", true, current == 1);
        menu.addItem (3, "SAW",      true, current == 2);
        menu.addItem (4, "SQUARE",   true, current == 3);

        juce::Component::SafePointer<WaveformDisplay> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                            [safe] (int result)
        {
            if (safe == nullptr || result == 0)
                return;

            if (auto* param = safe->waveParam)
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost (param->convertTo0to1 ((float) (result - 1)));
                param->endChangeGesture();
            }
        });
    }

    void timerCallback() override
    {
        const int t    = (waveRaw != nullptr) ? (int) waveRaw->load() : 0;
        const float pw = (pwRaw != nullptr)   ? pwRaw->load() : 0.5f;
        const bool sy  = (syncRaw != nullptr) && (syncRaw->load() > 0.5f);
        const float fq = (freqRaw != nullptr) ? freqRaw->load() : 0.0f;
        const bool on  = (onRaw != nullptr)   && (onRaw->load (std::memory_order_relaxed) > 0.5f);

        const auto& disp = getWtDisp (activeLayer);
        const bool hasVoice = disp.activeVoices.load (std::memory_order_relaxed) > 0;
        const float wp = hasVoice ? disp.pos.load (std::memory_order_relaxed)
                                  : ((wtPosRaw != nullptr) ? wtPosRaw->load() : 0.0f);
        const float wa = hasVoice ? disp.warp.load (std::memory_order_relaxed)
                                  : ((wtWarpAmtRaw != nullptr) ? wtWarpAmtRaw->load() : 0.0f);
        const float wi = (wtInterpRaw != nullptr)   ? wtInterpRaw->load() : 1.0f;
        const int mm   = (wtMorphRaw != nullptr)    ? (int) wtMorphRaw->load() : 0;
        const int wm   = (wtWarpModeRaw != nullptr) ? (int) wtWarpModeRaw->load() : 0;
        const auto* wtPtr = (getWavetable)          ? getWavetable (activeLayer).get() : nullptr;

        if (t != lastType || pw != lastPw || sy != lastSync || fq != lastFreq
            || activeOsc != lastOsc || activeLayer != lastLayer || on != lastOn
            || std::abs (wp - lastWtPos) > 0.001f || wi != lastWtInterp
            || mm != lastWtMorph || wm != lastWtWarpMode || std::abs (wa - lastWtWarpAmt) > 0.001f
            || wtPtr != lastWtPtr)
        {
            lastType = t;
            lastPw = pw;
            lastSync = sy;
            lastFreq = fq;
            lastOsc = activeOsc;
            lastLayer = activeLayer;
            lastOn = on;
            lastWtPos = wp;
            lastWtInterp = wi;
            lastWtMorph = mm;
            lastWtWarpMode = wm;
            lastWtWarpAmt = wa;
            lastWtPtr = wtPtr;
            repaint();
        }

        // La superficie 3D tiene animacion propia aunque no cambien parametros.
        if (activeOsc == diffrakt::OscWT)
            repaint();
    }

    juce::AudioProcessorValueTreeState& apvts;
    std::function<const WtDisplayState& (int)> getWtDisp;
    std::function<std::shared_ptr<const wavetable::WavetableData> (int)> getWavetable;
    std::function<void (int, const juce::File&)> onFileDrop;

    int activeLayer = 0;
    int activeOsc = 0;

    std::atomic<float>* onRaw = nullptr;
    juce::RangedAudioParameter* waveParam = nullptr;
    std::atomic<float>* waveRaw = nullptr;
    std::atomic<float>* pwRaw = nullptr;
    std::atomic<float>* syncRaw = nullptr;
    std::atomic<float>* freqRaw = nullptr;

    std::atomic<float>* wtPosRaw = nullptr;
    std::atomic<float>* wtInterpRaw = nullptr;
    std::atomic<float>* wtMorphRaw = nullptr;
    std::atomic<float>* wtWarpModeRaw = nullptr;
    std::atomic<float>* wtWarpAmtRaw = nullptr;

    int lastType = -1, lastOsc = -1, lastLayer = -1;
    float lastPw = -1.0f, lastFreq = -1.0f;
    bool lastSync = false, lastOn = true;
    float lastWtPos = -1.0f, lastWtInterp = -1.0f, lastWtWarpAmt = -1.0f;
    int lastWtMorph = -1, lastWtWarpMode = -1;
    const wavetable::WavetableData* lastWtPtr = nullptr;
    bool dragHover = false;
};
