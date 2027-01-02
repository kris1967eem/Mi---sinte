#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>
#include "ArpSystem.h"
#include "ArpTypes.h"

namespace arp_ui
{
    inline constexpr int kDesignW    = 1000;
    inline constexpr int kDesignH    = 478;
    inline constexpr int kSeqRows    = 16;
    inline constexpr int kGutterW    = 66;
    inline constexpr int kArpMinTr   = -24;
    inline constexpr int kArpMaxTr   = 24;
    inline constexpr int kArpRefNote = 60; // C3 = MIDI 60 (Ableton Live) = 0 ARP

    inline juce::String noteName (int midiNote)
    {
        static const char* const kNames[12] = {
            "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
        };
        const int clamped = std::clamp (midiNote, 0, 127);
        const int oct = (clamped / 12) - 2; // Ableton Live: MIDI 60 = C3
        return juce::String (kNames[clamped % 12]) + juce::String (oct);
    }

    inline juce::String transposeName (int st)
    {
        if (st == 0) return "0 ARP";
        return (st > 0 ? "+" : "") + juce::String (st);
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
        sl.setColour (juce::Slider::backgroundColourId,     juce::Colour (0xff141820));
        sl.setColour (juce::Slider::trackColourId,          accent.withAlpha (0.58f));
        sl.setColour (juce::Slider::textBoxOutlineColourId, juce::Colour (0xff2e3442));
        sl.setColour (juce::Slider::textBoxTextColourId,    juce::Colours::white.withAlpha (0.92f));
        sl.setColour (juce::Slider::thumbColourId,          accent.brighter (0.35f));
    }

    inline void drawGlassFrame (juce::Graphics& g, juce::Rectangle<float> r, float radius = 6.0f)
    {
        juce::ColourGradient bg (juce::Colour (0xff101216), r.getX(), r.getY(),
                                 juce::Colour (0xff14171c), r.getX(), r.getBottom(), false);
        g.setGradientFill (bg);
        g.fillRoundedRectangle (r, radius);
        g.setColour (juce::Colour (0xff090a0d));
        g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.drawHorizontalLine (juce::roundToInt (r.getBottom() + 0.5f), r.getX() + radius * 0.7f, r.getRight() - radius * 0.7f);
    }

