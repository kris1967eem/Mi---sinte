#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include "DiffraktParams.h"
#include "NoiseSamplerEngine.h"

// Visor del Sampler con controles integrados:
//   - Drag & Drop de WAV y MP3 (mono o estereo)
//   - Marcadores arrastrables de Sample Start (S), Loop Start (L1) y Loop End (L2)
//   - Barra superior integrada: FWD / BWD / P-P, LOOP, 1-SHOT
//   - Rejilla de tiempo / beats cuando WARP esta activo
//   - Cabezal de reproduccion en vivo
class SamplerWaveDisplay final : public juce::Component,
                                 public juce::FileDragAndDropTarget,
                                 private juce::Timer
{
public:
    SamplerWaveDisplay (juce::AudioProcessorValueTreeState& state,
                        const std::atomic<float>* playheadPtr,
                        std::function<std::shared_ptr<const SamplerData>()> dataGetterFn,
                        std::function<void (const juce::File&)> onDropFn)
        : apvts (state),
          playhead01 (playheadPtr),
          getSamplerData (std::move (dataGetterFn)),
          onFileDrop (std::move (onDropFn))
    {
        onRaw      = apvts.getRawParameterValue ("smp_on");
        startRaw   = apvts.getRawParameterValue ("smp_start");
        lStartRaw  = apvts.getRawParameterValue ("smp_lstart");
        lEndRaw    = apvts.getRawParameterValue ("smp_lend");
        dirRaw     = apvts.getRawParameterValue ("smp_dir");
        loopOnRaw  = apvts.getRawParameterValue ("smp_loop");
        warpOnRaw  = apvts.getRawParameterValue ("smp_warp");
        bpmSyncRaw = apvts.getRawParameterValue ("smp_sync");

        startParam  = apvts.getParameter ("smp_start");
        lStartParam = apvts.getParameter ("smp_lstart");
        lEndParam   = apvts.getParameter ("smp_lend");
        dirParam    = apvts.getParameter ("smp_dir");

        dirBtn.onClick = [this] { showDirMenu(); };
        addAndMakeVisible (dirBtn);

        loopBtn.setClickingTogglesState (true);
        addAndMakeVisible (loopBtn);
        loopAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "smp_loop", loopBtn);

        oneShotBtn.setClickingTogglesState (true);
        addAndMakeVisible (oneShotBtn);
        oneShotAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "smp_oneshot", oneShotBtn);

        startTimerHz (30);
    }

    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        if (files.isEmpty())
            return false;
        const auto ext = juce::File (files[0]).getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".mp3" || ext == ".aif" || ext == ".aiff" || ext == ".flac";
    }

    void fileDragEnter (const juce::StringArray&, int, int) override { dragHover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override             { dragHover = false; repaint(); }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        dragHover = false;
        if (! files.isEmpty() && onFileDrop)
            onFileDrop (juce::File (files[0]));
        repaint();
    }

    void resized() override
    {
        const float s = (float) getWidth() / 294.0f;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        dirBtn.setBounds     (S (126), S (4), S (50), S (16));
        loopBtn.setBounds    (S (180), S (4), S (44), S (16));
        oneShotBtn.setBounds (S (228), S (4), S (60), S (16));
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (juce::Colour (0xff0b0e16));
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (dragHover ? juce::Colour (0xff36d8e6) : juce::Colour (0xff2b466b));
        g.drawRoundedRectangle (bounds, 6.0f, dragHover ? 2.2f : 1.1f);

        const auto data    = getSamplerData ? getSamplerData() : nullptr;
        const bool isOn    = (onRaw != nullptr) && (onRaw->load (std::memory_order_relaxed) > 0.5f);
        const float s01    = (startRaw != nullptr)  ? startRaw->load() : 0.0f;
        const float ls     = (lStartRaw != nullptr) ? lStartRaw->load() : 0.0f;
        const float le     = (lEndRaw != nullptr)   ? lEndRaw->load() : 1.0f;
        const bool loop    = (loopOnRaw != nullptr) && (loopOnRaw->load() > 0.5f);
        const bool warpOn  = (warpOnRaw != nullptr) && (warpOnRaw->load (std::memory_order_relaxed) > 0.5f);

        // Nombre del sample arriba a la izquierda dentro del visor
        g.setColour (juce::Colours::white.withAlpha (data != nullptr ? 0.85f : 0.45f));
        g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
        const juce::String title = (data != nullptr) ? data->name : "DROP WAV / MP3";
        g.drawText (title, 8, 4, 114, 16, juce::Justification::centredLeft, true);

        const auto waveArea = getWaveArea();
        g.setColour (juce::Colour (0xff07090f));
        g.fillRoundedRectangle (waveArea, 4.0f);

        if (data == nullptr || data->numSamples < 8)
        {
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            g.setFont (juce::Font (juce::FontOptions (11.0f)));
            g.drawText ("Arrastra un archivo .WAV o .MP3 aqui", waveArea.toNearestInt(), juce::Justification::centred);
        }
        else
        {
            // Zona sombreada de Loop si esta activo
            if (loop)
            {
                const float lx0 = waveArea.getX() + ls * waveArea.getWidth();
                const float lx1 = waveArea.getX() + le * waveArea.getWidth();
                g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.12f));
                g.fillRect (lx0, waveArea.getY(), std::max (2.0f, lx1 - lx0), waveArea.getHeight());
            }

            // Rejilla de tiempo / beats cuando WARP esta activado
            if (warpOn)
            {
                const double lenSec = (data->lengthSec > 0.0)
                                        ? data->lengthSec
                                        : ((double) data->numSamples / std::max (1.0, data->sampleRate));

                g.setFont (juce::Font (juce::FontOptions (8.0f, juce::Font::bold)));

                if (data->detectedBeats >= 2)
                {
                    const int totalBeats = data->detectedBeats;
                    const int step = (totalBeats > 32) ? 4 : ((totalBeats > 16) ? 2 : 1);

                    for (int b = 0; b <= totalBeats; ++b)
                    {
                        const float gx = waveArea.getX() + ((float) b / (float) totalBeats) * waveArea.getWidth();
                        const bool isBar = (b % 4 == 0);
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (isBar ? 0.34f : 0.14f));
                        g.drawVerticalLine (juce::roundToInt (gx), waveArea.getY(), waveArea.getBottom());

                        if (b > 0 && b < totalBeats && (b % step == 0))
                        {
                            g.setColour (juce::Colour (0xff36d8e6).withAlpha (isBar ? 0.85f : 0.55f));
                            g.drawText (juce::String (b + 1), juce::roundToInt (gx + 2.0f),
                                        juce::roundToInt (waveArea.getY() + 1.0f), 20, 10, juce::Justification::left);
                        }
                    }
                }
                else
                {
                    static constexpr double kSteps[] = { 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0 };
                    double dt = 1.0;
                    for (double cand : kSteps)
                    {
                        dt = cand;
                        if (lenSec / cand <= 12.0)
                            break;
                    }

                    for (double t = dt; t < lenSec - dt * 0.15; t += dt)
                    {
                        const float gx = waveArea.getX() + (float) (t / lenSec) * waveArea.getWidth();
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.20f));
                        g.drawVerticalLine (juce::roundToInt (gx), waveArea.getY(), waveArea.getBottom());

                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.65f));
                        const juce::String lbl = (dt < 1.0) ? (juce::String (t, 2) + "s") : (juce::String (t, 1) + "s");
                        g.drawText (lbl, juce::roundToInt (gx + 2.0f),
                                    juce::roundToInt (waveArea.getY() + 1.0f), 32, 10, juce::Justification::left);
                    }
                }
            }

            // Forma de onda desde picos precalculados
            const float cy = waveArea.getCentreY();
            const float halfH = waveArea.getHeight() * 0.46f;
            const auto col = juce::Colour (0xfff2ba49).withAlpha (isOn ? 0.90f : 0.30f);
            g.setColour (col);

            const float bw = waveArea.getWidth() / (float) SamplerData::kPeakBuckets;
            for (int b = 0; b < SamplerData::kPeakBuckets; ++b)
            {
                const float x = waveArea.getX() + (float) b * bw;
                const float yTop = cy - data->peaksMax[(size_t) b] * halfH;
                const float yBot = cy - data->peaksMin[(size_t) b] * halfH;
                g.drawVerticalLine (juce::roundToInt (x), yTop, std::max (yTop + 1.0f, yBot));
            }

            // Marcador Start (verde/ambar)
            const float sx = waveArea.getX() + s01 * waveArea.getWidth();
            g.setColour (juce::Colour (0xff89eb36));
            g.drawVerticalLine (juce::roundToInt (sx), waveArea.getY(), waveArea.getBottom());
            g.fillRoundedRectangle (sx - 5.0f, waveArea.getY(), 10.0f, 11.0f, 2.0f);
            g.setColour (juce::Colour (0xff0d1806));
            g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::bold)));
            g.drawText ("S", juce::roundToInt (sx - 5.0f), juce::roundToInt (waveArea.getY()), 10, 11, juce::Justification::centred);

            // Marcadores Loop Start / Loop End (cian)
            if (loop)
            {
                auto drawLoopMarker = [&] (float norm, const char* tag)
                {
                    const float lx = waveArea.getX() + norm * waveArea.getWidth();
                    g.setColour (juce::Colour (0xff36d8e6));
                    g.drawVerticalLine (juce::roundToInt (lx), waveArea.getY(), waveArea.getBottom());
                    g.fillRoundedRectangle (lx - 6.0f, waveArea.getBottom() - 11.0f, 12.0f, 11.0f, 2.0f);
                    g.setColour (juce::Colour (0xff071418));
                    g.drawText (tag, juce::roundToInt (lx - 6.0f), juce::roundToInt (waveArea.getBottom() - 11.0f), 12, 11, juce::Justification::centred);
                };
                drawLoopMarker (ls, "L1");
                drawLoopMarker (le, "L2");
            }

            // Playhead en vivo
            if (playhead01 != nullptr)
            {
                const float ph = playhead01->load (std::memory_order_relaxed);
                if (ph >= 0.0f && ph <= 1.0f)
                {
                    const float px = waveArea.getX() + ph * waveArea.getWidth();
                    g.setColour (juce::Colours::white.withAlpha (0.9f));
                    g.drawVerticalLine (juce::roundToInt (px), waveArea.getY(), waveArea.getBottom());
                }
            }
        }

        if (dragHover)
        {
            g.setColour (juce::Colour (0xff0b0e16).withAlpha (0.85f));
            g.fillRoundedRectangle (bounds.reduced (2.0f), 5.0f);
            g.setColour (juce::Colour (0xff36d8e6));
            g.setFont (juce::Font (juce::FontOptions (12.5f, juce::Font::bold)));
            g.drawText ("DROP WAV / MP3", bounds.toNearestInt(), juce::Justification::centred);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto waveArea = getWaveArea();
        if (! waveArea.contains (e.position))
            return;

        const float x = e.position.x;
        const float sx  = waveArea.getX() + (startRaw != nullptr ? startRaw->load() : 0.0f) * waveArea.getWidth();
        const float l1x = waveArea.getX() + (lStartRaw != nullptr ? lStartRaw->load() : 0.0f) * waveArea.getWidth();
        const float l2x = waveArea.getX() + (lEndRaw != nullptr ? lEndRaw->load() : 1.0f) * waveArea.getWidth();
        const bool loop = (loopOnRaw != nullptr) && (loopOnRaw->load() > 0.5f);

        dragTarget = DragTarget::Start;
        float bestDist = std::abs (x - sx);

        if (loop)
        {
            const float d1 = std::abs (x - l1x);
            const float d2 = std::abs (x - l2x);
            if (d1 <= bestDist) { bestDist = d1; dragTarget = DragTarget::LoopStart; }
            if (d2 <= bestDist) { bestDist = d2; dragTarget = DragTarget::LoopEnd; }
        }

        if (auto* p = activeDragParam())
            p->beginChangeGesture();

        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragTarget == DragTarget::None)
            return;

        const auto waveArea = getWaveArea();
        float norm = std::clamp ((e.position.x - waveArea.getX()) / std::max (1.0f, waveArea.getWidth()), 0.0f, 1.0f);

        if (dragTarget == DragTarget::Start)
            norm = std::min (norm, 0.98f);
        else if (dragTarget == DragTarget::LoopStart && lEndRaw != nullptr)
            norm = std::min (norm, lEndRaw->load() - 0.02f);
        else if (dragTarget == DragTarget::LoopEnd && lStartRaw != nullptr)
            norm = std::max (norm, lStartRaw->load() + 0.02f);

        if (auto* p = activeDragParam())
            p->setValueNotifyingHost (p->convertTo0to1 (norm));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (auto* p = activeDragParam())
            p->endChangeGesture();
        dragTarget = DragTarget::None;
    }

