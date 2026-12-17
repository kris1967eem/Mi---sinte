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

        decayPopupSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        decayPopupSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        decayPopupSlider.setRange (10.0, 3000.0, 1.0);
        decayPopupSlider.setSkewFactorFromMidPoint (350.0);
        decayPopupSlider.setColour (juce::Slider::trackColourId, juce::Colour (0xff38bdf8));
        decayPopupSlider.setColour (juce::Slider::thumbColourId, juce::Colours::white);
        decayPopupSlider.setColour (juce::Slider::backgroundColourId, juce::Colour (0xff2b3f63));
        decayPopupSlider.onValueChange = [this]
        {
            if (store != nullptr && decayEditNodeIdx >= 0)
            {
                const float ms = static_cast<float> (decayPopupSlider.getValue());
                store->setNodeDecayMs (decayEditNodeIdx, ms);
                decayValueLabel.setText (juce::String (juce::roundToInt (ms)) + " ms", juce::dontSendNotification);
                if (onSelectionChanged)
                    onSelectionChanged();
                repaint();
            }
        };
        addChildComponent (decayPopupSlider);

        decayValueLabel.setJustificationType (juce::Justification::centred);
        decayValueLabel.setColour (juce::Label::textColourId, juce::Colour (0xff7dd3fc));
        decayValueLabel.setColour (juce::Label::backgroundColourId, juce::Colour (0xff0c1526));
        decayValueLabel.setColour (juce::Label::outlineColourId, juce::Colour (0xff38bdf8).withAlpha (0.65f));
        decayValueLabel.setFont (juce::Font (juce::FontOptions (11.5f, juce::Font::bold)));
        addChildComponent (decayValueLabel);

        decayCloseBtn.setButtonText ("OK");
        decayCloseBtn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff38bdf8));
        decayCloseBtn.setColour (juce::TextButton::textColourOffId, juce::Colour (0xff07131d));
        decayCloseBtn.onClick = [this] { hideDecayPopup(); };
        addChildComponent (decayCloseBtn);

        startTimerHz (24);
    }

    std::function<void()> onSelectionChanged;
    std::function<void (const juce::File&)> onAudioFile;
    std::function<void()> onExpand;

    void setStore (klouds::KloudsStore* s, const juce::String& prefix, bool big = false)
    {
        hideDecayPopup();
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

    void hideDecayPopup()
    {
        decayEditNodeIdx = -1;
        decayPopupBounds = {};
        decayPopupSlider.setVisible (false);
        decayValueLabel.setVisible (false);
        decayCloseBtn.setVisible (false);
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
        const float barH   = bigMode ? 12.0f : 7.0f;

        const auto& nodes = store->getNodes();
        if (nodes.empty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.4f));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 11.5f : 9.5f)));
            g.drawText ("DRAG SLICES OR .KLDGRAIN HERE", timelineArea.toNearestInt(), juce::Justification::centred);
        }
        else
        {
            const auto barRect = juce::Rectangle<float> (lineX0, lineY - barH * 0.5f, lineW, barH);
            if (nodes.size() == 1)
            {
                g.setColour (nodes[0].colour.withAlpha (0.85f));
                g.fillRoundedRectangle (barRect, barH * 0.5f);
            }
            else
            {
                juce::ColourGradient grad (nodes.front().colour, lineX0, lineY,
                                           nodes.back().colour,  lineX1, lineY, false);
                for (const auto& n : nodes)
                    grad.addColour (juce::jlimit (0.0, 1.0, (double) n.timelinePos), n.colour);
                g.setGradientFill (grad);
                g.fillRoundedRectangle (barRect, barH * 0.5f);
            }
        }

        float livePos = store->display.playhead01.load (std::memory_order_relaxed);
        const bool playing = livePos >= 0.0f;
        if (! playing)
            livePos = (posRaw != nullptr) ? posRaw->load (std::memory_order_relaxed) : 0.5f;
        const float curX = lineX0 + juce::jlimit (0.0f, 1.0f, livePos) * lineW;
        g.setColour (juce::Colours::white.withAlpha (playing ? 0.92f : 0.50f));
        g.drawLine (curX, timelineArea.getY() + 3.0f, curX, timelineArea.getBottom() - 3.0f, playing ? 2.0f : 1.2f);

        const int selIdx = store->getSelectedNodeIndex();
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
        if (decayEditNodeIdx < 0 || decayPopupBounds.isEmpty() || store == nullptr)
            return;

        const auto box = decayPopupBounds.toFloat();
        g.setColour (juce::Colour (0xff152238));
        g.fillRoundedRectangle (box, 8.0f);
        g.setColour (juce::Colour (0xff38bdf8));
        g.drawRoundedRectangle (box, 8.0f, 1.8f);

        g.setColour (juce::Colour (0xff1f3354));
        g.fillRoundedRectangle (box.withHeight (22.0f), 8.0f);

        const auto& nodes = store->getNodes();
        juce::String title = "DECAY";
        if (decayEditNodeIdx >= 0 && decayEditNodeIdx < (int) nodes.size())
            title += "  -  " + nodes[(size_t) decayEditNodeIdx].name.toUpperCase();

        g.setColour (juce::Colours::white);
        g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
        g.drawText (title, decayPopupBounds.getX() + 10, decayPopupBounds.getY() + 3,
                    decayPopupBounds.getWidth() - 52, 16, juce::Justification::left);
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

        if (decayEditNodeIdx >= 0 && ! decayPopupBounds.contains (e.getPosition()))
            hideDecayPopup();

        const int nodeIdx = findTimelineNodeAt (e.position);
        if (nodeIdx >= 0)
        {
            if (e.mods.isRightButtonDown())
            {
                hideDecayPopup();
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
            showDecayPopupForNode (targetNode, e.getPosition());
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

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
    void showDecayPopupForNode (int nodeIdx, juce::Point<int> clickPt)
    {
        if (store == nullptr) return;
        const auto& nodes = store->getNodes();
        if (nodeIdx < 0 || nodeIdx >= (int) nodes.size()) return;

        decayEditNodeIdx = nodeIdx;
        const int popW = std::min (286, std::max (226, getWidth() - 12));
        const int popH = 56;
        const int px = juce::jlimit (6, std::max (6, getWidth() - popW - 6), clickPt.x - popW / 2);
        const int py = juce::jlimit (6, std::max (6, getHeight() - popH - 6), clickPt.y - popH - 8);
        decayPopupBounds = { px, py, popW, popH };

        const float curDecay = nodes[(size_t) nodeIdx].decayMs;
        decayPopupSlider.setValue (curDecay, juce::dontSendNotification);
        decayValueLabel.setText (juce::String (juce::roundToInt (curDecay)) + " ms", juce::dontSendNotification);

        const int valW = 64;
        decayPopupSlider.setBounds (px + 8, py + 26, popW - valW - 20, 22);
        decayValueLabel.setBounds  (px + popW - valW - 8, py + 26, valW, 22);
        decayCloseBtn.setBounds    (px + popW - 40, py + 3, 32, 16);

        decayPopupSlider.setVisible (true);
        decayValueLabel.setVisible (true);
        decayCloseBtn.setVisible (true);
        decayPopupSlider.toFront (true);
        decayValueLabel.toFront (true);
        decayCloseBtn.toFront (true);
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

    juce::Slider decayPopupSlider;
    juce::Label decayValueLabel;
    juce::TextButton decayCloseBtn;
    juce::Rectangle<int> decayPopupBounds;
    int decayEditNodeIdx = -1;

    uint32_t lastRev = 0;
    float lastPlayhead = -2.0f;
    float lastBasePos = -1.0f;
};


