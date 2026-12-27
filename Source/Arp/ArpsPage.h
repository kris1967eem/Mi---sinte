#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include "ArpSystem.h"
#include "ArpTypes.h"

namespace arp_ui
{
    inline constexpr int kDesignW    = 1000;
    inline constexpr int kDesignH    = 478;
    inline constexpr int kVisibleCols = 16;
    inline constexpr int kSeqRows    = 16;
    inline constexpr int kGutterW    = 48;

    inline juce::String noteName (int midiNote)
    {
        static const char* const kNames[12] = {
            "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
        };
        const int clamped = std::clamp (midiNote, 0, 127);
        const int oct = (clamped / 12) - 1;
        return juce::String (kNames[clamped % 12]) + juce::String (oct);
    }

    inline bool isBlackKey (int midiNote) noexcept
    {
        const int pc = ((midiNote % 12) + 12) % 12;
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    }

    inline juce::File getPresetsDirectory()
    {
        auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                       .getChildFile ("DIFFRAKT")
                       .getChildFile ("ARPs");
        if (! dir.exists())
            dir.createDirectory();
        return dir;
    }

    inline void styleButton (juce::TextButton& btn, juce::Colour accent, bool toggle = false)
    {
        const auto darkTxt = accent.getPerceivedBrightness() > 0.55f
                                 ? juce::Colour (0xff0b0e13)
                                 : juce::Colours::white;
        btn.setClickingTogglesState (toggle);
        btn.setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff191d26));
        btn.setColour (juce::TextButton::buttonOnColourId, accent);
        btn.setColour (juce::TextButton::textColourOffId,  juce::Colours::white.withAlpha (0.82f));
        btn.setColour (juce::TextButton::textColourOnId,   darkTxt);
    }

    inline void styleCombo (juce::ComboBox& box, juce::Colour accent)
    {
        box.setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff141820));
        box.setColour (juce::ComboBox::outlineColourId,    juce::Colour (0xff2e3442));
        box.setColour (juce::ComboBox::textColourId,       juce::Colours::white.withAlpha (0.90f));
        box.setColour (juce::ComboBox::arrowColourId,      accent);
    }

    inline void styleSlider (juce::Slider& sl, juce::Colour accent)
    {
        sl.setSliderStyle (juce::Slider::LinearBar);
        sl.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 58, 18);
        sl.setColour (juce::Slider::backgroundColourId, juce::Colour (0xff141820));
        sl.setColour (juce::Slider::trackColourId,      accent.withAlpha (0.58f));
        sl.setColour (juce::Slider::textBoxOutlineColourId, juce::Colour (0xff2e3442));
        sl.setColour (juce::Slider::textBoxTextColourId,    juce::Colours::white.withAlpha (0.92f));
        sl.setColour (juce::Slider::thumbColourId,          accent.brighter (0.35f));
    }

    inline void drawGlassFrame (juce::Graphics& g, juce::Rectangle<float> r, float radius = 6.0f)
    {
        juce::ColourGradient bg (juce::Colour (0xff11141b), r.getX(), r.getY(),
                                 juce::Colour (0xff171b24), r.getX(), r.getBottom(), false);
        g.setGradientFill (bg);
        g.fillRoundedRectangle (r, radius);
        g.setColour (juce::Colour (0xff2d3340));
        g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
    }

    // =========================================================================
    //  Grid interactivo: modo ARP (pads) / modo SEQ (piano roll) / Playback
    // =========================================================================
    class ArpGridCanvas final : public juce::Component,
                                public juce::FileDragAndDropTarget
    {
    public:
        std::function<void()> onPatternEdited;
        std::function<void (const juce::File&)> onMidiFileDropped;

        void setContext (arp_core::ArpEngine* eng,
                         int slotIndex,
                         int pageIndex,
                         int totalSteps,
                         bool seqMode,
                         bool playbackMode,
                         int seqBaseNote,
                         juce::Colour col)
        {
            engine      = eng;
            slotIdx     = std::clamp (slotIndex, 0, arp_core::kNumPatternSlots - 1);
            pageIdx     = std::clamp (pageIndex, 0, 3);
            numSteps    = std::clamp (totalSteps, 1, arp_core::kMaxSteps);
            isSeq       = seqMode;
            isPlayback  = playbackMode;
            baseNote    = std::clamp (seqBaseNote, 12, 127 - kSeqRows);
            accent      = col;
            repaint();
        }

        void setPlayhead (int stepIdx, float phase01, bool playing)
        {
            if (playheadStep != stepIdx || std::abs (playheadPhase - phase01) > 0.01f || isPlaying != playing)
            {
                playheadStep  = stepIdx;
                playheadPhase = phase01;
                isPlaying     = playing;
                repaint();
            }
        }

        void setDragHighlight (bool shouldShow)
        {
            if (dragHover != shouldShow)
            {
                dragHover = shouldShow;
                repaint();
            }
        }

        // --- FileDragAndDropTarget (.mid / .midi) ---
        bool isInterestedInFileDrag (const juce::StringArray& files) override
        {
            for (const auto& f : files)
            {
                const auto ext = juce::File (f).getFileExtension().toLowerCase();
                if (ext == ".mid" || ext == ".midi")
                    return true;
            }
            return false;
        }

        void fileDragEnter (const juce::StringArray&, int, int) override { setDragHighlight (true); }
        void fileDragExit  (const juce::StringArray&) override           { setDragHighlight (false); }

        void filesDropped (const juce::StringArray& files, int, int) override
        {
            setDragHighlight (false);
            for (const auto& path : files)
            {
                juce::File f (path);
                const auto ext = f.getFileExtension().toLowerCase();
                if (ext == ".mid" || ext == ".midi")
                {
                    if (onMidiFileDropped)
                        onMidiFileDropped (f);
                    return;
                }
            }
        }

        void paint (juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds().toFloat();
            drawGlassFrame (g, bounds, 6.0f);

            if (engine == nullptr)
                return;

            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            const float gutterW = (float) kGutterW * s;
            const auto gridArea = bounds.withTrimmedLeft (gutterW).reduced (4.0f, 4.0f);
            const auto gutterArea = bounds.withWidth (gutterW).reduced (2.0f, 4.0f);

            if (isPlayback)
            {
                paintPlayback (g, gridArea, gutterArea, s);
            }
            else if (isSeq)
            {
                paintSeq (g, gridArea, gutterArea, s);
            }
            else
            {
                paintArp (g, gridArea, gutterArea, s);
            }

            if (dragHover)
            {
                g.setColour (accent.withAlpha (0.20f));
                g.fillRoundedRectangle (bounds.reduced (2.0f), 6.0f);
                g.setColour (accent);
                g.drawRoundedRectangle (bounds.reduced (2.0f), 6.0f, 2.0f);
                g.setFont (juce::Font (juce::FontOptions (15.0f * s, juce::Font::bold)));
                g.setColour (juce::Colours::white);
                g.drawText ("DROP .MID FILE HERE", bounds, juce::Justification::centred);
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (engine == nullptr || isPlayback)
                return;

            const auto gridArea = getGridArea();
            if (! gridArea.contains (e.position))
                return;

            const int col = getColAtX (e.position.x, gridArea);
            const int stepIdx = pageIdx * kVisibleCols + col;
            if (stepIdx < 0 || stepIdx >= arp_core::kMaxSteps)
                return;

            auto& pattern = engine->getEditableBank().slots[(size_t) slotIdx];
            auto& step = pattern.steps[(size_t) stepIdx];

            if (! isSeq)
            {
                if (e.mods.isRightButtonDown())
                {
                    step.active = false;
                    arpPaintState = false;
                }
                else
                {
                    arpPaintState = ! step.active;
                    step.active = arpPaintState;
                    if (step.active && step.noteCount == 0)
                        step.addNote (60, 100);
                }
                arpDragging = true;
                lastPaintStep = stepIdx;
                commit();
                return;
            }

            // Modo SEQ (piano roll)
            const int note = getNoteAtY (e.position.y, gridArea);
            if (note < 0 || note > 127)
                return;

            if (e.mods.isRightButtonDown())
            {
                step.removeNote (note);
                if (step.noteCount == 0)
                    step.active = false;
                commit();
                return;
            }

            bool exists = false;
            for (std::uint8_t k = 0; k < step.noteCount; ++k)
                if (step.notes[k].note == note)
                    exists = true;

            seqDragStep  = stepIdx;
            seqDragNote  = note;
            seqDragMoved = false;
            seqExisted   = exists;

            if (! exists)
            {
                step.addNote (note, 100);
                commit();
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (engine == nullptr || isPlayback)
                return;

            const auto gridArea = getGridArea();

            if (! isSeq && arpDragging)
            {
                const int col = getColAtX (e.position.x, gridArea);
                const int stepIdx = pageIdx * kVisibleCols + col;
                if (stepIdx >= 0 && stepIdx < arp_core::kMaxSteps && stepIdx != lastPaintStep)
                {
                    auto& step = engine->getEditableBank().slots[(size_t) slotIdx].steps[(size_t) stepIdx];
                    step.active = arpPaintState;
                    if (step.active && step.noteCount == 0)
                        step.addNote (60, 100);
                    lastPaintStep = stepIdx;
                    commit();
                }
                return;
            }

            if (isSeq && seqDragStep >= 0 && seqDragNote >= 0)
            {
                const int newNote = getNoteAtY (e.position.y, gridArea);
                if (newNote >= 0 && newNote <= 127 && newNote != seqDragNote)
                {
                    auto& step = engine->getEditableBank().slots[(size_t) slotIdx].steps[(size_t) seqDragStep];
                    step.removeNote (seqDragNote);
                    step.addNote (newNote, 100);
                    seqDragNote  = newNote;
                    seqDragMoved = true;
                    commit();
                }
            }
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (engine == nullptr)
                return;

            if (isSeq && seqDragStep >= 0 && seqDragNote >= 0 && seqExisted && ! seqDragMoved)
            {
                auto& step = engine->getEditableBank().slots[(size_t) slotIdx].steps[(size_t) seqDragStep];
                step.removeNote (seqDragNote);
                if (step.noteCount == 0)
                    step.active = false;
                commit();
            }

            arpDragging   = false;
            lastPaintStep = -1;
            seqDragStep   = -1;
            seqDragNote   = -1;
            seqDragMoved  = false;
            seqExisted    = false;
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (engine == nullptr || isPlayback || ! isSeq)
                return;

            const auto gridArea = getGridArea();
            if (! gridArea.contains (e.position))
                return;

            const int col = getColAtX (e.position.x, gridArea);
            const int stepIdx = pageIdx * kVisibleCols + col;
            const int note = getNoteAtY (e.position.y, gridArea);
            if (stepIdx >= 0 && stepIdx < arp_core::kMaxSteps && note >= 0 && note <= 127)
            {
                auto& step = engine->getEditableBank().slots[(size_t) slotIdx].steps[(size_t) stepIdx];
                step.removeNote (note);
                if (step.noteCount == 0)
                    step.active = false;
                commit();
            }
        }

    private:
        void commit()
        {
            engine->commitBank();
            repaint();
            if (onPatternEdited)
                onPatternEdited();
        }

        juce::Rectangle<float> getGridArea() const noexcept
        {
            const auto bounds = getLocalBounds().toFloat();
            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            const float gutterW = (float) kGutterW * s;
            return bounds.withTrimmedLeft (gutterW).reduced (4.0f, 4.0f);
        }

        int getColAtX (float px, juce::Rectangle<float> gridArea) const noexcept
        {
            const float norm = (px - gridArea.getX()) / std::max (1.0f, gridArea.getWidth());
            return std::clamp ((int) std::floor (norm * (float) kVisibleCols), 0, kVisibleCols - 1);
        }

        int getNoteAtY (float py, juce::Rectangle<float> gridArea) const noexcept
        {
            const float norm = (py - gridArea.getY()) / std::max (1.0f, gridArea.getHeight());
            const int rowFromTop = std::clamp ((int) std::floor (norm * (float) kSeqRows), 0, kSeqRows - 1);
            return baseNote + (kSeqRows - 1 - rowFromTop);
        }

        void paintArp (juce::Graphics& g,
                       juce::Rectangle<float> gridArea,
                       juce::Rectangle<float> gutterArea,
                       float s)
        {
            g.setColour (accent.withAlpha (0.85f));
            g.setFont (juce::Font (juce::FontOptions (9.5f * s, juce::Font::bold)));
            g.drawText ("ARP\nSTEPS", gutterArea, juce::Justification::centred);

            const auto& pattern = engine->getEditableBank().slots[(size_t) slotIdx];
            const float colW = gridArea.getWidth() / (float) kVisibleCols;
            const int startStep = pageIdx * kVisibleCols;

            for (int c = 0; c < kVisibleCols; ++c)
            {
                const int stepIdx = startStep + c;
                const bool inRange = (stepIdx < numSteps);
                const bool isBeat  = (stepIdx % 4 == 0);
                const bool isHead  = (isPlaying && stepIdx == playheadStep);
                const auto& st     = pattern.steps[(size_t) stepIdx];

                auto cell = juce::Rectangle<float> (
                    gridArea.getX() + (float) c * colW + 2.0f,
                    gridArea.getY() + 2.0f,
                    colW - 4.0f,
                    gridArea.getHeight() - 4.0f);

                // Fondo columna
                g.setColour (isBeat ? juce::Colour (0xff1c222e) : juce::Colour (0xff141821));
                g.fillRoundedRectangle (cell, 5.0f);

                if (st.active && inRange)
                {
                    const float padTop = cell.getY() + 22.0f * s;
                    const float padBottom = cell.getBottom() - 8.0f * s;
                    const float fullH = std::max (8.0f, padBottom - padTop);
                    const float fillH = fullH * std::clamp (st.velo1, 0.12f, 1.0f);

                    auto pad = juce::Rectangle<float> (cell.getX() + 3.0f, padTop, cell.getWidth() - 6.0f, fullH);
                    g.setColour (accent.withAlpha (0.14f));
                    g.fillRoundedRectangle (pad, 4.0f);

                    auto fill = juce::Rectangle<float> (pad.getX(), padBottom - fillH, pad.getWidth(), fillH);
                    juce::ColourGradient grad (accent.brighter (0.20f), fill.getX(), fill.getY(),
                                               accent.darker (0.25f), fill.getX(), fill.getBottom(), false);
                    g.setGradientFill (grad);
                    g.fillRoundedRectangle (fill, 4.0f);

                    if (st.tie)
                    {
                        g.setColour (juce::Colours::white.withAlpha (0.75f));
                        g.fillRoundedRectangle (cell.getRight() - 4.0f, cell.getCentreY() - 5.0f * s, 9.0f, 10.0f * s, 3.0f);
                    }
                    if (st.slide)
                    {
                        g.setColour (juce::Colour (0xffffe066));
                        g.fillEllipse (cell.getCentreX() - 4.0f * s, padTop - 9.0f * s, 8.0f * s, 8.0f * s);
                    }
                }
                else if (! inRange)
                {
                    g.setColour (juce::Colour (0x880a0c10));
                    g.fillRoundedRectangle (cell, 5.0f);
                }

                // Numero de paso
                g.setFont (juce::Font (juce::FontOptions (9.5f * s, isBeat ? juce::Font::bold : juce::Font::plain)));
                g.setColour (inRange ? (isBeat ? accent.withAlpha (0.95f) : juce::Colours::white.withAlpha (0.55f))
                                     : juce::Colours::white.withAlpha (0.20f));
                g.drawText (juce::String (stepIdx + 1),
                            cell.withHeight (16.0f * s),
                            juce::Justification::centred);

                // Borde playhead
                if (isHead)
                {
                    g.setColour (accent.brighter (0.4f));
                    g.drawRoundedRectangle (cell.reduced (0.5f), 5.0f, 2.0f);
                }
                else
                {
                    g.setColour (st.active && inRange ? accent.withAlpha (0.55f) : juce::Colour (0xff272d39));
                    g.drawRoundedRectangle (cell.reduced (0.5f), 5.0f, 1.0f);
                }
            }
        }

        void paintSeq (juce::Graphics& g,
                       juce::Rectangle<float> gridArea,
                       juce::Rectangle<float> gutterArea,
                       float s)
        {
            const auto& pattern = engine->getEditableBank().slots[(size_t) slotIdx];
            const float colW = gridArea.getWidth() / (float) kVisibleCols;
            const float rowH = gridArea.getHeight() / (float) kSeqRows;
            const int startStep = pageIdx * kVisibleCols;

            // Filas (piano gutter + fondo de filas)
            for (int r = 0; r < kSeqRows; ++r)
            {
                const int midiNote = baseNote + (kSeqRows - 1 - r);
                const bool blk = isBlackKey (midiNote);
                const bool isC = (midiNote % 12 == 0);
                const float y = gridArea.getY() + (float) r * rowH;

                g.setColour (blk ? juce::Colour (0xff10131a) : juce::Colour (0xff171c26));
                g.fillRect (gridArea.getX(), y, gridArea.getWidth(), rowH);

                // Tecla izquierda
                auto keyRect = juce::Rectangle<float> (gutterArea.getX(), y + 0.5f, gutterArea.getWidth() - 1.0f, rowH - 1.0f);
                g.setColour (blk ? juce::Colour (0xff12151c) : (isC ? accent.withAlpha (0.22f) : juce::Colour (0xff252b38)));
                g.fillRoundedRectangle (keyRect, 2.0f);
                g.setFont (juce::Font (juce::FontOptions (8.5f * s, isC ? juce::Font::bold : juce::Font::plain)));
                g.setColour (isC ? accent.brighter (0.25f) : juce::Colours::white.withAlpha (blk ? 0.35f : 0.65f));
                g.drawText (noteName (midiNote), keyRect.reduced (2.0f, 0.0f), juce::Justification::centredRight);

                g.setColour (isC ? accent.withAlpha (0.26f) : juce::Colour (0xff232936));
                g.drawHorizontalLine (juce::roundToInt (y), gridArea.getX(), gridArea.getRight());
            }

            // Lineas verticales y pasos fuera de rango
            for (int c = 0; c < kVisibleCols; ++c)
            {
                const int stepIdx = startStep + c;
                const bool inRange = (stepIdx < numSteps);
                const bool isBeat  = (stepIdx % 4 == 0);
                const float x = gridArea.getX() + (float) c * colW;

                if (! inRange)
                {
                    g.setColour (juce::Colour (0x800a0c10));
                    g.fillRect (x, gridArea.getY(), colW, gridArea.getHeight());
                }

                if (isPlaying && stepIdx == playheadStep)
                {
                    g.setColour (accent.withAlpha (0.14f));
                    g.fillRect (x, gridArea.getY(), colW, gridArea.getHeight());
                    g.setColour (accent.brighter (0.3f));
                    g.fillRect (x, gridArea.getY(), colW, 2.5f);
                }

                g.setColour (isBeat ? juce::Colour (0xff363e50) : juce::Colour (0xff222835));
                g.drawVerticalLine (juce::roundToInt (x), gridArea.getY(), gridArea.getBottom());

                // Notas del paso
                const auto& st = pattern.steps[(size_t) stepIdx];
                if (st.active && st.noteCount > 0)
                {
                    for (std::uint8_t k = 0; k < st.noteCount; ++k)
                    {
                        const int nn = st.notes[k].note;
                        if (nn < baseNote || nn >= baseNote + kSeqRows)
                            continue;
                        const int rowFromTop = (kSeqRows - 1) - (nn - baseNote);
                        const float ny = gridArea.getY() + (float) rowFromTop * rowH + 1.5f;
                        const float extraW = st.tie ? 4.0f : 0.0f;
                        auto noteRect = juce::Rectangle<float> (x + 1.5f, ny, colW - 3.0f + extraW, rowH - 3.0f);

                        const float alpha = (inRange ? 0.50f : 0.20f) + 0.48f * std::clamp (st.velo1, 0.0f, 1.0f);
                        g.setColour (accent.withAlpha (alpha));
                        g.fillRoundedRectangle (noteRect, 3.0f);
                        g.setColour (st.slide ? juce::Colour (0xffffe066) : accent.brighter (0.4f).withAlpha (inRange ? 0.9f : 0.35f));
                        g.drawRoundedRectangle (noteRect, 3.0f, st.slide ? 1.5f : 0.8f);
                    }
                }
            }
        }

        void paintPlayback (juce::Graphics& g,
                            juce::Rectangle<float> gridArea,
                            juce::Rectangle<float> gutterArea,
                            float s)
        {
            g.setColour (accent.withAlpha (0.85f));
            g.setFont (juce::Font (juce::FontOptions (9.5f * s, juce::Font::bold)));
            g.drawText ("MIDI\nCLIP", gutterArea, juce::Justification::centred);

            const auto clip = engine->getMidiClipSlot().getMessageOwner();
            if (clip == nullptr || clip->noteCount == 0)
            {
                g.setColour (juce::Colours::white.withAlpha (0.45f));
                g.setFont (juce::Font (juce::FontOptions (13.0f * s, juce::Font::bold)));
                g.drawText ("Drag & drop a .MID file here (or click LOAD .MID)",
                            gridArea, juce::Justification::centred);
                return;
            }

            int minNote = 127, maxNote = 0;
            for (int i = 0; i < clip->noteCount; ++i)
            {
                minNote = std::min (minNote, (int) clip->notes[(size_t) i].note);
                maxNote = std::max (maxNote, (int) clip->notes[(size_t) i].note);
            }
            const int pitchSpan = std::max (12, (maxNote - minNote) + 2);
            const double lenPpq = std::max (0.25, clip->loopLengthPpq);

            // Rejilla de tiempos
            const int numBeats = (int) std::ceil (lenPpq);
            for (int b = 0; b <= numBeats; ++b)
            {
                const float bx = gridArea.getX() + gridArea.getWidth() * (float) ((double) b / lenPpq);
                g.setColour ((b % 4 == 0) ? juce::Colour (0xff384154) : juce::Colour (0xff232936));
                g.drawVerticalLine (juce::roundToInt (bx), gridArea.getY(), gridArea.getBottom());
            }

            // Notas del clip
            for (int i = 0; i < clip->noteCount; ++i)
            {
                const auto& n = clip->notes[(size_t) i];
                const float x1 = gridArea.getX() + gridArea.getWidth() * (float) (n.startPpq / lenPpq);
                const float x2 = gridArea.getX() + gridArea.getWidth() * (float) (n.endPpq / lenPpq);
                const float normY = (float) (n.note - minNote + 1) / (float) pitchSpan;
                const float nh = std::max (4.0f, gridArea.getHeight() / (float) pitchSpan - 1.0f);
                const float ny = gridArea.getBottom() - normY * gridArea.getHeight();
                auto nr = juce::Rectangle<float> (x1, ny, std::max (3.0f, x2 - x1 - 1.0f), nh);
                g.setColour (accent.withAlpha (0.45f + 0.50f * n.velocity));
                g.fillRoundedRectangle (nr, 2.0f);
            }

            if (isPlaying)
            {
                const float px = gridArea.getX() + gridArea.getWidth() * std::clamp (playheadPhase, 0.0f, 1.0f);
                g.setColour (juce::Colours::white.withAlpha (0.90f));
                g.fillRect (px - 1.0f, gridArea.getY(), 2.0f, gridArea.getHeight());
            }
        }

        arp_core::ArpEngine* engine = nullptr;
        int   slotIdx = 0;
        int   pageIdx = 0;
        int   numSteps = 16;
        int   baseNote = 48;
        int   playheadStep = -1;
        float playheadPhase = 0.0f;
        bool  isSeq = false;
        bool  isPlayback = false;
        bool  isPlaying = false;
        bool  dragHover = false;
        juce::Colour accent { 0xff36d8e6 };

        bool arpDragging = false;
        bool arpPaintState = true;
        int  lastPaintStep = -1;

        int  seqDragStep = -1;
        int  seqDragNote = -1;
        bool seqDragMoved = false;
        bool seqExisted = false;
    };

    // =========================================================================
    //  Carril de barras VELO 1 / VELO 2 (listo para Matriz de Modulacion)
    // =========================================================================
    class ArpVeloLane final : public juce::Component
    {
    public:
        explicit ArpVeloLane (int laneIndex, const juce::String& laneTitle)
            : lane (laneIndex), title (laneTitle) {}

        std::function<void()> onPatternEdited;

        void setContext (arp_core::ArpEngine* eng, int slotIndex, int pageIndex, int totalSteps, juce::Colour col)
        {
            engine   = eng;
            slotIdx  = std::clamp (slotIndex, 0, arp_core::kNumPatternSlots - 1);
            pageIdx  = std::clamp (pageIndex, 0, 3);
            numSteps = std::clamp (totalSteps, 1, arp_core::kMaxSteps);
            accent   = col;
            repaint();
        }

        void setPlayhead (int stepIdx, bool playing)
        {
            if (playheadStep != stepIdx || isPlaying != playing)
            {
                playheadStep = stepIdx;
                isPlaying = playing;
                repaint();
            }
        }

        void paint (juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds().toFloat();
            drawGlassFrame (g, bounds, 5.0f);

            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            const float gutterW = (float) kGutterW * s;
            const auto laneArea = bounds.withTrimmedLeft (gutterW).reduced (4.0f, 3.0f);
            const auto gutterArea = bounds.withWidth (gutterW).reduced (2.0f, 2.0f);

            g.setColour (accent.withAlpha (0.90f));
            g.setFont (juce::Font (juce::FontOptions (9.0f * s, juce::Font::bold)));
            g.drawText (title, gutterArea, juce::Justification::centred);

            if (engine == nullptr)
                return;

            const auto& pattern = engine->getEditableBank().slots[(size_t) slotIdx];
            const float colW = laneArea.getWidth() / (float) kVisibleCols;
            const int startStep = pageIdx * kVisibleCols;

            for (int c = 0; c < kVisibleCols; ++c)
            {
                const int stepIdx = startStep + c;
                const bool inRange = (stepIdx < numSteps);
                const auto& st = pattern.steps[(size_t) stepIdx];
                const float val = std::clamp (lane == 0 ? st.velo1 : st.velo2, 0.0f, 1.0f);

                auto colRect = juce::Rectangle<float> (
                    laneArea.getX() + (float) c * colW + 2.0f,
                    laneArea.getY(),
                    colW - 4.0f,
                    laneArea.getHeight());

                g.setColour (juce::Colour (0xff10131a));
                g.fillRoundedRectangle (colRect, 2.0f);

                const float barH = std::max (2.0f, colRect.getHeight() * val);
                auto bar = juce::Rectangle<float> (colRect.getX() + 1.0f, colRect.getBottom() - barH,
                                                   colRect.getWidth() - 2.0f, barH);
                const float alpha = ! inRange ? 0.14f : (st.active ? 0.88f : 0.30f);
                g.setColour (accent.withAlpha (alpha));
                g.fillRoundedRectangle (bar, 2.0f);

                if (isPlaying && stepIdx == playheadStep)
                {
                    g.setColour (juce::Colours::white.withAlpha (0.80f));
                    g.drawRoundedRectangle (colRect, 2.0f, 1.2f);
                }
            }
        }

        void mouseDown (const juce::MouseEvent& e) override { applyAt (e.position); }
        void mouseDrag (const juce::MouseEvent& e) override { applyAt (e.position); }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (engine == nullptr)
                return;
            const auto laneArea = getLaneArea();
            if (! laneArea.contains (e.position))
                return;
            const int col = getColAtX (e.position.x, laneArea);
            const int stepIdx = pageIdx * kVisibleCols + col;
            if (stepIdx < 0 || stepIdx >= arp_core::kMaxSteps)
                return;
            auto& st = engine->getEditableBank().slots[(size_t) slotIdx].steps[(size_t) stepIdx];
            if (lane == 0) st.velo1 = 0.85f;
            else           st.velo2 = 0.50f;
            engine->commitBank();
            repaint();
            if (onPatternEdited) onPatternEdited();
        }

    private:
        juce::Rectangle<float> getLaneArea() const noexcept
        {
            const auto bounds = getLocalBounds().toFloat();
            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            return bounds.withTrimmedLeft ((float) kGutterW * s).reduced (4.0f, 3.0f);
        }

        int getColAtX (float px, juce::Rectangle<float> area) const noexcept
        {
            const float norm = (px - area.getX()) / std::max (1.0f, area.getWidth());
            return std::clamp ((int) std::floor (norm * (float) kVisibleCols), 0, kVisibleCols - 1);
        }

        void applyAt (juce::Point<float> pos)
        {
            if (engine == nullptr)
                return;
            const auto area = getLaneArea();
            const int col = getColAtX (pos.x, area);
            const int stepIdx = pageIdx * kVisibleCols + col;
            if (stepIdx < 0 || stepIdx >= arp_core::kMaxSteps)
                return;

            const float val = std::clamp (1.0f - (pos.y - area.getY()) / std::max (1.0f, area.getHeight()), 0.0f, 1.0f);
            auto& st = engine->getEditableBank().slots[(size_t) slotIdx].steps[(size_t) stepIdx];
            if (lane == 0) st.velo1 = val;
            else           st.velo2 = val;

            engine->commitBank();
            repaint();
            if (onPatternEdited)
                onPatternEdited();
        }

        int lane = 0;
        juce::String title;
        arp_core::ArpEngine* engine = nullptr;
        int  slotIdx = 0;
        int  pageIdx = 0;
        int  numSteps = 16;
        int  playheadStep = -1;
        bool isPlaying = false;
        juce::Colour accent { 0xff36d8e6 };
    };

    // =========================================================================
    //  Tira TIE (ligadura / sustain) + SLIDE (glide por paso)
    // =========================================================================
    class ArpTieSlideStrip final : public juce::Component
    {
    public:
        std::function<void()> onPatternEdited;

        void setContext (arp_core::ArpEngine* eng, int slotIndex, int pageIndex, int totalSteps, juce::Colour col)
        {
            engine   = eng;
            slotIdx  = std::clamp (slotIndex, 0, arp_core::kNumPatternSlots - 1);
            pageIdx  = std::clamp (pageIndex, 0, 3);
            numSteps = std::clamp (totalSteps, 1, arp_core::kMaxSteps);
            accent   = col;
            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds().toFloat();
            drawGlassFrame (g, bounds, 5.0f);

            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            const float gutterW = (float) kGutterW * s;
            const auto area = bounds.withTrimmedLeft (gutterW).reduced (4.0f, 2.0f);
            const float halfH = area.getHeight() * 0.5f;

            g.setFont (juce::Font (juce::FontOptions (8.5f * s, juce::Font::bold)));
            g.setColour (juce::Colours::white.withAlpha (0.80f));
            g.drawText ("TIE",   juce::Rectangle<float> (2.0f, area.getY(), gutterW - 4.0f, halfH), juce::Justification::centred);
            g.setColour (juce::Colour (0xffffe066));
            g.drawText ("SLIDE", juce::Rectangle<float> (2.0f, area.getY() + halfH, gutterW - 4.0f, halfH), juce::Justification::centred);

            if (engine == nullptr)
                return;

            const auto& pattern = engine->getEditableBank().slots[(size_t) slotIdx];
            const float colW = area.getWidth() / (float) kVisibleCols;
            const int startStep = pageIdx * kVisibleCols;

            for (int c = 0; c < kVisibleCols; ++c)
            {
                const int stepIdx = startStep + c;
                const bool inRange = (stepIdx < numSteps);
                const auto& st = pattern.steps[(size_t) stepIdx];
                const float x = area.getX() + (float) c * colW + 3.0f;
                const float w = colW - 6.0f;

                auto tieRect = juce::Rectangle<float> (x, area.getY() + 2.0f, w + (st.tie ? 5.0f : 0.0f), halfH - 3.0f);
                g.setColour (st.tie ? (inRange ? accent.withAlpha (0.85f) : accent.withAlpha (0.25f))
                                    : juce::Colour (0xff12151d));
                g.fillRoundedRectangle (tieRect, 3.0f);

                auto sldRect = juce::Rectangle<float> (x, area.getY() + halfH + 1.5f, w, halfH - 3.0f);
                g.setColour (st.slide ? (inRange ? juce::Colour (0xffffd24a) : juce::Colour (0x55ffd24a))
                                      : juce::Colour (0xff12151d));
                g.fillRoundedRectangle (sldRect, 3.0f);
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (engine == nullptr)
                return;
            const auto area = getArea();
            if (! area.contains (e.position))
                return;
            dragRow = (e.position.y < area.getCentreY()) ? 0 : 1;
            const int col = getColAtX (e.position.x, area);
            const int stepIdx = pageIdx * kVisibleCols + col;
            if (stepIdx < 0 || stepIdx >= arp_core::kMaxSteps)
                return;
            auto& st = engine->getEditableBank().slots[(size_t) slotIdx].steps[(size_t) stepIdx];
            dragValue = (dragRow == 0) ? ! st.tie : ! st.slide;
            apply (stepIdx);
            lastStep = stepIdx;
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (engine == nullptr || dragRow < 0)
                return;
            const auto area = getArea();
            const int col = getColAtX (e.position.x, area);
            const int stepIdx = pageIdx * kVisibleCols + col;
            if (stepIdx >= 0 && stepIdx < arp_core::kMaxSteps && stepIdx != lastStep)
            {
                apply (stepIdx);
                lastStep = stepIdx;
            }
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            dragRow = -1;
            lastStep = -1;
        }

    private:
        juce::Rectangle<float> getArea() const noexcept
        {
            const auto bounds = getLocalBounds().toFloat();
            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            return bounds.withTrimmedLeft ((float) kGutterW * s).reduced (4.0f, 2.0f);
        }

        int getColAtX (float px, juce::Rectangle<float> area) const noexcept
        {
            const float norm = (px - area.getX()) / std::max (1.0f, area.getWidth());
            return std::clamp ((int) std::floor (norm * (float) kVisibleCols), 0, kVisibleCols - 1);
        }

        void apply (int stepIdx)
        {
            auto& st = engine->getEditableBank().slots[(size_t) slotIdx].steps[(size_t) stepIdx];
            if (dragRow == 0) st.tie = dragValue;
            else              st.slide = dragValue;
            engine->commitBank();
            repaint();
            if (onPatternEdited)
                onPatternEdited();
        }

        arp_core::ArpEngine* engine = nullptr;
        int  slotIdx = 0;
        int  pageIdx = 0;
        int  numSteps = 16;
        int  dragRow = -1;
        int  lastStep = -1;
        bool dragValue = false;
        juce::Colour accent { 0xff36d8e6 };
    };
} // namespace arp_ui

// =============================================================================
//  Pagina completa ARPs (page == 5, 1000 x 478)
// =============================================================================
class ArpsPage final : public juce::Component, private juce::Timer
{
public:
    static constexpr int kDesignW = arp_ui::kDesignW;
    static constexpr int kDesignH = arp_ui::kDesignH;

    ArpsPage (juce::AudioProcessorValueTreeState& state, arp_core::ArpSystem& sys)
        : apvts (state), arpSystem (sys)
    {
        // --- Sub-tabs ARP 1..4 ---
        for (int i = 0; i < arp_core::kNumArps; ++i)
        {
            tabBtn[i].setButtonText ("ARP " + juce::String (i + 1));
            arp_ui::styleButton (tabBtn[i], arp_core::arpColour (i), true);
            tabBtn[i].onClick = [this, i] { selectArp (i); };
            addAndMakeVisible (tabBtn[i]);
        }

        // --- Botones globales del ARP activo ---
        onBtn.setButtonText ("ON");
        engineBtn.setButtonText ("ARP");
        latchBtn.setButtonText ("LATCH");
        syncBtn.setButtonText ("SYNC");
        presetsBtn.setButtonText ("PRESETS");

        for (auto* b : { &onBtn, &engineBtn, &latchBtn, &syncBtn, &presetsBtn })
            addAndMakeVisible (*b);

        engineBtn.onClick = [this]
        {
            if (auto* p = apvts.getParameter (arp_core::arpPrefix (activeArp) + "engine"))
            {
                const float next = (engineMode == 0) ? 1.0f : 0.0f;
                p->beginChangeGesture();
                p->setValueNotifyingHost (next);
                p->endChangeGesture();
            }
        };
        presetsBtn.onClick = [this] { showPresetsMenu(); };

        // --- Fila de parametros ---
        auto addCap = [this] (juce::Label& l, const juce::String& txt)
        {
            l.setText (txt, juce::dontSendNotification);
            l.setJustificationType (juce::Justification::centredLeft);
            l.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.58f));
            addAndMakeVisible (l);
        };

        addCap (modeCap,   "MODE");
        addCap (stepsCap,  "STEPS");
        addCap (octCap,    "OCT");
        addCap (rateCap,   "RATE");
        addCap (lengthCap, "LENGTH");
        addCap (swingCap,  "SWING");
        addCap (slideCap,  "SLIDE");

        modeBox.addItemList (arp_core::getPlayModeNames(), 1);
        divBox.addItemList (arp_core::getRateDivNames(), 1);
        feelBox.addItemList (arp_core::getRateFeelNames(), 1);
        for (auto* c : { &modeBox, &divBox, &feelBox })
            addAndMakeVisible (*c);

        for (auto* s : { &stepsSlider, &octSlider, &freeHzSlider, &lengthSlider, &swingSlider, &slideSlider })
            addAndMakeVisible (*s);

        // --- Slots P1..P8 ---
        for (int i = 0; i < arp_core::kNumPatternSlots; ++i)
        {
            slotBtn[i].setButtonText ("P" + juce::String (i + 1));
            slotBtn[i].onClick = [this, i] { setSlotParam (i + 1); };
            addAndMakeVisible (slotBtn[i]);
        }

        // --- Paginas del grid (1-16, 17-32, 33-48, 49-64) ---
        static const char* const kPageLabels[4] = { "1-16", "17-32", "33-48", "49-64" };
        for (int i = 0; i < 4; ++i)
        {
            pageBtn[i].setButtonText (kPageLabels[i]);
            pageBtn[i].onClick = [this, i]
            {
                activePage = i;
                refreshContext();
            };
            addAndMakeVisible (pageBtn[i]);
        }

        // --- Herramientas ---
        rotLeftBtn.setButtonText  ("<");
        rotRightBtn.setButtonText (">");
        euclidBtn.setButtonText   ("EUCLID");
        rndBtn.setButtonText      ("RND");
        clearBtn.setButtonText    ("CLR");
        octDownBtn.setButtonText  ("OCT-");
        octUpBtn.setButtonText    ("OCT+");
        loadMidBtn.setButtonText  ("LOAD .MID");
        clearMidBtn.setButtonText ("X");

        for (auto* b : { &rotLeftBtn, &rotRightBtn, &euclidBtn, &rndBtn, &clearBtn,
                         &octDownBtn, &octUpBtn, &loadMidBtn, &clearMidBtn })
            addAndMakeVisible (*b);

        rotLeftBtn.onClick = [this]
        {
            auto& eng = arpSystem.getEngine (activeArp);
            eng.getEditableBank().slots[(size_t) activeSlot].rotate (numSteps, -1);
            eng.commitBank();
            refreshContext();
        };
        rotRightBtn.onClick = [this]
        {
            auto& eng = arpSystem.getEngine (activeArp);
            eng.getEditableBank().slots[(size_t) activeSlot].rotate (numSteps, 1);
            eng.commitBank();
            refreshContext();
        };
        euclidBtn.onClick = [this] { showEuclidMenu(); };
        rndBtn.onClick    = [this] { randomiseCurrentSlot(); };
        clearBtn.onClick  = [this]
        {
            auto& eng = arpSystem.getEngine (activeArp);
            eng.getEditableBank().slots[(size_t) activeSlot].clearAll();
            eng.commitBank();
            refreshContext();
        };
        octDownBtn.onClick = [this]
        {
            seqBaseNote = std::max (24, seqBaseNote - 12);
            refreshContext();
        };
        octUpBtn.onClick = [this]
        {
            seqBaseNote = std::min (96, seqBaseNote + 12);
            refreshContext();
        };
        loadMidBtn.onClick  = [this] { chooseMidiFile(); };
        clearMidBtn.onClick = [this]
        {
            arpSystem.getEngine (activeArp).clearMidiClip();
            updateClipLabel();
            refreshContext();
        };

        clipNameLabel.setJustificationType (juce::Justification::centredLeft);
        clipNameLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.70f));
        addAndMakeVisible (clipNameLabel);

        // --- Grid + carriles ---
        grid.onPatternEdited     = [this] { velo1Lane.repaint(); velo2Lane.repaint(); tieSlideStrip.repaint(); };
        grid.onMidiFileDropped   = [this] (const juce::File& f) { loadMidiFile (f); };
        velo1Lane.onPatternEdited = [this] { grid.repaint(); };
        velo2Lane.onPatternEdited = [this] { grid.repaint(); };
        tieSlideStrip.onPatternEdited = [this] { grid.repaint(); };

        addAndMakeVisible (grid);
        addAndMakeVisible (velo1Lane);
        addAndMakeVisible (velo2Lane);
        addAndMakeVisible (tieSlideStrip);

        selectArp (0);
        startTimerHz (30);
    }

    ~ArpsPage() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        g.setColour (juce::Colour (0xff0c0e13));
        g.fillRect (bounds);

        const float s = bounds.getWidth() / (float) kDesignW;
        // Panel superior para controles
        arp_ui::drawGlassFrame (g, juce::Rectangle<float> (12.0f * s, 40.0f * s, (kDesignW - 24.0f) * s, 48.0f * s), 6.0f);
    }

    void resized() override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        // Barra superior (y = 8..34)
        for (int i = 0; i < arp_core::kNumArps; ++i)
            tabBtn[i].setBounds (S (12 + i * 86), S (8), S (80), S (26));

        onBtn.setBounds      (S (390), S (8), S (56),  S (26));
        engineBtn.setBounds  (S (452), S (8), S (88),  S (26));
        latchBtn.setBounds   (S (546), S (8), S (74),  S (26));
        syncBtn.setBounds    (S (626), S (8), S (74),  S (26));
        presetsBtn.setBounds (S (884), S (8), S (104), S (26));

        // Etiquetas de parametros (y = 43..57)
        auto fCap = juce::Font (juce::FontOptions (9.5f * s, juce::Font::bold));
        for (auto* l : { &modeCap, &stepsCap, &octCap, &rateCap, &lengthCap, &swingCap, &slideCap })
            l->setFont (fCap);

        modeCap.setBounds   (S (22),  S (44), S (116), S (13));
        stepsCap.setBounds  (S (150), S (44), S (92),  S (13));
        octCap.setBounds    (S (252), S (44), S (72),  S (13));
        rateCap.setBounds   (S (336), S (44), S (166), S (13));
        lengthCap.setBounds (S (524), S (44), S (146), S (13));
        swingCap.setBounds  (S (682), S (44), S (146), S (13));
        slideCap.setBounds  (S (840), S (44), S (138), S (13));

        // Controles de parametros (y = 58..80)
        modeBox.setBounds       (S (22),  S (59), S (116), S (21));
        stepsSlider.setBounds   (S (150), S (59), S (92),  S (21));
        octSlider.setBounds     (S (252), S (59), S (72),  S (21));
        divBox.setBounds        (S (336), S (59), S (78),  S (21));
        feelBox.setBounds       (S (418), S (59), S (88),  S (21));
        freeHzSlider.setBounds  (S (336), S (59), S (170), S (21));
        lengthSlider.setBounds  (S (524), S (59), S (146), S (21));
        swingSlider.setBounds   (S (682), S (59), S (146), S (21));
        slideSlider.setBounds   (S (840), S (59), S (138), S (21));

        // Barra de patrones / paginas / herramientas (y = 94..118)
        for (int i = 0; i < arp_core::kNumPatternSlots; ++i)
            slotBtn[i].setBounds (S (12 + i * 32), S (94), S (29), S (22));

        for (int i = 0; i < 4; ++i)
            pageBtn[i].setBounds (S (276 + i * 48), S (94), S (45), S (22));

        rotLeftBtn.setBounds  (S (478), S (94), S (26), S (22));
        rotRightBtn.setBounds (S (507), S (94), S (26), S (22));
        euclidBtn.setBounds   (S (537), S (94), S (58), S (22));
        rndBtn.setBounds      (S (599), S (94), S (44), S (22));
        clearBtn.setBounds    (S (647), S (94), S (44), S (22));
        octDownBtn.setBounds  (S (697), S (94), S (42), S (22));
        octUpBtn.setBounds    (S (742), S (94), S (42), S (22));

        loadMidBtn.setBounds    (S (792), S (94), S (76), S (22));
        clearMidBtn.setBounds   (S (871), S (94), S (24), S (22));
        clipNameLabel.setFont   (juce::Font (juce::FontOptions (9.5f * s, juce::Font::plain)));
        clipNameLabel.setBounds (S (898), S (94), S (90), S (22));

        // Grid y carriles alineados verticalmente
        grid.setBounds          (S (12), S (122), S (kDesignW - 24), S (224));
        velo1Lane.setBounds     (S (12), S (351), S (kDesignW - 24), S (42));
        velo2Lane.setBounds     (S (12), S (397), S (kDesignW - 24), S (42));
        tieSlideStrip.setBounds (S (12), S (443), S (kDesignW - 24), S (29));
    }

