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
            const float wAmt  = hasVoice ? std::clamp (disp.warp.load (std::memory_order_relaxed), 0.0f, 1.0f)
                                         : ((wtWarpAmtRaw != nullptr) ? wtWarpAmtRaw->load() : 0.0f);

            const float interp  = (wtInterpRaw != nullptr)   ? std::clamp (wtInterpRaw->load(), 0.0f, 1.0f) : 1.0f;
            const bool spectral = (wtMorphRaw != nullptr)    ? (wtMorphRaw->load() > 0.5f) : false;
            const int wMode     = (wtWarpModeRaw != nullptr) ? (int) wtWarpModeRaw->load() : 0;

            const float fpos = pos01 * static_cast<float> (wavetable::WavetableData::kFrames - 1);
            const int f0 = std::min (static_cast<int> (fpos), wavetable::WavetableData::kFrames - 1);
            const int f1 = std::min (f0 + 1, wavetable::WavetableData::kFrames - 1);
            const float rawFrac = fpos - static_cast<float> (f0);

            float frac = 0.0f;
            if (interp > 0.001f)
            {
                if (interp < 0.5f)
                {
                    const float width = std::max (0.02f, interp * 2.0f);
                    frac = std::clamp ((rawFrac - 0.5f) / width + 0.5f, 0.0f, 1.0f);
                }
                else
                {
                    const float s = (interp - 0.5f) * 2.0f;
                    const float smooth = rawFrac * rawFrac * (3.0f - 2.0f * rawFrac);
                    frac = rawFrac + (smooth - rawFrac) * s;
                }
            }

            const float* d0 = spectral ? wt->spectralFrame (f0, 0) : wt->frame (f0, 0);
            const float* d1 = spectral ? wt->spectralFrame (f1, 0) : wt->frame (f1, 0);
            constexpr int N = wavetable::WavetableData::kSamples;

            for (int i = 0; i <= steps; ++i)
            {
                const float ph0 = juce::jmin (static_cast<float> (i) / static_cast<float> (steps), 0.99999f);
                const float ph = wavetable::WTOscillator::warpPhase (ph0, wMode, wAmt);

                const float idxF = ph * static_cast<float> (N);
                const int i0 = static_cast<int> (idxF) & (N - 1);
                const int i1 = (i0 + 1) & (N - 1);
                const float t = idxF - std::floor (idxF);

                const float s0 = d0[i0] + (d0[i1] - d0[i0]) * t;
                const float s1 = d1[i0] + (d1[i1] - d1[i0]) * t;
                const float s = std::clamp (s0 + (s1 - s0) * frac, -1.2f, 1.2f);

                const float x = area.getX() + area.getWidth() * (static_cast<float> (i) / static_cast<float> (steps));
                const float y = cy - s * amp;

                if (i == 0) p.startNewSubPath (x, y);
                else        p.lineTo (x, y);
            }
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