    // =========================================================================
    //  Grid interactivo: bancos independientes para ARP y SEQ
    // =========================================================================
    class ArpGridCanvas final : public juce::Component,
                                public juce::FileDragAndDropTarget,
                                private juce::Timer
    {
    public:
        ArpGridCanvas()
        {
            setWantsKeyboardFocus (true);
        }

        ~ArpGridCanvas() override { stopTimer(); }

        std::function<void()> onPatternEdited;
        std::function<void()> onClipEdited;
        std::function<void()> onClipSelectionChanged;
        std::function<void (const juce::File&)> onMidiFileDropped;
        std::function<void (int)> onSeqBaseNoteChanged;
        std::function<void (int)> onArpBaseOffsetChanged;
        std::function<void (int)> onClipBaseNoteChanged;

        void setContext (arp_core::ArpEngine* eng,
                         int slotIndex,
                         int totalSteps,
                         bool seqMode,
                         bool playbackMode,
                         int seqBaseNoteIn,
                         int arpBaseOffsetIn,
                         int clipBaseNoteIn,
                         juce::Colour col)
        {
            const bool engineChanged = (engine != eng);
            const bool modeChanged   = (isPlayback != playbackMode);
            engine        = eng;
            slotIdx       = std::clamp (slotIndex, 0, arp_core::kNumPatternSlots - 1);
            numSteps      = std::clamp (totalSteps, 1, arp_core::kMaxSteps);
            isSeq         = seqMode;
            isPlayback    = playbackMode;
            seqBaseNote   = std::clamp (seqBaseNoteIn, 0, 127 - kSeqRows);
            arpBaseOffset = std::clamp (arpBaseOffsetIn, kArpMinTr, kArpMaxTr - kSeqRows + 1);
            clipBaseNote  = std::clamp (clipBaseNoteIn, 0, 127 - kSeqRows);
            accent        = col;

            if (engineChanged || (modeChanged && ! isPlayback))
            {
                clipSelection.clear();
                resetClipDragState();
            }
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

        void clearClipSelection()
        {
            clipSelection.clear();
            resetClipDragState();
            notifyClipSelectionChanged();
            repaint();
        }

        void centerClipView()
        {
            if (engine == nullptr)
                return;
            const auto clip = engine->getMidiClipSlot().getMessageOwner();
            if (clip == nullptr || clip->noteCount <= 0)
                return;
            int mn = 60, mx = 60;
            clip->getPitchBounds (mn, mx);
            const int target = std::clamp ((mn + mx - kSeqRows) / 2, 0, 127 - kSeqRows);
            if (target != clipBaseNote)
            {
                clipBaseNote = target;
                if (onClipBaseNoteChanged)
                    onClipBaseNoteChanged (clipBaseNote);
            }
            repaint();
        }

        bool hasClipSelection() const noexcept { return ! clipSelection.empty(); }
        bool hasClipClipboard() const noexcept { return ! clipClipboard.empty(); }

        void selectAllClipNotes()
        {
            if (engine == nullptr)
                return;
            const auto clip = engine->getMidiClipSlot().getMessageOwner();
            clipSelection.clear();
            if (clip != nullptr)
            {
                for (int i = 0; i < clip->noteCount; ++i)
                    clipSelection.push_back (i);
            }
            notifyClipSelectionChanged();
            repaint();
        }

        void copySelectedClipNotes()
        {
            if (engine == nullptr || clipSelection.empty())
                return;
            const auto clip = engine->getMidiClipSlot().getMessageOwner();
            if (clip == nullptr || clip->noteCount <= 0)
                return;

            double minStart = 1.0e12;
            double maxEnd   = 0.0;
            std::vector<arp_core::MidiClipNote> temp;
            temp.reserve (clipSelection.size());

            for (int idx : clipSelection)
            {
                if (idx >= 0 && idx < clip->noteCount)
                {
                    const auto& n = clip->notes[static_cast<size_t> (idx)];
                    minStart = std::min (minStart, n.startPpq);
                    maxEnd   = std::max (maxEnd, n.endPpq);
                    temp.push_back (n);
                }
            }
            if (temp.empty())
                return;

            clipClipboard.clear();
            clipClipboard.reserve (temp.size());
            for (auto n : temp)
            {
                n.startPpq -= minStart;
                n.endPpq   -= minStart;
                clipClipboard.push_back (n);
            }
            clipClipboardSpan = std::max (arp_core::kMinClipNoteLenPpq, maxEnd - minStart);
            notifyClipSelectionChanged();
        }

        void pasteClipNotes()
        {
            if (engine == nullptr || clipClipboard.empty())
                return;

            const auto current = engine->getMidiClipSlot().getMessageOwner();
            auto next = (current != nullptr)
                            ? current->clone()
                            : arp_core::MidiClipData::createEmpty (4.0, "Custom Clip");

            double pasteOrigin = 0.0;
            if (current != nullptr && current->noteCount > 0)
            {
                if (! clipSelection.empty())
                {
                    double maxSelEnd = 0.0;
                    for (int idx : clipSelection)
                        if (idx >= 0 && idx < current->noteCount)
                            maxSelEnd = std::max (maxSelEnd, current->notes[static_cast<size_t> (idx)].endPpq);
                    pasteOrigin = std::ceil (maxSelEnd / arp_core::kClipSnapPpq) * arp_core::kClipSnapPpq;
                }
                else
                {
                    double maxAllEnd = 0.0;
                    for (int i = 0; i < current->noteCount; ++i)
                        maxAllEnd = std::max (maxAllEnd, current->notes[static_cast<size_t> (i)].endPpq);
                    pasteOrigin = std::ceil (maxAllEnd / arp_core::kClipSnapPpq) * arp_core::kClipSnapPpq;
                }
            }

            if (pasteOrigin + clipClipboardSpan > arp_core::kMaxClipLoopPpq)
                pasteOrigin = std::max (0.0, arp_core::kMaxClipLoopPpq - clipClipboardSpan);

            const double requiredEnd = pasteOrigin + clipClipboardSpan;
            if (requiredEnd > next->loopLengthPpq)
                next->loopLengthPpq = std::clamp (std::ceil (requiredEnd), 1.0, arp_core::kMaxClipLoopPpq);

            std::vector<TaggedClipNote> tagged;
            tagged.reserve (static_cast<size_t> (next->noteCount) + clipClipboard.size());
            for (int i = 0; i < next->noteCount; ++i)
                tagged.push_back ({ next->notes[static_cast<size_t> (i)], false });

            for (const auto& srcNote : clipClipboard)
            {
                if (static_cast<int> (tagged.size()) >= arp_core::kMaxClipNotes)
                    break;
                arp_core::MidiClipNote pasted = srcNote;
                pasted.startPpq = std::max (0.0, pasteOrigin + srcNote.startPpq);
                pasted.endPpq   = std::max (pasted.startPpq + arp_core::kMinClipNoteLenPpq,
                                            pasteOrigin + srcNote.endPpq);
                pasted.endPpq   = std::min (pasted.endPpq, next->loopLengthPpq);
                if (pasted.endPpq <= pasted.startPpq + 1.0e-6)
                    continue;
                tagged.push_back ({ pasted, true });
            }

            publishTaggedClip (std::move (next), tagged);
        }

        void deleteSelectedClipNotes()
        {
            if (engine == nullptr || clipSelection.empty())
                return;
            const auto current = engine->getMidiClipSlot().getMessageOwner();
            if (current == nullptr || current->noteCount <= 0)
                return;

            std::vector<std::uint8_t> removeMask (static_cast<size_t> (current->noteCount), 0);
            for (int idx : clipSelection)
                if (idx >= 0 && idx < current->noteCount)
                    removeMask[static_cast<size_t> (idx)] = 1;

            auto next = current->clone();
            int write = 0;
            for (int i = 0; i < current->noteCount; ++i)
            {
                if (removeMask[static_cast<size_t> (i)] == 0)
                    next->notes[static_cast<size_t> (write++)] = current->notes[static_cast<size_t> (i)];
            }
            next->noteCount = write;
            clipSelection.clear();

            if (next->noteCount == 0)
                engine->clearMidiClip();
            else
                engine->publishMidiClip (std::move (next));

            notifyClipSelectionChanged();
            if (onClipEdited)
                onClipEdited();
            repaint();
        }

        void quantizeClipNotes (double gridPpq, bool quantizeEnd, bool onlySelected)
        {
            if (engine == nullptr || gridPpq <= 1.0e-6)
                return;
            const auto current = engine->getMidiClipSlot().getMessageOwner();
            if (current == nullptr || current->noteCount <= 0)
                return;

            const double len = std::max (0.25, current->loopLengthPpq);
            std::vector<std::uint8_t> mask (static_cast<size_t> (current->noteCount), onlySelected ? 0 : 1);
            if (onlySelected)
            {
                if (clipSelection.empty())
                    return;
                for (int idx : clipSelection)
                    if (idx >= 0 && idx < current->noteCount)
                        mask[static_cast<size_t> (idx)] = 1;
            }

            auto next = current->clone();
            std::vector<TaggedClipNote> tagged;
            tagged.reserve (static_cast<size_t> (current->noteCount));

            for (int i = 0; i < current->noteCount; ++i)
            {
                auto n = current->notes[static_cast<size_t> (i)];
                const bool target = (mask[static_cast<size_t> (i)] != 0);
                if (target)
                {
                    const double origDur = std::max (arp_core::kMinClipNoteLenPpq, n.endPpq - n.startPpq);
                    double newStart = std::round (n.startPpq / gridPpq) * gridPpq;

                    if (! quantizeEnd)
                    {
                        newStart = std::clamp (newStart, 0.0, std::max (0.0, len - origDur));
                        n.startPpq = newStart;
                        n.endPpq   = std::min (len, newStart + origDur);
                    }
                    else
                    {
                        newStart = std::clamp (newStart, 0.0, std::max (0.0, len - arp_core::kMinClipNoteLenPpq));
                        double newEnd = std::round (n.endPpq / gridPpq) * gridPpq;
                        if (newEnd <= newStart + 1.0e-6)
                            newEnd = newStart + gridPpq;
                        newEnd = std::clamp (newEnd, newStart + arp_core::kMinClipNoteLenPpq, len);
                        n.startPpq = newStart;
                        n.endPpq   = newEnd;
                    }
                }
                tagged.push_back ({ n, isClipNoteSelected (i) });
            }

            publishTaggedClip (std::move (next), tagged);
        }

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

        bool keyPressed (const juce::KeyPress& key) override
        {
            if (! isPlayback || engine == nullptr)
                return false;

            const auto mods = key.getModifiers();
            const int kc = key.getKeyCode();

            if (kc == juce::KeyPress::deleteKey || kc == juce::KeyPress::backspaceKey)
            {
                deleteSelectedClipNotes();
                return true;
            }

            if (mods.isCommandDown())
            {
                if (kc == 'c' || kc == 'C')
                {
                    copySelectedClipNotes();
                    return true;
                }
                if (kc == 'v' || kc == 'V')
                {
                    pasteClipNotes();
                    return true;
                }
                if (kc == 'a' || kc == 'A')
                {
                    selectAllClipNotes();
                    return true;
                }
            }

            if (! clipSelection.empty())
            {
                if (kc == juce::KeyPress::upKey)
                {
                    nudgeSelectedClipNotes (0.0, mods.isShiftDown() ? 12 : 1);
                    return true;
                }
                if (kc == juce::KeyPress::downKey)
                {
                    nudgeSelectedClipNotes (0.0, mods.isShiftDown() ? -12 : -1);
                    return true;
                }
                if (kc == juce::KeyPress::leftKey)
                {
                    const double step = mods.isAltDown() ? 0.03125 : arp_core::kClipSnapPpq;
                    nudgeSelectedClipNotes (-step, 0);
                    return true;
                }
                if (kc == juce::KeyPress::rightKey)
                {
                    const double step = mods.isAltDown() ? 0.03125 : arp_core::kClipSnapPpq;
                    nudgeSelectedClipNotes (step, 0);
                    return true;
                }
            }

            return false;
        }

        void paint (juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds().toFloat();
            drawGlassFrame (g, bounds, 6.0f);

            if (engine == nullptr)
                return;

            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            const float gutterW = (float) kGutterW * s;
            const auto headerH = 14.0f * s;
            const auto inner   = bounds.reduced (4.0f, 3.0f);
            const auto gutterArea = juce::Rectangle<float> (inner.getX(), inner.getY() + headerH, gutterW - 4.0f, inner.getHeight() - headerH);
            const auto gridArea   = juce::Rectangle<float> (bounds.getX() + gutterW, inner.getY() + headerH, inner.getRight() - (bounds.getX() + gutterW), inner.getHeight() - headerH);
            const auto headerArea = juce::Rectangle<float> (gridArea.getX(), inner.getY(), gridArea.getWidth(), headerH);

            if (isPlayback)
            {
                paintPlayback (g, headerArea, gridArea, gutterArea, s);
            }
            else
            {
                paintStepHeader (g, headerArea, s);
                if (isSeq)
                    paintSeq (g, gridArea, gutterArea, s);
                else
                    paintArp (g, gridArea, gutterArea, s);
            }

            if (autoScrollDir != 0)
            {
                g.setColour (accent.withAlpha (0.85f));
                const float edgeY = (autoScrollDir > 0) ? gridArea.getY() : (gridArea.getBottom() - 3.0f);
                g.fillRect (gridArea.getX(), edgeY, gridArea.getWidth(), 3.0f);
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

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
        {
            if (std::abs (wheel.deltaY) < 0.001f)
                return;

            const int step = e.mods.isShiftDown() ? 12 : (std::abs (wheel.deltaY) > 0.3f ? 2 : 1);
            const int dir  = (wheel.deltaY > 0.0f) ? 1 : -1;
            shiftScaleBy (dir * step);
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            if (engine == nullptr)
            {
                setMouseCursor (juce::MouseCursor::NormalCursor);
                return;
            }

            const auto gutterArea = getGutterArea();
            const bool overRuler = gutterArea.contains (e.position);
            if (hoverRuler != overRuler)
            {
                hoverRuler = overRuler;
                repaint();
            }

            if (overRuler)
            {
                setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
                return;
            }

            const auto gridArea = getGridArea();
            if (isPlayback)
            {
                if (gridArea.contains (e.position))
                {
                    int hitIdx = -1;
                    ClipHitZone zone = ClipHitZone::None;
                    if (findClipNoteHit (e.position, gridArea, hitIdx, zone)
                        && (zone == ClipHitZone::LeftEdge || zone == ClipHitZone::RightEdge))
                    {
                        setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
                        return;
                    }
                }
                setMouseCursor (juce::MouseCursor::NormalCursor);
                return;
            }

            if (isSeq && gridArea.contains (e.position))
            {
                int hitStart = -1, hitNote = -1, hitLen = 1;
                SeqHitZone zone = SeqHitZone::None;
                if (findSeqNoteHit (e.position, gridArea, hitStart, hitNote, hitLen, zone)
                    && (zone == SeqHitZone::LeftEdge || zone == SeqHitZone::RightEdge))
                {
                    setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
                    return;
                }
            }

            setMouseCursor (juce::MouseCursor::NormalCursor);
        }

        void mouseExit (const juce::MouseEvent&) override
        {
            if (hoverRuler)
            {
                hoverRuler = false;
                repaint();
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            grabKeyboardFocus();

            if (engine == nullptr)
                return;

            const auto gutterArea = getGutterArea();
            if (gutterArea.contains (e.position))
            {
                rulerDragging     = true;
                rulerDragStartY   = e.position.y;
                rulerDragStartVal = isPlayback ? clipBaseNote : (isSeq ? seqBaseNote : arpBaseOffset);
                return;
            }

            const auto gridArea = getGridArea();
            if (! gridArea.contains (e.position))
                return;

            if (isPlayback)
            {
                handleClipMouseDown (e, gridArea);
                return;
            }

            const int stepIdx = getStepAtX (e.position.x, gridArea);
            if (stepIdx < 0 || stepIdx >= numSteps)
                return;

            auto& pattern = engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx];

            if (! isSeq)
            {
                auto& step = pattern.steps[(size_t) stepIdx];
                const int tr = getTransposeAtY (e.position.y, gridArea);
                if (e.mods.isRightButtonDown())
                {
                    step.active = false;
                    arpDragging = false;
                    commit();
                    return;
                }

                const bool sameExisting = step.active && (step.arpTranspose == tr);
                arpDragMoved   = false;
                arpWasExisting = sameExisting;
                arpLastStep    = stepIdx;
                lastDragStep   = stepIdx;
                arpDragging    = true;

                if (! sameExisting)
                {
                    step.active       = true;
                    step.arpTranspose = static_cast<std::int8_t> (std::clamp (tr, kArpMinTr, kArpMaxTr));
                    commit();
                }
                return;
            }

            int hitStart = -1, hitNote = -1, hitLen = 1;
            SeqHitZone zone = SeqHitZone::None;
            const bool hitExisting = findSeqNoteHit (e.position, gridArea, hitStart, hitNote, hitLen, zone);

            if (e.mods.isRightButtonDown())
            {
                if (hitExisting)
                {
                    auto& st = pattern.steps[(size_t) hitStart];
                    st.removeNote (hitNote);
                    if (st.noteCount == 0)
                        st.active = false;
                    commit();
                }
                return;
            }

            if (hitExisting)
            {
                seqAnchorStart = hitStart;
                seqDragNote    = hitNote;
                seqCurrentLen  = hitLen;
                seqFixedEnd    = std::clamp (hitStart + hitLen - 1, hitStart, numSteps - 1);
                seqDragMoved   = false;

                if (zone == SeqHitZone::RightEdge)
                    seqDragMode = SeqDragMode::ResizeRight;
                else if (zone == SeqHitZone::LeftEdge)
                    seqDragMode = SeqDragMode::ResizeLeft;
                else
                    seqDragMode = SeqDragMode::MoveOrDelete;
                return;
            }

            const int note = getMidiNoteAtY (e.position.y, gridArea);
            if (note < 0 || note > 127)
                return;

            auto& step = pattern.steps[(size_t) stepIdx];
            step.addNote (note, 100, 1);
            seqDragMode    = SeqDragMode::ResizeRight;
            seqAnchorStart = stepIdx;
            seqDragNote    = note;
            seqCurrentLen  = 1;
            seqFixedEnd    = stepIdx;
            seqDragMoved   = true;
            commit();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (engine == nullptr)
                return;

            if (rulerDragging)
            {
                const auto gutterArea = getGutterArea();
                const float rowH = std::max (6.0f, gutterArea.getHeight() / (float) kSeqRows);
                const int deltaRows = juce::roundToInt ((e.position.y - rulerDragStartY) / rowH);
                const int target = rulerDragStartVal + deltaRows;
                if (isPlayback)
                {
                    const int clamped = std::clamp (target, 0, 127 - kSeqRows);
                    if (clamped != clipBaseNote)
                    {
                        clipBaseNote = clamped;
                        if (onClipBaseNoteChanged) onClipBaseNoteChanged (clipBaseNote);
                        repaint();
                    }
                }
                else if (isSeq)
                {
                    const int clamped = std::clamp (target, 0, 127 - kSeqRows);
                    if (clamped != seqBaseNote)
                    {
                        seqBaseNote = clamped;
                        if (onSeqBaseNoteChanged) onSeqBaseNoteChanged (seqBaseNote);
                        repaint();
                    }
                }
                else
                {
                    const int clamped = std::clamp (target, kArpMinTr, kArpMaxTr - kSeqRows + 1);
                    if (clamped != arpBaseOffset)
                    {
                        arpBaseOffset = clamped;
                        if (onArpBaseOffsetChanged) onArpBaseOffsetChanged (arpBaseOffset);
                        repaint();
                    }
                }
                return;
            }

            const auto gridArea = getGridArea();

            if (isPlayback)
            {
                handleClipMouseDrag (e, gridArea);
                return;
            }

            if (! isSeq && arpDragging)
            {
                const int stepIdx = getStepAtX (e.position.x, gridArea);
                lastDragStep = stepIdx;
                updateAutoScroll (e.position.y, gridArea);

                const int tr = getTransposeAtY (e.position.y, gridArea);
                applyArpDragStep (stepIdx, tr);
                return;
            }

            if (isSeq && seqDragMode != SeqDragMode::None && seqDragNote >= 0)
            {
                auto& pattern = engine->getEditableBankFor (true).slots[(size_t) slotIdx];

                if (seqDragMode == SeqDragMode::ResizeRight)
                {
                    stopAutoScroll();
                    const int curStep = getStepAtX (e.position.x, gridArea);
                    const int newLen  = std::clamp (curStep - seqAnchorStart + 1, 1, numSteps - seqAnchorStart);
                    if (newLen != seqCurrentLen)
                    {
                        pattern.steps[(size_t) seqAnchorStart].setNoteLength (seqDragNote, newLen);
                        seqCurrentLen = newLen;
                        seqDragMoved  = true;
                        commit();
                    }
                    return;
                }

                if (seqDragMode == SeqDragMode::ResizeLeft)
                {
                    stopAutoScroll();
                    const int curStep  = getStepAtX (e.position.x, gridArea);
                    const int newStart = std::clamp (curStep, 0, seqFixedEnd);
                    if (newStart != seqAnchorStart)
                    {
                        auto& oldSt = pattern.steps[(size_t) seqAnchorStart];
                        const int vel = oldSt.getNoteVelocity (seqDragNote);
                        oldSt.removeNote (seqDragNote);
                        if (oldSt.noteCount == 0)
                            oldSt.active = false;

                        const int newLen = std::clamp (seqFixedEnd - newStart + 1, 1, numSteps - newStart);
                        pattern.steps[(size_t) newStart].addNote (seqDragNote, vel, newLen);
                        seqAnchorStart = newStart;
                        seqCurrentLen  = newLen;
                        seqDragMoved   = true;
                        commit();
                    }
                    return;
                }

                if (seqDragMode == SeqDragMode::MoveOrDelete)
                {
                    updateAutoScroll (e.position.y, gridArea);
                    const int newNote = getMidiNoteAtY (e.position.y, gridArea);
                    applySeqMoveNote (newNote);
                }
            }
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            stopAutoScroll();

            if (isPlayback)
            {
                resetClipDragState();
                repaint();
                return;
            }

            if (engine != nullptr)
            {
                if (! isSeq && arpDragging && arpWasExisting && ! arpDragMoved && arpLastStep >= 0 && arpLastStep < numSteps)
                {
                    auto& step = engine->getEditableBankFor (false).slots[(size_t) slotIdx].steps[(size_t) arpLastStep];
                    step.active = false;
                    commit();
                }
                else if (isSeq && seqDragMode == SeqDragMode::MoveOrDelete && ! seqDragMoved
                         && seqAnchorStart >= 0 && seqAnchorStart < numSteps && seqDragNote >= 0)
                {
                    auto& step = engine->getEditableBankFor (true).slots[(size_t) slotIdx].steps[(size_t) seqAnchorStart];
                    step.removeNote (seqDragNote);
                    if (step.noteCount == 0)
                        step.active = false;
                    commit();
                }
            }

            rulerDragging  = false;
            arpDragging    = false;
            arpDragMoved   = false;
            arpWasExisting = false;
            arpLastStep    = -1;
            lastDragStep   = -1;

            seqDragMode    = SeqDragMode::None;
            seqAnchorStart = -1;
            seqDragNote    = -1;
            seqCurrentLen  = 1;
            seqFixedEnd    = -1;
            seqDragMoved   = false;
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (engine == nullptr)
                return;

            const auto gridArea = getGridArea();
            if (! gridArea.contains (e.position))
                return;

            if (isPlayback)
            {
                // Evita borrar al instante una nota recien creada por doble clic en espacio vacio
                if (juce::Time::getMillisecondCounter() - lastClipCreatedMs < 350)
                    return;

                int hitIdx = -1;
                ClipHitZone zone = ClipHitZone::None;
                if (findClipNoteHit (e.position, gridArea, hitIdx, zone))
                {
                    deleteClipNoteAtIndex (hitIdx);
                }
                return;
            }

            auto& pattern = engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx];

            if (! isSeq)
            {
                const int stepIdx = getStepAtX (e.position.x, gridArea);
                if (stepIdx >= 0 && stepIdx < numSteps)
                {
                    pattern.steps[(size_t) stepIdx].active = false;
                    commit();
                }
                return;
            }

            int hitStart = -1, hitNote = -1, hitLen = 1;
            SeqHitZone zone = SeqHitZone::None;
            if (findSeqNoteHit (e.position, gridArea, hitStart, hitNote, hitLen, zone))
            {
                auto& step = pattern.steps[(size_t) hitStart];
                step.removeNote (hitNote);
                if (step.noteCount == 0)
                    step.active = false;
                commit();
            }
        }
private:
        enum class SeqHitZone   { None, LeftEdge, Body, RightEdge };
        enum class SeqDragMode  { None, MoveOrDelete, ResizeLeft, ResizeRight };
        enum class ClipHitZone  { None, LeftEdge, Body, RightEdge };
        enum class ClipDragMode { None, Move, ResizeLeft, ResizeRight, Marquee };

        struct TaggedClipNote
        {
            arp_core::MidiClipNote note;
            bool selected = false;
        };

        void notifyClipSelectionChanged()
        {
            if (onClipSelectionChanged)
                onClipSelectionChanged();
        }

        void resetClipDragState()
        {
            clipDragMode = ClipDragMode::None;
            clipDragSnapshot.reset();
            clipDragMask.clear();
            clipDragLastDeltaPpq  = 0.0;
            clipDragLastDeltaSemi = 0;
            rulerDragging         = false;
        }

        double getClipLoopLen() const noexcept
        {
            if (engine != nullptr)
                if (const auto clip = engine->getMidiClipSlot().getMessageOwner())
                    return std::max (0.25, clip->loopLengthPpq);
            return 4.0;
        }

        double snapClipPpq (double rawPpq, bool snapToSixteenth) const noexcept
        {
            if (! snapToSixteenth)
                return rawPpq; // movimiento 100% libre por defecto
            return std::round (rawPpq / arp_core::kClipSnapPpq) * arp_core::kClipSnapPpq;
        }

        int getClipMidiNoteAtY (float py, juce::Rectangle<float> gridArea) const noexcept
        {
            const float norm = (py - gridArea.getY()) / std::max (1.0f, gridArea.getHeight());
            const int rowFromTop = std::clamp ((int) std::floor (norm * (float) kSeqRows), 0, kSeqRows - 1);
            return std::clamp (clipBaseNote + (kSeqRows - 1 - rowFromTop), 0, 127);
        }

        double getClipPpqAtX (float px, juce::Rectangle<float> gridArea, double lenPpq) const noexcept
        {
            const double norm = std::clamp ((double) (px - gridArea.getX()) / std::max (1.0, (double) gridArea.getWidth()), 0.0, 1.0);
            return norm * lenPpq;
        }

        bool isClipNoteSelected (int idx) const noexcept
        {
            for (int s : clipSelection)
                if (s == idx)
                    return true;
            return false;
        }

        void publishTaggedClip (std::shared_ptr<arp_core::MidiClipData> next,
                                std::vector<TaggedClipNote>& tagged)
        {
            std::sort (tagged.begin(), tagged.end(),
                       [] (const TaggedClipNote& a, const TaggedClipNote& b)
                       {
                           return (a.note.startPpq < b.note.startPpq)
                               || (a.note.startPpq == b.note.startPpq && a.note.note < b.note.note);
                       });

            const int count = std::min (static_cast<int> (tagged.size()), arp_core::kMaxClipNotes);
            next->noteCount = count;
            clipSelection.clear();
            for (int i = 0; i < count; ++i)
            {
                next->notes[static_cast<size_t> (i)] = tagged[static_cast<size_t> (i)].note;
                if (tagged[static_cast<size_t> (i)].selected)
                    clipSelection.push_back (i);
            }

            engine->publishMidiClip (std::move (next));
            notifyClipSelectionChanged();
            if (onClipEdited)
                onClipEdited();
            repaint();
        }

        void deleteClipNoteAtIndex (int index)
        {
            if (engine == nullptr)
                return;
            const auto current = engine->getMidiClipSlot().getMessageOwner();
            if (current == nullptr || index < 0 || index >= current->noteCount)
                return;

            auto next = current->clone();
            next->removeNote (index);
            clipSelection.clear();
            if (next->noteCount == 0)
                engine->clearMidiClip();
            else
                engine->publishMidiClip (std::move (next));

            notifyClipSelectionChanged();
            if (onClipEdited)
                onClipEdited();
            repaint();
        }

        void showClipContextMenu (bool onNote)
        {
            const auto clip = (engine != nullptr) ? engine->getMidiClipSlot().getMessageOwner() : nullptr;
            const bool hasNotes = (clip != nullptr && clip->noteCount > 0);
            const bool hasSel   = ! clipSelection.empty();

            juce::PopupMenu menu;

            if (onNote && hasSel)
            {
                juce::PopupMenu qStart;
                qStart.addItem (101, "1/4  (Beat)");
                qStart.addItem (102, "1/8");
                qStart.addItem (103, "1/16 (Step)");
                qStart.addItem (104, "1/32");
                qStart.addSeparator();
                qStart.addItem (105, "1/8 T (Triplet)");
                qStart.addItem (106, "1/16 T (Triplet)");
                menu.addSubMenu ("Quantize Start", qStart);

                juce::PopupMenu qBoth;
                qBoth.addItem (201, "1/4  (Beat)");
                qBoth.addItem (202, "1/8");
                qBoth.addItem (203, "1/16 (Step)");
                qBoth.addItem (204, "1/32");
                qBoth.addSeparator();
                qBoth.addItem (205, "1/8 T (Triplet)");
                qBoth.addItem (206, "1/16 T (Triplet)");
                menu.addSubMenu ("Quantize Start + End", qBoth);

                menu.addSeparator();
                menu.addItem (301, "Copy  (Ctrl+C)");
                menu.addItem (302, "Paste (Ctrl+V)", ! clipClipboard.empty());
                menu.addItem (303, "Select All (Ctrl+A)", hasNotes);
                menu.addSeparator();
                menu.addItem (304, "Delete (Del)");
            }
            else
            {
                if (hasNotes)
                {
                    juce::PopupMenu qAll;
                    qAll.addItem (111, "1/4  (Beat)");
                    qAll.addItem (112, "1/8");
                    qAll.addItem (113, "1/16 (Step)");
                    qAll.addItem (114, "1/32");
                    qAll.addSeparator();
                    qAll.addItem (115, "1/8 T (Triplet)");
                    qAll.addItem (116, "1/16 T (Triplet)");
                    menu.addSubMenu ("Quantize All Notes (Start)", qAll);
                    menu.addSeparator();
                }
                menu.addItem (302, "Paste (Ctrl+V)", ! clipClipboard.empty());
                menu.addItem (303, "Select All (Ctrl+A)", hasNotes);
            }

            juce::Component::SafePointer<ArpGridCanvas> safe (this);
            menu.showMenuAsync (juce::PopupMenu::Options(), [safe] (int result)
            {
                if (safe == nullptr || result == 0)
                    return;

                auto gridForCode = [] (int code) -> double
                {
                    switch (code)
                    {
                        case 1: return 1.0;
                        case 2: return 0.5;
                        case 3: return 0.25;
                        case 4: return 0.125;
                        case 5: return 1.0 / 3.0;
                        case 6: return 1.0 / 6.0;
                        default: return 0.25;
                    }
                };

                if (result >= 101 && result <= 106)
                    safe->quantizeClipNotes (gridForCode (result - 100), false, true);
                else if (result >= 111 && result <= 116)
                    safe->quantizeClipNotes (gridForCode (result - 110), false, false);
                else if (result >= 201 && result <= 206)
                    safe->quantizeClipNotes (gridForCode (result - 200), true, true);
                else if (result == 301)
                    safe->copySelectedClipNotes();
                else if (result == 302)
                    safe->pasteClipNotes();
                else if (result == 303)
                    safe->selectAllClipNotes();
                else if (result == 304)
                    safe->deleteSelectedClipNotes();
            });
        }

        void nudgeSelectedClipNotes (double deltaPpq, int deltaSemi)
        {
            if (engine == nullptr || clipSelection.empty())
                return;
            const auto current = engine->getMidiClipSlot().getMessageOwner();
            if (current == nullptr || current->noteCount <= 0)
                return;

            std::vector<std::uint8_t> mask (static_cast<size_t> (current->noteCount), 0);
            for (int idx : clipSelection)
                if (idx >= 0 && idx < current->noteCount)
                    mask[static_cast<size_t> (idx)] = 1;

            applyClipTransform (current, mask, ClipDragMode::Move, deltaPpq, deltaSemi);
        }

        void applyClipTransform (const std::shared_ptr<const arp_core::MidiClipData>& baseClip,
                                 const std::vector<std::uint8_t>& mask,
                                 ClipDragMode mode,
                                 double rawDeltaPpq,
                                 int rawDeltaSemi)
        {
            if (baseClip == nullptr || engine == nullptr)
                return;

            const double len = std::max (0.25, baseClip->loopLengthPpq);
            double deltaPpq = rawDeltaPpq;
            int deltaSemi = rawDeltaSemi;

            if (mode == ClipDragMode::Move)
            {
                double minStart = len;
                double maxEnd   = 0.0;
                int minNote = 127;
                int maxNote = 0;
                bool any = false;
                for (int i = 0; i < baseClip->noteCount; ++i)
                {
                    if (i < static_cast<int> (mask.size()) && mask[static_cast<size_t> (i)] != 0)
                    {
                        const auto& n = baseClip->notes[static_cast<size_t> (i)];
                        minStart = std::min (minStart, n.startPpq);
                        maxEnd   = std::max (maxEnd, n.endPpq);
                        minNote  = std::min (minNote, static_cast<int> (n.note));
                        maxNote  = std::max (maxNote, static_cast<int> (n.note));
                        any = true;
                    }
                }
                if (! any)
                    return;

                deltaPpq  = std::clamp (deltaPpq, -minStart, len - maxEnd);
                deltaSemi = std::clamp (deltaSemi, -minNote, 127 - maxNote);
            }

            auto next = baseClip->clone();
            std::vector<TaggedClipNote> tagged;
            tagged.reserve (static_cast<size_t> (baseClip->noteCount));

            for (int i = 0; i < baseClip->noteCount; ++i)
            {
                auto n = baseClip->notes[static_cast<size_t> (i)];
                const bool sel = (i < static_cast<int> (mask.size()) && mask[static_cast<size_t> (i)] != 0);
                if (sel)
                {
                    if (mode == ClipDragMode::Move)
                    {
                        n.startPpq = std::max (0.0, n.startPpq + deltaPpq);
                        n.endPpq   = std::min (len, std::max (n.startPpq + arp_core::kMinClipNoteLenPpq, n.endPpq + deltaPpq));
                        n.note     = static_cast<std::uint8_t> (std::clamp (static_cast<int> (n.note) + deltaSemi, 0, 127));
                    }
                    else if (mode == ClipDragMode::ResizeRight)
                    {
                        const double newEnd = std::clamp (n.endPpq + deltaPpq, n.startPpq + arp_core::kMinClipNoteLenPpq, len);
                        n.endPpq = newEnd;
                        clipDefaultLenPpq = std::clamp (newEnd - n.startPpq, arp_core::kMinClipNoteLenPpq, 4.0);
                    }
                    else if (mode == ClipDragMode::ResizeLeft)
                    {
                        const double newStart = std::clamp (n.startPpq + deltaPpq, 0.0, n.endPpq - arp_core::kMinClipNoteLenPpq);
                        n.startPpq = newStart;
                        clipDefaultLenPpq = std::clamp (n.endPpq - newStart, arp_core::kMinClipNoteLenPpq, 4.0);
                    }
                }
                tagged.push_back ({ n, sel });
            }

            publishTaggedClip (std::move (next), tagged);
        }

        void beginClipDrag (ClipDragMode mode,
                            const std::shared_ptr<const arp_core::MidiClipData>& clip,
                            juce::Point<float> pos,
                            juce::Rectangle<float> gridArea)
        {
            if (clip == nullptr)
                return;
            clipDragMode          = mode;
            clipDragSnapshot      = clip->clone();
            clipDragStartPpq      = getClipPpqAtX (pos.x, gridArea, std::max (0.25, clip->loopLengthPpq));
            clipDragStartNote     = getClipMidiNoteAtY (pos.y, gridArea);
            clipDragLastDeltaPpq  = 0.0;
            clipDragLastDeltaSemi = 0;
            clipDragMask.assign (static_cast<size_t> (clip->noteCount), 0);
            for (int idx : clipSelection)
                if (idx >= 0 && idx < clip->noteCount)
                    clipDragMask[static_cast<size_t> (idx)] = 1;
        }

        bool findClipNoteHit (juce::Point<float> pos,
                              juce::Rectangle<float> gridArea,
                              int& outIndex,
                              ClipHitZone& outZone) const noexcept
        {
            if (engine == nullptr)
                return false;
            const auto clip = engine->getMidiClipSlot().getMessageOwner();
            if (clip == nullptr || clip->noteCount <= 0)
                return false;

            const double lenPpq = std::max (0.25, clip->loopLengthPpq);
            const float rowH = gridArea.getHeight() / (float) kSeqRows;

            for (int i = clip->noteCount - 1; i >= 0; --i)
            {
                const auto& n = clip->notes[static_cast<size_t> (i)];
                const int nn = static_cast<int> (n.note);
                if (nn < clipBaseNote || nn >= clipBaseNote + kSeqRows)
                    continue;

                const float x1 = gridArea.getX() + gridArea.getWidth() * static_cast<float> (n.startPpq / lenPpq);
                const float x2 = gridArea.getX() + gridArea.getWidth() * static_cast<float> (n.endPpq / lenPpq);
                const float nw = std::max (5.0f, x2 - x1 - 1.0f);
                const int rowFromTop = (kSeqRows - 1) - (nn - clipBaseNote);
                const float ny = gridArea.getY() + static_cast<float> (rowFromTop) * rowH + 1.0f;
                auto rect = juce::Rectangle<float> (x1, ny, nw, rowH - 2.0f);

                if (rect.contains (pos))
                {
                    outIndex = i;
                    const float edge = std::clamp (nw * 0.28f, 4.0f, 9.0f);
                    if (nw >= 10.0f && pos.x >= rect.getRight() - edge)
                        outZone = ClipHitZone::RightEdge;
                    else if (nw >= 10.0f && pos.x <= rect.getX() + edge)
                        outZone = ClipHitZone::LeftEdge;
                    else
                        outZone = ClipHitZone::Body;
                    return true;
                }
            }
            outIndex = -1;
            outZone  = ClipHitZone::None;
            return false;
        }

        void handleClipMouseDown (const juce::MouseEvent& e, juce::Rectangle<float> gridArea)
        {
            const auto clip = engine->getMidiClipSlot().getMessageOwner();

            int hitIdx = -1;
            ClipHitZone zone = ClipHitZone::None;
            const bool hitNote = findClipNoteHit (e.position, gridArea, hitIdx, zone);

            // Clic derecho -> menu contextual con Quantize, Copy, Paste, Select All y Delete
            if (e.mods.isRightButtonDown())
            {
                if (hitNote && ! isClipNoteSelected (hitIdx))
                {
                    clipSelection.clear();
                    clipSelection.push_back (hitIdx);
                    notifyClipSelectionChanged();
                    repaint();
                }
                showClipContextMenu (hitNote);
                return;
            }

            if (hitNote && clip != nullptr)
            {
                if (e.mods.isShiftDown())
                {
                    auto it = std::find (clipSelection.begin(), clipSelection.end(), hitIdx);
                    if (it != clipSelection.end())
                        clipSelection.erase (it);
                    else
                        clipSelection.push_back (hitIdx);
                    notifyClipSelectionChanged();
                    repaint();
                    return;
                }

                if (! isClipNoteSelected (hitIdx))
                {
                    clipSelection.clear();
                    clipSelection.push_back (hitIdx);
                    notifyClipSelectionChanged();
                }

                const ClipDragMode mode = (zone == ClipHitZone::RightEdge)
                                              ? ClipDragMode::ResizeRight
                                              : ((zone == ClipHitZone::LeftEdge)
                                                     ? ClipDragMode::ResizeLeft
                                                     : ClipDragMode::Move);
                beginClipDrag (mode, clip, e.position, gridArea);
                repaint();
                return;
            }

            // Clic en espacio vacio + Shift -> caja de seleccion (marquee)
            if (e.mods.isShiftDown())
            {
                clipSelection.clear();
                clipDragMode  = ClipDragMode::Marquee;
                marqueeStart  = e.position;
                marqueeEnd    = e.position;
                notifyClipSelectionChanged();
                repaint();
                return;
            }

            // Clic en espacio vacio -> crear nueva nota en posicion exacta (Alt = snap 1/16)
            auto next = (clip != nullptr)
                            ? clip->clone()
                            : arp_core::MidiClipData::createEmpty (4.0, "Custom Clip");

            const double len = std::max (0.25, next->loopLengthPpq);
            const double rawPpq = getClipPpqAtX (e.position.x, gridArea, len);
            double startPpq = e.mods.isAltDown()
                                  ? (std::floor (rawPpq / arp_core::kClipSnapPpq) * arp_core::kClipSnapPpq)
                                  : rawPpq;
            startPpq = std::clamp (startPpq, 0.0, std::max (0.0, len - arp_core::kMinClipNoteLenPpq));
            const double endPpq = std::min (len, startPpq + std::max (arp_core::kMinClipNoteLenPpq, clipDefaultLenPpq));
            const int midiNote = getClipMidiNoteAtY (e.position.y, gridArea);

            const int insertedIdx = next->addNote (startPpq, endPpq, midiNote, 0.85f);
            if (insertedIdx < 0)
                return;

            lastClipCreatedMs = juce::Time::getMillisecondCounter();
            std::shared_ptr<const arp_core::MidiClipData> published = next;
            engine->publishMidiClip (published);

            clipSelection.clear();
            clipSelection.push_back (insertedIdx);
            beginClipDrag (ClipDragMode::ResizeRight, published, e.position, gridArea);
            clipDragStartPpq = endPpq; // permite arrastrar el borde derecho desde el primer pixel
            notifyClipSelectionChanged();
            if (onClipEdited)
                onClipEdited();
            repaint();
        }

        void handleClipMouseDrag (const juce::MouseEvent& e, juce::Rectangle<float> gridArea)
        {
            if (clipDragMode == ClipDragMode::None)
                return;

            if (clipDragMode == ClipDragMode::Marquee)
            {
                marqueeEnd = e.position;
                const auto clip = engine->getMidiClipSlot().getMessageOwner();
                clipSelection.clear();
                if (clip != nullptr && clip->noteCount > 0)
                {
                    const auto box = juce::Rectangle<float>::leftTopRightBottom (
                        std::min (marqueeStart.x, marqueeEnd.x),
                        std::min (marqueeStart.y, marqueeEnd.y),
                        std::max (marqueeStart.x, marqueeEnd.x),
                        std::max (marqueeStart.y, marqueeEnd.y));
                    const double lenPpq = std::max (0.25, clip->loopLengthPpq);
                    const float rowH = gridArea.getHeight() / (float) kSeqRows;

                    for (int i = 0; i < clip->noteCount; ++i)
                    {
                        const auto& n = clip->notes[static_cast<size_t> (i)];
                        const int nn = static_cast<int> (n.note);
                        if (nn < clipBaseNote || nn >= clipBaseNote + kSeqRows)
                            continue;
                        const float x1 = gridArea.getX() + gridArea.getWidth() * static_cast<float> (n.startPpq / lenPpq);
                        const float x2 = gridArea.getX() + gridArea.getWidth() * static_cast<float> (n.endPpq / lenPpq);
                        const int rowFromTop = (kSeqRows - 1) - (nn - clipBaseNote);
                        const float ny = gridArea.getY() + static_cast<float> (rowFromTop) * rowH + 1.0f;
                        auto rect = juce::Rectangle<float> (x1, ny, std::max (4.0f, x2 - x1 - 1.0f), rowH - 2.0f);
                        if (rect.intersects (box))
                            clipSelection.push_back (i);
                    }
                }
                notifyClipSelectionChanged();
                repaint();
                return;
            }

            if (clipDragSnapshot == nullptr)
                return;

            const double lenPpq = std::max (0.25, clipDragSnapshot->loopLengthPpq);
            // Movimiento/redimensionado 100% libre por defecto; mantener Alt ajusta a 1/16
            const bool snapToSixteenth = e.mods.isAltDown();

            const double curPpq = getClipPpqAtX (e.position.x, gridArea, lenPpq);
            const double deltaPpq = snapClipPpq (curPpq - clipDragStartPpq, snapToSixteenth);

            if (clipDragMode == ClipDragMode::Move)
            {
                updateAutoScroll (e.position.y, gridArea);
                const int curNote = getClipMidiNoteAtY (e.position.y, gridArea);
                const int deltaSemi = curNote - clipDragStartNote;
                if (std::abs (deltaPpq - clipDragLastDeltaPpq) > 1.0e-6 || deltaSemi != clipDragLastDeltaSemi)
                {
                    clipDragLastDeltaPpq  = deltaPpq;
                    clipDragLastDeltaSemi = deltaSemi;
                    applyClipTransform (clipDragSnapshot, clipDragMask, ClipDragMode::Move, deltaPpq, deltaSemi);
                }
                return;
            }

            stopAutoScroll();
            if (std::abs (deltaPpq - clipDragLastDeltaPpq) > 1.0e-6)
            {
                clipDragLastDeltaPpq = deltaPpq;
                applyClipTransform (clipDragSnapshot, clipDragMask, clipDragMode, deltaPpq, 0);
            }
        }

        void timerCallback() override
        {
            if (engine == nullptr || autoScrollDir == 0)
            {
                stopAutoScroll();
                return;
            }

            if (isPlayback && clipDragMode == ClipDragMode::Move && clipDragSnapshot != nullptr)
            {
                const int prevBase = clipBaseNote;
                shiftScaleBy (autoScrollDir);
                if (clipBaseNote == prevBase)
                {
                    stopAutoScroll();
                    return;
                }
                const int edgeNote = (autoScrollDir > 0)
                                         ? std::clamp (clipBaseNote + kSeqRows - 1, 0, 127)
                                         : std::clamp (clipBaseNote, 0, 127);
                const int deltaSemi = edgeNote - clipDragStartNote;
                if (deltaSemi != clipDragLastDeltaSemi)
                {
                    clipDragLastDeltaSemi = deltaSemi;
                    applyClipTransform (clipDragSnapshot, clipDragMask, ClipDragMode::Move, clipDragLastDeltaPpq, deltaSemi);
                }
                return;
            }

            if (isSeq && seqDragMode == SeqDragMode::MoveOrDelete && seqDragNote >= 0)
            {
                const int prevBase = seqBaseNote;
                shiftScaleBy (autoScrollDir);
                const int edgeNote = (autoScrollDir > 0)
                                         ? std::clamp (seqBaseNote + kSeqRows - 1, 0, 127)
                                         : std::clamp (seqBaseNote, 0, 127);
                applySeqMoveNote (edgeNote);
                if (seqBaseNote == prevBase && seqDragNote == edgeNote)
                    stopAutoScroll();
                return;
            }

            if (! isSeq && ! isPlayback && arpDragging && lastDragStep >= 0 && lastDragStep < numSteps)
            {
                const int prevBase = arpBaseOffset;
                shiftScaleBy (autoScrollDir);
                const int edgeTr = (autoScrollDir > 0)
                                       ? std::clamp (arpBaseOffset + kSeqRows - 1, kArpMinTr, kArpMaxTr)
                                       : std::clamp (arpBaseOffset, kArpMinTr, kArpMaxTr);
                applyArpDragStep (lastDragStep, edgeTr);
                if (arpBaseOffset == prevBase)
                    stopAutoScroll();
                return;
            }

            stopAutoScroll();
        }

        void updateAutoScroll (float mouseY, juce::Rectangle<float> gridArea)
        {
            const float edgeMargin = 4.0f;
            int dir = 0;
            float overflow = 0.0f;

            if (mouseY < gridArea.getY() + edgeMargin)
            {
                dir = 1;
                overflow = (gridArea.getY() + edgeMargin) - mouseY;
            }
            else if (mouseY > gridArea.getBottom() - edgeMargin)
            {
                dir = -1;
                overflow = mouseY - (gridArea.getBottom() - edgeMargin);
            }

            if (dir == 0)
            {
                stopAutoScroll();
                return;
            }

            const int interval = (overflow > 18.0f) ? 45 : 100;
            if (dir != autoScrollDir || interval != autoScrollIntervalMs || ! isTimerRunning())
            {
                autoScrollDir = dir;
                autoScrollIntervalMs = interval;
                startTimer (interval);
                repaint();
            }
        }

        void stopAutoScroll()
        {
            if (isTimerRunning())
                stopTimer();
            if (autoScrollDir != 0 || autoScrollIntervalMs != 0)
            {
                autoScrollDir = 0;
                autoScrollIntervalMs = 0;
                repaint();
            }
        }

        void applyArpDragStep (int stepIdx, int tr)
        {
            if (engine == nullptr || stepIdx < 0 || stepIdx >= numSteps)
                return;
            const int clampedTr = std::clamp (tr, kArpMinTr, kArpMaxTr);
            auto& step = engine->getEditableBankFor (false).slots[(size_t) slotIdx].steps[(size_t) stepIdx];
            if (stepIdx != arpLastStep || ! step.active || step.arpTranspose != clampedTr)
            {
                step.active       = true;
                step.arpTranspose = static_cast<std::int8_t> (clampedTr);
                arpLastStep  = stepIdx;
                arpDragMoved = true;
                commit();
            }
        }

        void applySeqMoveNote (int newNote)
        {
            if (engine == nullptr || seqAnchorStart < 0 || seqAnchorStart >= numSteps || seqDragNote < 0)
                return;
            const int clamped = std::clamp (newNote, 0, 127);
            if (clamped != seqDragNote)
            {
                auto& st = engine->getEditableBankFor (true).slots[(size_t) slotIdx].steps[(size_t) seqAnchorStart];
                const int vel = st.getNoteVelocity (seqDragNote);
                st.removeNote (seqDragNote);
                st.addNote (clamped, vel, seqCurrentLen);
                seqDragNote  = clamped;
                seqDragMoved = true;
                commit();
            }
        }

        bool findSeqNoteHit (juce::Point<float> pos,
                             juce::Rectangle<float> gridArea,
                             int& outStartStep,
                             int& outNote,
                             int& outLen,
                             SeqHitZone& outZone) const noexcept
        {
            if (engine == nullptr)
                return false;

            const auto& pattern = engine->getEditableBankFor (true).slots[(size_t) slotIdx];
            const float colW = gridArea.getWidth() / (float) numSteps;
            const float rowH = gridArea.getHeight() / (float) kSeqRows;
            const float padX = (numSteps > 32) ? 0.5f : 1.5f;

            for (int c = numSteps - 1; c >= 0; --c)
            {
                const auto& st = pattern.steps[(size_t) c];
                if (! st.active || st.noteCount == 0)
                    continue;

                const float x = gridArea.getX() + (float) c * colW;
                for (int k = static_cast<int> (st.noteCount) - 1; k >= 0; --k)
                {
                    const auto& slot = st.notes[(size_t) k];
                    const int nn = slot.note;
                    if (nn < seqBaseNote || nn >= seqBaseNote + kSeqRows)
                        continue;

                    const int maxDrawLen = std::max (1, numSteps - c);
                    const int drawLen = std::clamp (static_cast<int> (slot.lengthSteps), 1, maxDrawLen);
                    const int rowFromTop = (kSeqRows - 1) - (nn - seqBaseNote);
                    const float ny = gridArea.getY() + (float) rowFromTop * rowH + 1.0f;
                    const float nw = std::max (3.0f, (float) drawLen * colW - padX * 2.0f);
                    auto rect = juce::Rectangle<float> (x + padX, ny, nw, rowH - 2.0f);

                    if (rect.contains (pos))
                    {
                        outStartStep = c;
                        outNote      = nn;
                        outLen       = drawLen;

                        const float edge = std::clamp (std::min (nw * 0.28f, colW * 0.35f), 4.0f, 9.0f);
                        if (nw >= 10.0f && pos.x >= rect.getRight() - edge)
                            outZone = SeqHitZone::RightEdge;
                        else if (nw >= 10.0f && pos.x <= rect.getX() + edge)
                            outZone = SeqHitZone::LeftEdge;
                        else
                            outZone = SeqHitZone::Body;
                        return true;
                    }
                }
            }
            outZone = SeqHitZone::None;
            return false;
        }

        void shiftScaleBy (int delta)
        {
            if (isPlayback)
            {
                const int next = std::clamp (clipBaseNote + delta, 0, 127 - kSeqRows);
                if (next != clipBaseNote)
                {
                    clipBaseNote = next;
                    if (onClipBaseNoteChanged) onClipBaseNoteChanged (clipBaseNote);
                    repaint();
                }
            }
            else if (isSeq)
            {
                const int next = std::clamp (seqBaseNote + delta, 0, 127 - kSeqRows);
                if (next != seqBaseNote)
                {
                    seqBaseNote = next;
                    if (onSeqBaseNoteChanged) onSeqBaseNoteChanged (seqBaseNote);
                    repaint();
                }
            }
            else
            {
                const int next = std::clamp (arpBaseOffset + delta, kArpMinTr, kArpMaxTr - kSeqRows + 1);
                if (next != arpBaseOffset)
                {
                    arpBaseOffset = next;
                    if (onArpBaseOffsetChanged) onArpBaseOffsetChanged (arpBaseOffset);
                    repaint();
                }
            }
        }

        void commit()
        {
            engine->commitBankFor (isSeq);
            repaint();
            if (onPatternEdited)
                onPatternEdited();
        }

        juce::Rectangle<float> getGutterArea() const noexcept
        {
            const auto bounds = getLocalBounds().toFloat();
            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            const float gutterW = (float) kGutterW * s;
            const auto headerH = 14.0f * s;
            const auto inner = bounds.reduced (4.0f, 3.0f);
            return juce::Rectangle<float> (inner.getX(), inner.getY() + headerH, gutterW - 4.0f, inner.getHeight() - headerH);
        }

        juce::Rectangle<float> getGridArea() const noexcept
        {
            const auto bounds = getLocalBounds().toFloat();
            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            const float gutterW = (float) kGutterW * s;
            const auto headerH = 14.0f * s;
            const auto inner = bounds.reduced (4.0f, 3.0f);
            return juce::Rectangle<float> (bounds.getX() + gutterW, inner.getY() + headerH,
                                           inner.getRight() - (bounds.getX() + gutterW),
                                           inner.getHeight() - headerH);
        }

        int getStepAtX (float px, juce::Rectangle<float> gridArea) const noexcept
        {
            const float norm = (px - gridArea.getX()) / std::max (1.0f, gridArea.getWidth());
            return std::clamp ((int) std::floor (norm * (float) numSteps), 0, numSteps - 1);
        }

        int getMidiNoteAtY (float py, juce::Rectangle<float> gridArea) const noexcept
        {
            const float norm = (py - gridArea.getY()) / std::max (1.0f, gridArea.getHeight());
            const int rowFromTop = std::clamp ((int) std::floor (norm * (float) kSeqRows), 0, kSeqRows - 1);
            return seqBaseNote + (kSeqRows - 1 - rowFromTop);
        }

        int getTransposeAtY (float py, juce::Rectangle<float> gridArea) const noexcept
        {
            const float norm = (py - gridArea.getY()) / std::max (1.0f, gridArea.getHeight());
            const int rowFromTop = std::clamp ((int) std::floor (norm * (float) kSeqRows), 0, kSeqRows - 1);
            return std::clamp (arpBaseOffset + (kSeqRows - 1 - rowFromTop), kArpMinTr, kArpMaxTr);
        }

        void paintStepHeader (juce::Graphics& g, juce::Rectangle<float> headerArea, float s)
        {
            const float colW = headerArea.getWidth() / (float) numSteps;
            const int labelEvery = (numSteps <= 24) ? 1 : ((numSteps <= 32) ? 2 : 4);
            const float fontSize = (numSteps <= 24) ? (8.8f * s) : (7.8f * s);

            g.setFont (juce::Font (juce::FontOptions (fontSize, juce::Font::bold)));
            for (int c = 0; c < numSteps; ++c)
            {
                const float x = headerArea.getX() + (float) c * colW;
                const bool isBar  = (c % 16 == 0);
                const bool isBeat = (c % 4 == 0);
                const bool isHead = (isPlaying && c == playheadStep);

                if (isHead)
                {
                    g.setColour (accent.withAlpha (0.42f));
                    g.fillRect (x, headerArea.getY(), colW, headerArea.getHeight());
                }

                if ((c % labelEvery == 0) || isHead)
                {
                    g.setColour (isHead ? juce::Colours::white
                                        : (isBar ? accent.brighter (0.2f)
                                                 : (isBeat ? accent.withAlpha (0.85f)
                                                           : juce::Colours::white.withAlpha (0.45f))));
                    g.drawText (juce::String (c + 1),
                                juce::Rectangle<float> (x, headerArea.getY(), std::max (colW, 14.0f * s), headerArea.getHeight()),
                                labelEvery == 1 ? juce::Justification::centred : juce::Justification::centredLeft,
                                false);
                }
            }
        }

        void paintRulerBorderHints (juce::Graphics& g, juce::Rectangle<float> gutterArea, float s)
        {
            if (hoverRuler)
            {
                g.setColour (accent.withAlpha (0.40f));
                g.drawRoundedRectangle (gutterArea.expanded (1.0f), 3.0f, 1.3f);
            }
            g.setFont (juce::Font (juce::FontOptions (8.5f * s, juce::Font::bold)));
            g.setColour (accent.withAlpha (hoverRuler ? 0.98f : 0.62f));
            g.drawText ("^", juce::Rectangle<float> (gutterArea.getX(), gutterArea.getY() - 13.0f * s, gutterArea.getWidth(), 11.0f * s),
                        juce::Justification::centred, false);
        }

void paintArp (juce::Graphics& g,
                       juce::Rectangle<float> gridArea,
                       juce::Rectangle<float> gutterArea,
                       float s)
        {
            const auto& pattern = engine->getEditableBankFor (false).slots[(size_t) slotIdx];
            const float colW = gridArea.getWidth() / (float) numSteps;
            const float rowH = gridArea.getHeight() / (float) kSeqRows;

            for (int r = 0; r < kSeqRows; ++r)
            {
                const int st = arpBaseOffset + (kSeqRows - 1 - r);
                const int midiNote = std::clamp (kArpRefNote + st, 0, 127);
                const bool blk = isBlackKey (midiNote);
                const bool isC = (midiNote % 12 == 0);
                const bool isRoot = (st == 0);
                const float y = gridArea.getY() + (float) r * rowH;

                g.setColour (isRoot ? accent.withAlpha (0.14f)
                                    : (blk ? juce::Colour (0xff10131a) : juce::Colour (0xff171c26)));
                g.fillRect (gridArea.getX(), y, gridArea.getWidth(), rowH);

                auto keyRect = juce::Rectangle<float> (gutterArea.getX(), y + 0.5f, gutterArea.getWidth() - 1.0f, rowH - 1.0f);
                g.setColour (isRoot ? accent.withAlpha (0.34f)
                                    : (blk ? juce::Colour (0xff12151c)
                                           : (isC ? accent.withAlpha (0.24f) : juce::Colour (0xff252b38))));
                g.fillRoundedRectangle (keyRect, 2.0f);

                if (isRoot || isC)
                {
                    g.setColour (accent.withAlpha (isRoot ? 0.65f : 0.40f));
                    g.drawRoundedRectangle (keyRect.reduced (0.3f), 2.0f, 0.8f);
                }
                else if (blk)
                {
                    g.setColour (juce::Colour (0xff232936));
                    g.drawRoundedRectangle (keyRect.reduced (0.3f), 2.0f, 0.6f);
                }

                if (isRoot)
                {
                    g.setFont (juce::Font (juce::FontOptions (7.8f * s, juce::Font::bold)));
                    g.setColour (accent.brighter (0.50f));
                    g.drawText ("0", keyRect.reduced (3.0f, 0.0f), juce::Justification::centredLeft, false);
                }

                g.setFont (juce::Font (juce::FontOptions (8.8f * s, (isRoot || isC) ? juce::Font::bold : juce::Font::plain)));
                g.setColour (isRoot ? accent.brighter (0.45f)
                                    : (isC ? accent.brighter (0.32f)
                                           : juce::Colours::white.withAlpha (blk ? 0.48f : 0.80f)));
                g.drawText (noteName (midiNote), keyRect.reduced (3.0f, 0.0f), juce::Justification::centredRight, false);

                g.setColour (isRoot ? accent.withAlpha (0.40f)
                                    : (isC ? accent.withAlpha (0.28f) : juce::Colour (0xff232936)));
                g.drawHorizontalLine (juce::roundToInt (y), gridArea.getX(), gridArea.getRight());
            }

            paintRulerBorderHints (g, gutterArea, s);

            const float corner = numSteps > 32 ? 1.5f : 3.0f;
            for (int c = 0; c < numSteps; ++c)
            {
                const float x = gridArea.getX() + (float) c * colW;
                const bool isBar  = (c % 16 == 0);
                const bool isBeat = (c % 4 == 0);
                const bool isHead = (isPlaying && c == playheadStep);

                if (isHead)
                {
                    g.setColour (accent.withAlpha (0.16f));
                    g.fillRect (x, gridArea.getY(), colW, gridArea.getHeight());
                    g.setColour (accent.brighter (0.35f));
                    g.fillRect (x, gridArea.getY(), colW, 2.5f);
                }

                g.setColour (isBar ? juce::Colour (0xff49556f) : (isBeat ? juce::Colour (0xff31394b) : juce::Colour (0xff1f2430)));
                g.drawVerticalLine (juce::roundToInt (x), gridArea.getY(), gridArea.getBottom());

                const auto& stData = pattern.steps[(size_t) c];
                if (! stData.active)
                    continue;

                const int tr = std::clamp (static_cast<int> (stData.arpTranspose), kArpMinTr, kArpMaxTr);
                if (tr < arpBaseOffset || tr >= arpBaseOffset + kSeqRows)
                {
                    const float iy = (tr >= arpBaseOffset + kSeqRows) ? (gridArea.getY() + 1.5f) : (gridArea.getBottom() - 4.5f);
                    g.setColour (isHead ? juce::Colours::white : accent.withAlpha (0.78f));
                    g.fillRect (x + 1.0f, iy, std::max (2.0f, colW - 2.0f), 3.0f);
                    continue;
                }

                const int rowFromTop = (kSeqRows - 1) - (tr - arpBaseOffset);
                const float ny = gridArea.getY() + (float) rowFromTop * rowH + 1.5f;
                const float padX = (numSteps > 32) ? 0.5f : 1.5f;
                const float tieExtra = (stData.tie && c + 1 < numSteps) ? (colW * 0.25f) : 0.0f;
                auto noteRect = juce::Rectangle<float> (x + padX, ny, std::max (3.0f, colW - padX * 2.0f) + tieExtra, rowH - 3.0f);

                if (isHead)
                {
                    g.setColour (accent.withAlpha (0.35f));
                    g.fillRoundedRectangle (noteRect.expanded (2.0f), corner + 1.0f);

                    juce::ColourGradient grad (accent.interpolatedWith (juce::Colours::white, 0.68f), noteRect.getX(), noteRect.getY(),
                                               accent.brighter (0.25f), noteRect.getX(), noteRect.getBottom(), false);
                    g.setGradientFill (grad);
                    g.fillRoundedRectangle (noteRect, corner);

                    g.setColour (stData.slide ? juce::Colour (0xfffff2a6) : juce::Colours::white.withAlpha (0.92f));
                    g.drawRoundedRectangle (noteRect, corner, 1.4f);
                }
                else
                {
                    const float veloAlpha = 0.44f + 0.44f * std::clamp (stData.velo1, 0.0f, 1.0f);
                    juce::ColourGradient grad (accent.darker (0.04f).withAlpha (veloAlpha), noteRect.getX(), noteRect.getY(),
                                               accent.darker (0.30f).withAlpha (veloAlpha), noteRect.getX(), noteRect.getBottom(), false);
                    g.setGradientFill (grad);
                    g.fillRoundedRectangle (noteRect, corner);

                    if (stData.slide)
                    {
                        g.setColour (juce::Colour (0xffffe066));
                        g.drawRoundedRectangle (noteRect, corner, 1.6f);
                    }
                    else if (numSteps <= 48)
                    {
                        g.setColour (accent.brighter (0.30f).withAlpha (0.85f));
                        g.drawRoundedRectangle (noteRect, corner, 0.8f);
                    }
                }
            }
        }

        void paintSeq (juce::Graphics& g,
                       juce::Rectangle<float> gridArea,
                       juce::Rectangle<float> gutterArea,
                       float s)
        {
            const auto& pattern = engine->getEditableBankFor (true).slots[(size_t) slotIdx];
            const float colW = gridArea.getWidth() / (float) numSteps;
            const float rowH = gridArea.getHeight() / (float) kSeqRows;

            for (int r = 0; r < kSeqRows; ++r)
            {
                const int midiNote = seqBaseNote + (kSeqRows - 1 - r);
                const bool blk = isBlackKey (midiNote);
                const bool isC = (midiNote % 12 == 0);
                const float y = gridArea.getY() + (float) r * rowH;

                g.setColour (blk ? juce::Colour (0xff10131a) : juce::Colour (0xff171c26));
                g.fillRect (gridArea.getX(), y, gridArea.getWidth(), rowH);

                auto keyRect = juce::Rectangle<float> (gutterArea.getX(), y + 0.5f, gutterArea.getWidth() - 1.0f, rowH - 1.0f);
                g.setColour (blk ? juce::Colour (0xff12151c) : (isC ? accent.withAlpha (0.24f) : juce::Colour (0xff252b38)));
                g.fillRoundedRectangle (keyRect, 2.0f);

                if (isC)
                {
                    g.setColour (accent.withAlpha (0.40f));
                    g.drawRoundedRectangle (keyRect.reduced (0.3f), 2.0f, 0.8f);
                }
                else if (blk)
                {
                    g.setColour (juce::Colour (0xff232936));
                    g.drawRoundedRectangle (keyRect.reduced (0.3f), 2.0f, 0.6f);
                }

                g.setFont (juce::Font (juce::FontOptions (8.8f * s, isC ? juce::Font::bold : juce::Font::plain)));
                g.setColour (isC ? accent.brighter (0.32f) : juce::Colours::white.withAlpha (blk ? 0.48f : 0.80f));
                g.drawText (noteName (midiNote), keyRect.reduced (3.0f, 0.0f), juce::Justification::centredRight, false);

                g.setColour (isC ? accent.withAlpha (0.28f) : juce::Colour (0xff232936));
                g.drawHorizontalLine (juce::roundToInt (y), gridArea.getX(), gridArea.getRight());
            }

            paintRulerBorderHints (g, gutterArea, s);

            for (int c = 0; c < numSteps; ++c)
            {
                const float x = gridArea.getX() + (float) c * colW;
                const bool isBar  = (c % 16 == 0);
                const bool isBeat = (c % 4 == 0);

                if (isPlaying && c == playheadStep)
                {
                    g.setColour (accent.withAlpha (0.16f));
                    g.fillRect (x, gridArea.getY(), colW, gridArea.getHeight());
                    g.setColour (accent.brighter (0.35f));
                    g.fillRect (x, gridArea.getY(), colW, 2.5f);
                }

                g.setColour (isBar ? juce::Colour (0xff49556f) : (isBeat ? juce::Colour (0xff31394b) : juce::Colour (0xff1f2430)));
                g.drawVerticalLine (juce::roundToInt (x), gridArea.getY(), gridArea.getBottom());
            }

            const float padX = (numSteps > 32) ? 0.5f : 1.5f;
            const float corner = numSteps > 32 ? 1.5f : 3.0f;
            for (int c = 0; c < numSteps; ++c)
            {
                const auto& stData = pattern.steps[(size_t) c];
                if (! stData.active || stData.noteCount == 0)
                    continue;

                const float x = gridArea.getX() + (float) c * colW;
                const float tieExtra = (stData.tie && c + 1 < numSteps) ? (colW * 0.20f) : 0.0f;

                for (std::uint8_t k = 0; k < stData.noteCount; ++k)
                {
                    const auto& slot = stData.notes[k];
                    const int nn = slot.note;
                    const int maxDrawLen = std::max (1, numSteps - c);
                    const int drawLen = std::clamp (static_cast<int> (slot.lengthSteps), 1, maxDrawLen);
                    const float nw = std::max (3.0f, (float) drawLen * colW - padX * 2.0f) + tieExtra;
                    const bool noteIsPlaying = (isPlaying && playheadStep >= c && playheadStep < c + drawLen);

                    if (nn < seqBaseNote || nn >= seqBaseNote + kSeqRows)
                    {
                        const float iy = (nn >= seqBaseNote + kSeqRows) ? (gridArea.getY() + 1.5f) : (gridArea.getBottom() - 4.5f);
                        g.setColour (noteIsPlaying ? juce::Colours::white : accent.withAlpha (0.78f));
                        g.fillRect (x + padX, iy, nw, 2.5f);
                        continue;
                    }

                    const int rowFromTop = (kSeqRows - 1) - (nn - seqBaseNote);
                    const float ny = gridArea.getY() + (float) rowFromTop * rowH + 1.5f;
                    auto noteRect = juce::Rectangle<float> (x + padX, ny, nw, rowH - 3.0f);

                    if (noteIsPlaying)
                    {
                        g.setColour (accent.withAlpha (0.36f));
                        g.fillRoundedRectangle (noteRect.expanded (2.0f), corner + 1.0f);

                        juce::ColourGradient grad (accent.interpolatedWith (juce::Colours::white, 0.68f), noteRect.getX(), noteRect.getY(),
                                                   accent.brighter (0.25f), noteRect.getX(), noteRect.getBottom(), false);
                        g.setGradientFill (grad);
                        g.fillRoundedRectangle (noteRect, corner);

                        g.setColour (stData.slide ? juce::Colour (0xfffff2a6) : juce::Colours::white.withAlpha (0.92f));
                        g.drawRoundedRectangle (noteRect, corner, 1.4f);
                    }
                    else
                    {
                        const float veloAlpha = 0.44f + 0.44f * std::clamp (stData.velo1, 0.0f, 1.0f);
                        juce::ColourGradient grad (accent.darker (0.04f).withAlpha (veloAlpha), noteRect.getX(), noteRect.getY(),
                                                   accent.darker (0.30f).withAlpha (veloAlpha), noteRect.getX(), noteRect.getBottom(), false);
                        g.setGradientFill (grad);
                        g.fillRoundedRectangle (noteRect, corner);

                        if (stData.slide)
                        {
                            g.setColour (juce::Colour (0xffffe066));
                            g.drawRoundedRectangle (noteRect, corner, 1.6f);
                        }
                        else
                        {
                            g.setColour (accent.brighter (0.30f).withAlpha (0.85f));
                            g.drawRoundedRectangle (noteRect, corner, 0.8f);
                        }
                    }

                    if (nw >= 18.0f)
                    {
                        g.setColour (juce::Colours::white.withAlpha (noteIsPlaying ? 0.95f : 0.65f));
                        g.fillRect (noteRect.getX() + 2.0f, noteRect.getY() + 2.0f, 1.5f, noteRect.getHeight() - 4.0f);
                        g.fillRect (noteRect.getRight() - 3.5f, noteRect.getY() + 2.0f, 1.5f, noteRect.getHeight() - 4.0f);
                    }
                }
            }
        }

        void paintPlayback (juce::Graphics& g,
                            juce::Rectangle<float> headerArea,
                            juce::Rectangle<float> gridArea,
                            juce::Rectangle<float> gutterArea,
                            float s)
        {
            const auto clip = engine->getMidiClipSlot().getMessageOwner();
            const double lenPpq = (clip != nullptr) ? std::max (0.25, clip->loopLengthPpq) : 4.0;
            const float rowH = gridArea.getHeight() / (float) kSeqRows;

            // Piano roll izquierdo (notacion Ableton Live: C3 = MIDI 60)
            for (int r = 0; r < kSeqRows; ++r)
            {
                const int midiNote = clipBaseNote + (kSeqRows - 1 - r);
                const bool blk = isBlackKey (midiNote);
                const bool isC = (midiNote % 12 == 0);
                const bool isRoot = (midiNote == kArpRefNote);
                const float y = gridArea.getY() + (float) r * rowH;

                g.setColour (isRoot ? accent.withAlpha (0.10f)
                                    : (blk ? juce::Colour (0xff10131a) : juce::Colour (0xff171c26)));
                g.fillRect (gridArea.getX(), y, gridArea.getWidth(), rowH);

                auto keyRect = juce::Rectangle<float> (gutterArea.getX(), y + 0.5f, gutterArea.getWidth() - 1.0f, rowH - 1.0f);
                g.setColour (isRoot ? accent.withAlpha (0.32f)
                                    : (blk ? juce::Colour (0xff12151c)
                                           : (isC ? accent.withAlpha (0.22f) : juce::Colour (0xff252b38))));
                g.fillRoundedRectangle (keyRect, 2.0f);

                if (isRoot || isC)
                {
                    g.setColour (accent.withAlpha (isRoot ? 0.65f : 0.40f));
                    g.drawRoundedRectangle (keyRect.reduced (0.3f), 2.0f, 0.8f);
                }
                else if (blk)
                {
                    g.setColour (juce::Colour (0xff232936));
                    g.drawRoundedRectangle (keyRect.reduced (0.3f), 2.0f, 0.6f);
                }

                g.setFont (juce::Font (juce::FontOptions (8.8f * s, (isRoot || isC) ? juce::Font::bold : juce::Font::plain)));
                g.setColour (isRoot ? accent.brighter (0.45f)
                                    : (isC ? accent.brighter (0.32f)
                                           : juce::Colours::white.withAlpha (blk ? 0.48f : 0.80f)));
                g.drawText (noteName (midiNote), keyRect.reduced (3.0f, 0.0f), juce::Justification::centredRight, false);

                g.setColour (isRoot ? accent.withAlpha (0.36f)
                                    : (isC ? accent.withAlpha (0.26f) : juce::Colour (0xff232936)));
                g.drawHorizontalLine (juce::roundToInt (y), gridArea.getX(), gridArea.getRight());
            }

            paintRulerBorderHints (g, gutterArea, s);

            // Cabecera de pulsos (beats) y rejilla vertical
            const int numBeats = (int) std::ceil (lenPpq);
            const float beatW = gridArea.getWidth() / (float) lenPpq;
            const float subW = beatW * (float) arp_core::kClipSnapPpq;
            const bool drawSixteenths = (subW >= 7.0f);
            const int labelEvery = (beatW >= 24.0f) ? 1 : ((beatW >= 12.0f) ? 2 : 4);

            if (drawSixteenths)
            {
                const int totalSubs = (int) std::ceil (lenPpq / arp_core::kClipSnapPpq);
                g.setColour (juce::Colour (0xff1a1f2b));
                for (int sub = 1; sub < totalSubs; ++sub)
                {
                    if (sub % 4 == 0)
                        continue;
                    const float sx = gridArea.getX() + gridArea.getWidth() * (float) (((double) sub * arp_core::kClipSnapPpq) / lenPpq);
                    g.drawVerticalLine (juce::roundToInt (sx), gridArea.getY(), gridArea.getBottom());
                }
            }

            g.setFont (juce::Font (juce::FontOptions (8.4f * s, juce::Font::bold)));
            for (int b = 0; b < numBeats; ++b)
            {
                const float bx = gridArea.getX() + gridArea.getWidth() * (float) ((double) b / lenPpq);
                const bool isBar = (b % 4 == 0);
                g.setColour (isBar ? juce::Colour (0xff49556f) : juce::Colour (0xff2f3748));
                g.drawVerticalLine (juce::roundToInt (bx), gridArea.getY(), gridArea.getBottom());

                if (b % labelEvery == 0)
                {
                    g.setColour (isBar ? accent.brighter (0.25f) : juce::Colours::white.withAlpha (0.55f));
                    g.drawText (juce::String (b + 1),
                                juce::Rectangle<float> (bx + 2.0f, headerArea.getY(), std::max (20.0f, beatW), headerArea.getHeight()),
                                juce::Justification::centredLeft, false);
                }
            }

            if (clip == nullptr || clip->noteCount == 0)
            {
                g.setColour (juce::Colours::white.withAlpha (0.48f));
                g.setFont (juce::Font (juce::FontOptions (12.0f * s, juce::Font::bold)));
                g.drawText ("Drop .MID, click LOAD .MID, or click to add notes",
                            gridArea, juce::Justification::centred);
                return;
            }

            const double playPpq = (double) std::clamp (playheadPhase, 0.0f, 1.0f) * lenPpq;

            for (int i = 0; i < clip->noteCount; ++i)
            {
                const auto& n = clip->notes[static_cast<size_t> (i)];
                const float x1 = gridArea.getX() + gridArea.getWidth() * (float) (n.startPpq / lenPpq);
                const float x2 = gridArea.getX() + gridArea.getWidth() * (float) (n.endPpq / lenPpq);
                const float nw = std::max (4.0f, x2 - x1 - 1.0f);
                const bool selected = isClipNoteSelected (i);
                const bool sounding = isPlaying && playPpq >= n.startPpq && playPpq < n.endPpq;
                const int nn = static_cast<int> (n.note);

                if (nn < clipBaseNote || nn >= clipBaseNote + kSeqRows)
                {
                    const float iy = (nn >= clipBaseNote + kSeqRows) ? (gridArea.getY() + 1.5f) : (gridArea.getBottom() - 4.5f);
                    g.setColour (selected ? juce::Colours::white : accent.withAlpha (sounding ? 0.95f : 0.72f));
                    g.fillRect (x1, iy, nw, 3.0f);
                    continue;
                }

                const int rowFromTop = (kSeqRows - 1) - (nn - clipBaseNote);
                const float ny = gridArea.getY() + (float) rowFromTop * rowH + 1.5f;
                auto nr = juce::Rectangle<float> (x1, ny, nw, rowH - 3.0f);

                if (selected || sounding)
                {
                    g.setColour (accent.withAlpha (selected ? 0.38f : 0.28f));
                    g.fillRoundedRectangle (nr.expanded (1.5f), 3.0f);

                    juce::ColourGradient grad (
                        accent.interpolatedWith (juce::Colours::white, selected ? 0.62f : 0.45f), nr.getX(), nr.getY(),
                        accent.brighter (0.18f), nr.getX(), nr.getBottom(), false);
                    g.setGradientFill (grad);
                    g.fillRoundedRectangle (nr, 2.5f);

                    g.setColour (selected ? juce::Colours::white : juce::Colours::white.withAlpha (0.85f));
                    g.drawRoundedRectangle (nr, 2.5f, selected ? 1.8f : 1.1f);
                }
                else
                {
                    const float veloAlpha = 0.46f + 0.46f * std::clamp (n.velocity, 0.0f, 1.0f);
                    juce::ColourGradient grad (
                        accent.darker (0.04f).withAlpha (veloAlpha), nr.getX(), nr.getY(),
                        accent.darker (0.30f).withAlpha (veloAlpha), nr.getX(), nr.getBottom(), false);
                    g.setGradientFill (grad);
                    g.fillRoundedRectangle (nr, 2.5f);

                    g.setColour (accent.brighter (0.30f).withAlpha (0.85f));
                    g.drawRoundedRectangle (nr, 2.5f, 0.8f);
                }

                if (nw >= 16.0f)
                {
                    g.setColour (juce::Colours::white.withAlpha (selected ? 0.95f : 0.60f));
                    g.fillRect (nr.getX() + 2.0f, nr.getY() + 2.0f, 1.4f, nr.getHeight() - 4.0f);
                    g.fillRect (nr.getRight() - 3.4f, nr.getY() + 2.0f, 1.4f, nr.getHeight() - 4.0f);
                }
            }

            if (clipDragMode == ClipDragMode::Marquee)
            {
                const auto box = juce::Rectangle<float>::leftTopRightBottom (
                    std::min (marqueeStart.x, marqueeEnd.x),
                    std::min (marqueeStart.y, marqueeEnd.y),
                    std::max (marqueeStart.x, marqueeEnd.x),
                    std::max (marqueeStart.y, marqueeEnd.y));
                g.setColour (accent.withAlpha (0.18f));
                g.fillRect (box);
                g.setColour (juce::Colours::white.withAlpha (0.85f));
                g.drawRect (box, 1.0f);
            }

            if (isPlaying)
            {
                const float px = gridArea.getX() + gridArea.getWidth() * std::clamp (playheadPhase, 0.0f, 1.0f);
                g.setColour (accent.withAlpha (0.32f));
                g.fillRect (px - 3.0f, gridArea.getY(), 6.0f, gridArea.getHeight());
                g.setColour (juce::Colours::white.withAlpha (0.94f));
                g.fillRect (px - 1.0f, gridArea.getY(), 2.0f, gridArea.getHeight());
            }
        }

        arp_core::ArpEngine* engine = nullptr;
        int   slotIdx = 0;
        int   numSteps = 16;
        int   seqBaseNote = 52;
        int   arpBaseOffset = -7;
        int   clipBaseNote = 52;
        int   playheadStep = -1;
        float playheadPhase = 0.0f;
        bool  isSeq = false;
        bool  isPlayback = false;
        bool  isPlaying = false;
        bool  dragHover = false;
        bool  hoverRuler = false;
        juce::Colour accent { 0xff36d8e6 };

        bool  rulerDragging = false;
        float rulerDragStartY = 0.0f;
        int   rulerDragStartVal = 0;

        int  autoScrollDir = 0;
        int  autoScrollIntervalMs = 0;
        int  lastDragStep = -1;

        bool arpDragging = false;
        bool arpDragMoved = false;
        bool arpWasExisting = false;
        int  arpLastStep = -1;

        SeqDragMode seqDragMode = SeqDragMode::None;
        int  seqAnchorStart = -1;
        int  seqDragNote = -1;
        int  seqCurrentLen = 1;
        int  seqFixedEnd = -1;
        bool seqDragMoved = false;

        // Estado de edicion del clip MIDI en modo Playback
        std::vector<int> clipSelection;
        std::vector<arp_core::MidiClipNote> clipClipboard;
        double clipClipboardSpan = 0.0;
        double clipDefaultLenPpq = 0.25;
        juce::uint32 lastClipCreatedMs = 0;

        ClipDragMode clipDragMode = ClipDragMode::None;
        std::shared_ptr<arp_core::MidiClipData> clipDragSnapshot;
        std::vector<std::uint8_t> clipDragMask;
        double clipDragStartPpq = 0.0;
        int    clipDragStartNote = 60;
        double clipDragLastDeltaPpq = 0.0;
        int    clipDragLastDeltaSemi = 0;
        juce::Point<float> marqueeStart, marqueeEnd;
    };

    // =========================================================================
    //  Carril de barras VELO 1 / VELO 2 (independiente para ARP y SEQ)
    // =========================================================================
    class ArpVeloLane final : public juce::Component
    {
    public:
        explicit ArpVeloLane (int laneIndex, const juce::String& laneTitle)
            : lane (laneIndex), title (laneTitle) {}

        std::function<void()> onPatternEdited;

        void setContext (arp_core::ArpEngine* eng, int slotIndex, int totalSteps, bool seqMode, juce::Colour col)
        {
            engine   = eng;
            slotIdx  = std::clamp (slotIndex, 0, arp_core::kNumPatternSlots - 1);
            numSteps = std::clamp (totalSteps, 1, arp_core::kMaxSteps);
            isSeq    = seqMode;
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
            const auto laneArea = getLaneArea();
            const auto gutterArea = bounds.withWidth (gutterW).reduced (2.0f, 2.0f);

            g.setColour (accent.withAlpha (0.92f));
            g.setFont (juce::Font (juce::FontOptions (9.6f * s, juce::Font::bold)));
            g.drawText (title, gutterArea, juce::Justification::centred);

            if (engine == nullptr)
                return;

            const auto& pattern = engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx];
            const float colW = laneArea.getWidth() / (float) numSteps;
            const float padX = (numSteps > 32) ? 0.5f : 1.5f;
            const float corner = numSteps > 32 ? 1.0f : 2.0f;

            for (int c = 0; c < numSteps; ++c)
            {
                const auto& st = pattern.steps[(size_t) c];
                const float val = std::clamp (lane == 0 ? st.velo1 : st.velo2, 0.0f, 1.0f);
                const bool barLit = isSeq || st.active;
                const bool isHead = (isPlaying && c == playheadStep);

                auto colRect = juce::Rectangle<float> (
                    laneArea.getX() + (float) c * colW + padX,
                    laneArea.getY(),
                    std::max (2.0f, colW - padX * 2.0f),
                    laneArea.getHeight());

                g.setColour (juce::Colour (0xff10131a));
                g.fillRoundedRectangle (colRect, corner);

                if (isHead)
                {
                    g.setColour (accent.withAlpha (0.20f));
                    g.fillRoundedRectangle (colRect, corner);
                    g.setColour (accent.interpolatedWith (juce::Colours::white, 0.55f).withAlpha (0.90f));
                    g.fillRect (colRect.getX(), colRect.getY(), colRect.getWidth(), 2.0f);
                }

                const float barH = std::max (2.0f, colRect.getHeight() * val);
                auto bar = juce::Rectangle<float> (colRect.getX() + (numSteps > 32 ? 0.0f : 1.0f),
                                                   colRect.getBottom() - barH,
                                                   std::max (2.0f, colRect.getWidth() - (numSteps > 32 ? 0.0f : 2.0f)),
                                                   barH);

                if (isHead)
                {
                    if (barLit)
                    {
                        g.setColour (accent.withAlpha (0.30f));
                        g.fillRoundedRectangle (bar.expanded (1.5f, 1.0f), corner + 0.5f);

                        juce::ColourGradient grad (accent.interpolatedWith (juce::Colours::white, 0.68f), bar.getX(), bar.getY(),
                                                   accent.interpolatedWith (juce::Colours::white, 0.36f), bar.getX(), bar.getBottom(), false);
                        g.setGradientFill (grad);
                        g.fillRoundedRectangle (bar, corner);

                        g.setColour (juce::Colours::white.withAlpha (0.95f));
                        g.fillRect (bar.getX(), bar.getY(), bar.getWidth(), std::min (2.0f, bar.getHeight()));

                        g.setColour (juce::Colours::white.withAlpha (0.92f));
                        g.drawRoundedRectangle (bar, corner, 1.1f);
                    }
                    else
                    {
                        g.setColour (accent.withAlpha (0.45f));
                        g.fillRoundedRectangle (bar, corner);
                    }
                }
                else
                {
                    if (barLit)
                    {
                        g.setColour (accent.darker (0.28f).withAlpha (0.72f));
                        g.fillRoundedRectangle (bar, corner);
                        g.setColour (accent.brighter (0.15f).withAlpha (0.65f));
                        g.fillRect (bar.getX(), bar.getY(), bar.getWidth(), std::min (1.0f, bar.getHeight()));
                    }
                    else
                    {
                        g.setColour (accent.darker (0.35f).withAlpha (0.24f));
                        g.fillRoundedRectangle (bar, corner);
                    }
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
            const int stepIdx = getStepAtX (e.position.x, laneArea);
            if (stepIdx < 0 || stepIdx >= numSteps)
                return;
            auto& st = engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx].steps[(size_t) stepIdx];
            if (lane == 0) st.velo1 = 0.85f;
            else           st.velo2 = 0.50f;
            engine->commitBankFor (isSeq);
            repaint();
            if (onPatternEdited) onPatternEdited();
        }

    private:
        juce::Rectangle<float> getLaneArea() const noexcept
        {
            const auto bounds = getLocalBounds().toFloat();
            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            const float gutterW = (float) kGutterW * s;
            const auto inner = bounds.reduced (4.0f, 3.0f);
            return juce::Rectangle<float> (bounds.getX() + gutterW, inner.getY(),
                                           inner.getRight() - (bounds.getX() + gutterW),
                                           inner.getHeight());
        }

        int getStepAtX (float px, juce::Rectangle<float> area) const noexcept
        {
            const float norm = (px - area.getX()) / std::max (1.0f, area.getWidth());
            return std::clamp ((int) std::floor (norm * (float) numSteps), 0, numSteps - 1);
        }
void applyAt (juce::Point<float> pos)
        {
            if (engine == nullptr)
                return;
            const auto area = getLaneArea();
            if (! area.expanded (0.0f, 6.0f).contains (pos))
                return;
            const int stepIdx = getStepAtX (pos.x, area);
            if (stepIdx < 0 || stepIdx >= numSteps)
                return;

            const float val = std::clamp (1.0f - (pos.y - area.getY()) / std::max (1.0f, area.getHeight()), 0.0f, 1.0f);
            auto& st = engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx].steps[(size_t) stepIdx];
            if (lane == 0) st.velo1 = val;
            else           st.velo2 = val;

            engine->commitBankFor (isSeq);
            repaint();
            if (onPatternEdited)
                onPatternEdited();
        }

        int lane = 0;
        juce::String title;
        arp_core::ArpEngine* engine = nullptr;
        int  slotIdx = 0;
        int  numSteps = 16;
        bool isSeq = false;
        int  playheadStep = -1;
        bool isPlaying = false;
        juce::Colour accent { 0xff36d8e6 };
    };

    // =========================================================================
    //  Tira TIE (barra continua estirable) + SLIDE (independiente ARP y SEQ)
    // =========================================================================
    class ArpTieSlideStrip final : public juce::Component
    {
    public:
        std::function<void()> onPatternEdited;

        void setContext (arp_core::ArpEngine* eng, int slotIndex, int totalSteps, bool seqMode, juce::Colour col)
        {
            engine   = eng;
            slotIdx  = std::clamp (slotIndex, 0, arp_core::kNumPatternSlots - 1);
            numSteps = std::clamp (totalSteps, 1, arp_core::kMaxSteps);
            isSeq    = seqMode;
            accent   = col;
            repaint();
        }

        void setPlayhead (int stepIdx, bool playing)
        {
            if (playheadStep != stepIdx || isPlaying != playing)
            {
                playheadStep = stepIdx;
                isPlaying    = playing;
                repaint();
            }
        }

        void paint (juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds().toFloat();
            drawGlassFrame (g, bounds, 5.0f);

            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            const float gutterW = (float) kGutterW * s;
            const auto area = getArea();
            const float halfH = area.getHeight() * 0.5f;

            g.setFont (juce::Font (juce::FontOptions (9.2f * s, juce::Font::bold)));
            g.setColour (juce::Colours::white.withAlpha (0.85f));
            g.drawText ("TIE",   juce::Rectangle<float> (2.0f, area.getY(), gutterW - 4.0f, halfH), juce::Justification::centred);
            g.setColour (juce::Colour (0xffffe066));
            g.drawText ("SLIDE", juce::Rectangle<float> (2.0f, area.getY() + halfH, gutterW - 4.0f, halfH), juce::Justification::centred);

            if (engine == nullptr)
                return;

            const auto& pattern = engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx];
            const float colW = area.getWidth() / (float) numSteps;
            const float padX = (numSteps > 32) ? 0.5f : 1.5f;
            const float corner = numSteps > 32 ? 1.0f : 2.5f;

            for (int c = 0; c < numSteps; ++c)
            {
                const auto& st = pattern.steps[(size_t) c];
                const float x = area.getX() + (float) c * colW + padX;
                const float w = std::max (2.0f, colW - padX * 2.0f);
                const bool isHead = (isPlaying && c == playheadStep);

                auto tiePad = juce::Rectangle<float> (x, area.getY() + 1.5f, w, halfH - 2.5f);
                g.setColour (isHead ? juce::Colour (0xff10131a).interpolatedWith (accent, 0.22f)
                                    : juce::Colour (0xff10131a));
                g.fillRoundedRectangle (tiePad, corner);

                auto sldRect = juce::Rectangle<float> (x, area.getY() + halfH + 1.5f, w, halfH - 2.5f);
                if (st.slide)
                {
                    if (isHead)
                    {
                        g.setColour (juce::Colour (0xffffe066).withAlpha (0.30f));
                        g.fillRoundedRectangle (sldRect.expanded (1.0f, 1.0f), corner + 0.5f);
                        g.setColour (juce::Colour (0xfffff28c));
                        g.fillRoundedRectangle (sldRect, corner);
                        g.setColour (juce::Colours::white.withAlpha (0.90f));
                        g.drawRoundedRectangle (sldRect, corner, 1.0f);
                    }
                    else
                    {
                        g.setColour (juce::Colour (0xffd9b036));
                        g.fillRoundedRectangle (sldRect, corner);
                    }
                }
                else
                {
                    g.setColour (isHead ? juce::Colour (0xff10131a).interpolatedWith (accent, 0.16f)
                                        : juce::Colour (0xff10131a));
                    g.fillRoundedRectangle (sldRect, corner);
                }

                if (isHead)
                {
                    g.setColour (accent.interpolatedWith (juce::Colours::white, 0.55f).withAlpha (0.85f));
                    g.fillRect (area.getX() + (float) c * colW, area.getY(), colW, 2.0f);
                }
            }

            int c = 0;
            while (c < numSteps)
            {
                if (! pattern.steps[(size_t) c].tie)
                {
                    ++c;
                    continue;
                }
                const int start = c;
                while (c + 1 < numSteps && pattern.steps[(size_t) (c + 1)].tie)
                    ++c;
                const int end = c;

                const float bx = area.getX() + (float) start * colW + padX;
                const float bw = (float) (end - start + 1) * colW - padX * 2.0f;
                auto bar = juce::Rectangle<float> (bx, area.getY() + 1.5f, std::max (4.0f, bw), halfH - 2.5f);
                const bool barActive = (isPlaying && playheadStep >= start && playheadStep <= end);

                if (barActive)
                {
                    g.setColour (accent.withAlpha (0.32f));
                    g.fillRoundedRectangle (bar.expanded (1.0f, 1.0f), 3.5f);

                    juce::ColourGradient grad (accent.interpolatedWith (juce::Colours::white, 0.58f), bar.getX(), bar.getY(),
                                               accent.brighter (0.20f), bar.getX(), bar.getBottom(), false);
                    g.setGradientFill (grad);
                    g.fillRoundedRectangle (bar, 3.0f);
                    g.setColour (juce::Colours::white.withAlpha (0.90f));
                    g.drawRoundedRectangle (bar, 3.0f, 1.1f);
                }
                else
                {
                    juce::ColourGradient grad (accent.darker (0.04f), bar.getX(), bar.getY(),
                                               accent.darker (0.30f), bar.getX(), bar.getBottom(), false);
                    g.setGradientFill (grad);
                    g.fillRoundedRectangle (bar, 3.0f);
                    g.setColour (accent.brighter (0.28f));
                    g.drawRoundedRectangle (bar, 3.0f, 0.9f);
                }

                if (bw >= 10.0f)
                {
                    g.setColour (juce::Colours::white.withAlpha (barActive ? 0.95f : 0.72f));
                    g.fillRect (bar.getX() + 2.0f, bar.getY() + 3.0f, 1.8f, bar.getHeight() - 6.0f);
                    g.fillRect (bar.getRight() - 3.8f, bar.getY() + 3.0f, 1.8f, bar.getHeight() - 6.0f);
                }
                ++c;
            }
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            if (engine == nullptr)
                return;
            const auto area = getArea();
            if (area.contains (e.position) && e.position.y < area.getCentreY())
            {
                const int hitStep = getStepAtX (e.position.x, area);
                int rStart = 0, rEnd = 0;
                if (findTieRun (hitStep, rStart, rEnd))
                {
                    const float colW = area.getWidth() / (float) numSteps;
                    const float runL = area.getX() + (float) rStart * colW;
                    const float runR = area.getX() + (float) (rEnd + 1) * colW;
                    const float edge = std::clamp (colW * 0.30f, 5.0f, 10.0f);
                    if (std::abs (e.position.x - runL) <= edge || std::abs (e.position.x - runR) <= edge)
                    {
                        setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
                        return;
                    }
                }
            }
            setMouseCursor (juce::MouseCursor::NormalCursor);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (engine == nullptr)
                return;
            const auto area = getArea();
            if (! area.contains (e.position))
                return;

            const int stepIdx = getStepAtX (e.position.x, area);
            if (stepIdx < 0 || stepIdx >= numSteps)
                return;

            if (e.position.y < area.getCentreY())
            {
                dragRow = 0;
                tieDragMoved = false;
                tieClickStep = stepIdx;

                auto& pattern = engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx];

                if (e.mods.isRightButtonDown())
                {
                    pattern.steps[(size_t) stepIdx].tie = false;
                    tieMode = TieDragMode::None;
                    commit();
                    return;
                }

                int rStart = 0, rEnd = 0;
                if (findTieRun (stepIdx, rStart, rEnd))
                {
                    const float colW = area.getWidth() / (float) numSteps;
                    const float runL = area.getX() + (float) rStart * colW;
                    const float runR = area.getX() + (float) (rEnd + 1) * colW;
                    const float edge = std::clamp (colW * 0.30f, 5.0f, 10.0f);

                    tieRunStart = rStart;
                    tieRunEnd   = rEnd;
                    if (std::abs (e.position.x - runR) <= edge)
                        tieMode = TieDragMode::ResizeRight;
                    else if (std::abs (e.position.x - runL) <= edge)
                        tieMode = TieDragMode::ResizeLeft;
                    else
                        tieMode = TieDragMode::ToggleIfNoDrag;
                }
                else
                {
                    tieMode     = TieDragMode::CreateStretch;
                    tieAnchor   = stepIdx;
                    tieRunStart = stepIdx;
                    tieRunEnd   = stepIdx;
                    pattern.steps[(size_t) stepIdx].tie = true;
                    commit();
                }
                return;
            }

            dragRow = 1;
            auto& st = engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx].steps[(size_t) stepIdx];
            slideDragValue = ! st.slide;
            st.slide = slideDragValue;
            lastSlideStep = stepIdx;
            commit();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (engine == nullptr || dragRow < 0)
                return;
            const auto area = getArea();
            const int stepIdx = getStepAtX (e.position.x, area);
            if (stepIdx < 0 || stepIdx >= numSteps)
                return;

