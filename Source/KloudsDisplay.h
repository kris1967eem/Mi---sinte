#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "KloudsCore.h"
#include <algorithm>
#include <cmath>
#include <functional>

class KloudsDisplay final : public juce::Component,
                            public juce::FileDragAndDropTarget,
                            private juce::Timer
{
public:
    explicit KloudsDisplay (juce::AudioProcessorValueTreeState& state)
        : apvts (state)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        startTimerHz (24);
    }

    std::function<void()> onSelectionChanged;
    std::function<void (const juce::File&)> onAudioFile;
    std::function<void()> onExpand;

    void setStore (klouds::KloudsStore* s, const juce::String& prefix, bool big = false)
    {
        hideSpanPopup();
        store = s;
        unitPrefix = prefix;
        bigMode = big;
        posRaw = apvts.getRawParameterValue (prefix + "kld_pos");
        hoveredSliceIdx = -1;
        hoveredEdgeSlice = -1;
        draggingSliceIdx = -1;
        draggingTimelineNode = -1;
        resizingSliceIdx = -1;
        resizingStartEdge = false;
        lastRev = 0;
        repaint();
    }

    void hideSpanPopup()
    {
        spanEditNodeIdx = -1;
        draggingSpanPopup = false;
        spanPopupBounds = {};
        spanTrackBounds = {};
        spanOkBounds = {};
        repaint();
    }

    static bool isSupportedAudioFile (const juce::String& path)
    {
        const auto ext = juce::File (path).getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".mp3" || ext == ".aif" || ext == ".aiff" || ext == ".flac";
    }

    static bool isGrainPresetFile (const juce::String& path)
    {
        return juce::File (path).getFileExtension().toLowerCase() == ".kldgrain";
    }

    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (const auto& f : files)
            if (isSupportedAudioFile (f) || isGrainPresetFile (f))
                return true;
        return false;
    }
    void fileDragEnter (const juce::StringArray& files, int, int) override
    {
        fileDragOver = true;
        draggingGrainPreset = false;
        for (const auto& f : files)
            if (isGrainPresetFile (f)) { draggingGrainPreset = true; break; }
        repaint();
    }

    void fileDragExit (const juce::StringArray&) override
    {
        fileDragOver = false;
        draggingGrainPreset = false;
        repaint();
    }

    void filesDropped (const juce::StringArray& files, int x, int) override
    {
        fileDragOver = false;
        draggingGrainPreset = false;
        for (const auto& f : files)
        {
            if (isGrainPresetFile (f))
            {
                if (store != nullptr)
                {
                    const float pos01 = xToTimelinePos ((float) x);
                    if (store->loadGrainFileAtPos (juce::File (f), pos01) >= 0 && onSelectionChanged)
                        onSelectionChanged();
                }
                break;
            }
            if (isSupportedAudioFile (f))
            {
                if (onAudioFile)
                    onAudioFile (juce::File (f));
                break;
            }
        }
        lastRev = 0;
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (juce::Colour (0xff090d16));
        g.fillRoundedRectangle (bounds, 7.0f);
        const auto borderCol = fileDragOver
            ? (draggingGrainPreset ? juce::Colour (0xfff59e0b) : juce::Colour (0xff38bdf8))
            : juce::Colour (0xff274770);
        g.setColour (borderCol);
        g.drawRoundedRectangle (bounds, 7.0f, fileDragOver ? 1.8f : 1.0f);

        if (store == nullptr)
            return;

        const auto waveArea     = getWaveArea();
        const auto timelineArea = getTimelineArea();

        g.setColour (juce::Colour (0xff0c121e));
        g.fillRoundedRectangle (waveArea, 5.0f);

        const auto& slices = store->getSlices();
        const float wX = waveArea.getX();
        const float wW = std::max (8.0f, waveArea.getWidth());
        const float wY = waveArea.getY();
        const float wH = waveArea.getHeight();
        for (int i = 0; i < (int) slices.size(); ++i)
        {
            const auto& sl = slices[(size_t) i];
            const float x0 = wX + sl.start01 * wW;
            const float x1 = wX + sl.end01   * wW;
            const bool isHover = (i == hoveredSliceIdx || i == draggingSliceIdx);

            g.setColour (sl.colour.withAlpha (isHover ? 0.26f : 0.13f));
            g.fillRect (juce::Rectangle<float> (x0, wY, std::max (1.0f, x1 - x0), wH));

            const bool edgeHi = (i == hoveredEdgeSlice || i == resizingSliceIdx);
            g.setColour (sl.colour.withAlpha (edgeHi ? 0.95f : 0.55f));
            g.drawLine (x0, wY, x0, wY + wH, edgeHi ? 2.0f : 1.0f);

            if (bigMode && (x1 - x0) > 22.0f)
            {
                g.setColour (sl.colour.withAlpha (0.85f));
                g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
                g.drawText (juce::String (i + 1), juce::roundToInt (x0 + 3.0f), juce::roundToInt (wY + 2.0f),
                            juce::roundToInt (x1 - x0 - 4.0f), 13, juce::Justification::left);
            }
        }

        const auto sd = store->getSampleData();
        if (sd != nullptr && sd->numSamples > 8 && ! sd->ch0.empty())
        {
            const float midY = wY + wH * 0.5f;
            const float gainVis = std::clamp (store->getMasterGain() / 2.2f, 0.05f, 1.85f);
            const float maxHalfH = wH * 0.47f;
            const float ampH = wH * 0.42f * gainVis;
            const int pixW = std::max (16, juce::roundToInt (wW));

            juce::Path wavePath;
            wavePath.preallocateSpace (pixW * 2 + 4);

            for (int px = 0; px < pixW; ++px)
            {
                const int s0 = (px * sd->numSamples) / pixW;
                const int s1 = std::max (s0 + 1, ((px + 1) * sd->numSamples) / pixW);
                float maxV = 0.0f;
                const int step = std::max (1, (s1 - s0) / 8);
                for (int s = s0; s < s1 && s < sd->numSamples; s += step)
                    maxV = std::max (maxV, std::abs (sd->ch0[(size_t) s]));

                const float x = wX + (float) px;
                const float dy = std::min (maxHalfH, maxV * ampH);
                if (px == 0) wavePath.startNewSubPath (x, midY - dy);
                else         wavePath.lineTo (x, midY - dy);
            }
            for (int px = pixW - 1; px >= 0; --px)
            {
                const int s0 = (px * sd->numSamples) / pixW;
                const int s1 = std::max (s0 + 1, ((px + 1) * sd->numSamples) / pixW);
                float maxV = 0.0f;
                const int step = std::max (1, (s1 - s0) / 8);
                for (int s = s0; s < s1 && s < sd->numSamples; s += step)
                    maxV = std::max (maxV, std::abs (sd->ch0[(size_t) s]));

                const float x = wX + (float) px;
                const float dy = std::min (maxHalfH, maxV * ampH);
                wavePath.lineTo (x, midY + dy);
            }
            wavePath.closeSubPath();

            g.setColour (juce::Colours::white.withAlpha (0.28f));
            g.fillPath (wavePath);
            g.setColour (juce::Colours::white.withAlpha (0.62f));
            g.strokePath (wavePath, juce::PathStrokeType (1.0f));
        }
        else if (store->getNodes().empty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.38f));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 12.5f : 10.0f, juce::Font::bold)));
            g.drawText ("EMPTY  -  DROP AUDIO OR .KLDGRAIN", waveArea.toNearestInt(), juce::Justification::centred);
        }

        if (store->getSampleName().isNotEmpty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.65f));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 11.0f : 9.5f, juce::Font::bold)));
            g.drawText (store->getSampleName(), waveArea.toNearestInt().reduced (6, 3), juce::Justification::topRight);
        }

        g.setColour (juce::Colour (0xff070a11));
        g.fillRoundedRectangle (timelineArea, 5.0f);
        g.setColour (juce::Colour (0xff273d5e));
        g.drawRoundedRectangle (timelineArea, 5.0f, 1.0f);

        const float padX = bigMode ? 14.0f : 9.0f;
        const float lineX0 = timelineArea.getX() + padX;
        const float lineX1 = timelineArea.getRight() - padX;
        const float lineW  = std::max (8.0f, lineX1 - lineX0);
        const float lineY  = timelineArea.getCentreY();
        const float barH   = bigMode ? 16.0f : 10.0f;

        g.setColour (juce::Colour (0xff121a2a));
        g.fillRoundedRectangle (juce::Rectangle<float> (lineX0, lineY - barH * 0.5f, lineW, barH), barH * 0.5f);

        const auto& nodes = store->getNodes();
        const int selIdx = store->getSelectedNodeIndex();
        if (nodes.empty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.4f));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 11.5f : 9.5f)));
            g.drawText ("DRAG SLICES OR .KLDGRAIN HERE", timelineArea.toNearestInt(), juce::Justification::centred);
        }
        else
        {
            for (int i = 0; i < (int) nodes.size(); ++i)
            {
                const auto& n = nodes[(size_t) i];
                const float halfW = std::max (3.0f, n.span01 * 0.5f * lineW);
                const float cx = lineX0 + n.timelinePos * lineW;
                const float rx0 = std::max (lineX0, cx - halfW);
                const float rx1 = std::min (lineX1, cx + halfW);
                const bool sel = (i == selIdx);

                if (rx1 > rx0 + 1.0f)
                {
                    const auto spanRect = juce::Rectangle<float> (rx0, lineY - barH * 0.5f, rx1 - rx0, barH);
                    g.setColour (n.colour.withAlpha (sel ? 0.55f : 0.34f));
                    g.fillRoundedRectangle (spanRect, barH * 0.45f);
                    g.setColour (n.colour.withAlpha (sel ? 0.95f : 0.65f));
                    g.drawRoundedRectangle (spanRect, barH * 0.45f, sel ? 1.4f : 0.9f);
                }
            }
        }
        float livePos = store->display.playhead01.load (std::memory_order_relaxed);
        const bool playing = livePos >= 0.0f;
        if (! playing)
            livePos = (posRaw != nullptr) ? posRaw->load (std::memory_order_relaxed) : 0.5f;
        const float curX = lineX0 + juce::jlimit (0.0f, 1.0f, livePos) * lineW;
        g.setColour (juce::Colours::white.withAlpha (playing ? 0.92f : 0.55f));
        g.drawLine (curX, timelineArea.getY() + 3.0f, curX, timelineArea.getBottom() - 3.0f, playing ? 2.0f : 1.2f);

        const float nodeR = bigMode ? 9.0f : 5.8f;
        for (int i = 0; i < (int) nodes.size(); ++i)
        {
            const auto& n = nodes[(size_t) i];
            const float nx = lineX0 + n.timelinePos * lineW;
            const bool sel = (i == selIdx);
            const bool isCustom = (n.customSample != nullptr);

            if (sel)
            {
                g.setColour (n.colour.withAlpha (0.35f));
                g.fillEllipse (nx - nodeR * 1.9f, lineY - nodeR * 1.9f, nodeR * 3.8f, nodeR * 3.8f);
            }

            if (isCustom)
            {
                juce::Path diamond;
                diamond.startNewSubPath (nx, lineY - nodeR * 1.15f);
                diamond.lineTo (nx + nodeR * 1.15f, lineY);
                diamond.lineTo (nx, lineY + nodeR * 1.15f);
                diamond.lineTo (nx - nodeR * 1.15f, lineY);
                diamond.closeSubPath();
                g.setColour (n.colour);
                g.fillPath (diamond);
                g.setColour (sel ? juce::Colours::white : juce::Colour (0xff090d16));
                g.strokePath (diamond, juce::PathStrokeType (sel ? 2.0f : 1.2f));
            }
            else
            {
                g.setColour (n.colour);
                g.fillEllipse (nx - nodeR, lineY - nodeR, nodeR * 2.0f, nodeR * 2.0f);
                g.setColour (sel ? juce::Colours::white : juce::Colour (0xff090d16));
                g.drawEllipse (nx - nodeR, lineY - nodeR, nodeR * 2.0f, nodeR * 2.0f, sel ? 2.0f : 1.2f);
            }

            if (bigMode)
            {
                g.setColour (juce::Colours::white.withAlpha (0.85f));
                g.setFont (juce::Font (juce::FontOptions (9.0f, juce::Font::bold)));
                const auto tag = isCustom ? n.name.substring (0, 6) : ("S" + juce::String (n.sliceIndex + 1));
                g.drawText (tag, juce::roundToInt (nx - 22.0f), juce::roundToInt (lineY + nodeR + 1.0f), 44, 12, juce::Justification::centred);
            }
        }

        if (draggingSliceIdx >= 0 && draggingSliceIdx < (int) slices.size())
        {
            const auto col = slices[(size_t) draggingSliceIdx].colour;
            g.setColour (col.withAlpha (0.35f));
            g.fillEllipse (dragPos.x - 13.0f, dragPos.y - 13.0f, 26.0f, 26.0f);
            g.setColour (col);
            g.fillEllipse (dragPos.x - 7.0f, dragPos.y - 7.0f, 14.0f, 14.0f);
            g.setColour (juce::Colours::white);
            g.drawEllipse (dragPos.x - 7.0f, dragPos.y - 7.0f, 14.0f, 14.0f, 1.4f);
        }
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        if (spanEditNodeIdx < 0 || spanPopupBounds.isEmpty() || store == nullptr)
            return;

        const auto& nodes = store->getNodes();
        if (spanEditNodeIdx >= (int) nodes.size())
            return;

        const auto& node = nodes[(size_t) spanEditNodeIdx];
        const auto box = spanPopupBounds.toFloat();

        g.setColour (juce::Colour (0xf5132036));
        g.fillRoundedRectangle (box, 8.0f);
        g.setColour (juce::Colour (0xff38bdf8));
        g.drawRoundedRectangle (box, 8.0f, 1.8f);

        g.setColour (juce::Colour (0xff1d3152));
        g.fillRoundedRectangle (box.withHeight (22.0f), 8.0f);

        g.setColour (juce::Colours::white);
        g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
        g.drawText ("GRAIN REGION  -  " + node.name.toUpperCase(),
                    spanPopupBounds.getX() + 10, spanPopupBounds.getY() + 3,
                    spanPopupBounds.getWidth() - 52, 16, juce::Justification::left);

        const auto okR = spanOkBounds.toFloat();
        g.setColour (juce::Colour (0xff38bdf8));
        g.fillRoundedRectangle (okR, 4.0f);
        g.setColour (juce::Colour (0xff07131d));
        g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
        g.drawText ("OK", spanOkBounds, juce::Justification::centred);

        const auto tr = spanTrackBounds.toFloat();
        const float cy = tr.getCentreY();
        const float trackH = 8.0f;
        const auto trackRect = juce::Rectangle<float> (tr.getX(), cy - trackH * 0.5f, tr.getWidth(), trackH);

        g.setColour (juce::Colour (0xff263859));
        g.fillRoundedRectangle (trackRect, 4.0f);

        const float norm = std::clamp ((node.span01 - 0.015f) / (1.0f - 0.015f), 0.0f, 1.0f);
        const float fillW = norm * tr.getWidth();
        if (fillW > 1.0f)
        {
            g.setColour (node.colour);
            g.fillRoundedRectangle (trackRect.withWidth (fillW), 4.0f);
        }

        const float thumbX = tr.getX() + fillW;
        g.setColour (juce::Colours::white);
        g.fillEllipse (thumbX - 7.5f, cy - 7.5f, 15.0f, 15.0f);
        g.setColour (juce::Colour (0xff07131d));
        g.drawEllipse (thumbX - 7.5f, cy - 7.5f, 15.0f, 15.0f, 1.8f);

        const int pct = juce::roundToInt (node.span01 * 100.0f);
        const int ms  = juce::roundToInt (node.decayMs);
        const auto valRect = juce::Rectangle<int> (spanTrackBounds.getRight() + 8, spanPopupBounds.getY() + 26,
                                                   spanPopupBounds.getRight() - spanTrackBounds.getRight() - 14, 24);
        g.setColour (juce::Colour (0xff0b1322));
        g.fillRoundedRectangle (valRect.toFloat(), 4.0f);
        g.setColour (juce::Colour (0xff7dd3fc));
        g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
        g.drawText (juce::String (pct) + "% (" + juce::String (ms) + "ms)", valRect, juce::Justification::centred);
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        bool isStart = false;
        const int edgeIdx = bigMode ? findSliceEdgeAt (e.position, isStart) : -1;
        const int slIdx   = findSliceAt (e.position);

        if (edgeIdx != hoveredEdgeSlice || slIdx != hoveredSliceIdx)
        {
            hoveredEdgeSlice = edgeIdx;
            hoveredSliceIdx  = slIdx;
            setMouseCursor (edgeIdx >= 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor);
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        if (spanEditNodeIdx >= 0 && ! spanPopupBounds.isEmpty())
        {
            const auto pt = e.getPosition();
            if (spanOkBounds.contains (pt))
            {
                hideSpanPopup();
                return;
            }
            if (spanPopupBounds.contains (pt))
            {
                draggingSpanPopup = true;
                updateSpanFromMouseX (e.position.x);
                return;
            }
            hideSpanPopup();
        }

        const int nodeIdx = findTimelineNodeAt (e.position);
        if (nodeIdx >= 0)
        {
            if (e.mods.isRightButtonDown())
            {
                hideSpanPopup();
                store->removeNode (nodeIdx);
                if (onSelectionChanged) onSelectionChanged();
                repaint();
                return;
            }
            store->selectNode (nodeIdx);
            draggingTimelineNode = nodeIdx;
            if (onSelectionChanged) onSelectionChanged();
            repaint();
            return;
        }

        if (bigMode)
        {
            bool isStart = false;
            const int edgeIdx = findSliceEdgeAt (e.position, isStart);
            if (edgeIdx >= 0)
            {
                resizingSliceIdx  = edgeIdx;
                resizingStartEdge = isStart;
                return;
            }
        }

        const int slIdx = findSliceAt (e.position);
        if (slIdx >= 0)
        {
            draggingSliceIdx = slIdx;
            dragPos = e.position;
            repaint();
        }
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        draggingSliceIdx = -1;
        draggingTimelineNode = -1;

        int targetNode = findTimelineNodeAt (e.position);
        if (targetNode < 0)
        {
            const int slIdx = findSliceAt (e.position);
            if (slIdx >= 0)
            {
                const auto& nodes = store->getNodes();
                for (int i = 0; i < (int) nodes.size(); ++i)
                {
                    if (nodes[(size_t) i].sliceIndex == slIdx)
                    {
                        targetNode = i;
                        break;
                    }
                }
                if (targetNode < 0)
                {
                    const auto& slices = store->getSlices();
                    const float midPos = (slIdx < (int) slices.size())
                        ? 0.5f * (slices[(size_t) slIdx].start01 + slices[(size_t) slIdx].end01)
                        : 0.5f;
                    targetNode = store->addNode (slIdx, midPos);
                }
            }
        }

        if (targetNode >= 0)
        {
            store->selectNode (targetNode);
            if (onSelectionChanged)
                onSelectionChanged();
            showSpanPopupForNode (targetNode, e.getPosition());
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        if (draggingSpanPopup && spanEditNodeIdx >= 0)
        {
            updateSpanFromMouseX (e.position.x);
            return;
        }

        if (draggingTimelineNode >= 0)
        {
            store->moveNode (draggingTimelineNode, xToTimelinePos (e.position.x));
            draggingTimelineNode = store->getSelectedNodeIndex();
            if (onSelectionChanged) onSelectionChanged();
            repaint();
        }
        else if (resizingSliceIdx >= 0)
        {
            const auto& slices = store->getSlices();
            if (resizingSliceIdx < (int) slices.size())
            {
                const float normX = xToWavePos (e.position.x);
                const auto& sl = slices[(size_t) resizingSliceIdx];
                if (resizingStartEdge)
                {
                    store->updateSliceBounds (resizingSliceIdx, normX, sl.end01);
                    if (resizingSliceIdx > 0)
                        store->updateSliceBounds (resizingSliceIdx - 1, slices[(size_t) (resizingSliceIdx - 1)].start01, normX);
                }
                else
                {
                    store->updateSliceBounds (resizingSliceIdx, sl.start01, normX);
                    if (resizingSliceIdx + 1 < (int) slices.size())
                        store->updateSliceBounds (resizingSliceIdx + 1, normX, slices[(size_t) (resizingSliceIdx + 1)].end01);
                }
                repaint();
            }
        }
        else if (draggingSliceIdx >= 0)
        {
            dragPos = e.position;
            repaint();
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        draggingSpanPopup = false;

        if (draggingSliceIdx >= 0)
        {
            if (getTimelineArea().expanded (0.0f, 12.0f).contains (e.position))
            {
                store->addNode (draggingSliceIdx, xToTimelinePos (e.position.x));
                if (onSelectionChanged) onSelectionChanged();
            }
            draggingSliceIdx = -1;
            repaint();
        }
        draggingTimelineNode = -1;
        resizingSliceIdx = -1;
    }

private:
    void showSpanPopupForNode (int nodeIdx, juce::Point<int> clickPt)
    {
        if (store == nullptr) return;
        const auto& nodes = store->getNodes();
        if (nodeIdx < 0 || nodeIdx >= (int) nodes.size()) return;

        spanEditNodeIdx = nodeIdx;
        const int popW = std::min (288, std::max (240, getWidth() - 10));
        const int popH = 56;
        const int px = juce::jlimit (5, std::max (5, getWidth() - popW - 5), clickPt.x - popW / 2);
        const int py = juce::jlimit (5, std::max (5, getHeight() - popH - 5), clickPt.y - popH - 6);
        spanPopupBounds = { px, py, popW, popH };
        spanOkBounds    = { px + popW - 40, py + 3, 33, 16 };
        spanTrackBounds = { px + 12, py + 26, popW - 110, 24 };
        repaint();
    }

    void updateSpanFromMouseX (float mouseX)
    {
        if (store == nullptr || spanEditNodeIdx < 0 || spanTrackBounds.isEmpty())
            return;
        const float norm = std::clamp ((mouseX - (float) spanTrackBounds.getX()) / std::max (8.0f, (float) spanTrackBounds.getWidth()), 0.0f, 1.0f);
        const float newSpan = 0.015f + norm * (1.0f - 0.015f);
        store->setNodeSpan01 (spanEditNodeIdx, newSpan);
        if (onSelectionChanged)
            onSelectionChanged();
        repaint();
    }

    juce::Rectangle<float> getWaveArea() const
    {
        auto r = getLocalBounds().toFloat().reduced (5.0f);
        const float tlH = bigMode ? 54.0f : 32.0f;
        return r.withTrimmedBottom (tlH + 4.0f);
    }

    juce::Rectangle<float> getTimelineArea() const
    {
        auto r = getLocalBounds().toFloat().reduced (5.0f);
        const float tlH = bigMode ? 54.0f : 32.0f;
        return r.removeFromBottom (tlH);
    }

    float xToWavePos (float x) const
    {
        const auto w = getWaveArea();
        return juce::jlimit (0.0f, 1.0f, (x - w.getX()) / std::max (8.0f, w.getWidth()));
    }

    float xToTimelinePos (float x) const
    {
        const auto tl = getTimelineArea();
        const float padX = bigMode ? 14.0f : 9.0f;
        const float x0 = tl.getX() + padX;
        const float w  = std::max (8.0f, tl.getWidth() - padX * 2.0f);
        return juce::jlimit (0.0f, 1.0f, (x - x0) / w);
    }

    int findSliceEdgeAt (juce::Point<float> pos, bool& outIsStart) const
    {
        if (store == nullptr) return -1;
        const auto w = getWaveArea();
        if (! w.contains (pos)) return -1;

        const auto& slices = store->getSlices();
        const float wX = w.getX();
        const float wW = std::max (8.0f, w.getWidth());

        for (int i = 0; i < (int) slices.size(); ++i)
        {
            const float x0 = wX + slices[(size_t) i].start01 * wW;
            const float x1 = wX + slices[(size_t) i].end01   * wW;
            if (i > 0 && std::abs (pos.x - x0) <= 5.0f)
            {
                outIsStart = true;
                return i;
            }
            if (i + 1 < (int) slices.size() && std::abs (pos.x - x1) <= 5.0f)
            {
                outIsStart = false;
                return i;
            }
        }
        return -1;
    }

    int findSliceAt (juce::Point<float> pos) const
    {
        if (store == nullptr) return -1;
        const auto w = getWaveArea();
        if (! w.contains (pos)) return -1;

        const float normX = xToWavePos (pos.x);
        const auto& slices = store->getSlices();
        for (int i = 0; i < (int) slices.size(); ++i)
        {
            if (normX >= slices[(size_t) i].start01 && normX <= slices[(size_t) i].end01)
                return i;
        }
        return -1;
    }

    int findTimelineNodeAt (juce::Point<float> pos) const
    {
        if (store == nullptr) return -1;
        const auto tl = getTimelineArea();
        if (! tl.expanded (0.0f, 6.0f).contains (pos)) return -1;

        const float padX = bigMode ? 14.0f : 9.0f;
        const float x0 = tl.getX() + padX;
        const float w  = std::max (8.0f, tl.getWidth() - padX * 2.0f);
        const float y  = tl.getCentreY();

        const auto& nodes = store->getNodes();
        float bestDist = bigMode ? 16.0f : 10.0f;
        int best = -1;
        for (int i = 0; i < (int) nodes.size(); ++i)
        {
            const float nx = x0 + nodes[(size_t) i].timelinePos * w;
            const float d = pos.getDistanceFrom ({ nx, y });
            if (d < bestDist) { bestDist = d; best = i; }
        }
        return best;
    }

    void timerCallback() override
    {
        if (store == nullptr || ! isVisible()) return;
        const uint32_t rev = store->getUiRevision();
        const float ph = store->display.playhead01.load (std::memory_order_relaxed);
        const float basePos = (posRaw != nullptr) ? posRaw->load (std::memory_order_relaxed) : 0.5f;
        if (rev != lastRev || std::abs (ph - lastPlayhead) > 0.002f || std::abs (basePos - lastBasePos) > 0.002f)
        {
            lastRev = rev;
            lastPlayhead = ph;
            lastBasePos = basePos;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    klouds::KloudsStore* store = nullptr;
    juce::String unitPrefix;
    std::atomic<float>* posRaw = nullptr;

    bool bigMode = false;
    bool fileDragOver = false;
    bool draggingGrainPreset = false;
    int hoveredSliceIdx = -1;
    int hoveredEdgeSlice = -1;
    int draggingSliceIdx = -1;
    int draggingTimelineNode = -1;
    int resizingSliceIdx = -1;
    bool resizingStartEdge = false;
    juce::Point<float> dragPos;

    juce::Rectangle<int> spanPopupBounds;
    juce::Rectangle<int> spanTrackBounds;
    juce::Rectangle<int> spanOkBounds;
    int spanEditNodeIdx = -1;
    bool draggingSpanPopup = false;

    uint32_t lastRev = 0;
    float lastPlayhead = -2.0f;
    float lastBasePos = -1.0f;
};

