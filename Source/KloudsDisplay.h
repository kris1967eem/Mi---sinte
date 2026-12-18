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
        hoveredRegionNode = -1;
        hoveredRegionLeftEdge = false;
        resizingRegionNode = -1;
        resizingRegionLeftEdge = false;
        lastRev = 0;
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
        const int previewIdx = store->display.previewSlice.load (std::memory_order_relaxed);

        for (int i = 0; i < (int) slices.size(); ++i)
        {
            const auto& sl = slices[(size_t) i];
            const float x0 = wX + sl.start01 * wW;
            const float x1 = wX + sl.end01   * wW;
            const bool isHover = (i == hoveredSliceIdx || i == draggingSliceIdx || i == previewIdx);

            g.setColour (sl.colour.withAlpha (isHover ? 0.30f : 0.14f));
            g.fillRect (juce::Rectangle<float> (x0, wY, std::max (1.0f, x1 - x0), wH));

            const bool edgeHi = (i == hoveredEdgeSlice || i == resizingSliceIdx);
            g.setColour (sl.colour.withAlpha (edgeHi ? 0.95f : 0.58f));
            g.drawLine (x0, wY, x0, wY + wH, edgeHi ? 2.0f : 1.0f);

            if (bigMode && (x1 - x0) > 22.0f)
            {
                g.setColour (sl.colour.withAlpha (0.88f));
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

            const juce::Colour waveTint = slices.empty()
                ? juce::Colours::white
                : slices[0].colour.interpolatedWith (juce::Colours::white, 0.45f);
            g.setColour (waveTint.withAlpha (0.30f));
            g.fillPath (wavePath);
            g.setColour (waveTint.withAlpha (0.76f));
            g.strokePath (wavePath, juce::PathStrokeType (1.05f));
        }
        else if (store->getNodes().empty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.38f));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 12.5f : 10.0f, juce::Font::bold)));
            g.drawText ("EMPTY  -  DROP AUDIO OR .KLDGRAIN", waveArea.toNearestInt(), juce::Justification::centred);
        }
        if (store->getSampleName().isNotEmpty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.68f));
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
        const float barH   = bigMode ? 18.0f : 11.0f;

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
                const float rx0 = lineX0 + n.regionStart01 * lineW;
                const float rx1 = lineX0 + n.regionEnd01   * lineW;
                const float nx  = lineX0 + n.timelinePos   * lineW;
                const bool sel  = (i == selIdx);

                if (rx1 > rx0 + 1.0f)
                {
                    const auto spanRect = juce::Rectangle<float> (rx0, lineY - barH * 0.5f, rx1 - rx0, barH);
                    juce::ColourGradient regGrad (n.colour.withAlpha (0.14f), rx0, lineY,
                                                  n.colour.withAlpha (0.14f), rx1, lineY, false);
                    const float peakRel = std::clamp ((nx - rx0) / std::max (1.0f, rx1 - rx0), 0.05f, 0.95f);
                    regGrad.addColour (peakRel, n.colour.withAlpha (sel ? 0.58f : 0.36f));
                    g.setGradientFill (regGrad);
                    g.fillRoundedRectangle (spanRect, 3.0f);

                    g.setColour (n.colour.withAlpha (sel ? 0.92f : 0.55f));
                    g.drawRoundedRectangle (spanRect, 3.0f, sel ? 1.3f : 0.8f);

                    const bool leftHi  = (hoveredRegionNode == i && hoveredRegionLeftEdge)
                                      || (resizingRegionNode == i && resizingRegionLeftEdge);
                    const bool rightHi = (hoveredRegionNode == i && ! hoveredRegionLeftEdge)
                                      || (resizingRegionNode == i && ! resizingRegionLeftEdge);

                    g.setColour (leftHi ? juce::Colours::white : n.colour.brighter (0.35f));
                    g.fillRoundedRectangle (rx0 - 2.0f, lineY - barH * 0.62f, 4.0f, barH * 1.24f, 1.5f);

                    g.setColour (rightHi ? juce::Colours::white : n.colour.brighter (0.35f));
                    g.fillRoundedRectangle (rx1 - 2.0f, lineY - barH * 0.62f, 4.0f, barH * 1.24f, 1.5f);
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

            if (sel)
            {
                g.setColour (n.colour.withAlpha (0.35f));
                g.fillEllipse (nx - nodeR * 1.9f, lineY - nodeR * 1.9f, nodeR * 3.8f, nodeR * 3.8f);
            }

            g.setColour (n.colour);
            g.fillEllipse (nx - nodeR, lineY - nodeR, nodeR * 2.0f, nodeR * 2.0f);
            g.setColour (sel ? juce::Colours::white : juce::Colour (0xff090d16));
            g.drawEllipse (nx - nodeR, lineY - nodeR, nodeR * 2.0f, nodeR * 2.0f, sel ? 2.0f : 1.2f);

            if (bigMode)
            {
                g.setColour (juce::Colours::white.withAlpha (0.85f));
                g.setFont (juce::Font (juce::FontOptions (9.0f, juce::Font::bold)));
                const auto tag = (n.customSample != nullptr) ? n.name.substring (0, 6) : ("S" + juce::String (n.sliceIndex + 1));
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

    void mouseMove (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        bool regLeft = false;
        const int regNode  = findRegionHandleAt (e.position, regLeft);
        bool isStart = false;
        const int edgeIdx  = (regNode < 0 && bigMode) ? findSliceEdgeAt (e.position, isStart) : -1;
        const int slIdx    = findSliceAt (e.position);

        if (regNode != hoveredRegionNode || regLeft != hoveredRegionLeftEdge
            || edgeIdx != hoveredEdgeSlice || slIdx != hoveredSliceIdx)
        {
            hoveredRegionNode     = regNode;
            hoveredRegionLeftEdge = regLeft;
            hoveredEdgeSlice      = edgeIdx;
            hoveredSliceIdx       = slIdx;
            const bool resizeCursor = (regNode >= 0 || edgeIdx >= 0);
            setMouseCursor (resizeCursor ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor);
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        bool regLeft = false;
        const int regNode = findRegionHandleAt (e.position, regLeft);
        if (regNode >= 0)
        {
            store->selectNode (regNode);
            resizingRegionNode     = regNode;
            resizingRegionLeftEdge = regLeft;
            if (onSelectionChanged) onSelectionChanged();
            repaint();
            return;
        }

        const int nodeIdx = findTimelineNodeAt (e.position);
        if (nodeIdx >= 0)
        {
            if (e.mods.isRightButtonDown())
            {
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
            store->display.previewSlice.store (slIdx, std::memory_order_relaxed);
            repaint();
        }
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        const int slIdx = findSliceAt (e.position);
        if (slIdx >= 0)
        {
            if (! bigMode && onExpand)
            {
                onExpand();
                return;
            }
            const float curPos = (posRaw != nullptr) ? posRaw->load (std::memory_order_relaxed) : 0.5f;
            store->addNode (slIdx, curPos);
            if (onSelectionChanged) onSelectionChanged();
            repaint();
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        if (resizingRegionNode >= 0)
        {
            const auto& nodes = store->getNodes();
            if (resizingRegionNode < (int) nodes.size())
            {
                const float normX = xToTimelinePos (e.position.x);
                const auto& nd = nodes[(size_t) resizingRegionNode];
                if (resizingRegionLeftEdge)
                    store->setNodeRegionBounds (resizingRegionNode, normX, nd.regionEnd01);
                else
                    store->setNodeRegionBounds (resizingRegionNode, nd.regionStart01, normX);
                if (onSelectionChanged) onSelectionChanged();
                repaint();
            }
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

        store->display.previewSlice.store (-1, std::memory_order_relaxed);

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
        resizingRegionNode = -1;
    }

private:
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

    int findRegionHandleAt (juce::Point<float> pos, bool& outIsLeft) const
    {
        if (store == nullptr) return -1;
        const auto tl = getTimelineArea();
        if (! tl.expanded (0.0f, 6.0f).contains (pos)) return -1;

        const float padX = bigMode ? 14.0f : 9.0f;
        const float x0 = tl.getX() + padX;
        const float w  = std::max (8.0f, tl.getWidth() - padX * 2.0f);

        const auto& nodes = store->getNodes();
        const int selIdx = store->getSelectedNodeIndex();
        const float tol = bigMode ? 6.5f : 5.0f;

        auto checkNode = [&] (int i) -> int
        {
            if (i < 0 || i >= (int) nodes.size()) return -1;
            const auto& n = nodes[(size_t) i];
            const float rx0 = x0 + n.regionStart01 * w;
            const float rx1 = x0 + n.regionEnd01   * w;
            if (std::abs (pos.x - rx0) <= tol) { outIsLeft = true;  return i; }
            if (std::abs (pos.x - rx1) <= tol) { outIsLeft = false; return i; }
            return -1;
        };

        if (const int hitSel = checkNode (selIdx); hitSel >= 0)
            return hitSel;

        for (int i = 0; i < (int) nodes.size(); ++i)
        {
            if (i == selIdx) continue;
            if (const int hit = checkNode (i); hit >= 0)
                return hit;
        }
        return -1;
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
            if (i > 0 && std::abs (pos.x - x0) <= 5.0f) { outIsStart = true;  return i; }
            if (i + 1 < (int) slices.size() && std::abs (pos.x - x1) <= 5.0f) { outIsStart = false; return i; }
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
            if (normX >= slices[(size_t) i].start01 && normX <= slices[(size_t) i].end01)
                return i;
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
        float bestDist = bigMode ? 14.0f : 9.0f;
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
    int hoveredRegionNode = -1;
    bool hoveredRegionLeftEdge = false;
    int resizingRegionNode = -1;
    bool resizingRegionLeftEdge = false;
    juce::Point<float> dragPos;

    uint32_t lastRev = 0;
    float lastPlayhead = -2.0f;
    float lastBasePos = -1.0f;
};