            if (dragRow == 0)
            {
                auto& pattern = engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx];

                if (tieMode == TieDragMode::CreateStretch)
                {
                    const int newStart = std::min (tieAnchor, stepIdx);
                    const int newEnd   = std::max (tieAnchor, stepIdx);
                    if (newStart != tieRunStart || newEnd != tieRunEnd)
                    {
                        for (int i = tieRunStart; i <= tieRunEnd; ++i)
                            pattern.steps[(size_t) i].tie = false;
                        for (int i = newStart; i <= newEnd; ++i)
                            pattern.steps[(size_t) i].tie = true;
                        tieRunStart  = newStart;
                        tieRunEnd    = newEnd;
                        tieDragMoved = true;
                        commit();
                    }
                }
                else if (tieMode == TieDragMode::ResizeRight)
                {
                    const int newEnd = std::clamp (stepIdx, tieRunStart, numSteps - 1);
                    if (newEnd != tieRunEnd)
                    {
                        if (newEnd > tieRunEnd)
                            for (int i = tieRunEnd + 1; i <= newEnd; ++i)
                                pattern.steps[(size_t) i].tie = true;
                        else
                            for (int i = newEnd + 1; i <= tieRunEnd; ++i)
                                pattern.steps[(size_t) i].tie = false;
                        tieRunEnd    = newEnd;
                        tieDragMoved = true;
                        commit();
                    }
                }
                else if (tieMode == TieDragMode::ResizeLeft)
                {
                    const int newStart = std::clamp (stepIdx, 0, tieRunEnd);
                    if (newStart != tieRunStart)
                    {
                        if (newStart < tieRunStart)
                            for (int i = newStart; i < tieRunStart; ++i)
                                pattern.steps[(size_t) i].tie = true;
                        else
                            for (int i = tieRunStart; i < newStart; ++i)
                                pattern.steps[(size_t) i].tie = false;
                        tieRunStart  = newStart;
                        tieDragMoved = true;
                        commit();
                    }
                }
                else if (tieMode == TieDragMode::ToggleIfNoDrag && stepIdx != tieClickStep)
                {
                    tieMode = TieDragMode::ResizeRight;
                    tieDragMoved = true;
                }
                return;
            }

            if (dragRow == 1 && stepIdx != lastSlideStep)
            {
                engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx].steps[(size_t) stepIdx].slide = slideDragValue;
                lastSlideStep = stepIdx;
                commit();
            }
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (engine != nullptr && dragRow == 0 && tieMode == TieDragMode::ToggleIfNoDrag && ! tieDragMoved
                && tieClickStep >= 0 && tieClickStep < numSteps)
            {
                engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx].steps[(size_t) tieClickStep].tie = false;
                commit();
            }

            dragRow       = -1;
            tieMode       = TieDragMode::None;
            tieDragMoved  = false;
            tieClickStep  = -1;
            lastSlideStep = -1;
        }

    private:
        enum class TieDragMode { None, CreateStretch, ResizeLeft, ResizeRight, ToggleIfNoDrag };

        void commit()
        {
            engine->commitBankFor (isSeq);
            repaint();
            if (onPatternEdited)
                onPatternEdited();
        }

        bool findTieRun (int stepIdx, int& outStart, int& outEnd) const noexcept
        {
            if (engine == nullptr || stepIdx < 0 || stepIdx >= numSteps)
                return false;
            const auto& pattern = engine->getEditableBankFor (isSeq).slots[(size_t) slotIdx];
            if (! pattern.steps[(size_t) stepIdx].tie)
                return false;
            int s = stepIdx;
            int e = stepIdx;
            while (s > 0 && pattern.steps[(size_t) (s - 1)].tie) --s;
            while (e + 1 < numSteps && pattern.steps[(size_t) (e + 1)].tie) ++e;
            outStart = s;
            outEnd   = e;
            return true;
        }

        juce::Rectangle<float> getArea() const noexcept
        {
            const auto bounds = getLocalBounds().toFloat();
            const float s = bounds.getWidth() / (float) (kDesignW - 24);
            const float gutterW = (float) kGutterW * s;
            const auto inner = bounds.reduced (4.0f, 2.0f);
            return juce::Rectangle<float> (bounds.getX() + gutterW, inner.getY(),
                                           inner.getRight() - (bounds.getX() + gutterW),
                                           inner.getHeight());
        }

        int getStepAtX (float px, juce::Rectangle<float> area) const noexcept
        {
            const float norm = (px - area.getX()) / std::max (1.0f, area.getWidth());
            return std::clamp ((int) std::floor (norm * (float) numSteps), 0, numSteps - 1);
        }

        arp_core::ArpEngine* engine = nullptr;
        int  slotIdx = 0;
        int  numSteps = 16;
        bool isSeq = false;
        int  playheadStep = -1;
        bool isPlaying = false;
        int  dragRow = -1;
        int  lastSlideStep = -1;
        bool slideDragValue = false;

        TieDragMode tieMode = TieDragMode::None;
        int  tieAnchor = 0;
        int  tieRunStart = 0;
        int  tieRunEnd = 0;
        int  tieClickStep = -1;
        bool tieDragMoved = false;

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
        for (int i = 0; i < arp_core::kNumArps; ++i)
        {
            tabBtn[i].setButtonText ("ARP " + juce::String (i + 1));
            arp_ui::styleButton (tabBtn[i], arp_core::arpColour (i), true);
            tabBtn[i].onClick = [this, i] { selectArp (i); };
            addAndMakeVisible (tabBtn[i]);
        }

        engineArpBtn.setButtonText ("ARP");
        engineSeqBtn.setButtonText ("SEQ");
        engineArpBtn.onClick = [this] { setEngineParam (0); };
        engineSeqBtn.onClick = [this] { setEngineParam (1); };

        onBtn.setButtonText ("ON");
        latchBtn.setButtonText ("LATCH");
        syncBtn.setButtonText ("SYNC");
        presetsBtn.setButtonText ("PRESETS");

        for (auto* b : { &engineArpBtn, &engineSeqBtn, &onBtn, &latchBtn, &syncBtn, &presetsBtn })
            addAndMakeVisible (*b);

        presetsBtn.onClick = [this] { showPresetsMenu(); };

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
        addCap (slideCap,  "SLIDE (ms)");

        modeBox.onChange = [this]
        {
            if (updatingModeBox)
                return;

            const int selId = modeBox.getSelectedId();
            if (selId <= 0)
                return;

            int targetMode = static_cast<int> (arp_core::PlayMode::Up);
            if (engineMode == 1)
            {
                if (selId == 2)      targetMode = static_cast<int> (arp_core::PlayMode::Down);     // Poly
                else if (selId == 3) targetMode = static_cast<int> (arp_core::PlayMode::Playback); // Playback (.mid)
            }
            else
            {
                targetMode = std::clamp (selId - 1, 0, static_cast<int> (arp_core::PlayMode::Count) - 1);
                if (targetMode == static_cast<int> (arp_core::PlayMode::Playback))
                    targetMode = static_cast<int> (arp_core::PlayMode::Up);
            }

            if (auto* mp = apvts.getParameter (arp_core::arpPrefix (activeArp) + "mode"))
            {
                mp->beginChangeGesture();
                mp->setValueNotifyingHost (mp->convertTo0to1 ((float) targetMode));
                mp->endChangeGesture();
            }
        };

        divBox.addItemList (arp_core::getRateDivNames(), 1);
        feelBox.addItemList (arp_core::getRateFeelNames(), 1);
        for (auto* c : { &modeBox, &divBox, &feelBox })
            addAndMakeVisible (*c);

        for (auto* s : { &stepsSlider, &octSlider, &freeHzSlider, &lengthSlider, &swingSlider, &slideSlider })
            addAndMakeVisible (*s);

        for (int i = 0; i < arp_core::kNumPatternSlots; ++i)
        {
            slotBtn[i].setButtonText ("P" + juce::String (i + 1));
            slotBtn[i].onClick = [this, i] { setSlotParam (i + 1); };
            addAndMakeVisible (slotBtn[i]);
        }

        static constexpr int kQuickLengths[4] = { 8, 16, 32, 64 };
        for (int i = 0; i < 4; ++i)
        {
            lenBtn[i].setButtonText (juce::String (kQuickLengths[i]));
            lenBtn[i].onClick = [this, steps = kQuickLengths[i]] { setStepsParam (steps); };
            addAndMakeVisible (lenBtn[i]);
        }

        rotLeftBtn.setButtonText   ("<");
        rotRightBtn.setButtonText  (">");
        euclidBtn.setButtonText    ("EUCLID");
        rndBtn.setButtonText       ("RND");
        clipCopyBtn.setButtonText  ("COPY");
        clipPasteBtn.setButtonText ("PASTE");
        clipDelBtn.setButtonText   ("DEL");
        clearBtn.setButtonText     ("CLR");
        octDownBtn.setButtonText   ("OCT-");
        octUpBtn.setButtonText     ("OCT+");
        loadMidBtn.setButtonText   ("LOAD .MID");
        clearMidBtn.setButtonText  ("X");

        for (auto* b : { &rotLeftBtn, &rotRightBtn, &euclidBtn, &rndBtn,
                         &clipCopyBtn, &clipPasteBtn, &clipDelBtn, &clearBtn,
                         &octDownBtn, &octUpBtn, &loadMidBtn, &clearMidBtn })
            addAndMakeVisible (*b);

        clipCopyBtn.onClick  = [this] { grid.copySelectedClipNotes(); updateClipEditButtons(); };
        clipPasteBtn.onClick = [this] { grid.pasteClipNotes(); updateClipLabel(); updateClipEditButtons(); };
        clipDelBtn.onClick   = [this] { grid.deleteSelectedClipNotes(); updateClipLabel(); updateClipEditButtons(); };

        rotLeftBtn.onClick = [this]
        {
            const bool isSeq = (engineMode == 1);
            auto& eng = arpSystem.getEngine (activeArp);
            eng.getEditableBankFor (isSeq).slots[(size_t) activeSlot].rotate (numSteps, -1);
            eng.commitBankFor (isSeq);
            refreshContext();
        };
        rotRightBtn.onClick = [this]
        {
            const bool isSeq = (engineMode == 1);
            auto& eng = arpSystem.getEngine (activeArp);
            eng.getEditableBankFor (isSeq).slots[(size_t) activeSlot].rotate (numSteps, 1);
            eng.commitBankFor (isSeq);
            refreshContext();
        };
        euclidBtn.onClick = [this] { showEuclidMenu(); };
        rndBtn.onClick    = [this] { randomiseCurrentSlot(); };
        clearBtn.onClick  = [this]
        {
            const bool isSeq = (engineMode == 1);
            const bool isPlayback = isSeq && (playModeIdx == static_cast<int> (arp_core::PlayMode::Playback));
            auto& eng = arpSystem.getEngine (activeArp);
            if (isPlayback)
            {
                eng.clearMidiClip();
                grid.clearClipSelection();
                updateClipLabel();
                refreshContext();
                return;
            }
            eng.getEditableBankFor (isSeq).slots[(size_t) activeSlot].clearAll();
            eng.commitBankFor (isSeq);
            refreshContext();
        };
        octDownBtn.onClick = [this]
        {
            const bool isSeq = (engineMode == 1);
            const bool isPlayback = isSeq && (playModeIdx == static_cast<int> (arp_core::PlayMode::Playback));
            if (isPlayback)
                clipBaseNote = std::max (0, clipBaseNote - 12);
            else if (isSeq)
                seqBaseNote = std::max (0, seqBaseNote - 12);
            else
                arpBaseOffset = std::max (arp_ui::kArpMinTr, arpBaseOffset - 12);
            refreshContext();
        };
        octUpBtn.onClick = [this]
        {
            const bool isSeq = (engineMode == 1);
            const bool isPlayback = isSeq && (playModeIdx == static_cast<int> (arp_core::PlayMode::Playback));
            if (isPlayback)
                clipBaseNote = std::min (127 - arp_ui::kSeqRows, clipBaseNote + 12);
            else if (isSeq)
                seqBaseNote = std::min (127 - arp_ui::kSeqRows, seqBaseNote + 12);
            else
                arpBaseOffset = std::min (arp_ui::kArpMaxTr - arp_ui::kSeqRows + 1, arpBaseOffset + 12);
            refreshContext();
        };
        loadMidBtn.onClick  = [this] { chooseMidiFile(); };
        clearMidBtn.onClick = [this]
        {
            grid.clearClipSelection();
            arpSystem.getEngine (activeArp).clearMidiClip();
            if (playModeIdx == static_cast<int> (arp_core::PlayMode::Playback))
            {
                if (auto* mp = apvts.getParameter (arp_core::arpPrefix (activeArp) + "mode"))
                {
                    mp->beginChangeGesture();
                    mp->setValueNotifyingHost (0.0f);
                    mp->endChangeGesture();
                }
            }
            updateClipLabel();
            refreshContext();
        };

        clipNameLabel.setJustificationType (juce::Justification::centredLeft);
        clipNameLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.70f));
        addAndMakeVisible (clipNameLabel);

        grid.onPatternEdited          = [this] { velo1Lane.repaint(); velo2Lane.repaint(); tieSlideStrip.repaint(); };
        grid.onMidiFileDropped        = [this] (const juce::File& f) { loadMidiFile (f); };
        grid.onClipEdited             = [this] { updateClipLabel(); updateClipEditButtons(); };
        grid.onClipSelectionChanged   = [this] { updateClipEditButtons(); };
        grid.onSeqBaseNoteChanged     = [this] (int n) { seqBaseNote = n; };
        grid.onArpBaseOffsetChanged   = [this] (int o) { arpBaseOffset = o; };
        grid.onClipBaseNoteChanged    = [this] (int n) { clipBaseNote = n; };
        velo1Lane.onPatternEdited     = [this] { grid.repaint(); };
        velo2Lane.onPatternEdited     = [this] { grid.repaint(); };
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
        arp_ui::drawGlassFrame (g, juce::Rectangle<float> (12.0f * s, 40.0f * s, (kDesignW - 24.0f) * s, 48.0f * s), 6.0f);
    }

    void resized() override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        for (int i = 0; i < arp_core::kNumArps; ++i)
            tabBtn[i].setBounds (S (12 + i * 86), S (8), S (80), S (26));

        engineArpBtn.setBounds (S (368), S (8), S (54),  S (26));
        engineSeqBtn.setBounds (S (424), S (8), S (54),  S (26));

        onBtn.setBounds        (S (492), S (8), S (54),  S (26));
        latchBtn.setBounds     (S (552), S (8), S (72),  S (26));
        syncBtn.setBounds      (S (630), S (8), S (70),  S (26));
        presetsBtn.setBounds   (S (884), S (8), S (104), S (26));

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

        modeBox.setBounds       (S (22),  S (59), S (116), S (21));
        stepsSlider.setBounds   (S (150), S (59), S (92),  S (21));
        octSlider.setBounds     (S (252), S (59), S (72),  S (21));
        divBox.setBounds        (S (336), S (59), S (78),  S (21));
        feelBox.setBounds       (S (418), S (59), S (88),  S (21));
        freeHzSlider.setBounds  (S (336), S (59), S (170), S (21));
        lengthSlider.setBounds  (S (524), S (59), S (146), S (21));
        swingSlider.setBounds   (S (682), S (59), S (146), S (21));
        slideSlider.setBounds   (S (840), S (59), S (138), S (21));

        for (int i = 0; i < arp_core::kNumPatternSlots; ++i)
            slotBtn[i].setBounds (S (12 + i * 32), S (94), S (29), S (22));

        for (int i = 0; i < 4; ++i)
            lenBtn[i].setBounds (S (276 + i * 36), S (94), S (33), S (22));

        rotLeftBtn.setBounds   (S (432), S (94), S (26), S (22));
        rotRightBtn.setBounds  (S (461), S (94), S (26), S (22));
        euclidBtn.setBounds    (S (491), S (94), S (58), S (22));
        rndBtn.setBounds       (S (553), S (94), S (44), S (22));
        clipCopyBtn.setBounds  (S (432), S (94), S (50), S (22));
        clipPasteBtn.setBounds (S (486), S (94), S (54), S (22));
        clipDelBtn.setBounds   (S (544), S (94), S (48), S (22));
        clearBtn.setBounds     (S (601), S (94), S (44), S (22));
        octDownBtn.setBounds  (S (655), S (94), S (42), S (22));
        octUpBtn.setBounds    (S (700), S (94), S (42), S (22));

        loadMidBtn.setBounds    (S (754), S (94), S (78), S (22));
        clearMidBtn.setBounds   (S (835), S (94), S (24), S (22));
        clipNameLabel.setFont   (juce::Font (juce::FontOptions (9.5f * s, juce::Font::plain)));
        clipNameLabel.setBounds (S (863), S (94), S (125), S (22));

        grid.setBounds          (S (12), S (122), S (kDesignW - 24), S (224));
        velo1Lane.setBounds     (S (12), S (351), S (kDesignW - 24), S (42));
        velo2Lane.setBounds     (S (12), S (397), S (kDesignW - 24), S (42));
        tieSlideStrip.setBounds (S (12), S (443), S (kDesignW - 24), S (29));
    }

