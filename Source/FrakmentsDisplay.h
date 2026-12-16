#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "FrakmentsCore.h"
#include <functional>

class FrakmentsDisplay final : public juce::Component,
                               public juce::FileDragAndDropTarget,
                               private juce::Timer
{
public:
    explicit FrakmentsDisplay (juce::AudioProcessorValueTreeState& state)
        : apvts (state)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        startTimerHz (24);
    }

    std::function<void()> onSelectionChanged;
    std::function<void (const juce::File&)> onAudioFile;
    std::function<void()> onExpand;
    std::function<void (int)> onSaveNodeRequested;

    void setStore (frakments::FrakmentsStore* s, const juce::String& prefix, bool big = false)
    {
        store = s;
        unitPrefix = prefix;
        bigMode = big;
        posRaw   = apvts.getRawParameterValue (prefix + "frk_pos");
        noiseRaw = apvts.getRawParameterValue (prefix + "frk_noise");
        hoveredCloudIdx = -1;
        previewingCloudIdx = -1;
        draggingFromCloud = -1;
        draggingTimelineNode = -1;
        lastRev = 0;
        repaint();
    }

    static bool isSupportedAudioFile (const juce::String& path)
    {
        const auto ext = juce::File (path).getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".mp3" || ext == ".aif" || ext == ".aiff" || ext == ".flac";
    }

    static bool isSupportedGrainFile (const juce::String& path)
    {
        return juce::File (path).getFileExtension().toLowerCase() == ".frkgrain";
    }

    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (const auto& f : files)
            if (isSupportedAudioFile (f) || isSupportedGrainFile (f))
                return true;
        return false;
    }

    void fileDragEnter (const juce::StringArray&, int, int) override { fileDragOver = true; repaint(); }
    void fileDragExit  (const juce::StringArray&) override           { fileDragOver = false; repaint(); }

    void filesDropped  (const juce::StringArray& files, int x, int) override
    {
        fileDragOver = false;
        for (const auto& f : files)
        {
            const juce::File file (f);
            if (isSupportedGrainFile (f))
            {
                if (store != nullptr)
                {
                    const float dropPos = xToTimelinePos (static_cast<float> (x));
                    if (store->loadGrainFile (file, dropPos))
                    {
                        enableUnitIfNeeded();
                        if (onSelectionChanged)
                            onSelectionChanged();
                    }
                }
                break;
            }
            if (isSupportedAudioFile (f))
            {
                if (onAudioFile)
                    onAudioFile (file);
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
        g.setColour (fileDragOver ? juce::Colour (0xff2ee6a6) : juce::Colour (0xff274770));
        g.drawRoundedRectangle (bounds, 7.0f, fileDragOver ? 1.8f : 1.0f);

        if (store == nullptr)
            return;

        const auto cloudArea    = getCloudArea();
        const auto timelineArea = getTimelineArea();

        g.setColour (juce::Colour (0xff0c121e));
        g.fillRoundedRectangle (cloudArea, 5.0f);

        g.setColour (juce::Colours::white.withAlpha (0.52f));
        g.setFont (juce::Font (juce::FontOptions (bigMode ? 11.5f : 9.5f, juce::Font::bold)));
        g.drawText (store->getSampleName().isNotEmpty() ? store->getSampleName() : "DROP AUDIO OR .FRKGRAIN",
                    cloudArea.toNearestInt().reduced (6, 3), juce::Justification::topRight);

        const auto& cloud = store->getCloud();
        const float orbR = bigMode ? 8.5f : 4.4f;

        for (int i = 0; i < static_cast<int> (cloud.size()); ++i)
        {
            const auto& f = cloud[(size_t) i];
            const float cx = cloudArea.getX() + cloudArea.getWidth() * f.cloudX;
            const float cy = cloudArea.getY() + cloudArea.getHeight() * f.cloudY;

            const bool hover = (i == hoveredCloudIdx);
            const bool activePreview = (i == previewingCloudIdx);
            g.setColour (f.colour.withAlpha (activePreview ? 0.60f : (hover ? 0.45f : 0.22f)));
            g.fillEllipse (cx - orbR * 1.9f, cy - orbR * 1.9f, orbR * 3.8f, orbR * 3.8f);
            g.setColour (f.colour);
            g.fillEllipse (cx - orbR, cy - orbR, orbR * 2.0f, orbR * 2.0f);

            if (hover || activePreview)
            {
                g.setColour (juce::Colours::white);
                g.drawEllipse (cx - orbR - 2.0f, cy - orbR - 2.0f, (orbR + 2.0f) * 2.0f, (orbR + 2.0f) * 2.0f, activePreview ? 1.8f : 1.2f);
            }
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
        const float noiseDesat = (noiseRaw != nullptr) ? std::clamp (noiseRaw->load (std::memory_order_relaxed), 0.0f, 1.0f) : 0.0f;
        auto desaturateCol = [noiseDesat] (juce::Colour c)
        {
            if (noiseDesat <= 0.001f)
                return c;
            const float luma = c.getPerceivedBrightness();
            return c.interpolatedWith (juce::Colour::fromFloatRGBA (luma, luma, luma, 1.0f), noiseDesat * 0.65f);
        };

        if (nodes.empty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.4f));
            g.setFont (juce::Font (juce::FontOptions (bigMode ? 11.5f : 9.5f)));
            g.drawText ("DRAG COLORED GRAINS OR .FRKGRAIN HERE", timelineArea.toNearestInt(), juce::Justification::centred);
        }
        else
        {
            const auto barRect = juce::Rectangle<float> (lineX0, lineY - barH * 0.5f, lineW, barH);
            if (nodes.size() == 1)
            {
                g.setColour (desaturateCol (nodes[0].colour).withAlpha (0.85f));
                g.fillRoundedRectangle (barRect, barH * 0.5f);
            }
            else
            {
                juce::ColourGradient grad (desaturateCol (nodes.front().colour), lineX0, lineY,
                                           desaturateCol (nodes.back().colour),  lineX1, lineY, false);
                for (const auto& n : nodes)
                    grad.addColour (juce::jlimit (0.0, 1.0, static_cast<double> (n.timelinePos)), desaturateCol (n.colour));
                g.setGradientFill (grad);
                g.fillRoundedRectangle (barRect, barH * 0.5f);
            }
        }

        float livePos = store->display.playhead01.load (std::memory_order_relaxed);
        const bool playing = livePos >= 0.0f;
        if (! playing)
            livePos = (posRaw != nullptr) ? posRaw->load (std::memory_order_relaxed) : 0.5f;
        const float curX = lineX0 + juce::jlimit (0.0f, 1.0f, livePos) * lineW;
        g.setColour (juce::Colours::white.withAlpha (playing ? 0.92f : 0.45f));
        g.drawLine (curX, timelineArea.getY() + 3.0f, curX, timelineArea.getBottom() - 3.0f, playing ? 2.0f : 1.2f);

        const int selIdx = store->getSelectedNodeIndex();
        const float nodeR = bigMode ? 9.0f : 5.8f;
        for (int i = 0; i < static_cast<int> (nodes.size()); ++i)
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

            if (bigMode && std::abs (n.pitchSemis) >= 0.5f)
            {
                g.setColour (juce::Colours::white.withAlpha (0.85f));
                g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
                const juce::String pTxt = (n.pitchSemis > 0 ? "+" : "") + juce::String (juce::roundToInt (n.pitchSemis)) + "st";
                g.drawText (pTxt, juce::roundToInt (nx - 18.0f), juce::roundToInt (lineY + nodeR + 2.0f), 36, 12, juce::Justification::centred);
            }
        }

        if (draggingFromCloud >= 0 && draggingFromCloud < static_cast<int> (cloud.size()))
        {
            const auto col = cloud[(size_t) draggingFromCloud].colour;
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
        const int h = findCloudOrbAt (e.position);
        if (h != hoveredCloudIdx)
        {
            hoveredCloudIdx = h;
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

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

        const int cloudIdx = findCloudOrbAt (e.position);
        if (cloudIdx >= 0)
        {
            previewingCloudIdx = cloudIdx;
            store->startOrbPreview (cloudIdx);
            draggingFromCloud = cloudIdx;
            dragPos = e.position;
            repaint();
        }
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        const int nodeIdx = findTimelineNodeAt (e.position);
        if (bigMode && nodeIdx >= 0)
        {
            store->selectNode (nodeIdx);
            if (onSelectionChanged) onSelectionChanged();
            if (onSaveNodeRequested) onSaveNodeRequested (nodeIdx);
            return;
        }

        const int cloudIdx = findCloudOrbAt (e.position);
        if (cloudIdx >= 0)
        {
            const float curPos = (posRaw != nullptr) ? posRaw->load (std::memory_order_relaxed) : 0.5f;
            store->addNode (cloudIdx, curPos);
            if (onSelectionChanged) onSelectionChanged();
            repaint();
            return;
        }

        if (! bigMode && getCloudArea().contains (e.position) && onExpand)
            onExpand();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        if (draggingTimelineNode >= 0)
        {
            const float p = xToTimelinePos (e.position.x);
            store->moveNode (draggingTimelineNode, p);
            draggingTimelineNode = store->getSelectedNodeIndex();
            if (onSelectionChanged) onSelectionChanged();
            repaint();
        }
        else if (draggingFromCloud >= 0)
        {
            dragPos = e.position;
            repaint();
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (store == nullptr) return;

        if (previewingCloudIdx >= 0)
        {
            store->stopOrbPreview();
            previewingCloudIdx = -1;
        }

        if (draggingFromCloud >= 0)
        {
            if (getTimelineArea().expanded (0.0f, 12.0f).contains (e.position))
            {
                store->addNode (draggingFromCloud, xToTimelinePos (e.position.x));
                if (onSelectionChanged) onSelectionChanged();
            }
            draggingFromCloud = -1;
            repaint();
        }
        draggingTimelineNode = -1;
    }

private:
    void enableUnitIfNeeded()
    {
        if (unitPrefix.isEmpty())
            return;

        if (auto* p = apvts.getParameter (unitPrefix + "on"))
        {
            if (p->getValue() < 0.5f)
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (1.0f);
                p->endChangeGesture();
            }
        }
    }

    juce::Rectangle<float> getCloudArea() const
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

    float xToTimelinePos (float x) const
    {
        const auto tl = getTimelineArea();
        const float padX = bigMode ? 14.0f : 9.0f;
        const float x0 = tl.getX() + padX;
        const float w  = std::max (8.0f, tl.getWidth() - padX * 2.0f);
        return juce::jlimit (0.0f, 1.0f, (x - x0) / w);
    }

    int findCloudOrbAt (juce::Point<float> pos) const
    {
        if (store == nullptr) return -1;
        const auto area = getCloudArea();
        if (! area.contains (pos)) return -1;

        const auto& cloud = store->getCloud();
        float bestDist = bigMode ? 17.0f : 10.0f;
        int best = -1;
        for (int i = 0; i < static_cast<int> (cloud.size()); ++i)
        {
            const float cx = area.getX() + area.getWidth() * cloud[(size_t) i].cloudX;
            const float cy = area.getY() + area.getHeight() * cloud[(size_t) i].cloudY;
            const float d = pos.getDistanceFrom ({ cx, cy });
            if (d < bestDist) { bestDist = d; best = i; }
        }
        return best;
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
        for (int i = 0; i < static_cast<int> (nodes.size()); ++i)
        {
            const float nx = x0 + nodes[(size_t) i].timelinePos * w;
            const float d = pos.getDistanceFrom ({ nx, y });
            if (d < bestDist) { bestDist = d; best = i; }
        }
        return best;
    }

    void timerCallback() override
    {
        if (store == nullptr || ! isVisible())
            return;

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
    frakments::FrakmentsStore* store = nullptr;
    juce::String unitPrefix;
    std::atomic<float>* posRaw = nullptr;
    std::atomic<float>* noiseRaw = nullptr;

    bool bigMode = false;
    bool fileDragOver = false;
    int hoveredCloudIdx = -1;
    int previewingCloudIdx = -1;
    int draggingFromCloud = -1;
    int draggingTimelineNode = -1;
    juce::Point<float> dragPos;

    uint32_t lastRev = 0;
    float lastPlayhead = -2.0f;
    float lastBasePos = -1.0f;
};