private:
    void timerCallback() override
    {
        if (! isVisible())
            return;

        auto& eng = arpSystem.getEngine (activeArp);
        const int step  = eng.getPlayheadStep();
        const float ph  = eng.getStepPhase();
        const bool play = eng.isPlayingNow();

        grid.setPlayhead (step, ph, play);
        velo1Lane.setPlayhead (step, play);
        velo2Lane.setPlayhead (step, play);
    }

    void selectArp (int idx)
    {
        activeArp = std::clamp (idx, 0, arp_core::kNumArps - 1);
        const auto accent = arp_core::arpColour (activeArp);
        const auto p = arp_core::arpPrefix (activeArp);

        for (int i = 0; i < arp_core::kNumArps; ++i)
            tabBtn[i].setToggleState (i == activeArp, juce::dontSendNotification);

        // Restyle controls to match active ARP colour
        arp_ui::styleButton (onBtn, accent, true);
        arp_ui::styleButton (engineBtn, accent, false);
        arp_ui::styleButton (latchBtn, accent, true);
        arp_ui::styleButton (syncBtn, accent, true);
        arp_ui::styleButton (presetsBtn, accent, false);

        for (auto* b : { &rotLeftBtn, &rotRightBtn, &euclidBtn, &rndBtn, &clearBtn,
                         &octDownBtn, &octUpBtn, &loadMidBtn, &clearMidBtn })
            arp_ui::styleButton (*b, accent, false);

        for (int i = 0; i < arp_core::kNumPatternSlots; ++i)
            arp_ui::styleButton (slotBtn[i], accent, true);
        for (int i = 0; i < 4; ++i)
            arp_ui::styleButton (pageBtn[i], accent, true);

        for (auto* c : { &modeBox, &divBox, &feelBox })
            arp_ui::styleCombo (*c, accent);
        for (auto* s : { &stepsSlider, &octSlider, &freeHzSlider, &lengthSlider, &swingSlider, &slideSlider })
            arp_ui::styleSlider (*s, accent);

        // Reset old attachments before rebinding
        onAttach.reset();
        latchAttach.reset();
        syncAttach.reset();
        engineParamAttach.reset();
        modeAttach.reset();
        divAttach.reset();
        feelAttach.reset();
        slotParamAttach.reset();
        stepsAttach.reset();
        octAttach.reset();
        freeHzAttach.reset();
        lengthAttach.reset();
        swingAttach.reset();
        slideAttach.reset();

        onAttach    = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, p + "on", onBtn);
        latchAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, p + "latch", latchBtn);
        syncAttach  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, p + "sync", syncBtn);

        if (auto* ep = apvts.getParameter (p + "engine"))
        {
            engineParamAttach = std::make_unique<juce::ParameterAttachment> (
                *ep,
                [this] (float v)
                {
                    engineMode = (v >= 0.5f) ? 1 : 0;
                    engineBtn.setButtonText (engineMode == 1 ? "MODE: SEQ" : "MODE: ARP");
                    refreshContext();
                },
                apvts.undoManager);
            engineParamAttach->sendInitialUpdate();
        }

        if (auto* mp = apvts.getParameter (p + "mode"))
        {
            modeParamAttach = std::make_unique<juce::ParameterAttachment> (
                *mp,
                [this] (float v)
                {
                    playModeIdx = juce::roundToInt (v);
                    refreshContext();
                },
                apvts.undoManager);
            modeParamAttach->sendInitialUpdate();
        }

        if (auto* sp = apvts.getParameter (p + "sync"))
        {
            syncWatchAttach = std::make_unique<juce::ParameterAttachment> (
                *sp,
                [this] (float v)
                {
                    syncEnabled = (v > 0.5f);
                    updateSyncVisibility();
                },
                apvts.undoManager);
            syncWatchAttach->sendInitialUpdate();
        }

        if (auto* stp = apvts.getParameter (p + "steps"))
        {
            stepsWatchAttach = std::make_unique<juce::ParameterAttachment> (
                *stp,
                [this] (float v)
                {
                    numSteps = std::clamp (juce::roundToInt (v), 1, arp_core::kMaxSteps);
                    refreshContext();
                },
                apvts.undoManager);
            stepsWatchAttach->sendInitialUpdate();
        }

        if (auto* slp = apvts.getParameter (p + "slot"))
        {
            slotParamAttach = std::make_unique<juce::ParameterAttachment> (
                *slp,
                [this] (float v)
                {
                    activeSlot = std::clamp (juce::roundToInt (v) - 1, 0, arp_core::kNumPatternSlots - 1);
                    refreshContext();
                },
                apvts.undoManager);
            slotParamAttach->sendInitialUpdate();
        }

        modeAttach   = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, p + "mode", modeBox);
        divAttach    = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, p + "rate_div", divBox);
        feelAttach   = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, p + "rate_feel", feelBox);

        stepsAttach  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "steps", stepsSlider);
        octAttach    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "octave", octSlider);
        freeHzAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "free_hz", freeHzSlider);
        lengthAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "length", lengthSlider);
        swingAttach  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "swing", swingSlider);
        slideAttach  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "slide", slideSlider);

        // Formatos de texto SIEMPRE despues de crear SliderAttachment
        stepsSlider.textFromValueFunction  = [] (double v) { return juce::String (juce::roundToInt (v)); };
        octSlider.textFromValueFunction    = [] (double v) { return juce::String (juce::roundToInt (v)) + " oct"; };
        freeHzSlider.textFromValueFunction = [] (double v) { return juce::String (v, 1) + " Hz"; };
        lengthSlider.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + "%"; };
        swingSlider.textFromValueFunction  = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + "%"; };
        slideSlider.textFromValueFunction  = [] (double v) { return juce::String (juce::roundToInt (v)) + " ms"; };

        for (auto* sl : { &stepsSlider, &octSlider, &freeHzSlider, &lengthSlider, &swingSlider, &slideSlider })
            sl->updateText();

        updateClipLabel();
        updateSyncVisibility();
        refreshContext();
        repaint();
    }

    void updateSyncVisibility()
    {
        divBox.setVisible (syncEnabled);
        feelBox.setVisible (syncEnabled);
        freeHzSlider.setVisible (! syncEnabled);
        rateCap.setText (syncEnabled ? "RATE (SYNC)" : "RATE (FREE HZ)", juce::dontSendNotification);
    }

    void refreshContext()
    {
        const auto accent = arp_core::arpColour (activeArp);
        const auto accent2 = accent.withRotatedHue (0.14f).brighter (0.10f);
        auto& eng = arpSystem.getEngine (activeArp);

        for (int i = 0; i < arp_core::kNumPatternSlots; ++i)
            slotBtn[i].setToggleState (i == activeSlot, juce::dontSendNotification);

        for (int i = 0; i < 4; ++i)
        {
            pageBtn[i].setToggleState (i == activePage, juce::dontSendNotification);
            pageBtn[i].setAlpha (i * arp_ui::kVisibleCols < numSteps ? 1.0f : 0.45f);
        }

        const bool isSeq = (engineMode == 1);
        const bool isPlayback = (playModeIdx == static_cast<int> (arp_core::PlayMode::Playback));

        octDownBtn.setEnabled (isSeq && ! isPlayback);
        octUpBtn.setEnabled   (isSeq && ! isPlayback);
        octDownBtn.setAlpha     (isSeq && ! isPlayback ? 1.0f : 0.35f);
        octUpBtn.setAlpha       (isSeq && ! isPlayback ? 1.0f : 0.35f);

        grid.setContext (&eng, activeSlot, activePage, numSteps, isSeq, isPlayback, seqBaseNote, accent);
        velo1Lane.setContext (&eng, activeSlot, activePage, numSteps, accent);
        velo2Lane.setContext (&eng, activeSlot, activePage, numSteps, accent2);
        tieSlideStrip.setContext (&eng, activeSlot, activePage, numSteps, accent);
    }

    void setSlotParam (int oneBasedSlot)
    {
        if (auto* p = apvts.getParameter (arp_core::arpPrefix (activeArp) + "slot"))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 ((float) oneBasedSlot));
            p->endChangeGesture();
        }
    }

    void updateClipLabel()
    {
        const auto name = arpSystem.getEngine (activeArp).getMidiClipName();
        clipNameLabel.setText (name.isNotEmpty() ? name : "No .mid", juce::dontSendNotification);
    }

    void loadMidiFile (const juce::File& file)
    {
        if (! arpSystem.getEngine (activeArp).loadMidiClip (file))
            return;

        // Cambia automaticamente al modo Playback para escuchar el .mid enseguida
        if (auto* mp = apvts.getParameter (arp_core::arpPrefix (activeArp) + "mode"))
        {
            mp->beginChangeGesture();
            mp->setValueNotifyingHost (mp->convertTo0to1 ((float) static_cast<int> (arp_core::PlayMode::Playback)));
            mp->endChangeGesture();
        }
        updateClipLabel();
        refreshContext();
    }

    void chooseMidiFile()
    {
        fileChooser = std::make_unique<juce::FileChooser> (
            "Load MIDI file for ARP Playback",
            juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
            "*.mid;*.midi");

        juce::Component::SafePointer<ArpsPage> safe (this);
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                      | juce::FileBrowserComponent::canSelectFiles,
                                  [safe] (const juce::FileChooser& fc)
        {
            if (safe == nullptr)
                return;
            const auto f = fc.getResult();
            if (f.existsAsFile())
                safe->loadMidiFile (f);
        });
    }

    void showEuclidMenu()
    {
        juce::PopupMenu menu;
        static constexpr int kPulses[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 13, 16 };
        for (int p : kPulses)
            if (p <= numSteps)
                menu.addItem (p, juce::String (p) + " pulses / " + juce::String (numSteps) + " steps");

        juce::Component::SafePointer<ArpsPage> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&euclidBtn),
                            [safe] (int pulses)
        {
            if (safe == nullptr || pulses <= 0)
                return;
            auto& eng = safe->arpSystem.getEngine (safe->activeArp);
            eng.getEditableBank().slots[(size_t) safe->activeSlot].applyEuclidean (safe->numSteps, pulses, 0);
            eng.commitBank();
            safe->refreshContext();
        });
    }

    void randomiseCurrentSlot()
    {
        static constexpr int kMinorScale[7] = { 0, 2, 3, 5, 7, 8, 10 };
        auto& r = juce::Random::getSystemRandom();
        auto& eng = arpSystem.getEngine (activeArp);
        auto& pattern = eng.getEditableBank().slots[(size_t) activeSlot];

        for (int i = 0; i < numSteps; ++i)
        {
            auto& st = pattern.steps[(size_t) i];
            st.active = (r.nextFloat() < 0.72f);
            st.tie    = st.active && (r.nextFloat() < 0.14f);
            st.slide  = st.active && (r.nextFloat() < 0.16f);
            st.velo1  = 0.35f + 0.65f * r.nextFloat();
            st.velo2  = r.nextFloat();
            st.clearNotes();
            if (st.active)
            {
                const int deg = kMinorScale[r.nextInt (7)];
                const int oct = r.nextInt (2) * 12;
                st.addNote (std::clamp (seqBaseNote + deg + oct, 0, 127), 80 + r.nextInt (48));
            }
        }
        eng.commitBank();
        refreshContext();
    }

    void showPresetsMenu()
    {
        juce::PopupMenu menu;
        menu.addItem (1, "Save ARP " + juce::String (activeArp + 1) + " Preset (.dfarp)...");
        menu.addItem (2, "Load ARP " + juce::String (activeArp + 1) + " Preset (.dfarp)...");
        menu.addSeparator();
        menu.addItem (3, "Reset ARP " + juce::String (activeArp + 1) + " Patterns");

        juce::Component::SafePointer<ArpsPage> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presetsBtn),
                            [safe] (int result)
        {
            if (safe == nullptr)
                return;
            if (result == 1)      safe->savePresetAsync();
            else if (result == 2) safe->loadPresetAsync();
            else if (result == 3)
            {
                safe->arpSystem.getEngine (safe->activeArp).resetBank();
                safe->refreshContext();
            }
        });
    }

    void savePresetAsync()
    {
        fileChooser = std::make_unique<juce::FileChooser> (
            "Save ARP Preset",
            arp_ui::getPresetsDirectory().getChildFile ("ARP_" + juce::String (activeArp + 1) + ".dfarp"),
            "*.dfarp");

        juce::Component::SafePointer<ArpsPage> safe (this);
        const int idx = activeArp;
        fileChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                      | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [safe, idx] (const juce::FileChooser& fc)
        {
            if (safe == nullptr)
                return;
            auto f = fc.getResult();
            if (f == juce::File())
                return;
            if (! f.hasFileExtension (".dfarp"))
                f = f.withFileExtension (".dfarp");

            juce::XmlElement root ("DiffraktArpPreset");
            root.setAttribute ("version", 1);

            const auto p = arp_core::arpPrefix (idx);
            static const char* const kIds[] = {
                "on", "engine", "mode", "steps", "octave", "sync",
                "rate_div", "rate_feel", "free_hz", "length", "swing", "slide", "latch", "slot"
            };
            auto* prmXml = root.createNewChildElement ("Params");
            for (const char* id : kIds)
                if (auto* raw = safe->apvts.getRawParameterValue (p + id))
                    prmXml->setAttribute (id, (double) raw->load (std::memory_order_relaxed));

            auto* bankXml = root.createNewChildElement ("Bank");
            bankXml->addTextElement (safe->arpSystem.getEngine (idx).getEditableBank().serialise());

            root.writeTo (f);
        });
    }

    void loadPresetAsync()
    {
        fileChooser = std::make_unique<juce::FileChooser> (
            "Load ARP Preset",
            arp_ui::getPresetsDirectory(),
            "*.dfarp");

        juce::Component::SafePointer<ArpsPage> safe (this);
        const int idx = activeArp;
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                      | juce::FileBrowserComponent::canSelectFiles,
                                  [safe, idx] (const juce::FileChooser& fc)
        {
            if (safe == nullptr)
                return;
            const auto f = fc.getResult();
            if (! f.existsAsFile())
                return;

            auto xml = juce::parseXML (f);
            if (xml == nullptr || ! xml->hasTagName ("DiffraktArpPreset"))
                return;

            const auto p = arp_core::arpPrefix (idx);
            if (auto* prmXml = xml->getChildByName ("Params"))
            {
                static const char* const kIds[] = {
                    "on", "engine", "mode", "steps", "octave", "sync",
                    "rate_div", "rate_feel", "free_hz", "length", "swing", "slide", "latch", "slot"
                };
                for (const char* id : kIds)
                {
                    if (prmXml->hasAttribute (id))
                    {
                        if (auto* prm = safe->apvts.getParameter (p + id))
                        {
                            const float val = (float) prmXml->getDoubleAttribute (id);
                            prm->beginChangeGesture();
                            prm->setValueNotifyingHost (prm->convertTo0to1 (val));
                            prm->endChangeGesture();
                        }
                    }
                }
            }

            if (auto* bankXml = xml->getChildByName ("Bank"))
            {
                auto& eng = safe->arpSystem.getEngine (idx);
                if (eng.getEditableBank().deserialise (bankXml->getAllSubText()))
                    eng.commitBank();
            }

            safe->refreshContext();
        });
    }

    juce::AudioProcessorValueTreeState& apvts;
    arp_core::ArpSystem& arpSystem;

    int  activeArp   = 0;
    int  activeSlot  = 0;
    int  activePage  = 0;
    int  numSteps    = 16;
    int  engineMode  = 0;
    int  playModeIdx = 0;
    int  seqBaseNote = 48; // C3
    bool syncEnabled = true;

    juce::TextButton tabBtn[arp_core::kNumArps];
    juce::TextButton onBtn, engineBtn, latchBtn, syncBtn, presetsBtn;

    juce::Label    modeCap, stepsCap, octCap, rateCap, lengthCap, swingCap, slideCap;
    juce::ComboBox modeBox, divBox, feelBox;
    juce::Slider   stepsSlider, octSlider, freeHzSlider, lengthSlider, swingSlider, slideSlider;

    juce::TextButton slotBtn[arp_core::kNumPatternSlots];
    juce::TextButton pageBtn[4];
    juce::TextButton rotLeftBtn, rotRightBtn, euclidBtn, rndBtn, clearBtn;
    juce::TextButton octDownBtn, octUpBtn, loadMidBtn, clearMidBtn;
    juce::Label      clipNameLabel;

    arp_ui::ArpGridCanvas    grid;
    arp_ui::ArpVeloLane      velo1Lane { 0, "VELO 1" };
    arp_ui::ArpVeloLane      velo2Lane { 1, "VELO 2" };
    arp_ui::ArpTieSlideStrip tieSlideStrip;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>   onAttach, latchAttach, syncAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAttach, divAttach, feelAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>   stepsAttach, octAttach, freeHzAttach,
                                                                            lengthAttach, swingAttach, slideAttach;
    std::unique_ptr<juce::ParameterAttachment> engineParamAttach, modeParamAttach, syncWatchAttach,
                                               stepsWatchAttach, slotParamAttach;
    std::unique_ptr<juce::FileChooser> fileChooser;
};