private:
    void timerCallback() override
    {
        for (int i = 0; i < arp_core::kNumArps; ++i)
            arpSystem.getEngine (i).reclaimMidiClips();

        if (! isVisible())
            return;

        auto& eng = arpSystem.getEngine (activeArp);
        const int step  = eng.getPlayheadStep();
        const float ph  = eng.getStepPhase();
        const bool play = eng.isPlayingNow();

        grid.setPlayhead (step, ph, play);
        velo1Lane.setPlayhead (step, play);
        velo2Lane.setPlayhead (step, play);
        tieSlideStrip.setPlayhead (step, play);
    }

    void selectArp (int idx)
    {
        activeArp = std::clamp (idx, 0, arp_core::kNumArps - 1);
        modeBoxEngineMode = -1;
        modeBoxArpIdx     = -1;
        const auto accent = arp_core::arpColour (activeArp);
        const auto p = arp_core::arpPrefix (activeArp);

        for (int i = 0; i < arp_core::kNumArps; ++i)
            tabBtn[i].setToggleState (i == activeArp, juce::dontSendNotification);

        arp_ui::styleButton (engineArpBtn, accent, true);
        arp_ui::styleButton (engineSeqBtn, accent, true);
        arp_ui::styleButton (onBtn, accent, true);
        onBtn.setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff3a404d));
        onBtn.setColour (juce::TextButton::textColourOffId,  juce::Colour (0xffb8c0cf));
        arp_ui::styleButton (latchBtn, accent, true);
        arp_ui::styleButton (syncBtn, accent, true);
        arp_ui::styleButton (presetsBtn, accent, false);

        for (auto* b : { &rotLeftBtn, &rotRightBtn, &euclidBtn, &rndBtn,
                         &clipCopyBtn, &clipPasteBtn, &clipDelBtn, &clearBtn,
                         &octDownBtn, &octUpBtn, &loadMidBtn, &clearMidBtn })
            arp_ui::styleButton (*b, accent, false);

        for (int i = 0; i < arp_core::kNumPatternSlots; ++i)
            arp_ui::styleButton (slotBtn[i], accent, true);
        for (int i = 0; i < 4; ++i)
            arp_ui::styleButton (lenBtn[i], accent, true);

        for (auto* c : { &modeBox, &divBox, &feelBox })
            arp_ui::styleCombo (*c, accent);
        for (auto* s : { &stepsSlider, &octSlider, &freeHzSlider, &lengthSlider, &swingSlider, &slideSlider })
            arp_ui::styleSlider (*s, accent);

        onAttach.reset();
        onWatchAttach.reset();
        latchAttach.reset();
        syncAttach.reset();
        engineParamAttach.reset();
        modeParamAttach.reset();
        syncWatchAttach.reset();
        stepsWatchAttach.reset();
        slotParamAttach.reset();
        divAttach.reset();
        feelAttach.reset();
        stepsAttach.reset();
        octAttach.reset();
        freeHzAttach.reset();
        lengthAttach.reset();
        swingAttach.reset();
        slideAttach.reset();

        onAttach    = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, p + "on", onBtn);
        latchAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, p + "latch", latchBtn);
        syncAttach  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, p + "sync", syncBtn);

        if (auto* onp = apvts.getParameter (p + "on"))
        {
            onWatchAttach = std::make_unique<juce::ParameterAttachment> (
                *onp,
                [this] (float v)
                {
                    const bool isOn = (v > 0.5f);
                    onBtn.setButtonText (isOn ? "ON" : "OFF");
                    onBtn.repaint();
                },
                apvts.undoManager);
            onWatchAttach->sendInitialUpdate();
        }

        if (auto* ep = apvts.getParameter (p + "engine"))
        {
            engineParamAttach = std::make_unique<juce::ParameterAttachment> (
                *ep,
                [this] (float v)
                {
                    engineMode = (v >= 0.5f) ? 1 : 0;
                    engineArpBtn.setToggleState (engineMode == 0, juce::dontSendNotification);
                    engineSeqBtn.setToggleState (engineMode == 1, juce::dontSendNotification);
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

        divAttach    = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, p + "rate_div", divBox);
        feelAttach   = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, p + "rate_feel", feelBox);

        stepsAttach  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "steps", stepsSlider);
        octAttach    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "octave", octSlider);
        freeHzAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "free_hz", freeHzSlider);
        lengthAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "length", lengthSlider);
        swingAttach  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "swing", swingSlider);
        slideAttach  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "slide", slideSlider);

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

    void syncModeBox()
    {
        const bool isSeq      = (engineMode == 1);
        const bool isPlayback = isSeq && (playModeIdx == static_cast<int> (arp_core::PlayMode::Playback));

        if (modeBoxEngineMode != engineMode || modeBoxArpIdx != activeArp)
        {
            updatingModeBox = true;
            modeBox.clear (juce::dontSendNotification);

            if (isSeq)
            {
                modeBox.addItem ("Mono",     1);
                modeBox.addItem ("Poly",     2);
                modeBox.addItem ("Playback", 3);
            }
            else
            {
                // Playback (.mid) solo esta disponible en modo SEQ
                const auto names = arp_core::getPlayModeNames();
                for (int i = 0; i < names.size(); ++i)
                {
                    if (i == static_cast<int> (arp_core::PlayMode::Playback))
                        continue;
                    modeBox.addItem (names[i], i + 1);
                }
            }

            modeBoxEngineMode = engineMode;
            modeBoxArpIdx     = activeArp;
            updatingModeBox   = false;
        }

        updatingModeBox = true;
        int targetId = 1;
        if (isSeq)
        {
            targetId = isPlayback
                           ? 3
                           : (playModeIdx == static_cast<int> (arp_core::PlayMode::Down) ? 2 : 1);
        }
        else
        {
            if (playModeIdx == static_cast<int> (arp_core::PlayMode::Playback))
                targetId = 1; // Up
            else
                targetId = std::clamp (playModeIdx + 1, 1, static_cast<int> (arp_core::PlayMode::Count));
        }

        if (modeBox.getSelectedId() != targetId)
            modeBox.setSelectedId (targetId, juce::dontSendNotification);
        updatingModeBox = false;

        modeBox.setEnabled (true);
        modeBox.setAlpha   (1.0f);
        modeCap.setText    (isSeq ? (isPlayback ? "MODE (MIDI)" : "MODE (SEQ)") : "MODE",
                            juce::dontSendNotification);
    }

    void refreshContext()
    {
        const auto accent  = arp_core::arpColour (activeArp);
        const auto accent2 = accent.withRotatedHue (0.14f).brighter (0.10f);
        auto& eng = arpSystem.getEngine (activeArp);

        for (int i = 0; i < arp_core::kNumPatternSlots; ++i)
            slotBtn[i].setToggleState (i == activeSlot, juce::dontSendNotification);

        static constexpr int kQuickLengths[4] = { 8, 16, 32, 64 };
        for (int i = 0; i < 4; ++i)
            lenBtn[i].setToggleState (numSteps == kQuickLengths[i], juce::dontSendNotification);

        const bool isSeq      = (engineMode == 1);
        const bool isPlayback = isSeq && (playModeIdx == static_cast<int> (arp_core::PlayMode::Playback));

        syncModeBox();

        rotLeftBtn.setVisible   (! isPlayback);
        rotRightBtn.setVisible  (! isPlayback);
        euclidBtn.setVisible    (! isPlayback);
        rndBtn.setVisible       (! isPlayback);
        clipCopyBtn.setVisible  (isPlayback);
        clipPasteBtn.setVisible (isPlayback);
        clipDelBtn.setVisible   (isPlayback);

        for (int i = 0; i < arp_core::kNumPatternSlots; ++i)
        {
            slotBtn[i].setEnabled (! isPlayback);
            slotBtn[i].setAlpha   (! isPlayback ? 1.0f : 0.35f);
        }
        for (int i = 0; i < 4; ++i)
        {
            lenBtn[i].setEnabled (! isPlayback);
            lenBtn[i].setAlpha   (! isPlayback ? 1.0f : 0.35f);
        }

        loadMidBtn.setVisible    (isSeq);
        clearMidBtn.setVisible   (isSeq);
        clipNameLabel.setVisible (isSeq);

        octDownBtn.setEnabled (true);
        octUpBtn.setEnabled   (true);
        octDownBtn.setAlpha     (1.0f);
        octUpBtn.setAlpha       (1.0f);

        updateClipEditButtons();

        grid.setContext (&eng, activeSlot, numSteps, isSeq, isPlayback, seqBaseNote, arpBaseOffset, clipBaseNote, accent);
        velo1Lane.setContext (&eng, activeSlot, numSteps, isSeq, accent);
        velo2Lane.setContext (&eng, activeSlot, numSteps, isSeq, accent2);
        tieSlideStrip.setContext (&eng, activeSlot, numSteps, isSeq, accent);
    }

    void setEngineParam (int modeVal)
    {
        if (auto* p = apvts.getParameter (arp_core::arpPrefix (activeArp) + "engine"))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (modeVal == 1 ? 1.0f : 0.0f);
            p->endChangeGesture();
        }
    }

    void setStepsParam (int stepsCount)
    {
        if (auto* p = apvts.getParameter (arp_core::arpPrefix (activeArp) + "steps"))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 ((float) std::clamp (stepsCount, 1, arp_core::kMaxSteps)));
            p->endChangeGesture();
        }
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

    void updateClipEditButtons()
    {
        const bool hasSel  = grid.hasClipSelection();
        const bool hasClip = grid.hasClipClipboard();

        clipCopyBtn.setEnabled  (hasSel);
        clipCopyBtn.setAlpha    (hasSel ? 1.0f : 0.38f);
        clipDelBtn.setEnabled   (hasSel);
        clipDelBtn.setAlpha     (hasSel ? 1.0f : 0.38f);
        clipPasteBtn.setEnabled (hasClip);
        clipPasteBtn.setAlpha   (hasClip ? 1.0f : 0.38f);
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

        grid.clearClipSelection();
        if (const auto clip = arpSystem.getEngine (activeArp).getMidiClipSlot().getMessageOwner())
        {
            int mn = 60, mx = 60;
            clip->getPitchBounds (mn, mx);
            clipBaseNote = std::clamp ((mn + mx - arp_ui::kSeqRows) / 2, 0, 127 - arp_ui::kSeqRows);
        }

        const auto p = arp_core::arpPrefix (activeArp);
        if (auto* ep = apvts.getParameter (p + "engine"))
        {
            ep->beginChangeGesture();
            ep->setValueNotifyingHost (1.0f); // SEQ
            ep->endChangeGesture();
        }
        if (auto* mp = apvts.getParameter (p + "mode"))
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
            "Load MIDI file for SEQ Playback",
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
            const bool isSeq = (safe->engineMode == 1);
            auto& eng = safe->arpSystem.getEngine (safe->activeArp);
            eng.getEditableBankFor (isSeq).slots[(size_t) safe->activeSlot].applyEuclidean (safe->numSteps, pulses, 0);
            eng.commitBankFor (isSeq);
            safe->refreshContext();
        });
    }

    void randomiseCurrentSlot()
    {
        static constexpr int kMinorScale[7] = { 0, 2, 3, 5, 7, 8, 10 };
        static constexpr int kArpOffsets[6] = { 0, 0, 0, 7, 12, -12 };
        auto& r = juce::Random::getSystemRandom();
        const bool isSeq = (engineMode == 1);
        auto& eng = arpSystem.getEngine (activeArp);
        auto& pattern = eng.getEditableBankFor (isSeq).slots[(size_t) activeSlot];

        for (int i = 0; i < numSteps; ++i)
        {
            auto& st = pattern.steps[(size_t) i];
            st.active = (r.nextFloat() < 0.72f);
            st.tie    = st.active && (r.nextFloat() < 0.14f);
            st.slide  = st.active && (r.nextFloat() < 0.16f);
            st.velo1  = 0.35f + 0.65f * r.nextFloat();
            st.velo2  = r.nextFloat();
            if (isSeq)
            {
                st.clearNotes();
                if (st.active)
                {
                    const int deg = kMinorScale[r.nextInt (7)];
                    const int oct = r.nextInt (2) * 12;
                    const int maxLen = std::min (3, numSteps - i);
                    const int nLen = (r.nextFloat() < 0.22f && maxLen > 1) ? (2 + r.nextInt (maxLen - 1)) : 1;
                    st.addNote (std::clamp (seqBaseNote + deg + oct, 0, 127), 80 + r.nextInt (48), nLen);
                }
            }
            else
            {
                st.arpTranspose = static_cast<std::int8_t> (kArpOffsets[r.nextInt (6)]);
            }
        }
        eng.commitBankFor (isSeq);
        refreshContext();
    }

    void showPresetsMenu()
    {
        const juce::String modeLabel = (engineMode == 1) ? "SEQ" : "ARP";
        juce::PopupMenu menu;
        menu.addItem (1, "Save ARP " + juce::String (activeArp + 1) + " Preset (.dfarp)...");
        menu.addItem (2, "Load ARP " + juce::String (activeArp + 1) + " Preset (.dfarp)...");
        menu.addSeparator();
        menu.addItem (3, "Clear " + modeLabel + " Grid (Empty)");
        menu.addItem (4, "Reset ARP " + juce::String (activeArp + 1) + " (ARP + SEQ Empty)");
        menu.addSeparator();
        menu.addItem (5, "Load Default " + modeLabel + " Template");

        juce::Component::SafePointer<ArpsPage> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presetsBtn),
                            [safe] (int result)
        {
            if (safe == nullptr)
                return;
            auto& eng = safe->arpSystem.getEngine (safe->activeArp);
            const bool isSeq = (safe->engineMode == 1);
            if (result == 1)      safe->savePresetAsync();
            else if (result == 2) safe->loadPresetAsync();
            else if (result == 3)
            {
                eng.clearBankFor (isSeq);
                safe->refreshContext();
            }
            else if (result == 4)
            {
                eng.clearAllBanks();
                safe->refreshContext();
            }
            else if (result == 5)
            {
                eng.loadDefaultTemplateFor (isSeq);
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
            root.setAttribute ("version", 2);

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

            auto* seqXml = root.createNewChildElement ("SeqBank");
            seqXml->addTextElement (safe->arpSystem.getEngine (idx).getEditableSeqBank().serialise());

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

            auto& eng = safe->arpSystem.getEngine (idx);
            if (auto* bankXml = xml->getChildByName ("Bank"))
                if (eng.getEditableBank().deserialise (bankXml->getAllSubText()))
                    eng.commitBank();

            if (auto* seqXml = xml->getChildByName ("SeqBank"))
                if (eng.getEditableSeqBank().deserialise (seqXml->getAllSubText()))
                    eng.commitSeqBank();

            safe->refreshContext();
        });
    }

    juce::AudioProcessorValueTreeState& apvts;
    arp_core::ArpSystem& arpSystem;

    int  activeArp         = 0;
    int  activeSlot        = 0;
    int  numSteps          = 16;
    int  engineMode        = 0;
    int  playModeIdx       = 0;
    int  modeBoxEngineMode = -1;
    int  modeBoxArpIdx     = -1;
    bool updatingModeBox   = false;
    int  seqBaseNote       = 52;
    int  arpBaseOffset     = -7;
    int  clipBaseNote      = 52;
    bool syncEnabled       = true;

    juce::TextButton tabBtn[arp_core::kNumArps];
    juce::TextButton engineArpBtn, engineSeqBtn;
    juce::TextButton onBtn, latchBtn, syncBtn, presetsBtn;

    juce::Label    modeCap, stepsCap, octCap, rateCap, lengthCap, swingCap, slideCap;
    juce::ComboBox modeBox, divBox, feelBox;
    juce::Slider   stepsSlider, octSlider, freeHzSlider, lengthSlider, swingSlider, slideSlider;

    juce::TextButton slotBtn[arp_core::kNumPatternSlots];
    juce::TextButton lenBtn[4];
    juce::TextButton rotLeftBtn, rotRightBtn, euclidBtn, rndBtn, clearBtn;
    juce::TextButton clipCopyBtn, clipPasteBtn, clipDelBtn;
    juce::TextButton octDownBtn, octUpBtn, loadMidBtn, clearMidBtn;
    juce::Label      clipNameLabel;

    arp_ui::ArpGridCanvas    grid;
    arp_ui::ArpVeloLane      velo1Lane { 0, "VELO 1" };
    arp_ui::ArpVeloLane      velo2Lane { 1, "VELO 2" };
    arp_ui::ArpTieSlideStrip tieSlideStrip;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>   onAttach, latchAttach, syncAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> divAttach, feelAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>   stepsAttach, octAttach, freeHzAttach,
                                                                            lengthAttach, swingAttach, slideAttach;
    std::unique_ptr<juce::ParameterAttachment> onWatchAttach, engineParamAttach, modeParamAttach, syncWatchAttach,
                                               stepsWatchAttach, slotParamAttach;
    std::unique_ptr<juce::FileChooser> fileChooser;
};
