#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include "DiffraktParams.h"
#include "NoiseSamplerEngine.h"

// Editor en pantalla completa para el Sampler (modo SLICER y modo clasico).
// Incluye:
//   - Zoom real 1x..16x y desplazamiento horizontal
//   - Click-to-audition por slice (y atajo Espacio)
//   - TUNE (-24..+24 st) y PAN (L100..C..R100) individuales por slice
//   - SNAP a cruce por cero (Shift desactiva temporalmente)
//   - Selector de motor: STRETCH (ReCycle) / LOCK (Time-Lock) / REPITCH
class SamplerBigView final : public juce::Component,
                             public juce::FileDragAndDropTarget,
                             private juce::Timer,
                             private juce::ScrollBar::Listener
{
public:
    SamplerBigView (juce::AudioProcessorValueTreeState& state,
                    const std::atomic<float>* playheadPtr,
                    const std::atomic<int>* activeSlicePtr,
                    const SliceSlot* sliceSlotPtr,
                    std::function<std::shared_ptr<const SamplerData>()> dataGetterFn,
                    std::function<void (const juce::File&)> onDropFn,
                    std::function<void (const SliceTable&, bool syncCount)> onSlicesChangedFn,
                    std::function<void()> onAutoResliceFn,
                    std::function<void()> onCloseFn)
        : apvts (state),
          playhead01 (playheadPtr),
          activeSlice (activeSlicePtr),
          sliceSlot (sliceSlotPtr),
          getSamplerData (std::move (dataGetterFn)),
          onFileDrop (std::move (onDropFn)),
          onSlicesChanged (std::move (onSlicesChangedFn)),
          onAutoReslice (std::move (onAutoResliceFn)),
          onClose (std::move (onCloseFn))
    {
        setWantsKeyboardFocus (true);
        setOpaque (false);

        slicerOnRaw = apvts.getRawParameterValue ("smp_slicer");
        slModeRaw   = apvts.getRawParameterValue ("smp_sl_mode");
        slChokeRaw  = apvts.getRawParameterValue ("smp_sl_choke");
        slBaseRaw   = apvts.getRawParameterValue ("smp_sl_base");
        slCountRaw  = apvts.getRawParameterValue ("smp_sl_count");
        startRaw    = apvts.getRawParameterValue ("smp_start");
        lStartRaw   = apvts.getRawParameterValue ("smp_lstart");
        lEndRaw     = apvts.getRawParameterValue ("smp_lend");
        dirRaw      = apvts.getRawParameterValue ("smp_dir");
        loopOnRaw   = apvts.getRawParameterValue ("smp_loop");
        warpOnRaw   = apvts.getRawParameterValue ("smp_warp");

        startParam  = apvts.getParameter ("smp_start");
        lStartParam = apvts.getParameter ("smp_lstart");
        lEndParam   = apvts.getParameter ("smp_lend");
        dirParam    = apvts.getParameter ("smp_dir");

        // --- Barra superior ---
        slicerBtn.setClickingTogglesState (true);
        addAndMakeVisible (slicerBtn);
        slicerAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "smp_slicer", slicerBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter ("smp_sl_mode")))
            modeBox.addItemList (choice->choices, 1);
        addAndMakeVisible (modeBox);
        modeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "smp_sl_mode", modeBox);

        chokeBtn.setClickingTogglesState (true);
        addAndMakeVisible (chokeBtn);
        chokeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "smp_sl_choke", chokeBtn);

        autoBtn.setClickingTogglesState (false);
        autoBtn.setTooltip ("Auto-detect slices from transients (snaps to zero-crossing)");
        autoBtn.onClick = [this]
        {
            if (onAutoReslice)
                onAutoReslice();
            syncSelectedSliceControls();
            repaint();
        };
        addAndMakeVisible (autoBtn);

        dirBtn.setClickingTogglesState (false);
        dirBtn.onClick = [this] { showDirMenu(); };
        addAndMakeVisible (dirBtn);

        loopBtn.setClickingTogglesState (true);
        addAndMakeVisible (loopBtn);
        loopAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "smp_loop", loopBtn);

        oneShotBtn.setClickingTogglesState (true);
        addAndMakeVisible (oneShotBtn);
        oneShotAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "smp_oneshot", oneShotBtn);

        zoomOutBtn.setClickingTogglesState (false);
        zoomOutBtn.onClick = [this] { setZoom (zoom / 1.5, viewStart + viewSpan() * 0.5); };
        addAndMakeVisible (zoomOutBtn);

        zoomResetBtn.setClickingTogglesState (false);
        zoomResetBtn.setTooltip ("Reset zoom to 1x");
        zoomResetBtn.onClick = [this] { setZoom (1.0, 0.0); };
        addAndMakeVisible (zoomResetBtn);

        zoomInBtn.setClickingTogglesState (false);
        zoomInBtn.onClick = [this] { setZoom (zoom * 1.5, viewStart + viewSpan() * 0.5); };
        addAndMakeVisible (zoomInBtn);

        closeBtn.setClickingTogglesState (false);
        closeBtn.onClick = [this]
        {
            if (sliceSlot != nullptr)
                sliceSlot->audition.stop();
            if (onClose)
                onClose();
        };
        addAndMakeVisible (closeBtn);

        // --- Barra de desplazamiento horizontal ---
        hScroll.setAutoHide (false);
        hScroll.setColour (juce::ScrollBar::thumbColourId, juce::Colour (0xff36d8e6).withAlpha (0.75f));
        hScroll.setColour (juce::ScrollBar::trackColourId, juce::Colour (0xff0c1018));
        hScroll.addListener (this);
        addChildComponent (hScroll);

        // --- Controles globales del Slicer ---
        setupKnob (baseKnob,  "BASE",   "smp_sl_base",  juce::Colour (0xff36d8e6));
        baseKnob.slider.setNumDecimalPlacesToDisplay (0);
        baseKnob.slider.textFromValueFunction = [] (double val)
        {
            return slicer::noteNameFromMidi (juce::jlimit (0, 108, juce::roundToInt (val)));
        };
        baseKnob.slider.valueFromTextFunction = [] (const juce::String& str)
        {
            const auto t = str.trim().toUpperCase();
            if (t.isEmpty())
                return 60.0;
            int pc = -1;
            switch (t[0])
            {
                case 'C': pc = 0;  break;
                case 'D': pc = 2;  break;
                case 'E': pc = 4;  break;
                case 'F': pc = 5;  break;
                case 'G': pc = 7;  break;
                case 'A': pc = 9;  break;
                case 'B': pc = 11; break;
                default: break;
            }
            if (pc >= 0)
            {
                int idx = 1;
                if (idx < t.length() && t[idx] == '#') { ++pc; ++idx; }
                else if (idx < t.length() && t[idx] == 'B') { --pc; ++idx; }
                const int oct = t.substring (idx).getIntValue();
                return (double) juce::jlimit (0, 108, (oct + 2) * 12 + pc);
            }
            return (double) juce::jlimit (0, 108, t.getIntValue());
        };
        baseKnob.slider.updateText();

        setupKnob (countKnob, "SLICES", "smp_sl_count", juce::Colour (0xfff2ba49));
        countKnob.slider.setNumDecimalPlacesToDisplay (0);
        countKnob.slider.textFromValueFunction = [] (double val) { return juce::String (juce::roundToInt (val)); };
        countKnob.slider.updateText();

        setupKnob (decayKnob, "DECAY",  "smp_sl_decay", juce::Colour (0xff89eb36));
        decayKnob.slider.textFromValueFunction = [&s = decayKnob.slider] (double val)
        {
            if (val >= 0.995)
                return juce::String ("FULL");
            const int pct = juce::roundToInt (juce::jlimit (0.0, 1.0, s.valueToProportionOfLength (val)) * 100.0);
            return juce::String (juce::jlimit (0, 99, pct));
        };
        decayKnob.slider.valueFromTextFunction = [&s = decayKnob.slider] (const juce::String& str)
        {
            const auto t = str.trim().toUpperCase();
            if (t == "FULL" || t == "100")
                return 1.0;
            return s.proportionOfLengthToValue (juce::jlimit (0.0, 100.0, t.getDoubleValue()) / 100.0);
        };
        decayKnob.slider.updateText();

        setupKnob (startKnob, "START",  "smp_start",    juce::Colour (0xff89eb36));
        startKnob.slider.textFromValueFunction = [&s = startKnob.slider] (double val)
        {
            return juce::String (juce::roundToInt (s.valueToProportionOfLength (val) * 100.0));
        };
        startKnob.slider.valueFromTextFunction = [&s = startKnob.slider] (const juce::String& str)
        {
            return s.proportionOfLengthToValue (juce::jlimit (0.0, 100.0, str.getDoubleValue()) / 100.0);
        };
        startKnob.slider.updateText();

        // --- Inspector de Slice Seleccionada ---
        sliceInfoLabel.setJustificationType (juce::Justification::centredLeft);
        sliceInfoLabel.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
        sliceInfoLabel.setColour (juce::Label::textColourId, juce::Colour (0xff36d8e6));
        addAndMakeVisible (sliceInfoLabel);

        playSliceBtn.setClickingTogglesState (false);
        playSliceBtn.setTooltip ("Audition selected slice (Space)");
        playSliceBtn.onClick = [this] { auditionSelectedSlice(); };
        addAndMakeVisible (playSliceBtn);

        setupLocalKnob (tuneSlider, tuneLabel, "TUNE", -24.0, 24.0, 0.01, 0.0, juce::Colour (0xfff2ba49));
        tuneSlider.textFromValueFunction = [] (double val) { return slicer::formatTuneLabel ((float) val); };
        tuneSlider.valueFromTextFunction = [] (const juce::String& str)
        {
            return juce::jlimit (-24.0, 24.0, str.trim().replace ("st", "").getDoubleValue());
        };
        tuneSlider.onValueChange = [this]
        {
            if (! updatingSliceMetaUi)
                applySelectedSliceMeta ((float) tuneSlider.getValue(), (float) panSlider.getValue());
        };
        tuneSlider.updateText();

        setupLocalKnob (panSlider, panLabel, "PAN", -1.0, 1.0, 0.01, 0.0, juce::Colour (0xff36d8e6));
        panSlider.textFromValueFunction = [] (double val) { return slicer::formatPanLabel ((float) val); };
        panSlider.valueFromTextFunction = [] (const juce::String& str)
        {
            const auto t = str.trim().toUpperCase();
            if (t == "C" || t == "0") return 0.0;
            if (t.startsWithChar ('L')) return juce::jlimit (-1.0, 0.0, -t.substring (1).getDoubleValue() / 100.0);
            if (t.startsWithChar ('R')) return juce::jlimit (0.0, 1.0, t.substring (1).getDoubleValue() / 100.0);
            return juce::jlimit (-1.0, 1.0, t.getDoubleValue() / 100.0);
        };
        panSlider.onValueChange = [this]
        {
            if (! updatingSliceMetaUi)
                applySelectedSliceMeta ((float) tuneSlider.getValue(), (float) panSlider.getValue());
        };
        panSlider.updateText();

        resetSliceBtn.setClickingTogglesState (false);
        resetSliceBtn.setTooltip ("Reset selected slice Tune & Pan to 0 / C");
        resetSliceBtn.onClick = [this] { resetSelectedSliceMeta(); };
        addAndMakeVisible (resetSliceBtn);

        snapBtn.setClickingTogglesState (true);
        snapBtn.setTooltip ("Snap markers to zero-crossing (hold Shift to bypass)");
        snapBtn.setToggleState (sliceSlot == nullptr || sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed),
                                juce::dontSendNotification);
        snapBtn.onClick = [this]
        {
            if (sliceSlot != nullptr)
                sliceSlot->snapZeroCrossing.store (snapBtn.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible (snapBtn);

        pitchModeBtn.setClickingTogglesState (false);
        pitchModeBtn.setTooltip ("Sync pitch mode: STRETCH (ReCycle tail) / LOCK (Time-Lock) / REPITCH (classic)");
        pitchModeBtn.onClick = [this]
        {
            if (sliceSlot == nullptr)
                return;
            const int cur = std::clamp (sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2);
            const int next = (cur + 1) % 3;
            sliceSlot->pitchMode.store (next, std::memory_order_relaxed);
            updatePitchModeButton();
            repaint();
        };
        addAndMakeVisible (pitchModeBtn);
        updatePitchModeButton();

        hintLabel.setJustificationType (juce::Justification::centredLeft);
        hintLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.50f));
        hintLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (hintLabel);

        syncSelectedSliceControls();
        startTimerHz (30);
    }

    ~SamplerBigView() override
    {
        stopTimer();
        hScroll.removeListener (this);
    }

    void refresh()
    {
        lastDataPtr = nullptr;
        syncControlVisibility();
        syncSelectedSliceControls();
        updatePitchModeButton();
        updateScrollBar();
        repaint();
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
        viewStart = 0.0;
        zoom = 1.0;
        updateScrollBar();
        syncSelectedSliceControls();
        repaint();
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey)
        {
            if (sliceSlot != nullptr)
                sliceSlot->audition.stop();
            if (onClose)
                onClose();
            return true;
        }
        if (key == juce::KeyPress::spaceKey)
        {
            if (isSlicerOn())
            {
                auditionSelectedSlice();
                return true;
            }
        }
        const auto ch = key.getTextCharacter();
        if (ch == '+' || ch == '=')
        {
            setZoom (zoom * 1.5, viewStart + viewSpan() * 0.5);
            return true;
        }
        if (ch == '-')
        {
            setZoom (zoom / 1.5, viewStart + viewSpan() * 0.5);
            return true;
        }
        if (ch == '0')
        {
            setZoom (1.0, 0.0);
            return true;
        }
        return false;
    }

    void resized() override
    {
        const auto card = getCardBounds().toNearestInt();
        const int topY = card.getY() + 10;
        const int barH = 26;

        int rx = card.getRight() - 12;
        closeBtn.setBounds     (rx - 64, topY, 64, barH); rx -= 72;
        zoomInBtn.setBounds    (rx - 28, topY, 28, barH); rx -= 32;
        zoomResetBtn.setBounds (rx - 44, topY, 44, barH); rx -= 48;
        zoomOutBtn.setBounds   (rx - 28, topY, 28, barH); rx -= 38;

        oneShotBtn.setBounds (rx - 68, topY, 68, barH); rx -= 74;
        autoBtn.setBounds    (rx - 56, topY, 56, barH);
        loopBtn.setBounds    (rx - 54, topY, 54, barH); rx -= 62;
        chokeBtn.setBounds   (rx - 64, topY, 64, barH);
        dirBtn.setBounds     (rx - 54, topY, 54, barH); rx -= 70;
        modeBox.setBounds    (rx - 76, topY, 76, barH); rx -= 82;
        slicerBtn.setBounds  (rx - 68, topY, 68, barH);

        const auto wave = getWaveArea().toNearestInt();
        hScroll.setBounds (wave.getX(), wave.getBottom() + 4, wave.getWidth(), 14);

        const int botY = card.getBottom() - 82;
        placeKnob (baseKnob,  card.getX() + 14,  botY, 64, 42);
        placeKnob (countKnob, card.getX() + 84,  botY, 64, 42);
        placeKnob (decayKnob, card.getX() + 154, botY, 64, 42);
        placeKnob (startKnob, card.getX() + 14,  botY, 64, 42);

        // Grupo central: Inspector de Slice seleccionada
        const int inspX = card.getX() + 236;
        sliceInfoLabel.setBounds (inspX, botY + 2, 102, 18);
        playSliceBtn.setBounds   (inspX, botY + 24, 92, 26);

        tuneLabel.setBounds  (inspX + 106, botY, 72, 14);
        tuneSlider.setBounds (inspX + 106, botY + 14, 72, 42);

        panLabel.setBounds   (inspX + 184, botY, 72, 14);
        panSlider.setBounds  (inspX + 184, botY + 14, 72, 42);

        resetSliceBtn.setBounds (inspX + 262, botY + 24, 44, 26);

        // Grupo derecho: SNAP y modo ReCycle Stretch / Lock / Repitch
        const int modeX = card.getRight() - 152;
        snapBtn.setBounds      (modeX,      botY + 24, 56, 26);
        pitchModeBtn.setBounds (modeX + 62, botY + 24, 78, 26);

        hintLabel.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        hintLabel.setBounds (card.getX() + 16, card.getBottom() - 19, juce::jmax (160, card.getWidth() - 32), 15);

        updateScrollBar();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xe6080a0f));

        const auto card = getCardBounds();
        g.setColour (juce::Colour (0xff11141c));
        g.fillRoundedRectangle (card, 10.0f);
        g.setColour (dragHover ? juce::Colour (0xff36d8e6) : juce::Colour (0xff343c4d));
        g.drawRoundedRectangle (card, 10.0f, dragHover ? 2.0f : 1.2f);

        const auto data = getSamplerData ? getSamplerData() : nullptr;
        const bool isSlicer = isSlicerOn();
        const int sMode = getSlicerMode();
        const int baseMidi = getSlicerBase();

        // Separador visual sutil en la barra inferior (solo en modo Slicer)
        if (isSlicer)
        {
            const float sepX = card.getX() + 226.0f;
            const float sepTop = card.getBottom() - 78.0f;
            const float sepBot = card.getBottom() - 24.0f;
            g.setColour (juce::Colours::white.withAlpha (0.10f));
            g.drawVerticalLine (juce::roundToInt (sepX), sepTop, sepBot);
        }

        // Titulo e info arriba a la izquierda
        juce::String title = "SAMPLER";
        if (data != nullptr && data->numSamples >= 8)
        {
            title = data->name;
            title << "   |   " << juce::String (data->lengthSec, 2) << " s";
            if (data->detectedBpm > 0.0f)
                title << "   |   " << juce::String (data->detectedBpm, 1) << " BPM";
            if (isSlicer)
            {
                SliceTable cur;
                const int cnt = (sliceSlot != nullptr && sliceSlot->copyCurrent (cur)) ? cur.count : 0;
                if (cnt >= SliceTable::kMinSlices)
                    title << "   |   " << juce::String (cnt) << " SLICES";
            }
        }
        else
        {
            title = "SAMPLER  -  DROP WAV / MP3";
        }

        const int titleRight = juce::jmax (160, slicerBtn.getX() - 10);
        g.setColour (juce::Colours::white.withAlpha (0.90f));
        g.setFont (juce::Font (juce::FontOptions (12.5f, juce::Font::bold)));
        g.drawText (title,
                    juce::roundToInt (card.getX() + 14.0f),
                    juce::roundToInt (card.getY() + 10.0f),
                    juce::jmax (40, titleRight - juce::roundToInt (card.getX() + 14.0f)),
                    26,
                    juce::Justification::centredLeft, true);

        const auto ruler = getRulerArea();
        const auto wave  = getWaveArea();

        g.setColour (juce::Colour (0xff0c1018));
        g.fillRoundedRectangle (ruler, 3.0f);
        drawTimeRuler (g, ruler, data);

        g.setColour (juce::Colour (0xff06090f));
        g.fillRoundedRectangle (wave, 5.0f);
        g.setColour (juce::Colour (0xff24334b));
        g.drawRoundedRectangle (wave, 5.0f, 1.0f);

        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawHorizontalLine (juce::roundToInt (wave.getCentreY()), wave.getX(), wave.getRight());

        if (data == nullptr || data->numSamples < 8)
        {
            g.setColour (juce::Colours::white.withAlpha (0.40f));
            g.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)));
            g.drawText ("Drop a .WAV, .MP3, .AIFF or .FLAC file here", wave.toNearestInt(), juce::Justification::centred);
            return;
        }

        const double vStart = viewStart;
        const double vSpan  = viewSpan();
        const double vEnd   = vStart + vSpan;

        SliceTable curSlices;
        const bool hasSlices = isSlicer && (sliceSlot != nullptr) && sliceSlot->copyCurrent (curSlices);
        const int playingSlice = (activeSlice != nullptr) ? activeSlice->load (std::memory_order_relaxed) : -1;
        const int selSlice = (sliceSlot != nullptr) ? sliceSlot->selectedSlice.load (std::memory_order_relaxed) : -1;

        {
            juce::Graphics::ScopedSaveState clipState (g);
            g.reduceClipRegion (wave.toNearestInt());

            if (hasSlices)
            {
                for (int i = 0; i < curSlices.count; ++i)
                {
                    const double m0 = (double) curSlices.markers[(size_t) i];
                    const double m1 = (double) curSlices.markers[(size_t) (i + 1)];
                    if (m1 < vStart || m0 > vEnd)
                        continue;

                    const float x0 = normToX (m0, wave);
                    const float x1 = normToX (m1, wave);
                    const float sw = std::max (1.0f, x1 - x0);

                    if (i == playingSlice)
                    {
                        g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.22f));
                        g.fillRect (x0, wave.getY(), sw, wave.getHeight());
                        g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.95f));
                        g.fillRect (x0, wave.getY(), sw, 3.0f);
                    }
                    else if (i == selSlice)
                    {
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.11f));
                        g.fillRect (x0, wave.getY(), sw, wave.getHeight());
                    }
                    else
                    {
                        const bool even = (i % 2 == 0);
                        g.setColour (even ? juce::Colours::white.withAlpha (0.025f)
                                          : juce::Colour (0xff36d8e6).withAlpha (0.045f));
                        g.fillRect (x0, wave.getY(), sw, wave.getHeight());
                    }

                    if (i == selSlice)
                    {
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.85f));
                        g.drawRect (x0, wave.getY(), sw, wave.getHeight(), 1.5f);
                    }
                }
            }
            else
            {
                const bool loopOn = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);
                if (loopOn)
                {
                    const double ls = (lStartRaw != nullptr) ? (double) lStartRaw->load (std::memory_order_relaxed) : 0.0;
                    const double le = (lEndRaw != nullptr)   ? (double) lEndRaw->load (std::memory_order_relaxed)   : 1.0;
                    const float lx0 = normToX (ls, wave);
                    const float lx1 = normToX (le, wave);
                    g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.14f));
                    g.fillRect (lx0, wave.getY(), std::max (2.0f, lx1 - lx0), wave.getHeight());
                }

                const bool warpOn = (warpOnRaw != nullptr) && (warpOnRaw->load (std::memory_order_relaxed) > 0.5f);
                if (warpOn && data->detectedBeats >= 2)
                {
                    for (int b = 0; b <= data->detectedBeats; ++b)
                    {
                        const double bn = (double) b / (double) data->detectedBeats;
                        if (bn < vStart || bn > vEnd)
                            continue;
                        const bool isBar = (b % 4 == 0);
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (isBar ? 0.30f : 0.12f));
                        g.drawVerticalLine (juce::roundToInt (normToX (bn, wave)), wave.getY(), wave.getBottom());
                    }
                }
            }

            drawHighResWaveform (g, wave, *data, vStart, vEnd);

            if (hasSlices)
            {
                g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
                for (int i = 0; i < curSlices.count; ++i)
                {
                    const double m0 = (double) curSlices.markers[(size_t) i];
                    const double m1 = (double) curSlices.markers[(size_t) (i + 1)];
                    if (m1 < vStart || m0 > vEnd)
                        continue;

                    const float x0 = normToX (m0, wave);
                    const float x1 = normToX (m1, wave);
                    const float sw = x1 - x0;

                    if (sw >= 22.0f)
                    {
                        juce::String tag = "#" + juce::String (i + 1);
                        if (sMode == 1 && sw >= 48.0f)
                            tag << " " << slicer::noteNameFromMidi (baseMidi + i);
                        g.setColour (i == playingSlice ? juce::Colour (0xffffdf80)
                                                       : (i == selSlice ? juce::Colour (0xff36d8e6)
                                                                        : juce::Colours::white.withAlpha (0.72f)));
                        g.drawText (tag, juce::roundToInt (x0 + 5.0f), juce::roundToInt (wave.getY() + 4.0f),
                                    juce::roundToInt (sw - 8.0f), 16, juce::Justification::centredLeft, false);
                    }

                    // Micro-badges de TUNE y PAN sobre cada slice modificada
                    const auto& meta = curSlices.meta[(size_t) i];
                    const bool hasTune = (std::abs (meta.tuneSemis) >= 0.05f);
                    const bool hasPan  = (std::abs (meta.pan) >= 0.02f);
                    if (sw >= 26.0f && (hasTune || hasPan))
                    {
                        g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
                        float badgeY = wave.getY() + 21.0f;
                        if (hasTune)
                        {
                            g.setColour (juce::Colour (0xfff2ba49));
                            g.drawText (slicer::formatTuneShort (meta.tuneSemis) + "st",
                                        juce::roundToInt (x0 + 5.0f), juce::roundToInt (badgeY),
                                        juce::roundToInt (sw - 8.0f), 13, juce::Justification::centredLeft, false);
                            badgeY += 13.0f;
                        }
                        if (hasPan)
                        {
                            g.setColour (juce::Colour (0xff36d8e6));
                            g.drawText (slicer::formatPanLabel (meta.pan),
                                        juce::roundToInt (x0 + 5.0f), juce::roundToInt (badgeY),
                                        juce::roundToInt (sw - 8.0f), 13, juce::Justification::centredLeft, false);

                            if (sw >= 42.0f)
                            {
                                const float bx0 = x0 + 5.0f;
                                const float bw = std::min (44.0f, sw - 12.0f);
                                const float by = wave.getBottom() - 22.0f;
                                const float cx = bx0 + bw * 0.5f;
                                const float px = cx + meta.pan * (bw * 0.5f);
                                g.setColour (juce::Colours::white.withAlpha (0.20f));
                                g.fillRect (bx0, by, bw, 2.0f);
                                g.setColour (juce::Colour (0xff36d8e6));
                                g.fillRect (std::min (cx, px), by - 1.0f, std::max (2.0f, std::abs (px - cx)), 4.0f);
                            }
                        }
                        g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
                    }
                }

                for (int i = 1; i < curSlices.count; ++i)
                {
                    const double m = (double) curSlices.markers[(size_t) i];
                    if (m < vStart - 0.005 || m > vEnd + 0.005)
                        continue;

                    const float x = normToX (m, wave);
                    const bool hot = (i == dragDivider || i == hoverDivider);
                    const juce::Colour lineCol = hot ? juce::Colour (0xff36d8e6) : juce::Colour (0xfff2ba49).withAlpha (0.85f);

                    g.setColour (lineCol.withAlpha (hot ? 0.35f : 0.0f));
                    g.fillRect (x - 3.0f, wave.getY(), 6.0f, wave.getHeight());

                    g.setColour (lineCol);
                    g.fillRect (x - (hot ? 1.2f : 0.75f), wave.getY(), hot ? 2.4f : 1.5f, wave.getHeight());

                    const juce::Rectangle<float> handle (x - 6.0f, wave.getBottom() - 16.0f, 12.0f, 16.0f);
                    g.setColour (lineCol);
                    g.fillRoundedRectangle (handle, 2.5f);
                    g.setColour (juce::Colour (0xff0a0d12));
                    g.fillRect (x - 1.5f, wave.getBottom() - 12.0f, 1.0f, 8.0f);
                    g.fillRect (x + 0.5f, wave.getBottom() - 12.0f, 1.0f, 8.0f);
                }

                if (dragDivider >= 1 && dragDivider < curSlices.count)
                {
                    const double m = (double) curSlices.markers[(size_t) dragDivider];
                    const float x = std::clamp (normToX (m, wave), wave.getX() + 44.0f, wave.getRight() - 44.0f);
                    const double tSec = m * data->lengthSec;
                    const juce::String info = "#" + juce::String (dragDivider + 1) + "  " + juce::String (tSec, 3) + " s";
                    const juce::Rectangle<float> pill (x - 42.0f, wave.getY() + 24.0f, 84.0f, 20.0f);
                    g.setColour (juce::Colour (0xff0b181c).withAlpha (0.94f));
                    g.fillRoundedRectangle (pill, 4.0f);
                    g.setColour (juce::Colour (0xff36d8e6));
                    g.drawRoundedRectangle (pill, 4.0f, 1.1f);
                    g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
                    g.drawText (info, pill.toNearestInt(), juce::Justification::centred);
                }
            }
            else
            {
                const float s01 = (startRaw != nullptr)  ? startRaw->load (std::memory_order_relaxed) : 0.0f;
                const float ls  = (lStartRaw != nullptr) ? lStartRaw->load (std::memory_order_relaxed) : 0.0f;
                const float le  = (lEndRaw != nullptr)   ? lEndRaw->load (std::memory_order_relaxed) : 1.0f;
                const bool loopOn = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);

                const float sx = normToX ((double) s01, wave);
                drawClassicMarker (g, wave, sx, juce::Colour (0xff89eb36), "S", true);

                if (loopOn)
                {
                    drawClassicMarker (g, wave, normToX ((double) ls, wave), juce::Colour (0xff36d8e6), "L1", false);
                    drawClassicMarker (g, wave, normToX ((double) le, wave), juce::Colour (0xff36d8e6), "L2", false);
                }
            }

            if (playhead01 != nullptr)
            {
                const float ph = playhead01->load (std::memory_order_relaxed);
                if (ph >= 0.0f && ph <= 1.0f && (double) ph >= vStart && (double) ph <= vEnd)
                {
                    const float px = normToX ((double) ph, wave);
                    g.setColour (juce::Colours::white.withAlpha (0.28f));
                    g.fillRect (px - 2.0f, wave.getY(), 4.0f, wave.getHeight());
                    g.setColour (juce::Colours::white.withAlpha (0.95f));
                    g.fillRect (px - 0.75f, wave.getY(), 1.5f, wave.getHeight());
                }
            }
        }

        if (dragHover)
        {
            g.setColour (juce::Colour (0xff0b0e16).withAlpha (0.85f));
            g.fillRoundedRectangle (wave, 5.0f);
            g.setColour (juce::Colour (0xff36d8e6));
            g.setFont (juce::Font (juce::FontOptions (16.0f, juce::Font::bold)));
            g.drawText ("DROP WAV / MP3 / AIFF / FLAC", wave.toNearestInt(), juce::Justification::centred);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto wave = getWaveArea();
        if (! wave.contains (e.position))
        {
            if (hoverDivider != -1) { hoverDivider = -1; repaint(); }
            setMouseCursor (juce::MouseCursor::NormalCursor);
            return;
        }

        if (isSlicerOn())
        {
            const int found = findDividerNear (e.position.x, wave);
            if (found != hoverDivider)
            {
                hoverDivider = found;
                repaint();
            }
            setMouseCursor (found >= 1 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        }
        else
        {
            const float sx = normToX (startRaw != nullptr ? (double) startRaw->load (std::memory_order_relaxed) : 0.0, wave);
            const bool loopOn = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);
            bool nearMarker = (std::abs (e.position.x - sx) <= 8.0f);
            if (loopOn)
            {
                const float l1 = normToX (lStartRaw != nullptr ? (double) lStartRaw->load (std::memory_order_relaxed) : 0.0, wave);
                const float l2 = normToX (lEndRaw != nullptr   ? (double) lEndRaw->load (std::memory_order_relaxed)   : 1.0, wave);
                nearMarker = nearMarker || (std::abs (e.position.x - l1) <= 8.0f) || (std::abs (e.position.x - l2) <= 8.0f);
            }
            setMouseCursor (nearMarker ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (hoverDivider != -1) { hoverDivider = -1; repaint(); }
        setMouseCursor (juce::MouseCursor::NormalCursor);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        const auto wave = getWaveArea();
        if (! wave.contains (e.position))
            return;

        if (isSlicerOn())
        {
            const float norm = (float) xToNorm (e.position.x, wave);
            const int found = findDividerNear (e.position.x, wave);
            if (e.mods.isRightButtonDown())
            {
                if (found >= 1)
                {
                    deleteDivider (found);
                    return;
                }
                showContextMenu ((double) norm, findSliceAt (norm));
                return;
            }

            if (found >= 1 && sliceSlot != nullptr && sliceSlot->copyCurrent (draftTable))
            {
                dragDivider = found;
                repaint();
                return;
            }

            // Clic normal dentro del cuerpo de una slice: seleccionar + audicionar inmediatamente
            const int sIdx = findSliceAt (norm);
            if (sIdx >= 0 && sliceSlot != nullptr)
            {
                sliceSlot->selectedSlice.store (sIdx, std::memory_order_relaxed);
                sliceSlot->audition.trigger (sIdx, 0.92f);
                syncSelectedSliceControls();
                repaint();
            }
            return;
        }

        if (e.mods.isRightButtonDown())
            return;

        const float x = e.position.x;
        const float sx = normToX (startRaw != nullptr ? (double) startRaw->load (std::memory_order_relaxed) : 0.0, wave);
        const bool loopOn = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);

        dragTarget = DragTarget::Start;
        float best = std::abs (x - sx);

        if (loopOn)
        {
            const float l1 = normToX (lStartRaw != nullptr ? (double) lStartRaw->load (std::memory_order_relaxed) : 0.0, wave);
            const float l2 = normToX (lEndRaw != nullptr   ? (double) lEndRaw->load (std::memory_order_relaxed)   : 1.0, wave);
            const float d1 = std::abs (x - l1);
            const float d2 = std::abs (x - l2);
            if (d1 <= best) { best = d1; dragTarget = DragTarget::LoopStart; }
            if (d2 <= best) { best = d2; dragTarget = DragTarget::LoopEnd; }
        }

        if (auto* p = activeDragParam())
            p->beginChangeGesture();

        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto wave = getWaveArea();
        if (dragDivider >= 1)
        {
            if (dragDivider >= draftTable.count)
                return;
            const auto data = getSamplerData ? getSamplerData() : nullptr;
            const float minGap = slicer::minGapNormalized (data.get(), draftTable.count);
            const float minM = draftTable.markers[(size_t) (dragDivider - 1)] + minGap;
            const float maxM = draftTable.markers[(size_t) (dragDivider + 1)] - minGap;
            if (minM >= maxM)
                return;

            float target = (float) xToNorm (e.position.x, wave);
            const bool useSnap = (sliceSlot != nullptr) && sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed)
                                 && ! e.mods.isShiftDown();
            if (useSnap)
                target = slicer::snapNormalizedToZeroCrossing (data.get(), target, minM, maxM, 2.5, 2.5);
            else
                target = std::clamp (target, minM, maxM);

            if (std::abs (target - draftTable.markers[(size_t) dragDivider]) > 1.0e-5f)
            {
                draftTable.markers[(size_t) dragDivider] = target;
                draftTable.isCustom = true;
                if (onSlicesChanged)
                    onSlicesChanged (draftTable, false);
                repaint();
            }
            return;
        }

        if (dragTarget == DragTarget::None)
            return;

        float norm = (float) xToNorm (e.position.x, wave);
        if (dragTarget == DragTarget::Start)
            norm = std::min (norm, 0.98f);
        else if (dragTarget == DragTarget::LoopStart && lEndRaw != nullptr)
            norm = std::min (norm, lEndRaw->load (std::memory_order_relaxed) - 0.01f);
        else if (dragTarget == DragTarget::LoopEnd && lStartRaw != nullptr)
            norm = std::max (norm, lStartRaw->load (std::memory_order_relaxed) + 0.01f);

        if (auto* p = activeDragParam())
            p->setValueNotifyingHost (p->convertTo0to1 (norm));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragDivider >= 1)
        {
            dragDivider = -1;
            repaint();
            return;
        }

        if (auto* p = activeDragParam())
            p->endChangeGesture();
        dragTarget = DragTarget::None;
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! isSlicerOn() || e.mods.isRightButtonDown())
            return;

        const auto wave = getWaveArea();
        if (! wave.contains (e.position))
            return;

        addSliceAt ((float) xToNorm (e.position.x, wave), ! e.mods.isShiftDown());
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        const auto wave = getWaveArea();
        if (! wave.contains (e.position) && ! getRulerArea().contains (e.position))
            return;

        if (std::abs (wheel.deltaX) > 0.001f || (e.mods.isShiftDown() && std::abs (wheel.deltaY) > 0.001f))
        {
            const double span = viewSpan();
            if (span >= 0.999)
                return;
            const double d = (std::abs (wheel.deltaX) > 0.001f) ? -(double) wheel.deltaX : -(double) wheel.deltaY;
            viewStart = std::clamp (viewStart + d * span * 0.45, 0.0, std::max (0.0, 1.0 - span));
            updateScrollBar();
            repaint();
            return;
        }

        if (std::abs (wheel.deltaY) > 0.001f)
        {
            const double anchor = xToNorm (e.position.x, wave);
            const double factor = (wheel.deltaY > 0.0f) ? 1.32 : (1.0 / 1.32);
            setZoom (zoom * factor, anchor);
        }
    }