private:
    enum class DragTarget { None, Start, LoopStart, LoopEnd };

    juce::Rectangle<float> getWaveArea() const noexcept
    {
        return getLocalBounds().toFloat().reduced (6.0f, 4.0f).withTrimmedTop (20.0f);
    }

    juce::RangedAudioParameter* activeDragParam() const noexcept
    {
        switch (dragTarget)
        {
            case DragTarget::Start:     return startParam;
            case DragTarget::LoopStart: return lStartParam;
            case DragTarget::LoopEnd:   return lEndParam;
            default:                    return nullptr;
        }
    }

    void showDirMenu()
    {
        const int cur = (dirRaw != nullptr) ? (int) dirRaw->load() : 0;
        juce::PopupMenu menu;
        menu.addItem (1, "FORWARD",   true, cur == 0);
        menu.addItem (2, "BACKWARD",  true, cur == 1);
        menu.addItem (3, "PING-PONG", true, cur == 2);

        juce::Component::SafePointer<SamplerWaveDisplay> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&dirBtn),
                            [safe] (int res)
        {
            if (safe == nullptr || res <= 0 || safe->dirParam == nullptr)
                return;
            safe->dirParam->beginChangeGesture();
            safe->dirParam->setValueNotifyingHost (safe->dirParam->convertTo0to1 ((float) (res - 1)));
            safe->dirParam->endChangeGesture();
        });
    }

    void timerCallback() override
    {
        const int dir = (dirRaw != nullptr) ? (int) dirRaw->load() : 0;
        if (dir != lastDir)
        {
            lastDir = dir;
            static const char* dirShort[] = { "FWD", "BWD", "P-P" };
            dirBtn.setButtonText (dirShort[juce::jlimit (0, 2, dir)]);
        }

        const float ph = (playhead01 != nullptr) ? playhead01->load (std::memory_order_relaxed) : -1.0f;
        const float s  = (startRaw != nullptr) ? startRaw->load() : 0.0f;
        const float ls = (lStartRaw != nullptr) ? lStartRaw->load() : 0.0f;
        const float le = (lEndRaw != nullptr) ? lEndRaw->load() : 1.0f;
        const bool lo  = (loopOnRaw != nullptr) && (loopOnRaw->load() > 0.5f);
        const bool on  = (onRaw != nullptr) && (onRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool wp  = (warpOnRaw != nullptr) && (warpOnRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool sy  = (bpmSyncRaw != nullptr) && (bpmSyncRaw->load (std::memory_order_relaxed) > 0.5f);
        const auto* dp = getSamplerData ? getSamplerData().get() : nullptr;

        if (std::abs (ph - lastPh) > 0.002f || s != lastS || ls != lastLs || le != lastLe
            || lo != lastLoop || on != lastOn || wp != lastWarp || sy != lastSync || dp != lastDataPtr)
        {
            lastPh = ph;
            lastS = s;
            lastLs = ls;
            lastLe = le;
            lastLoop = lo;
            lastOn = on;
            lastWarp = wp;
            lastSync = sy;
            lastDataPtr = dp;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    const std::atomic<float>* playhead01 = nullptr;
    std::function<std::shared_ptr<const SamplerData>()> getSamplerData;
    std::function<void (const juce::File&)> onFileDrop;

    FlatPillButton dirBtn  { "FWD",  juce::Colour (0xfff2ba49), juce::Colour (0xff1a1206) };
    FlatPillButton loopBtn { "LOOP", juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    RoundLedButton oneShotBtn { "1-SHOT" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> loopAttach, oneShotAttach;

    std::atomic<float>* onRaw = nullptr;
    std::atomic<float>* startRaw = nullptr;
    std::atomic<float>* lStartRaw = nullptr;
    std::atomic<float>* lEndRaw = nullptr;
    std::atomic<float>* dirRaw = nullptr;
    std::atomic<float>* loopOnRaw = nullptr;
    std::atomic<float>* warpOnRaw = nullptr;
    std::atomic<float>* bpmSyncRaw = nullptr;

    juce::RangedAudioParameter* startParam = nullptr;
    juce::RangedAudioParameter* lStartParam = nullptr;
    juce::RangedAudioParameter* lEndParam = nullptr;
    juce::RangedAudioParameter* dirParam = nullptr;

    DragTarget dragTarget = DragTarget::None;
    bool dragHover = false;

    int lastDir = -1;
    float lastPh = -1.0f, lastS = -1.0f, lastLs = -1.0f, lastLe = -1.0f;
    bool lastLoop = false, lastOn = false, lastWarp = false, lastSync = false;
    const SamplerData* lastDataPtr = nullptr;
};
