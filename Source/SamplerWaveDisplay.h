#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include "DiffraktParams.h"
#include "NoiseSamplerEngine.h"

// Visor compacto del Sampler con controles integrados:
//   - Drag & Drop de WAV, MP3, AIFF y FLAC (mono o estereo)
//   - Marcadores arrastrables de Sample Start (S), Loop Start (L1) y Loop End (L2)
//   - Barra superior integrada: FWD / BWD / P-P, LOOP, 1-SHOT
//   - Rejilla de tiempo / beats cuando WARP esta activo
//   - Modo SLICER: zonas sombreadas, seleccion + clic para audicionar,
//     resaltado activo, badges de TUNE (-12..+12) y PAN, divisores arrastrables
//     con SNAP a cruce por cero (Shift para desactivar), doble clic para anadir
//     y clic derecho para menu contextual
//   - Linea de transporte (playhead) en vivo a 60 Hz con halo y puntero superior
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

        startTimerHz (60);
    }

    ~SamplerWaveDisplay() override
    {
        stopTimer();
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
        const float s01      = (startRaw != nullptr)  ? startRaw->load (std::memory_order_relaxed) : 0.0f;
        const float ls       = (lStartRaw != nullptr) ? lStartRaw->load (std::memory_order_relaxed) : 0.0f;
        const float le       = (lEndRaw != nullptr)   ? lEndRaw->load (std::memory_order_relaxed) : 1.0f;
        const bool loop      = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool warpOn    = (warpOnRaw != nullptr) && (warpOnRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool slicerOn  = isSlicerActive();
        const int sliceMode  = (slicerModeRaw != nullptr) ? (int) slicerModeRaw->load (std::memory_order_relaxed) : 0;
        const int sliceBase  = (slicerBaseRaw != nullptr) ? juce::roundToInt (slicerBaseRaw->load (std::memory_order_relaxed)) : 60;
        const int actSlice   = getEffectiveActiveSlice();
        const int selSlice   = getSelectedSlice();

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
            g.drawText ("Drop a .WAV or .MP3 file here", waveArea.toNearestInt(), juce::Justification::centred);
        }
        else
        {
            juce::Graphics::ScopedSaveState clipState (g);
            g.reduceClipRegion (waveArea.toNearestInt());

            SliceTable slices;
            const bool hasSlices = slicerOn && getCurrentSliceTable (slices);

            // Sombreado alternado de slices, seleccion y resaltado del slice activo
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
                        g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.92f));
                        g.fillRect (x0, waveArea.getY(), w, 2.5f);
                    }
                    else if (i == selSlice)
                    {
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.13f));
                        g.fillRect (x0, waveArea.getY(), w, waveArea.getHeight());
                    }
                    else
                    {
                        const auto shade = (i % 2 == 0) ? juce::Colour (0xff36d8e6).withAlpha (0.055f)
                                                        : juce::Colour (0xfff2ba49).withAlpha (0.025f);
                        g.setColour (shade);
                        g.fillRect (x0, waveArea.getY(), w, waveArea.getHeight());
                    }
                }
            }
            else if (loop)
            {
                // Zona sombreada de Loop si esta activo (modo clasico)
                const float lx0 = waveArea.getX() + ls * waveArea.getWidth();
                const float lx1 = waveArea.getX() + le * waveArea.getWidth();
                g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.12f));
                g.fillRect (lx0, waveArea.getY(), std::max (2.0f, lx1 - lx0), waveArea.getHeight());
            }

            // Rejilla de tiempo / beats cuando WARP esta activado y SLICER apagado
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

            // Forma de onda desde picos precalculados
            const float cy = waveArea.getCentreY();
            const float halfH = waveArea.getHeight() * 0.46f;
            const auto col = juce::Colour (0xfff2ba49).withAlpha (isOn ? 0.90f : 0.35f);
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
                // Divisores verticales arrastrables, etiquetas y micro-badges de TUNE/PAN
                g.setFont (juce::Font (juce::FontOptions (8.0f, juce::Font::bold)));
                for (int i = 0; i < slices.count; ++i)
                {
                    const float x0 = waveArea.getX() + slices.markers[(size_t) i] * waveArea.getWidth();
                    const float x1 = waveArea.getX() + slices.markers[(size_t) (i + 1)] * waveArea.getWidth();
                    const float w  = x1 - x0;

                    if (i == selSlice)
                    {
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.85f));
                        g.drawRect (x0 + 0.5f, waveArea.getY() + 0.5f, std::max (1.0f, w - 1.0f), waveArea.getHeight() - 1.0f, 1.2f);
                    }

                    if (i > 0)
                    {
                        const bool highlighted = (i == hoveredDivider || i == draggingDivider);
                        g.setColour (highlighted ? juce::Colour (0xff36d8e6)
                                                 : juce::Colour (0xff36d8e6).withAlpha (0.62f));
                        const float lw = highlighted ? 2.2f : 1.1f;
                        g.fillRect (x0 - lw * 0.5f, waveArea.getY(), lw, waveArea.getHeight());

                        // Pequena pestana superior en cada divisor
                        g.fillRoundedRectangle (x0 - (highlighted ? 4.0f : 2.5f), waveArea.getY(),
                                                highlighted ? 8.0f : 5.0f, 5.0f, 1.5f);
                    }

                    if (w >= 18.0f)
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
                                                   : (i == selSlice ? juce::Colour (0xff9af4ff)
                                                                    : juce::Colours::white.withAlpha (0.72f)));
                        g.drawText (tag, juce::roundToInt (x0 + 2.0f),
                                    juce::roundToInt (waveArea.getY() + 4.0f),
                                    juce::roundToInt (w - 3.0f), 11,
                                    juce::Justification::centredLeft, false);
                    }

                    // Micro-badges discretos de TUNE / PAN cuando no estan en 0 / C
                    if (w >= 26.0f && i < SliceTable::kMaxSlices)
                    {
                        const auto& meta = slices.meta[(size_t) i];
                        const juce::String tuneTxt = formatTuneShort (meta.tuneSemis);
                        const juce::String panTxt  = formatPanShort (meta.pan);
                        if (tuneTxt.isNotEmpty() || panTxt.isNotEmpty())
                        {
                            juce::String badge = tuneTxt;
                            if (badge.isNotEmpty() && panTxt.isNotEmpty() && w >= 48.0f)
                                badge << " " << panTxt;
                            else if (badge.isEmpty())
                                badge = panTxt;

                            g.setFont (juce::Font (juce::FontOptions (7.2f, juce::Font::bold)));
                            g.setColour (juce::Colour (0xff0a101a).withAlpha (0.82f));
                            const float bwBadge = std::min (w - 4.0f, (float) (badge.length() * 5 + 6));
                            g.fillRoundedRectangle (x0 + 2.0f, waveArea.getBottom() - 12.0f, bwBadge, 10.0f, 2.0f);
                            g.setColour (tuneTxt.isNotEmpty() ? juce::Colour (0xfff2ba49) : juce::Colour (0xff36d8e6));
                            g.drawText (badge, juce::roundToInt (x0 + 3.0f),
                                        juce::roundToInt (waveArea.getBottom() - 12.0f),
                                        juce::roundToInt (bwBadge - 2.0f), 10,
                                        juce::Justification::centred, false);
                            g.setFont (juce::Font (juce::FontOptions (8.0f, juce::Font::bold)));
                        }
                    }
                }
            }
            else
            {
                // Marcador Start (verde/ambar) - modo clasico
                const float sx = waveArea.getX() + s01 * waveArea.getWidth();
                g.setColour (juce::Colour (0xff89eb36));
                g.drawVerticalLine (juce::roundToInt (sx), waveArea.getY(), waveArea.getBottom());
                g.fillRoundedRectangle (sx - 5.0f, waveArea.getY(), 10.0f, 11.0f, 2.0f);
                g.setColour (juce::Colour (0xff0d1806));
                g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::bold)));
                g.drawText ("S", juce::roundToInt (sx - 5.0f), juce::roundToInt (waveArea.getY()), 10, 11, juce::Justification::centred);

                // Marcadores Loop Start / Loop End (cian) - modo clasico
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

            // Linea de transporte (playhead) en vivo con halo y triangulo superior
            const float ph = getEffectivePlayhead();
            if (ph >= 0.0f && ph <= 1.0f)
            {
                const float px = waveArea.getX() + ph * waveArea.getWidth();

                g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.28f));
                g.fillRect (px - 3.0f, waveArea.getY(), 6.0f, waveArea.getHeight());
                g.setColour (juce::Colours::white.withAlpha (0.45f));
                g.fillRect (px - 1.75f, waveArea.getY(), 3.5f, waveArea.getHeight());
                g.setColour (juce::Colours::white.withAlpha (0.98f));
                g.fillRect (px - 1.0f, waveArea.getY(), 2.0f, waveArea.getHeight());

                juce::Path tri;
                tri.addTriangle (px - 4.0f, waveArea.getY(),
                                 px + 4.0f, waveArea.getY(),
                                 px,        waveArea.getY() + 6.0f);
                g.setColour (juce::Colours::white);
                g.fillPath (tri);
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
            setMouseCursor (hit > 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor);
            repaint();
        }
        else if (waveArea.contains (e.position) && hit < 0)
        {
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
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
        else if (draggingDivider == -1)
        {
            setMouseCursor (juce::MouseCursor::NormalCursor);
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

            // Clic derecho: borrar divisor cercano o mostrar menu contextual de la slice
            if (e.mods.isPopupMenu())
            {
                const int nearDiv = findNearestDivider (e.position.x, waveArea, 8.5f);
                if (nearDiv > 0)
                    deleteDividerAt (nearDiv);
                else
                    showSliceContextMenu (norm, e.getScreenPosition());
                return;
            }

            // Clic izquierdo sobre un divisor: arrastrar corte
            const int hit = findNearestDivider (e.position.x, waveArea, 7.5f);
            if (hit > 0 && getCurrentSliceTable (dragTable))
            {
                draggingDivider = hit;
                hoveredDivider = hit;
                setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
                mouseDrag (e);
                return;
            }

            // Clic izquierdo dentro del cuerpo de una slice: seleccionar y audicionar
            SliceTable slices;
            if (getCurrentSliceTable (slices))
            {
                const int sIdx = findSliceAtNorm (slices, norm);
                if (sIdx >= 0 && sliceSlot != nullptr)
                {
                    sliceSlot->selectedSlice.store (sIdx, std::memory_order_relaxed);
                    sliceSlot->audition.trigger (sIdx, 0.92f);
                    lastSelectedSlice = sIdx;
                    repaint();
                }
            }
            return;
        }

        const float x = e.position.x;
        const float sx  = waveArea.getX() + (startRaw != nullptr ? startRaw->load (std::memory_order_relaxed) : 0.0f) * waveArea.getWidth();
        const float l1x = waveArea.getX() + (lStartRaw != nullptr ? lStartRaw->load (std::memory_order_relaxed) : 0.0f) * waveArea.getWidth();
        const float l2x = waveArea.getX() + (lEndRaw != nullptr ? lEndRaw->load (std::memory_order_relaxed) : 1.0f) * waveArea.getWidth();
        const bool loop = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);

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

            const bool snapOn = (sliceSlot != nullptr)
                                && sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed)
                                && ! e.mods.isShiftDown();
            if (snapOn)
                norm = snapNormToZeroCrossing (data.get(), norm);

            const float minGap = slicer::minGapNormalized (data.get(), dragTable.count);
            const float minM = dragTable.markers[(size_t) (draggingDivider - 1)] + minGap;
            const float maxM = dragTable.markers[(size_t) (draggingDivider + 1)] - minGap;

            if (minM <= maxM)
            {
                const float clamped = std::clamp (norm, minM, maxM);
                if (std::abs (clamped - dragTable.markers[(size_t) draggingDivider]) > 1.0e-5f)
                {
                    dragTable.markers[(size_t) draggingDivider] = clamped;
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
            norm = std::min (norm, lEndRaw->load (std::memory_order_relaxed) - 0.02f);
        else if (dragTarget == DragTarget::LoopEnd && lStartRaw != nullptr)
            norm = std::max (norm, lStartRaw->load (std::memory_order_relaxed) + 0.02f);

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

    static juce::String formatTuneShort (float tuneSemis)
    {
        const int st = std::clamp (juce::roundToInt (tuneSemis), -12, 12);
        if (st == 0)
            return {};
        return (st > 0 ? "+" : "") + juce::String (st) + "st";
    }

    static juce::String formatPanShort (float pan)
    {
        const int pct = std::clamp (juce::roundToInt (pan * 100.0f), -100, 100);
        if (std::abs (pct) < 2)
            return {};
        return (pct < 0 ? "L" : "R") + juce::String (std::abs (pct));
    }

    static float snapNormToZeroCrossing (const SamplerData* data, float norm) noexcept
    {
        if (data == nullptr || data->numSamples < 16 || data->ch0.empty())
            return norm;

        const int len = data->numSamples;
        const float* c0 = data->ch0.data();
        const float* c1 = (data->numChannels > 1 && (int) data->ch1.size() >= len) ? data->ch1.data() : nullptr;

        auto sampleAt = [c0, c1] (int idx) noexcept -> float
        {
            return c1 != nullptr ? 0.5f * (c0[idx] + c1[idx]) : c0[idx];
        };

        const int center = std::clamp (juce::roundToInt (norm * (float) (len - 1)), 1, len - 2);
        const double sr = data->sampleRate > 1000.0 ? data->sampleRate : 44100.0;
        const int back = std::max (8, (int) std::round (sr * 0.004));
        const int fwd  = std::max (8, (int) std::round (sr * 0.002));
        const int lo = std::max (1, center - back);
        const int hi = std::min (len - 2, center + fwd);

        int bestAsc = -1;
        int bestAscDist = hi - lo + 1;
        int bestAny = -1;
        int bestAnyDist = hi - lo + 1;
        int minAbsIdx = center;
        float minAbsVal = std::abs (sampleAt (center));

        for (int i = lo; i <= hi; ++i)
        {
            const float prev = sampleAt (i - 1);
            const float cur  = sampleAt (i);
            const float a = std::abs (cur);
            if (a < minAbsVal)
            {
                minAbsVal = a;
                minAbsIdx = i;
            }
            const int dist = std::abs (i - center);
            if (prev <= 0.0f && cur > 0.0f)
            {
                if (dist < bestAscDist) { bestAscDist = dist; bestAsc = i; }
            }
            else if (prev >= 0.0f && cur < 0.0f)
            {
                if (dist < bestAnyDist) { bestAnyDist = dist; bestAny = i; }
            }
        }

        const int chosen = (bestAsc >= 0) ? bestAsc : ((bestAny >= 0) ? bestAny : minAbsIdx);
        return std::clamp ((float) chosen / (float) (len - 1), 0.0f, 1.0f);
    }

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

    int getSelectedSlice() const noexcept
    {
        if (sliceSlot == nullptr)
            return -1;
        return sliceSlot->selectedSlice.load (std::memory_order_relaxed);
    }

    float getEffectivePlayhead() const noexcept
    {
        if (playhead01 != nullptr)
        {
            const float ph = playhead01->load (std::memory_order_relaxed);
            if (ph >= 0.0f && ph <= 1.0f)
                return ph;
        }
        if (sliceSlot != nullptr)
        {
            const float aph = sliceSlot->auditionPlayhead01.load (std::memory_order_relaxed);
            if (aph >= 0.0f && aph <= 1.0f)
                return aph;
        }
        return -1.0f;
    }

    int getEffectiveActiveSlice() const noexcept
    {
        if (activeSliceIdxPtr != nullptr)
        {
            const int a = activeSliceIdxPtr->load (std::memory_order_relaxed);
            if (a >= 0)
                return a;
        }
        if (sliceSlot != nullptr)
        {
            const int aa = sliceSlot->auditionActiveSlice.load (std::memory_order_relaxed);
            if (aa >= 0)
                return aa;
        }
        return -1;
    }

    static int findSliceAtNorm (const SliceTable& slices, float norm) noexcept
    {
        for (int i = 0; i < slices.count; ++i)
        {
            const float m0 = slices.markers[(size_t) i];
            const float m1 = slices.markers[(size_t) (i + 1)];
            if (norm >= m0 && (norm < m1 || i == slices.count - 1))
                return i;
        }
        return -1;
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

    void addDividerAt (float norm, bool allowSnap)
    {
        SliceTable slices;
        if (! getCurrentSliceTable (slices) || slices.count >= SliceTable::kMaxSlices)
            return;

        const auto data = getSamplerData ? getSamplerData() : nullptr;
        if (allowSnap && sliceSlot != nullptr && sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed))
            norm = snapNormToZeroCrossing (data.get(), norm);

        const float minGap = slicer::minGapNormalized (data.get(), slices.count + 1);

        int insertAt = 1;
        while (insertAt < slices.count && slices.markers[(size_t) insertAt] < norm)
            ++insertAt;

        const float left  = slices.markers[(size_t) (insertAt - 1)];
        const float right = slices.markers[(size_t) insertAt];
        if (norm < left + minGap || norm > right - minGap)
            return;

        SliceTable next;
        next.count = slices.count + 1;
        next.isCustom = true;
        for (int i = 0; i < insertAt; ++i)
            next.markers[(size_t) i] = slices.markers[(size_t) i];
        next.markers[(size_t) insertAt] = norm;
        for (int i = insertAt; i <= slices.count; ++i)
            next.markers[(size_t) (i + 1)] = slices.markers[(size_t) i];

        // Mantener metadatos (la nueva mitad hereda TUNE/PAN de la slice partida)
        const int srcIdx = std::clamp (insertAt - 1, 0, slices.count - 1);
        for (int i = 0; i <= srcIdx; ++i)
            next.meta[(size_t) i] = slices.meta[(size_t) i];
        next.meta[(size_t) (srcIdx + 1)] = slices.meta[(size_t) srcIdx];
        for (int i = srcIdx + 1; i < slices.count; ++i)
            next.meta[(size_t) (i + 1)] = slices.meta[(size_t) i];

        if (sliceSlot != nullptr)
            sliceSlot->selectedSlice.store (srcIdx + 1, std::memory_order_relaxed);
        if (onSlicesChanged)
            onSlicesChanged (next, true);
        repaint();
    }

    void deleteDividerAt (int dividerIdx)
    {
        SliceTable slices;
        if (! getCurrentSliceTable (slices) || slices.count <= SliceTable::kMinSlices)
            return;
        if (dividerIdx <= 0 || dividerIdx >= slices.count)
            return;

        SliceTable next;
        next.count = slices.count - 1;
        next.isCustom = true;
        for (int i = 0; i < dividerIdx; ++i)
            next.markers[(size_t) i] = slices.markers[(size_t) i];
        for (int i = dividerIdx + 1; i <= slices.count; ++i)
            next.markers[(size_t) (i - 1)] = slices.markers[(size_t) i];

        // Fusionar manteniendo metadatos de la slice izquierda
        for (int i = 0; i < dividerIdx; ++i)
            next.meta[(size_t) i] = slices.meta[(size_t) i];
        for (int i = dividerIdx + 1; i < slices.count; ++i)
            next.meta[(size_t) (i - 1)] = slices.meta[(size_t) i];

        if (sliceSlot != nullptr)
        {
            const int curSel = sliceSlot->selectedSlice.load (std::memory_order_relaxed);
            sliceSlot->selectedSlice.store (std::clamp (curSel, 0, next.count - 1), std::memory_order_relaxed);
        }

        hoveredDivider = -1;
        if (onSlicesChanged)
            onSlicesChanged (next, true);
        repaint();
    }

    void resetSliceMeta (int sliceIdx)
    {
        SliceTable slices;
        if (! getCurrentSliceTable (slices) || sliceIdx < 0 || sliceIdx >= slices.count)
            return;
        slices.meta[(size_t) sliceIdx].tuneSemis = 0.0f;
        slices.meta[(size_t) sliceIdx].pan = 0.0f;
        slices.isCustom = true;
        if (onSlicesChanged)
            onSlicesChanged (slices, false);
        repaint();
    }

    void resetAllSliceMeta()
    {
        SliceTable slices;
        if (! getCurrentSliceTable (slices))
            return;
        for (int i = 0; i < SliceTable::kMaxSlices; ++i)
        {
            slices.meta[(size_t) i].tuneSemis = 0.0f;
            slices.meta[(size_t) i].pan = 0.0f;
        }
        slices.isCustom = true;
        if (onSlicesChanged)
            onSlicesChanged (slices, false);
        repaint();
    }

    void showSliceContextMenu (float norm, juce::Point<int> screenPos)
    {
        SliceTable slices;
        const bool ok = getCurrentSliceTable (slices);
        const int sIdx = ok ? findSliceAtNorm (slices, norm) : -1;
        const bool canAdd = ok && slices.count < SliceTable::kMaxSlices;
        const bool canDel = ok && slices.count > SliceTable::kMinSlices;

        if (sIdx >= 0 && sliceSlot != nullptr)
            sliceSlot->selectedSlice.store (sIdx, std::memory_order_relaxed);

        juce::PopupMenu menu;
        menu.addItem (1, "Audition Slice", sIdx >= 0);
        menu.addItem (2, "Add Slice Here", canAdd);
        menu.addSeparator();
        menu.addItem (3, "Reset Slice Tune & Pan", sIdx >= 0);
        menu.addItem (4, "Reset All Slices Tune & Pan", ok);
        menu.addSeparator();
        menu.addItem (5, "Delete Left Divider", canDel && sIdx > 0);
        menu.addItem (6, "Delete Right Divider", canDel && sIdx >= 0 && sIdx < slices.count - 1);
        menu.addSeparator();
        menu.addItem (7, "Auto-detect Slices", ok);

        juce::Component::SafePointer<SamplerWaveDisplay> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea ({ screenPos.x, screenPos.y, 1, 1 }),
                            [safe, norm, sIdx] (int res)
        {
            if (safe == nullptr)
                return;
            switch (res)
            {
                case 1:
                    if (safe->sliceSlot != nullptr && sIdx >= 0)
                        safe->sliceSlot->audition.trigger (sIdx, 0.92f);
                    break;
                case 2: safe->addDividerAt (norm, true); break;
                case 3: safe->resetSliceMeta (sIdx); break;
                case 4: safe->resetAllSliceMeta(); break;
                case 5: safe->deleteDividerAt (sIdx); break;
                case 6: safe->deleteDividerAt (sIdx + 1); break;
                case 7: if (safe->onAutoReslice) safe->onAutoReslice(); break;
                default: break;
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
        const int cur = (dirRaw != nullptr) ? (int) dirRaw->load (std::memory_order_relaxed) : 0;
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
        const int dir = (dirRaw != nullptr) ? (int) dirRaw->load (std::memory_order_relaxed) : 0;
        if (dir != lastDir)
        {
            lastDir = dir;
            static const char* const dirShort[] = { "FWD", "BWD", "P-P" };
            dirBtn.setButtonText (dirShort[juce::jlimit (0, 2, dir)]);
        }

        const float ph = getEffectivePlayhead();
        const float s  = (startRaw != nullptr) ? startRaw->load (std::memory_order_relaxed) : 0.0f;
        const float ls = (lStartRaw != nullptr) ? lStartRaw->load (std::memory_order_relaxed) : 0.0f;
        const float le = (lEndRaw != nullptr) ? lEndRaw->load (std::memory_order_relaxed) : 1.0f;
        const bool lo  = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool on  = (onRaw != nullptr) && (onRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool wp  = (warpOnRaw != nullptr) && (warpOnRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool sy  = (bpmSyncRaw != nullptr) && (bpmSyncRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool sl  = isSlicerActive();
        const int slM  = (slicerModeRaw != nullptr) ? (int) slicerModeRaw->load (std::memory_order_relaxed) : 0;
        const int slB  = (slicerBaseRaw != nullptr) ? juce::roundToInt (slicerBaseRaw->load (std::memory_order_relaxed)) : 60;
        const int slA  = getEffectiveActiveSlice();
        const int slSel = getSelectedSlice();
        const auto* dp = getSamplerData ? getSamplerData().get() : nullptr;
        const auto* sp = (sliceSlot != nullptr) ? sliceSlot->load() : nullptr;

        if (std::abs (ph - lastPh) > 0.0005f || s != lastS || ls != lastLs || le != lastLe
            || lo != lastLoop || on != lastOn || wp != lastWarp || sy != lastSync
            || sl != lastSlicer || slM != lastSlMode || slB != lastSlBase || slA != lastActSlice
            || slSel != lastSelectedSlice || dp != lastDataPtr || sp != lastSlicePtr)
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
            lastSelectedSlice = slSel;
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
    int lastSlMode = -1, lastSlBase = -1, lastActSlice = -2, lastSelectedSlice = -2;
    const SamplerData* lastDataPtr = nullptr;
    const SliceTable* lastSlicePtr = nullptr;
};
