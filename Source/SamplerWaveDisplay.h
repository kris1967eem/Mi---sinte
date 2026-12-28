#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include "DiffraktParams.h"
#include "NoiseSamplerEngine.h"

// Visor compacto del Sampler:
//   - Drag & Drop de WAV / MP3 / AIFF / FLAC
//   - Marcadores S / L1 / L2 en modo clasico
//   - Modo SLICER:
//       * Clic normal sobre una slice = seleccionar + audicionar (incluso con el DAW parado)
//       * Arrastrar divisor = mover (Shift desactiva snap a cruce por cero)
//       * Doble clic = añadir corte (conservando Tune y Pan por slice)
//       * Clic derecho = borrar divisor o menu rapido (Audition, Reset, Copy to All, Auto)
class SamplerWaveDisplay final : public juce::Component,
                                 public juce::FileDragAndDropTarget,
                                 private juce::Timer
{
public:
    SamplerWaveDisplay (juce::AudioProcessorValueTreeState& state,
                        const std::atomic<float>* playheadPtr,
                        const std::atomic<int>* activeSlicePtr,
                        const SliceSlot* sliceSlotPtr,
                        std::function<std::shared_ptr<const SamplerData>()> dataGetterFn,
                        std::function<void (const juce::File&)> onDropFn,
                        std::function<void (const SliceTable&, bool syncCount)> onSlicesChangedFn,
                        std::function<void()> onAutoResliceFn)
        : apvts (state),
          playhead01 (playheadPtr),
          activeSliceIdxPtr (activeSlicePtr),
          sliceSlot (sliceSlotPtr),
          getSamplerData (std::move (dataGetterFn)),
          onFileDrop (std::move (onDropFn)),
          onSlicesChanged (std::move (onSlicesChangedFn)),
          onAutoReslice (std::move (onAutoResliceFn))
    {
        onRaw          = apvts.getRawParameterValue ("smp_on");
        startRaw       = apvts.getRawParameterValue ("smp_start");
        lStartRaw      = apvts.getRawParameterValue ("smp_lstart");
        lEndRaw        = apvts.getRawParameterValue ("smp_lend");
        dirRaw         = apvts.getRawParameterValue ("smp_dir");
        loopOnRaw      = apvts.getRawParameterValue ("smp_loop");
        warpOnRaw      = apvts.getRawParameterValue ("smp_warp");
        bpmSyncRaw     = apvts.getRawParameterValue ("smp_sync");
        slicerOnRaw    = apvts.getRawParameterValue ("smp_slicer");
        slicerModeRaw  = apvts.getRawParameterValue ("smp_sl_mode");
        slicerBaseRaw  = apvts.getRawParameterValue ("smp_sl_base");
        slicerCountRaw = apvts.getRawParameterValue ("smp_sl_count");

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

        const auto data      = getSamplerData ? getSamplerData() : nullptr;
        const bool isOn      = (onRaw != nullptr) && (onRaw->load (std::memory_order_relaxed) > 0.5f);
        const float s01      = (startRaw != nullptr)  ? startRaw->load() : 0.0f;
        const float ls       = (lStartRaw != nullptr) ? lStartRaw->load() : 0.0f;
        const float le       = (lEndRaw != nullptr)   ? lEndRaw->load() : 1.0f;
        const bool loop      = (loopOnRaw != nullptr) && (loopOnRaw->load() > 0.5f);
        const bool warpOn    = (warpOnRaw != nullptr) && (warpOnRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool slicerOn  = isSlicerActive();
        const int sliceMode  = (slicerModeRaw != nullptr) ? (int) slicerModeRaw->load (std::memory_order_relaxed) : 0;
        const int sliceBase  = (slicerBaseRaw != nullptr) ? juce::roundToInt (slicerBaseRaw->load (std::memory_order_relaxed)) : 60;
        const int actSlice   = (activeSliceIdxPtr != nullptr) ? activeSliceIdxPtr->load (std::memory_order_relaxed) : -1;
        const int selSlice   = (sliceSlot != nullptr) ? sliceSlot->selectedSlice.load (std::memory_order_relaxed) : -1;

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
            g.drawText ("Drop a .WAV or .MP3 file here", waveArea.toNearestInt(), juce::Justification::centred);
        }
        else
        {
            SliceTable slices;
            const bool hasSlices = slicerOn && getCurrentSliceTable (slices);

            if (hasSlices)
            {
                for (int i = 0; i < slices.count; ++i)
                {
                    const float x0 = waveArea.getX() + slices.markers[(size_t) i] * waveArea.getWidth();
                    const float x1 = waveArea.getX() + slices.markers[(size_t) (i + 1)] * waveArea.getWidth();
                    const float w  = std::max (1.0f, x1 - x0);

                    if (i == actSlice)
                    {
                        g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.26f));
                        g.fillRect (x0, waveArea.getY(), w, waveArea.getHeight());
                        g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.90f));
                        g.fillRect (x0, waveArea.getY(), w, 2.5f);
                    }
                    else if (i == selSlice)
                    {
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.12f));
                        g.fillRect (x0, waveArea.getY(), w, waveArea.getHeight());
                    }
                    else
                    {
                        const auto shade = (i % 2 == 0) ? juce::Colour (0xff36d8e6).withAlpha (0.04f)
                                                        : juce::Colour (0xfff2ba49).withAlpha (0.025f);
                        g.setColour (shade);
                        g.fillRect (x0, waveArea.getY(), w, waveArea.getHeight());
                    }

                    if (i == selSlice)
                    {
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.85f));
                        g.drawRect (x0, waveArea.getY(), w, waveArea.getHeight(), 1.2f);
                    }
                }
            }
            else if (loop)
            {
                const float lx0 = waveArea.getX() + ls * waveArea.getWidth();
                const float lx1 = waveArea.getX() + le * waveArea.getWidth();
                g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.12f));
                g.fillRect (lx0, waveArea.getY(), std::max (2.0f, lx1 - lx0), waveArea.getHeight());
            }

            if (warpOn && ! slicerOn)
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

            if (hasSlices)
            {
                g.setFont (juce::Font (juce::FontOptions (7.8f, juce::Font::bold)));
                for (int i = 0; i < slices.count; ++i)
                {
                    const float x0 = waveArea.getX() + slices.markers[(size_t) i] * waveArea.getWidth();
                    const float x1 = waveArea.getX() + slices.markers[(size_t) (i + 1)] * waveArea.getWidth();
                    const float w  = x1 - x0;

                    if (i > 0)
                    {
                        const bool highlighted = (i == hoveredDivider || i == draggingDivider);
                        g.setColour (highlighted ? juce::Colour (0xff36d8e6)
                                                 : juce::Colour (0xff36d8e6).withAlpha (0.62f));
                        const float lw = highlighted ? 2.2f : 1.1f;
                        g.fillRect (x0 - lw * 0.5f, waveArea.getY(), lw, waveArea.getHeight());

                        g.fillRoundedRectangle (x0 - (highlighted ? 4.0f : 2.5f), waveArea.getY(),
                                                highlighted ? 8.0f : 5.0f, 5.0f, 1.5f);
                    }

                    if (w >= 17.0f)
                    {
                        juce::String tag;
                        if (sliceMode == 1)
                        {
                            const int mappedMidi = sliceBase + i;
                            tag = (mappedMidi <= 127) ? slicer::noteNameFromMidi (mappedMidi) : "--";
                        }
                        else
                        {
                            tag = "#" + juce::String (i + 1);
                        }

                        g.setColour (i == actSlice ? juce::Colour (0xfffff2c6)
                                                   : (i == selSlice ? juce::Colour (0xff36d8e6)
                                                                    : juce::Colours::white.withAlpha (0.72f)));
                        g.drawText (tag, juce::roundToInt (x0 + 2.0f),
                                    juce::roundToInt (waveArea.getY() + 3.0f),
                                    juce::roundToInt (w - 3.0f), 10,
                                    juce::Justification::centredLeft, false);
                    }

                    // Micro-badge de TUNE/PAN si esta slice fue modificada
                    if (w >= 20.0f)
                    {
                        const auto& meta = slices.meta[(size_t) i];
                        const bool hasTune = (std::abs (meta.tuneSemis) >= 0.05f);
                        const bool hasPan  = (std::abs (meta.pan) >= 0.02f);
                        if (hasTune || hasPan)
                        {
                            juce::String badge;
                            if (hasTune) badge << slicer::formatTuneShort (meta.tuneSemis);
                            if (hasTune && hasPan && w >= 42.0f) badge << " ";
                            if (hasPan && (! hasTune || w >= 42.0f)) badge << slicer::formatPanLabel (meta.pan);

                            g.setColour (hasTune ? juce::Colour (0xfff2ba49) : juce::Colour (0xff36d8e6));
                            g.drawText (badge, juce::roundToInt (x0 + 2.0f),
                                        juce::roundToInt (waveArea.getBottom() - 12.0f),
                                        juce::roundToInt (w - 3.0f), 10,
                                        juce::Justification::centredLeft, false);
                        }
                    }
                }
            }
            else
            {
                const float sx = waveArea.getX() + s01 * waveArea.getWidth();
                g.setColour (juce::Colour (0xff89eb36));
                g.drawVerticalLine (juce::roundToInt (sx), waveArea.getY(), waveArea.getBottom());
                g.fillRoundedRectangle (sx - 5.0f, waveArea.getY(), 10.0f, 11.0f, 2.0f);
                g.setColour (juce::Colour (0xff0d1806));
                g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::bold)));
                g.drawText ("S", juce::roundToInt (sx - 5.0f), juce::roundToInt (waveArea.getY()), 10, 11, juce::Justification::centred);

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
            }

            if (playhead01 != nullptr)
            {
                const float ph = playhead01->load (std::memory_order_relaxed);
                if (ph >= 0.0f && ph <= 1.0f)
                {
                    const float px = waveArea.getX() + ph * waveArea.getWidth();
                    g.setColour (juce::Colours::white.withAlpha (0.92f));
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

    void mouseMove (const juce::MouseEvent& e) override
    {
        if (! isSlicerActive())
        {
            if (hoveredDivider != -1)
            {
                hoveredDivider = -1;
                setMouseCursor (juce::MouseCursor::NormalCursor);
                repaint();
            }
            return;
        }

        const auto waveArea = getWaveArea();
        const int hit = waveArea.contains (e.position) ? findNearestDivider (e.position.x, waveArea, 6.5f) : -1;
        if (hit != hoveredDivider)
        {
            hoveredDivider = hit;
            setMouseCursor (hit > 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (hoveredDivider != -1 && draggingDivider == -1)
        {
            hoveredDivider = -1;
            setMouseCursor (juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto waveArea = getWaveArea();
        if (! waveArea.contains (e.position))
            return;

        if (isSlicerActive())
        {
            const auto data = getSamplerData ? getSamplerData() : nullptr;
            if (data == nullptr || data->numSamples < 8)
                return;

            const float norm = std::clamp ((e.position.x - waveArea.getX()) / std::max (1.0f, waveArea.getWidth()), 0.0f, 1.0f);

            if (e.mods.isPopupMenu())
            {
                const int nearDiv = findNearestDivider (e.position.x, waveArea, 8.5f);
                if (nearDiv > 0)
                    deleteDividerAt (nearDiv);
                else
                    showSliceContextMenu (norm, findSliceAt (norm), e.getScreenPosition());
                return;
            }

            // Clic izquierdo cerca de un divisor: arrastrar divisor
            const int hit = findNearestDivider (e.position.x, waveArea, 7.5f);
            if (hit > 0 && getCurrentSliceTable (dragTable))
            {
                draggingDivider = hit;
                hoveredDivider = hit;
                setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
                mouseDrag (e);
                return;
            }

            // Clic normal dentro de una slice: seleccionar + audicionar inmediatamente
            const int sliceIdx = findSliceAt (norm);
            if (sliceIdx >= 0 && sliceSlot != nullptr)
            {
                sliceSlot->selectedSlice.store (sliceIdx, std::memory_order_relaxed);
                sliceSlot->audition.trigger (sliceIdx, 0.92f);
                repaint();
            }
            return;
        }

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
        if (draggingDivider > 0)
        {
            const auto waveArea = getWaveArea();
            float norm = std::clamp ((e.position.x - waveArea.getX()) / std::max (1.0f, waveArea.getWidth()), 0.0f, 1.0f);
            const auto data = getSamplerData ? getSamplerData() : nullptr;
            const float minGap = slicer::minGapNormalized (data.get(), dragTable.count);
            const float minM = dragTable.markers[(size_t) (draggingDivider - 1)] + minGap;
            const float maxM = dragTable.markers[(size_t) (draggingDivider + 1)] - minGap;

            if (minM <= maxM)
            {
                const bool useSnap = (sliceSlot != nullptr) && sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed)
                                     && ! e.mods.isShiftDown();
                if (useSnap)
                    norm = slicer::snapNormalizedToZeroCrossing (data.get(), norm, minM, maxM, 2.5, 2.5);
                else
                    norm = std::clamp (norm, minM, maxM);

                if (std::abs (norm - dragTable.markers[(size_t) draggingDivider]) > 1.0e-5f)
                {
                    dragTable.markers[(size_t) draggingDivider] = norm;
                    dragTable.isCustom = true;
                    if (onSlicesChanged)
                        onSlicesChanged (dragTable, false);
                    repaint();
                }
            }
            return;
        }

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
        if (draggingDivider > 0)
        {
            if (onSlicesChanged)
                onSlicesChanged (dragTable, false);
            draggingDivider = -1;
            repaint();
            return;
        }

        if (auto* p = activeDragParam())
            p->endChangeGesture();
        dragTarget = DragTarget::None;
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! isSlicerActive() || e.mods.isPopupMenu())
            return;

        const auto waveArea = getWaveArea();
        if (! waveArea.contains (e.position))
            return;

        const float norm = std::clamp ((e.position.x - waveArea.getX()) / std::max (1.0f, waveArea.getWidth()), 0.0f, 1.0f);
        addDividerAt (norm, ! e.mods.isShiftDown());
    }

private:
    enum class DragTarget { None, Start, LoopStart, LoopEnd };

    bool isSlicerActive() const noexcept
    {
        return (slicerOnRaw != nullptr) && (slicerOnRaw->load (std::memory_order_relaxed) > 0.5f);
    }

    bool getCurrentSliceTable (SliceTable& out) const noexcept
    {
        if (sliceSlot == nullptr)
            return false;
        return sliceSlot->copyCurrent (out);
    }

    int findSliceAt (float norm) const noexcept
    {
        SliceTable slices;
        if (! getCurrentSliceTable (slices))
            return -1;
        for (int i = 0; i < slices.count; ++i)
        {
            if (norm >= slices.markers[(size_t) i] && norm <= slices.markers[(size_t) (i + 1)])
                return i;
        }
        return slices.count - 1;
    }

    int findNearestDivider (float x, const juce::Rectangle<float>& waveArea, float maxPx) const noexcept
    {
        SliceTable slices;
        if (! getCurrentSliceTable (slices))
            return -1;

        int bestIdx = -1;
        float bestDist = maxPx;
        for (int i = 1; i < slices.count; ++i)
        {
            const float mx = waveArea.getX() + slices.markers[(size_t) i] * waveArea.getWidth();
            const float d = std::abs (x - mx);
            if (d <= bestDist)
            {
                bestDist = d;
                bestIdx = i;
            }
        }
        return bestIdx;
    }

    void addDividerAt (float norm, bool snap)
    {
        SliceTable slices;
        if (! getCurrentSliceTable (slices) || slices.count >= SliceTable::kMaxSlices)
            return;

        const auto data = getSamplerData ? getSamplerData() : nullptr;
        const float minGap = slicer::minGapNormalized (data.get(), slices.count + 1);
        float target = norm;
        if (snap && sliceSlot != nullptr && sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed))
            target = slicer::snapNormalizedToZeroCrossing (data.get(), norm, minGap, 1.0f - minGap, 3.0, 2.0);

        SliceTable next;
        if (! slicer::insertDividerKeepMeta (slices, target, minGap, next))
            return;

        if (onSlicesChanged)
            onSlicesChanged (next, true);
        repaint();
    }

    void deleteDividerAt (int dividerIdx)
    {
        SliceTable slices;
        if (! getCurrentSliceTable (slices))
            return;

        SliceTable next;
        if (! slicer::deleteDividerKeepMeta (slices, dividerIdx, next))
            return;

        hoveredDivider = -1;
        if (onSlicesChanged)
            onSlicesChanged (next, true);
        repaint();
    }

    void showSliceContextMenu (float norm, int sliceIdx, juce::Point<int> screenPos)
    {
        SliceTable slices;
        const bool ok = getCurrentSliceTable (slices);
        const bool canAdd = ok && slices.count < SliceTable::kMaxSlices;
        const bool validSlice = ok && sliceIdx >= 0 && sliceIdx < slices.count;

        juce::PopupMenu menu;
        menu.addItem (1, "Audition Slice", validSlice);
        menu.addItem (2, "Add slice here", canAdd);
        menu.addSeparator();
        menu.addItem (3, "Reset Slice Tune & Pan", validSlice);
        menu.addItem (4, "Copy Tune & Pan to All Slices", validSlice);
        menu.addItem (5, "Reset All Slices Tune & Pan", ok && slices.hasCustomMeta());
        menu.addSeparator();
        menu.addItem (6, "Auto-detect slices", ok);

        juce::Component::SafePointer<SamplerWaveDisplay> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea ({ screenPos.x, screenPos.y, 1, 1 }),
                            [safe, norm, sliceIdx] (int res)
        {
            if (safe == nullptr)
                return;
            if (res == 1 && safe->sliceSlot != nullptr && sliceIdx >= 0)
            {
                safe->sliceSlot->selectedSlice.store (sliceIdx, std::memory_order_relaxed);
                safe->sliceSlot->audition.trigger (sliceIdx, 0.92f);
                safe->repaint();
            }
            else if (res == 2)
            {
                safe->addDividerAt (norm, true);
            }
            else if (res == 3 && safe->onSlicesChanged)
            {
                SliceTable cur;
                if (safe->getCurrentSliceTable (cur) && sliceIdx >= 0 && sliceIdx < cur.count)
                {
                    cur.meta[(size_t) sliceIdx] = {};
                    safe->onSlicesChanged (cur, false);
                    safe->repaint();
                }
            }
            else if (res == 4 && safe->onSlicesChanged)
            {
                SliceTable cur;
                if (safe->getCurrentSliceTable (cur) && sliceIdx >= 0 && sliceIdx < cur.count)
                {
                    const auto src = cur.meta[(size_t) sliceIdx];
                    for (int i = 0; i < cur.count; ++i)
                        cur.meta[(size_t) i] = src;
                    safe->onSlicesChanged (cur, false);
                    safe->repaint();
                }
            }
            else if (res == 5 && safe->onSlicesChanged)
            {
                SliceTable cur;
                if (safe->getCurrentSliceTable (cur))
                {
                    cur.resetAllMeta();
                    safe->onSlicesChanged (cur, false);
                    safe->repaint();
                }
            }
            else if (res == 6 && safe->onAutoReslice)
            {
                safe->onAutoReslice();
            }
        });
    }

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
        const bool sl  = isSlicerActive();
        const int slM  = (slicerModeRaw != nullptr) ? (int) slicerModeRaw->load (std::memory_order_relaxed) : 0;
        const int slB  = (slicerBaseRaw != nullptr) ? juce::roundToInt (slicerBaseRaw->load (std::memory_order_relaxed)) : 60;
        const int slA  = (activeSliceIdxPtr != nullptr) ? activeSliceIdxPtr->load (std::memory_order_relaxed) : -1;
        const int slS  = (sliceSlot != nullptr) ? sliceSlot->selectedSlice.load (std::memory_order_relaxed) : -1;
        const auto* dp = getSamplerData ? getSamplerData().get() : nullptr;
        const auto* sp = (sliceSlot != nullptr) ? sliceSlot->load() : nullptr;

        if (std::abs (ph - lastPh) > 0.002f || s != lastS || ls != lastLs || le != lastLe
            || lo != lastLoop || on != lastOn || wp != lastWarp || sy != lastSync
            || sl != lastSlicer || slM != lastSlMode || slB != lastSlBase
            || slA != lastActSlice || slS != lastSelSlice
            || dp != lastDataPtr || sp != lastSlicePtr)
        {
            lastPh = ph;
            lastS = s;
            lastLs = ls;
            lastLe = le;
            lastLoop = lo;
            lastOn = on;
            lastWarp = wp;
            lastSync = sy;
            lastSlicer = sl;
            lastSlMode = slM;
            lastSlBase = slB;
            lastActSlice = slA;
            lastSelSlice = slS;
            lastDataPtr = dp;
            lastSlicePtr = sp;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    const std::atomic<float>* playhead01 = nullptr;
    const std::atomic<int>* activeSliceIdxPtr = nullptr;
    const SliceSlot* sliceSlot = nullptr;
    std::function<std::shared_ptr<const SamplerData>()> getSamplerData;
    std::function<void (const juce::File&)> onFileDrop;
    std::function<void (const SliceTable&, bool)> onSlicesChanged;
    std::function<void()> onAutoReslice;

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
    std::atomic<float>* slicerOnRaw = nullptr;
    std::atomic<float>* slicerModeRaw = nullptr;
    std::atomic<float>* slicerBaseRaw = nullptr;
    std::atomic<float>* slicerCountRaw = nullptr;

    juce::RangedAudioParameter* startParam = nullptr;
    juce::RangedAudioParameter* lStartParam = nullptr;
    juce::RangedAudioParameter* lEndParam = nullptr;
    juce::RangedAudioParameter* dirParam = nullptr;

    DragTarget dragTarget = DragTarget::None;
    bool dragHover = false;
    int hoveredDivider = -1;
    int draggingDivider = -1;
    SliceTable dragTable;

    int lastDir = -1;
    float lastPh = -1.0f, lastS = -1.0f, lastLs = -1.0f, lastLe = -1.0f;
    bool lastLoop = false, lastOn = false, lastWarp = false, lastSync = false;
    bool lastSlicer = false;
    int lastSlMode = -1, lastSlBase = -1, lastActSlice = -2, lastSelSlice = -2;
    const SamplerData* lastDataPtr = nullptr;
    const SliceTable* lastSlicePtr = nullptr;
};