private:
    enum class DragTarget { None, Start, LoopStart, LoopEnd };

    struct MiniKnob
    {
        juce::Slider slider;
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach;
    };

    juce::Rectangle<float> getCardBounds() const noexcept
    {
        return getLocalBounds().toFloat().reduced (14.0f);
    }

    juce::Rectangle<float> getRulerArea() const noexcept
    {
        return getCardBounds().reduced (12.0f, 0.0f).withTrimmedTop (44.0f).withHeight (18.0f);
    }

    juce::Rectangle<float> getWaveArea() const noexcept
    {
        return getCardBounds().reduced (12.0f, 0.0f).withTrimmedTop (64.0f).withTrimmedBottom (104.0f);
    }

    double viewSpan() const noexcept { return 1.0 / std::max (1.0, zoom); }

    float normToX (double norm, const juce::Rectangle<float>& wave) const noexcept
    {
        return wave.getX() + (float) ((norm - viewStart) / viewSpan()) * wave.getWidth();
    }

    double xToNorm (float x, const juce::Rectangle<float>& wave) const noexcept
    {
        const double rel = (double) (x - wave.getX()) / (double) std::max (1.0f, wave.getWidth());
        return std::clamp (viewStart + rel * viewSpan(), 0.0, 1.0);
    }

    bool isSlicerOn() const noexcept
    {
        return (slicerOnRaw != nullptr) && (slicerOnRaw->load (std::memory_order_relaxed) > 0.5f);
    }

    int getSlicerMode() const noexcept
    {
        return (slModeRaw != nullptr) ? std::clamp ((int) slModeRaw->load (std::memory_order_relaxed), 0, 1) : 0;
    }

    int getSlicerBase() const noexcept
    {
        return (slBaseRaw != nullptr) ? std::clamp (juce::roundToInt (slBaseRaw->load (std::memory_order_relaxed)), 0, 108) : 60;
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

    void setupKnob (MiniKnob& k, const juce::String& text, const juce::String& paramID, juce::Colour accent)
    {
        k.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 15);
        k.slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
        k.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
        k.slider.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
        k.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        k.slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.88f));
        addAndMakeVisible (k.slider);

        k.label.setText (text, juce::dontSendNotification);
        k.label.setJustificationType (juce::Justification::centred);
        k.label.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        k.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (k.label);

        k.attach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, paramID, k.slider);
    }

    void setupLocalKnob (juce::Slider& s, juce::Label& l, const juce::String& text,
                         double mn, double mx, double step, double defVal, juce::Colour accent)
    {
        s.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 68, 15);
        s.setRange (mn, mx, step);
        s.setDoubleClickReturnValue (true, defVal);
        s.setColour (juce::Slider::rotarySliderFillColourId, accent);
        s.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
        s.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
        s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        s.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.90f));
        addAndMakeVisible (s);

        l.setText (text, juce::dontSendNotification);
        l.setJustificationType (juce::Justification::centred);
        l.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        l.setColour (juce::Label::textColourId, accent.withAlpha (0.92f));
        addAndMakeVisible (l);
    }

    static void placeKnob (MiniKnob& k, int x, int y, int w, int sliderH)
    {
        k.label.setBounds (x, y, w, 14);
        k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, w - 2, 15);
        k.slider.setBounds (x, y + 14, w, sliderH);
    }

    void auditionSelectedSlice()
    {
        if (sliceSlot == nullptr)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur))
            return;
        const int idx = std::clamp (sliceSlot->selectedSlice.load (std::memory_order_relaxed), 0, cur.count - 1);
        sliceSlot->selectedSlice.store (idx, std::memory_order_relaxed);
        sliceSlot->audition.trigger (idx, 0.92f);
        repaint();
    }

    void applySelectedSliceMeta (float tuneSemis, float pan)
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur))
            return;
        const int idx = std::clamp (sliceSlot->selectedSlice.load (std::memory_order_relaxed), 0, cur.count - 1);
        cur.meta[(size_t) idx].tuneSemis = std::clamp (tuneSemis, -24.0f, 24.0f);
        cur.meta[(size_t) idx].pan       = std::clamp (pan, -1.0f, 1.0f);
        onSlicesChanged (cur, false);
        repaint();
    }

    void resetSelectedSliceMeta()
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur))
            return;
        const int idx = std::clamp (sliceSlot->selectedSlice.load (std::memory_order_relaxed), 0, cur.count - 1);
        cur.meta[(size_t) idx] = {};
        onSlicesChanged (cur, false);
        syncSelectedSliceControls();
        repaint();
    }

    void syncSelectedSliceControls()
    {
        if (sliceSlot == nullptr)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur))
        {
            sliceInfoLabel.setText ("SLICE --", juce::dontSendNotification);
            return;
        }

        const int idx = std::clamp (sliceSlot->selectedSlice.load (std::memory_order_relaxed), 0, cur.count - 1);
        sliceSlot->selectedSlice.store (idx, std::memory_order_relaxed);

        const int noteMidi = getSlicerBase() + idx;
        const juce::String noteStr = (noteMidi >= 0 && noteMidi <= 127) ? slicer::noteNameFromMidi (noteMidi) : "--";
        sliceInfoLabel.setText ("SLICE #" + juce::String (idx + 1).paddedLeft ('0', 2) + " · " + noteStr,
                                juce::dontSendNotification);

        const auto& meta = cur.meta[(size_t) idx];
        updatingSliceMetaUi = true;
        tuneSlider.setValue ((double) meta.tuneSemis, juce::dontSendNotification);
        panSlider.setValue ((double) meta.pan, juce::dontSendNotification);
        updatingSliceMetaUi = false;
    }

    void updatePitchModeButton()
    {
        const int pm = (sliceSlot != nullptr) ? std::clamp (sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2) : 0;
        if (pm == 0)
        {
            pitchModeBtn.setButtonText ("STRETCH");
            pitchModeBtn.setOnColour (juce::Colour (0xfff2ba49), juce::Colour (0xff1a1206));
        }
        else if (pm == 1)
        {
            pitchModeBtn.setButtonText ("LOCK");
            pitchModeBtn.setOnColour (juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c));
        }
        else
        {
            pitchModeBtn.setButtonText ("REPITCH");
            pitchModeBtn.setOnColour (juce::Colour (0xff89eb36), juce::Colour (0xff0d1806));
        }
        pitchModeBtn.setToggleState (true, juce::dontSendNotification);
        pitchModeBtn.repaint();
    }

    void setZoom (double newZoom, double anchorNorm)
    {
        const double oldSpan = viewSpan();
        const double rel = (anchorNorm - viewStart) / oldSpan;
        zoom = std::clamp (newZoom, 1.0, 16.0);
        const double span = viewSpan();
        viewStart = std::clamp (anchorNorm - rel * span, 0.0, std::max (0.0, 1.0 - span));

        zoomResetBtn.setButtonText (zoom < 1.05 ? "1x" : (juce::String (zoom, 1) + "x"));
        updateScrollBar();
        repaint();
    }

    void updateScrollBar()
    {
        const double span = viewSpan();
        const bool show = (span < 0.999);
        hScroll.setVisible (show);
        if (show)
        {
            syncingScroll = true;
            hScroll.setRangeLimits (0.0, 1.0, juce::dontSendNotification);
            hScroll.setCurrentRange (viewStart, span, juce::dontSendNotification);
            syncingScroll = false;
        }
    }

    void scrollBarMoved (juce::ScrollBar*, double newRangeStart) override
    {
        if (syncingScroll)
            return;
        const double span = viewSpan();
        viewStart = std::clamp (newRangeStart, 0.0, std::max (0.0, 1.0 - span));
        repaint();
    }

    int findSliceAt (float norm) const
    {
        if (sliceSlot == nullptr)
            return -1;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur))
            return -1;
        for (int i = 0; i < cur.count; ++i)
            if (norm >= cur.markers[(size_t) i] && norm <= cur.markers[(size_t) (i + 1)])
                return i;
        return cur.count - 1;
    }

    int findDividerNear (float x, const juce::Rectangle<float>& wave) const
    {
        if (sliceSlot == nullptr)
            return -1;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur))
            return -1;

        int bestIdx = -1;
        float bestDist = 9.0f;
        for (int i = 1; i < cur.count; ++i)
        {
            const float mx = normToX ((double) cur.markers[(size_t) i], wave);
            const float d = std::abs (x - mx);
            if (d < bestDist)
            {
                bestDist = d;
                bestIdx = i;
            }
        }
        return bestIdx;
    }

    void addSliceAt (float norm, bool snap)
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur))
            return;

        const auto data = getSamplerData ? getSamplerData() : nullptr;
        const float minGap = slicer::minGapNormalized (data.get(), cur.count + 1);
        float target = norm;
        if (snap && sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed))
            target = slicer::snapNormalizedToZeroCrossing (data.get(), norm, minGap, 1.0f - minGap, 3.0, 2.0);

        SliceTable next;
        if (! slicer::insertDividerKeepMeta (cur, target, minGap, next))
            return;

        onSlicesChanged (next, true);
        syncSelectedSliceControls();
        repaint();
    }

    void deleteDivider (int idx)
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur))
            return;

        SliceTable next;
        if (! slicer::deleteDividerKeepMeta (cur, idx, next))
            return;

        hoverDivider = -1;
        onSlicesChanged (next, true);
        syncSelectedSliceControls();
        repaint();
    }

    void showContextMenu (double normPos, int sliceIdx)
    {
        SliceTable cur;
        const bool ok = (sliceSlot != nullptr) && sliceSlot->copyCurrent (cur);
        const bool canAdd = ok && (cur.count < SliceTable::kMaxSlices);
        const bool validSlice = ok && sliceIdx >= 0 && sliceIdx < cur.count;

        juce::PopupMenu menu;
        menu.addItem (1, "Audition Slice", validSlice);
        menu.addItem (2, "Add slice here", canAdd);
        menu.addSeparator();
        menu.addItem (3, "Reset Slice Tune & Pan", validSlice);
        menu.addItem (4, "Copy Tune & Pan to All Slices", validSlice);
        menu.addItem (5, "Reset All Slices Tune & Pan", ok && cur.hasCustomMeta());
        menu.addSeparator();
        menu.addItem (6, "Auto-detect slices", true);
        menu.addItem (7, "Reset zoom (1x)", zoom > 1.01);

        juce::Component::SafePointer<SamplerBigView> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                            [safe, normPos, sliceIdx] (int res)
        {
            if (safe == nullptr)
                return;
            if (res == 1 && safe->sliceSlot != nullptr && sliceIdx >= 0)
            {
                safe->sliceSlot->selectedSlice.store (sliceIdx, std::memory_order_relaxed);
                safe->sliceSlot->audition.trigger (sliceIdx, 0.92f);
                safe->syncSelectedSliceControls();
                safe->repaint();
            }
            else if (res == 2)
            {
                safe->addSliceAt ((float) normPos, true);
            }
            else if (res == 3 && safe->onSlicesChanged && safe->sliceSlot != nullptr)
            {
                SliceTable t;
                if (safe->sliceSlot->copyCurrent (t) && sliceIdx >= 0 && sliceIdx < t.count)
                {
                    t.meta[(size_t) sliceIdx] = {};
                    safe->onSlicesChanged (t, false);
                    safe->syncSelectedSliceControls();
                    safe->repaint();
                }
            }
            else if (res == 4 && safe->onSlicesChanged && safe->sliceSlot != nullptr)
            {
                SliceTable t;
                if (safe->sliceSlot->copyCurrent (t) && sliceIdx >= 0 && sliceIdx < t.count)
                {
                    const auto src = t.meta[(size_t) sliceIdx];
                    for (int i = 0; i < t.count; ++i)
                        t.meta[(size_t) i] = src;
                    safe->onSlicesChanged (t, false);
                    safe->syncSelectedSliceControls();
                    safe->repaint();
                }
            }
            else if (res == 5 && safe->onSlicesChanged && safe->sliceSlot != nullptr)
            {
                SliceTable t;
                if (safe->sliceSlot->copyCurrent (t))
                {
                    t.resetAllMeta();
                    safe->onSlicesChanged (t, false);
                    safe->syncSelectedSliceControls();
                    safe->repaint();
                }
            }
            else if (res == 6 && safe->onAutoReslice)
            {
                safe->onAutoReslice();
                safe->syncSelectedSliceControls();
            }
            else if (res == 7)
            {
                safe->setZoom (1.0, 0.0);
            }
        });
    }

    void showDirMenu()
    {
        const int cur = (dirRaw != nullptr) ? (int) dirRaw->load (std::memory_order_relaxed) : 0;
        juce::PopupMenu menu;
        menu.addItem (1, "FORWARD",   true, cur == 0);
        menu.addItem (2, "BACKWARD",  true, cur == 1);
        menu.addItem (3, "PING-PONG", true, cur == 2);

        juce::Component::SafePointer<SamplerBigView> safe (this);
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

    void drawTimeRuler (juce::Graphics& g, const juce::Rectangle<float>& ruler,
                        const std::shared_ptr<const SamplerData>& data) const
    {
        if (data == nullptr || data->numSamples < 8)
            return;

        const double lenSec = (data->lengthSec > 0.0)
                                  ? data->lengthSec
                                  : ((double) data->numSamples / std::max (1.0, data->sampleRate));
        const double t0 = viewStart * lenSec;
        const double t1 = (viewStart + viewSpan()) * lenSec;
        const double visibleSec = std::max (0.001, t1 - t0);

        static constexpr double kSteps[] = { 0.01, 0.025, 0.05, 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0 };
        double dt = 1.0;
        for (double cand : kSteps)
        {
            dt = cand;
            if (visibleSec / cand <= 14.0)
                break;
        }

        g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
        const double firstTick = std::ceil (t0 / dt) * dt;
        for (double t = firstTick; t <= t1 + 1.0e-6; t += dt)
        {
            const float x = normToX (t / lenSec, ruler);
            g.setColour (juce::Colours::white.withAlpha (0.28f));
            g.drawVerticalLine (juce::roundToInt (x), ruler.getBottom() - 6.0f, ruler.getBottom());

            g.setColour (juce::Colours::white.withAlpha (0.62f));
            const int decimals = (dt < 0.05) ? 3 : ((dt < 1.0) ? 2 : 1);
            g.drawText (juce::String (t, decimals) + "s",
                        juce::roundToInt (x + 3.0f), juce::roundToInt (ruler.getY()),
                        48, juce::roundToInt (ruler.getHeight()), juce::Justification::centredLeft);
        }
    }

    static void drawHighResWaveform (juce::Graphics& g, const juce::Rectangle<float>& wave,
                                     const SamplerData& data, double vStart, double vEnd)
    {
        const int widthPx = juce::jmax (1, juce::roundToInt (wave.getWidth()));
        const int n = data.numSamples;
        if (n < 2 || data.ch0.empty())
            return;

        const float* c0 = data.ch0.data();
        const float* c1 = (data.numChannels > 1 && (int) data.ch1.size() >= n) ? data.ch1.data() : nullptr;

        const float cy = wave.getCentreY();
        const float halfH = wave.getHeight() * 0.45f;
        const double sStart = std::clamp (vStart, 0.0, 1.0) * (double) (n - 1);
        const double sEnd   = std::clamp (vEnd,   0.0, 1.0) * (double) (n - 1);
        const double samplesPerPx = (sEnd - sStart) / (double) widthPx;

        if (samplesPerPx <= 1.5)
        {
            juce::Path p;
            bool started = false;
            for (int px = 0; px <= widthPx; ++px)
            {
                const int idx = std::clamp (juce::roundToInt (sStart + (double) px * samplesPerPx), 0, n - 1);
                float v = c0[idx];
                if (c1 != nullptr)
                    v = 0.5f * (v + c1[idx]);
                const float x = wave.getX() + (float) px;
                const float y = cy - v * halfH;
                if (! started) { p.startNewSubPath (x, y); started = true; }
                else p.lineTo (x, y);
            }
            g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.95f));
            g.strokePath (p, juce::PathStrokeType (1.4f));
            return;
        }

        const juce::Colour peakCol (0xfff2ba49);
        const juce::Colour rmsCol  (0xffffe08c);

        for (int px = 0; px < widthPx; ++px)
        {
            const int i0 = std::clamp ((int) std::floor (sStart + (double) px * samplesPerPx), 0, n - 1);
            const int i1 = std::clamp (std::max (i0 + 1, (int) std::ceil (sStart + (double) (px + 1) * samplesPerPx)), i0 + 1, n);
            const int stride = std::max (1, (i1 - i0) / 128);

            float mn = 1.0f;
            float mx = -1.0f;
            double sumSq = 0.0;
            int cnt = 0;

            for (int i = i0; i < i1; i += stride)
            {
                float v = c0[i];
                if (c1 != nullptr)
                    v = 0.5f * (v + c1[i]);
                mn = std::min (mn, v);
                mx = std::max (mx, v);
                sumSq += (double) (v * v);
                ++cnt;
            }

            const float x = wave.getX() + (float) px;
            const float yTop = cy - mx * halfH;
            const float yBot = cy - mn * halfH;
            g.setColour (peakCol.withAlpha (0.78f));
            g.drawVerticalLine (juce::roundToInt (x), yTop, std::max (yTop + 1.0f, yBot));

            if (cnt > 0)
            {
                const float rms = (float) std::sqrt (sumSq / (double) cnt);
                g.setColour (rmsCol.withAlpha (0.42f));
                g.drawVerticalLine (juce::roundToInt (x), cy - rms * halfH, cy + rms * halfH);
            }
        }
    }

    static void drawClassicMarker (juce::Graphics& g, const juce::Rectangle<float>& wave,
                                   float x, juce::Colour col, const char* tag, bool top)
    {
        g.setColour (col);
        g.drawVerticalLine (juce::roundToInt (x), wave.getY(), wave.getBottom());
        const float hy = top ? wave.getY() : (wave.getBottom() - 16.0f);
        g.fillRoundedRectangle (x - 9.0f, hy, 18.0f, 16.0f, 3.0f);
        g.setColour (juce::Colour (0xff0a0d12));
        g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
        g.drawText (tag, juce::roundToInt (x - 9.0f), juce::roundToInt (hy), 18, 16, juce::Justification::centred);
    }

    void syncControlVisibility()
    {
        const bool isSlicer = isSlicerOn();
        const int sMode = getSlicerMode();
        const bool isChoke = (slChokeRaw == nullptr) || (slChokeRaw->load (std::memory_order_relaxed) > 0.5f);

        modeBox.setVisible (isSlicer);
        chokeBtn.setVisible (isSlicer);
        autoBtn.setVisible (isSlicer);
        dirBtn.setVisible (! isSlicer);
        loopBtn.setVisible (! isSlicer);

        chokeBtn.setButtonText (isChoke ? "CHOKE" : "POLY");
        chokeBtn.setOnColour (isChoke ? juce::Colour (0xff36d8e6) : juce::Colour (0xff89eb36),
                              juce::Colour (0xff0b181c));
        chokeBtn.repaint();

        baseKnob.slider.setVisible (isSlicer);
        baseKnob.label.setVisible (isSlicer);
        const bool baseEnabled = isSlicer && (sMode == 1);
        baseKnob.slider.setEnabled (baseEnabled);
        baseKnob.slider.setAlpha (baseEnabled ? 1.0f : 0.35f);
        baseKnob.label.setAlpha (baseEnabled ? 1.0f : 0.35f);

        countKnob.slider.setVisible (isSlicer);
        countKnob.label.setVisible (isSlicer);
        decayKnob.slider.setVisible (isSlicer);
        decayKnob.label.setVisible (isSlicer);

        sliceInfoLabel.setVisible (isSlicer);
        playSliceBtn.setVisible (isSlicer);
        tuneLabel.setVisible (isSlicer);
        tuneSlider.setVisible (isSlicer);
        panLabel.setVisible (isSlicer);
        panSlider.setVisible (isSlicer);
        resetSliceBtn.setVisible (isSlicer);
        snapBtn.setVisible (isSlicer);
        pitchModeBtn.setVisible (isSlicer);

        startKnob.slider.setVisible (! isSlicer);
        startKnob.label.setVisible (! isSlicer);

        hintLabel.setText (isSlicer
            ? "Click slice: select & audition (Space)   |   Drag line: move (Shift = free)   |   Double-click: add   |   Right-click: menu / delete   |   Esc: close"
            : "Drag S / L1 / L2 markers   |   Wheel: zoom   |   Shift + wheel: scroll   |   Esc: close",
            juce::dontSendNotification);
    }

    void timerCallback() override
    {
        if (! isVisible())
            return;

        const bool sl = isSlicerOn();
        const int sm = getSlicerMode();
        const bool ch = (slChokeRaw == nullptr) || (slChokeRaw->load (std::memory_order_relaxed) > 0.5f);
        const int sb = getSlicerBase();
        const int sc = (slCountRaw != nullptr) ? juce::roundToInt (slCountRaw->load (std::memory_order_relaxed)) : 16;
        const int dir = (dirRaw != nullptr) ? (int) dirRaw->load (std::memory_order_relaxed) : 0;
        const int sel = (sliceSlot != nullptr) ? sliceSlot->selectedSlice.load (std::memory_order_relaxed) : -1;
        const int pm  = (sliceSlot != nullptr) ? sliceSlot->pitchMode.load (std::memory_order_relaxed) : 0;
        const bool sn = (sliceSlot == nullptr) || sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed);
        const auto* sp = (sliceSlot != nullptr) ? sliceSlot->load() : nullptr;

        if (dir != lastDir)
        {
            lastDir = dir;
            static const char* const dirShort[] = { "FWD", "BWD", "P-P" };
            dirBtn.setButtonText (dirShort[juce::jlimit (0, 2, dir)]);
        }

        if (sn != lastSnap)
        {
            lastSnap = sn;
            snapBtn.setToggleState (sn, juce::dontSendNotification);
        }

        if (pm != lastPitchMode)
        {
            lastPitchMode = pm;
            updatePitchModeButton();
            repaint();
        }

        if (sl != lastSlicer || sm != lastMode || ch != lastChoke || sb != lastBase || sc != lastCount
            || sel != lastSelSlice || sp != lastSlicePtr)
        {
            lastSlicer   = sl;
            lastMode     = sm;
            lastChoke    = ch;
            lastBase     = sb;
            lastCount    = sc;
            lastSelSlice = sel;
            lastSlicePtr = sp;
            syncControlVisibility();
            syncSelectedSliceControls();
            repaint();
            return;
        }

        const float ph = (playhead01 != nullptr) ? playhead01->load (std::memory_order_relaxed) : -1.0f;
        const int as = (activeSlice != nullptr) ? activeSlice->load (std::memory_order_relaxed) : -1;
        const float s01 = (startRaw != nullptr) ? startRaw->load (std::memory_order_relaxed) : 0.0f;
        const float ls  = (lStartRaw != nullptr) ? lStartRaw->load (std::memory_order_relaxed) : 0.0f;
        const float le  = (lEndRaw != nullptr)   ? lEndRaw->load (std::memory_order_relaxed) : 1.0f;
        const bool lo   = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);
        const auto* dp  = getSamplerData ? getSamplerData().get() : nullptr;

        if (std::abs (ph - lastPh) > 0.001f || as != lastActiveSlice || s01 != lastS || ls != lastLs
            || le != lastLe || lo != lastLoop || dp != lastDataPtr)
        {
            lastPh = ph;
            lastActiveSlice = as;
            lastS = s01;
            lastLs = ls;
            lastLe = le;
            lastLoop = lo;
            lastDataPtr = dp;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    const std::atomic<float>* playhead01 = nullptr;
    const std::atomic<int>* activeSlice = nullptr;
    const SliceSlot* sliceSlot = nullptr;
    std::function<std::shared_ptr<const SamplerData>()> getSamplerData;
    std::function<void (const juce::File&)> onFileDrop;
    std::function<void (const SliceTable&, bool syncCount)> onSlicesChanged;
    std::function<void()> onAutoReslice;
    std::function<void()> onClose;

    FlatPillButton slicerBtn     { "SLICER",  juce::Colour (0xfff2ba49), juce::Colour (0xff1a1206) };
    FlatPillButton chokeBtn      { "CHOKE",   juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton autoBtn       { "AUTO",    juce::Colour (0xfff2ba49), juce::Colour (0xff1a1206) };
    FlatPillButton dirBtn        { "FWD",     juce::Colour (0xfff2ba49), juce::Colour (0xff1a1206) };
    FlatPillButton loopBtn       { "LOOP",    juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    RoundLedButton oneShotBtn    { "1-SHOT" };
    FlatPillButton zoomOutBtn    { "-",       juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton zoomResetBtn  { "1x",      juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton zoomInBtn     { "+",       juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton closeBtn      { "CLOSE",   juce::Colour (0xffff5c6c), juce::Colours::white };

    juce::Label sliceInfoLabel;
    FlatPillButton playSliceBtn  { "PLAY",    juce::Colour (0xff89eb36), juce::Colour (0xff0d1806) };
    juce::Label tuneLabel, panLabel;
    juce::Slider tuneSlider, panSlider;
    FlatPillButton resetSliceBtn { "RST",     juce::Colour (0xffff8d5c), juce::Colour (0xff1a0e06) };
    FlatPillButton snapBtn       { "SNAP",    juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton pitchModeBtn  { "STRETCH", juce::Colour (0xfff2ba49), juce::Colour (0xff1a1206) };

    juce::ComboBox modeBox;
    juce::ScrollBar hScroll { false };
    juce::Label hintLabel;

    MiniKnob baseKnob, countKnob, decayKnob, startKnob;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> slicerAttach, chokeAttach, loopAttach, oneShotAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAttach;

    std::atomic<float>* slicerOnRaw = nullptr;
    std::atomic<float>* slModeRaw = nullptr;
    std::atomic<float>* slChokeRaw = nullptr;
    std::atomic<float>* slBaseRaw = nullptr;
    std::atomic<float>* slCountRaw = nullptr;
    std::atomic<float>* startRaw = nullptr;
    std::atomic<float>* lStartRaw = nullptr;
    std::atomic<float>* lEndRaw = nullptr;
    std::atomic<float>* dirRaw = nullptr;
    std::atomic<float>* loopOnRaw = nullptr;
    std::atomic<float>* warpOnRaw = nullptr;

    juce::RangedAudioParameter* startParam = nullptr;
    juce::RangedAudioParameter* lStartParam = nullptr;
    juce::RangedAudioParameter* lEndParam = nullptr;
    juce::RangedAudioParameter* dirParam = nullptr;

    double zoom = 1.0;
    double viewStart = 0.0;
    bool syncingScroll = false;
    bool dragHover = false;
    bool updatingSliceMetaUi = false;

    int dragDivider = -1;
    int hoverDivider = -1;
    SliceTable draftTable {};
    DragTarget dragTarget = DragTarget::None;

    bool lastSlicer = false, lastChoke = true, lastLoop = false, lastSnap = true;
    int lastMode = -1, lastBase = -1, lastCount = -1, lastDir = -1, lastActiveSlice = -1;
    int lastSelSlice = -2, lastPitchMode = -1;
    float lastPh = -1.0f, lastS = -1.0f, lastLs = -1.0f, lastLe = -1.0f;
    const SamplerData* lastDataPtr = nullptr;
    const SliceTable* lastSlicePtr = nullptr;
};
