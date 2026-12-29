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
// Permite zoom real 1x..16x, desplazamiento horizontal, audicion por clic/Space,
// TUNE (-12..+12 st enteros) y PAN por slice, SNAP a cruce por cero,
// modo de pitch (STRETCH / LOCK / REPITCH), GAIN (-12..+24 dB) con escalado visual
// en vivo (tinte coral si supera 0 dB) y cabezal brillante a 60 Hz.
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
        autoBtn.setTooltip ("Auto-detect slices from transients");
        autoBtn.onClick = [this]
        {
            if (onAutoReslice)
                onAutoReslice();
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

        // --- Controles inferiores (APVTS) ---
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
                return static_cast<double> (juce::jlimit (0, 108, (oct + 2) * 12 + pc));
            }
            return static_cast<double> (juce::jlimit (0, 108, t.getIntValue()));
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

        // --- Inspector de Slice seleccionado ---
        sliceInfoLabel.setJustificationType (juce::Justification::centredLeft);
        sliceInfoLabel.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
        sliceInfoLabel.setColour (juce::Label::textColourId, juce::Colour (0xffffdf80));
        sliceInfoLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (sliceInfoLabel);

        playSliceBtn.setClickingTogglesState (false);
        playSliceBtn.setTooltip ("Audition selected slice (Space)");
        playSliceBtn.onClick = [this]
        {
            if (sliceSlot != nullptr)
            {
                const int sel = getValidSelectedSlice();
                if (sel >= 0)
                    sliceSlot->audition.requestSlice (sel);
            }
        };
        addAndMakeVisible (playSliceBtn);

        resetSliceBtn.setClickingTogglesState (false);
        resetSliceBtn.setTooltip ("Reset selected slice TUNE & PAN");
        resetSliceBtn.onClick = [this]
        {
            resetSliceMeta (getValidSelectedSlice());
        };
        addAndMakeVisible (resetSliceBtn);

        // TUNE por slice: -12..+12 semitonos enteros centrados en 0 (estilo SEMI)
        setupCustomKnob (tuneSlider, tuneLabel, "TUNE", juce::Colour (0xfff2ba49));
        tuneSlider.setRange (-12.0, 12.0, 1.0);
        tuneSlider.setDoubleClickReturnValue (true, 0.0);
        tuneSlider.setNumDecimalPlacesToDisplay (0);
        tuneSlider.textFromValueFunction = [] (double val)
        {
            return slicer::formatTuneLabel (static_cast<float> (std::round (val)));
        };
        tuneSlider.valueFromTextFunction = [] (const juce::String& str)
        {
            return std::round (std::clamp (str.getDoubleValue(), -12.0, 12.0));
        };
        tuneSlider.setValue (0.0, juce::dontSendNotification);
        tuneSlider.updateText();
        tuneSlider.onValueChange = [this]
        {
            if (syncingSliceControls)
                return;
            const int sel = getValidSelectedSlice();
            if (sel < 0 || sliceSlot == nullptr || ! onSlicesChanged)
                return;
            SliceTable tbl;
            if (! sliceSlot->copyCurrent (tbl) || sel >= tbl.count)
                return;
            const float st = static_cast<float> (std::round (std::clamp (tuneSlider.getValue(), -12.0, 12.0)));
            if (std::abs (tbl.meta[static_cast<size_t> (sel)].tuneSemis - st) > 1.0e-4f)
            {
                tbl.meta[static_cast<size_t> (sel)].tuneSemis = st;
                onSlicesChanged (tbl, false);
                repaint();
            }
        };

        // PAN por slice: L100..C..R100
        setupCustomKnob (panSlider, panLabel, "PAN", juce::Colour (0xff36d8e6));
        panSlider.setRange (-100.0, 100.0, 1.0);
        panSlider.setDoubleClickReturnValue (true, 0.0);
        panSlider.setNumDecimalPlacesToDisplay (0);
        panSlider.textFromValueFunction = [] (double val)
        {
            return slicer::formatPanLabel (static_cast<float> (val / 100.0));
        };
        panSlider.valueFromTextFunction = [] (const juce::String& str)
        {
            const auto t = str.trim().toUpperCase();
            if (t == "C" || t.isEmpty())
                return 0.0;
            if (t.startsWithChar ('L'))
                return -std::clamp (t.substring (1).getDoubleValue(), 0.0, 100.0);
            if (t.startsWithChar ('R'))
                return std::clamp (t.substring (1).getDoubleValue(), 0.0, 100.0);
            return std::clamp (t.getDoubleValue(), -100.0, 100.0);
        };
        panSlider.setValue (0.0, juce::dontSendNotification);
        panSlider.updateText();
        panSlider.onValueChange = [this]
        {
            if (syncingSliceControls)
                return;
            const int sel = getValidSelectedSlice();
            if (sel < 0 || sliceSlot == nullptr || ! onSlicesChanged)
                return;
            SliceTable tbl;
            if (! sliceSlot->copyCurrent (tbl) || sel >= tbl.count)
                return;
            const float p = std::clamp (static_cast<float> (panSlider.getValue() / 100.0), -1.0f, 1.0f);
            if (std::abs (tbl.meta[static_cast<size_t> (sel)].pan - p) > 1.0e-4f)
            {
                tbl.meta[static_cast<size_t> (sel)].pan = p;
                onSlicesChanged (tbl, false);
                repaint();
            }
        };

        // GAIN global del sample: -12..+24 dB (visible en Slicer y Sampler clasico)
        setupCustomKnob (gainSlider, gainLabel, "GAIN", juce::Colour (0xffff9f43));
        gainSlider.setRange (-12.0, 24.0, 0.5);
        gainSlider.setDoubleClickReturnValue (true, 0.0);
        gainSlider.setNumDecimalPlacesToDisplay (1);
        gainSlider.textFromValueFunction = [] (double val)
        {
            const double d = std::round (val * 2.0) * 0.5;
            return (d > 0.01 ? "+" : "") + juce::String (d, 1) + " dB";
        };
        gainSlider.valueFromTextFunction = [] (const juce::String& str)
        {
            return std::clamp (str.getDoubleValue(), -12.0, 24.0);
        };
        gainSlider.setTooltip ("Sample gain (-12 to +24 dB). Double-click to reset to 0 dB.");
        gainSlider.setValue (0.0, juce::dontSendNotification);
        gainSlider.updateText();
        gainSlider.onValueChange = [this]
        {
            if (syncingGainControl || sliceSlot == nullptr)
                return;
            const float db = std::clamp (static_cast<float> (gainSlider.getValue()), -12.0f, 24.0f);
            sliceSlot->sampleGainDb.store (db, std::memory_order_relaxed);
            lastGainDb = db;
            repaint();
        };

        // SNAP a cruce por cero
        snapBtn.setClickingTogglesState (true);
        snapBtn.setTooltip ("Snap slice markers to zero-crossing (hold Shift to bypass)");
        snapBtn.setToggleState (true, juce::dontSendNotification);
        snapBtn.onClick = [this]
        {
            if (sliceSlot != nullptr)
                sliceSlot->snapZeroCrossing.store (snapBtn.getToggleState(), std::memory_order_relaxed);
        };
        addAndMakeVisible (snapBtn);

        // Selector de modo de pitch en Sync: STRETCH / LOCK / REPITCH
        pitchModeBtn.setClickingTogglesState (false);
        pitchModeBtn.setTooltip ("Slicer Sync pitch mode: STRETCH / LOCK (formants) / REPITCH");
        pitchModeBtn.onClick = [this] { showPitchModeMenu(); };
        addAndMakeVisible (pitchModeBtn);

        hintLabel.setJustificationType (juce::Justification::centredRight);
        hintLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.58f));
        hintLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (hintLabel);

        startTimerHz (60);
    }

    ~SamplerBigView() override
    {
        stopTimer();
        hScroll.removeListener (this);
    }

    void refresh()
    {
        lastDataPtr = nullptr;
        syncGainFromSlot();
        syncSliceInspector();
        syncControlVisibility();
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
        repaint();
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey)
        {
            if (onClose)
                onClose();
            return true;
        }
        if (key == juce::KeyPress::spaceKey && isSlicerOn() && sliceSlot != nullptr)
        {
            const int sel = getValidSelectedSlice();
            if (sel >= 0)
            {
                sliceSlot->audition.requestSlice (sel);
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
        closeBtn.setBounds     (rx - 62, topY, 62, barH); rx -= 70;
        zoomInBtn.setBounds    (rx - 28, topY, 28, barH); rx -= 32;
        zoomResetBtn.setBounds (rx - 44, topY, 44, barH); rx -= 48;
        zoomOutBtn.setBounds   (rx - 28, topY, 28, barH); rx -= 36;

        oneShotBtn.setBounds (rx - 68, topY, 68, barH); rx -= 74;
        autoBtn.setBounds    (rx - 52, topY, 52, barH);
        loopBtn.setBounds    (rx - 54, topY, 54, barH); rx -= 60;
        chokeBtn.setBounds   (rx - 58, topY, 58, barH); rx -= 64;
        dirBtn.setBounds     (rx - 52, topY, 52, barH); rx -= 58;
        modeBox.setBounds    (rx - 70, topY, 70, barH); rx -= 76;
        slicerBtn.setBounds  (rx - 64, topY, 64, barH);

        const auto wave = getWaveArea().toNearestInt();
        hScroll.setBounds (wave.getX(), wave.getBottom() + 4, wave.getWidth(), 14);

        const int botY = card.getBottom() - 78;

        // Bloque izquierdo Slicer: BASE / SLICES / DECAY
        placeKnob (baseKnob,  card.getX() + 14,  botY, 64, 40);
        placeKnob (countKnob, card.getX() + 84,  botY, 64, 40);
        placeKnob (decayKnob, card.getX() + 154, botY, 64, 40);

        // Inspector central de Slice
        const int inspX = card.getX() + 236;
        sliceInfoLabel.setBounds (inspX, botY + 4, 130, 22);
        playSliceBtn.setBounds   (inspX, botY + 30, 62, 24);
        resetSliceBtn.setBounds  (inspX + 68, botY + 30, 56, 24);
        placeCustomKnob (tuneSlider, tuneLabel, inspX + 136, botY, 68, 40);
        placeCustomKnob (panSlider,  panLabel,  inspX + 210, botY, 68, 40);

        // Bloque derecho Slicer: GAIN + SNAP + STRETCH/LOCK/REPITCH
        snapBtn.setBounds      (card.getRight() - 96, botY + 4,  82, 24);
        pitchModeBtn.setBounds (card.getRight() - 96, botY + 32, 82, 26);

        // Modo clasico: START + GAIN + hint
        placeKnob (startKnob, card.getX() + 14, botY, 72, 40);
        if (isSlicerOn())
            placeCustomKnob (gainSlider, gainLabel, card.getRight() - 182, botY, 68, 40);
        else
            placeCustomKnob (gainSlider, gainLabel, card.getX() + 98, botY, 72, 40);

        hintLabel.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
        hintLabel.setBounds (card.getX() + 186, botY + 20, juce::jmax (120, card.getWidth() - 202), 26);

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
        const int selSlice = getValidSelectedSlice();
        const float gainDb  = (sliceSlot != nullptr) ? sliceSlot->sampleGainDb.load (std::memory_order_relaxed) : 0.0f;
        const float gainLin = ns_dsp::dbToGainClamped (gainDb);

        // Separadores visuales del panel inferior en modo Slicer
        if (isSlicer)
        {
            const float sepY0 = card.getBottom() - 74.0f;
            const float sepY1 = card.getBottom() - 12.0f;
            g.setColour (juce::Colours::white.withAlpha (0.09f));
            g.drawVerticalLine (juce::roundToInt (card.getX() + 226.0f), sepY0, sepY1);
            g.drawVerticalLine (juce::roundToInt (card.getRight() - 106.0f), sepY0, sepY1);
            g.drawVerticalLine (juce::roundToInt (card.getRight() - 190.0f), sepY0, sepY1);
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

        const int titleRight = juce::jmax (140, slicerBtn.getX() - 10);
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

        // Regla superior de tiempo
        g.setColour (juce::Colour (0xff0c1018));
        g.fillRoundedRectangle (ruler, 3.0f);
        drawTimeRuler (g, ruler, data);

        // Area principal de forma de onda
        g.setColour (juce::Colour (0xff06090f));
        g.fillRoundedRectangle (wave, 5.0f);
        g.setColour (juce::Colour (0xff24334b));
        g.drawRoundedRectangle (wave, 5.0f, 1.0f);

        // Linea central de cero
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
        const int playingSlice = currentActiveSlice();

        {
            juce::Graphics::ScopedSaveState clipState (g);
            g.reduceClipRegion (wave.toNearestInt());

            // 1. Sombreado de cortes (Slicer) o zona de Loop (clasico)
            if (hasSlices)
            {
                for (int i = 0; i < curSlices.count; ++i)
                {
                    const double m0 = static_cast<double> (curSlices.markers[static_cast<size_t> (i)]);
                    const double m1 = static_cast<double> (curSlices.markers[static_cast<size_t> (i + 1)]);
                    if (m1 < vStart || m0 > vEnd)
                        continue;

                    const float x0 = normToX (m0, wave);
                    const float x1 = normToX (m1, wave);
                    const float sw = std::max (1.0f, x1 - x0);

                    if (i == playingSlice)
                    {
                        g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.24f));
                        g.fillRect (x0, wave.getY(), sw, wave.getHeight());
                        g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.95f));
                        g.fillRect (x0, wave.getY(), sw, 3.0f);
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
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.80f));
                        g.drawRect (x0 + 0.5f, wave.getY() + 0.5f, std::max (1.0f, sw - 1.0f), wave.getHeight() - 1.0f, 1.5f);
                    }
                }
            }
            else
            {
                const bool loopOn = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);
                if (loopOn)
                {
                    const double ls = (lStartRaw != nullptr) ? static_cast<double> (lStartRaw->load (std::memory_order_relaxed)) : 0.0;
                    const double le = (lEndRaw != nullptr)   ? static_cast<double> (lEndRaw->load (std::memory_order_relaxed))   : 1.0;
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
                        const double bn = static_cast<double> (b) / static_cast<double> (data->detectedBeats);
                        if (bn < vStart || bn > vEnd)
                            continue;
                        const bool isBar = (b % 4 == 0);
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (isBar ? 0.30f : 0.12f));
                        g.drawVerticalLine (juce::roundToInt (normToX (bn, wave)), wave.getY(), wave.getBottom());
                    }
                }
            }

            // 2. Forma de onda en alta resolucion escalada en tiempo real por GAIN
            drawHighResWaveform (g, wave, *data, vStart, vEnd, gainLin);

            // Badge discreto de GAIN cuando difiere de 0 dB
            if (std::abs (gainDb) >= 0.4f)
            {
                const juce::String gText = "GAIN " + juce::String (gainDb > 0.0f ? "+" : "") + juce::String (gainDb, 1) + " dB";
                const juce::Rectangle<float> pill (wave.getRight() - 88.0f, wave.getY() + 6.0f, 82.0f, 18.0f);
                g.setColour (juce::Colour (0xff0b0e16).withAlpha (0.86f));
                g.fillRoundedRectangle (pill, 4.0f);
                g.setColour (gainDb > 0.0f ? juce::Colour (0xffff9f43) : juce::Colour (0xff36d8e6));
                g.drawRoundedRectangle (pill, 4.0f, 0.9f);
                g.setFont (juce::Font (juce::FontOptions (9.2f, juce::Font::bold)));
                g.drawText (gText, pill.toNearestInt(), juce::Justification::centred);
            }

            // 3. Divisores, etiquetas y badges TUNE/PAN (Slicer) o marcadores S/L1/L2 (clasico)
            if (hasSlices)
            {
                for (int i = 0; i < curSlices.count; ++i)
                {
                    const double m0 = static_cast<double> (curSlices.markers[static_cast<size_t> (i)]);
                    const double m1 = static_cast<double> (curSlices.markers[static_cast<size_t> (i + 1)]);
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
                        g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
                        g.setColour (i == playingSlice ? juce::Colour (0xffffdf80)
                                                       : (i == selSlice ? juce::Colour (0xff7eeef8)
                                                                        : juce::Colours::white.withAlpha (0.72f)));
                        g.drawText (tag, juce::roundToInt (x0 + 5.0f), juce::roundToInt (wave.getY() + 4.0f),
                                    juce::roundToInt (sw - 8.0f), 16, juce::Justification::centredLeft, false);

                        const auto& meta = curSlices.meta[static_cast<size_t> (i)];
                        const bool hasTune = (std::abs (meta.tuneSemis) >= 0.5f);
                        const bool hasPan  = (std::abs (meta.pan) >= 0.01f);
                        if ((hasTune || hasPan) && sw >= 38.0f)
                        {
                            juce::String info;
                            if (hasTune)
                                info += slicer::formatTuneShort (meta.tuneSemis) + "st";
                            if (hasPan)
                            {
                                if (info.isNotEmpty()) info += " ";
                                info += slicer::formatPanShort (meta.pan);
                            }
                            g.setFont (juce::Font (juce::FontOptions (9.0f, juce::Font::bold)));
                            g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.92f));
                            g.drawText (info, juce::roundToInt (x0 + 5.0f), juce::roundToInt (wave.getBottom() - 20.0f),
                                        juce::roundToInt (sw - 10.0f), 14, juce::Justification::centredLeft, true);
                        }
                    }
                }

                for (int i = 1; i < curSlices.count; ++i)
                {
                    const double m = static_cast<double> (curSlices.markers[static_cast<size_t> (i)]);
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
                    const double m = static_cast<double> (curSlices.markers[static_cast<size_t> (dragDivider)]);
                    const float x = std::clamp (normToX (m, wave), wave.getX() + 48.0f, wave.getRight() - 48.0f);
                    const double tSec = m * data->lengthSec;
                    const juce::String info = "#" + juce::String (dragDivider + 1) + "  " + juce::String (tSec, 3) + " s";
                    const juce::Rectangle<float> pill (x - 46.0f, wave.getY() + 24.0f, 92.0f, 20.0f);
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

                const float sx = normToX (static_cast<double> (s01), wave);
                drawClassicMarker (g, wave, sx, juce::Colour (0xff89eb36), "S", true);

                if (loopOn)
                {
                    drawClassicMarker (g, wave, normToX (static_cast<double> (ls), wave), juce::Colour (0xff36d8e6), "L1", false);
                    drawClassicMarker (g, wave, normToX (static_cast<double> (le), wave), juce::Colour (0xff36d8e6), "L2", false);
                }
            }

            // 4. Linea de transporte brillante en vivo (halo + nucleo + triangulo)
            const float ph = currentPlayhead01();
            if (ph >= 0.0f && ph <= 1.0f && static_cast<double> (ph) >= vStart && static_cast<double> (ph) <= vEnd)
            {
                const float px = normToX (static_cast<double> (ph), wave);
                g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.28f));
                g.fillRect (px - 4.0f, wave.getY(), 8.0f, wave.getHeight());
                g.setColour (juce::Colour (0xfffff7d6).withAlpha (0.98f));
                g.fillRect (px - 1.0f, wave.getY(), 2.0f, wave.getHeight());

                juce::Path tri;
                tri.addTriangle (px - 5.0f, wave.getY(),
                                 px + 5.0f, wave.getY(),
                                 px,        wave.getY() + 7.0f);
                g.setColour (juce::Colours::white);
                g.fillPath (tri);
            }
        }

        // Marca del cabezal sobre la regla superior
        const float rph = currentPlayhead01();
        if (rph >= 0.0f && rph <= 1.0f && static_cast<double> (rph) >= vStart && static_cast<double> (rph) <= vEnd)
        {
            const float rx = normToX (static_cast<double> (rph), ruler);
            g.setColour (juce::Colour (0xfffff7d6));
            g.fillRect (rx - 1.0f, ruler.getY(), 2.0f, ruler.getHeight());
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
            const float sx = normToX (startRaw != nullptr ? static_cast<double> (startRaw->load (std::memory_order_relaxed)) : 0.0, wave);
            const bool loopOn = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);
            bool nearMarker = (std::abs (e.position.x - sx) <= 8.0f);
            if (loopOn)
            {
                const float l1 = normToX (lStartRaw != nullptr ? static_cast<double> (lStartRaw->load (std::memory_order_relaxed)) : 0.0, wave);
                const float l2 = normToX (lEndRaw != nullptr   ? static_cast<double> (lEndRaw->load (std::memory_order_relaxed))   : 1.0, wave);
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
            const int found = findDividerNear (e.position.x, wave);
            const double norm = xToNorm (e.position.x, wave);

            if (e.mods.isRightButtonDown())
            {
                if (found >= 1)
                {
                    deleteDivider (found);
                    return;
                }
                showContextMenu (norm);
                return;
            }

            if (found >= 1 && sliceSlot != nullptr && sliceSlot->copyCurrent (draftTable))
            {
                dragDivider = found;
                repaint();
                return;
            }

            // Clic en el cuerpo de un slice: seleccionar y audicionar en vivo
            if (sliceSlot != nullptr)
            {
                SliceTable cur;
                if (sliceSlot->copyCurrent (cur))
                {
                    const int idx = findSliceAtNorm (cur, static_cast<float> (norm));
                    if (idx >= 0)
                    {
                        sliceSlot->selectedSlice.store (idx, std::memory_order_relaxed);
                        sliceSlot->audition.requestSlice (idx);
                        auditioningFromMouse = true;
                        syncSliceInspector();
                        repaint();
                    }
                }
            }
            return;
        }

        if (e.mods.isRightButtonDown())
            return;

        const float x = e.position.x;
        const float sx = normToX (startRaw != nullptr ? static_cast<double> (startRaw->load (std::memory_order_relaxed)) : 0.0, wave);
        const bool loopOn = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);

        dragTarget = DragTarget::Start;
        float best = std::abs (x - sx);

        if (loopOn)
        {
            const float l1 = normToX (lStartRaw != nullptr ? static_cast<double> (lStartRaw->load (std::memory_order_relaxed)) : 0.0, wave);
            const float l2 = normToX (lEndRaw != nullptr   ? static_cast<double> (lEndRaw->load (std::memory_order_relaxed))   : 1.0, wave);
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
            float target = static_cast<float> (xToNorm (e.position.x, wave));

            const bool useSnap = (sliceSlot != nullptr)
                                     ? (sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed) && ! e.mods.isShiftDown())
                                     : (! e.mods.isShiftDown());
            if (useSnap && data != nullptr)
                target = slicer::snapToZeroCrossing (data.get(), target, 0.008f);

            const float minGap = slicer::minGapNormalized (data.get(), draftTable.count);
            const float minM = draftTable.markers[static_cast<size_t> (dragDivider - 1)] + minGap;
            const float maxM = draftTable.markers[static_cast<size_t> (dragDivider + 1)] - minGap;
            if (minM >= maxM)
                return;
            target = std::clamp (target, minM, maxM);
            if (std::abs (target - draftTable.markers[static_cast<size_t> (dragDivider)]) > 1.0e-5f)
            {
                draftTable.markers[static_cast<size_t> (dragDivider)] = target;
                draftTable.isCustom = true;
                if (onSlicesChanged)
                    onSlicesChanged (draftTable, false);
                syncSliceInspector();
                repaint();
            }
            return;
        }

        if (dragTarget == DragTarget::None)
            return;

        float norm = static_cast<float> (xToNorm (e.position.x, wave));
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
        if (auditioningFromMouse)
        {
            if (sliceSlot != nullptr)
                sliceSlot->audition.requestStop();
            auditioningFromMouse = false;
        }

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

        addSliceAt (static_cast<float> (xToNorm (e.position.x, wave)), ! e.mods.isShiftDown());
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
            const double d = (std::abs (wheel.deltaX) > 0.001f) ? -static_cast<double> (wheel.deltaX) : -static_cast<double> (wheel.deltaY);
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
        return getCardBounds().reduced (12.0f, 0.0f).withTrimmedTop (64.0f).withTrimmedBottom (94.0f);
    }

    double viewSpan() const noexcept { return 1.0 / std::max (1.0, zoom); }

    float normToX (double norm, const juce::Rectangle<float>& wave) const noexcept
    {
        return wave.getX() + static_cast<float> ((norm - viewStart) / viewSpan()) * wave.getWidth();
    }

    double xToNorm (float x, const juce::Rectangle<float>& wave) const noexcept
    {
        const double rel = static_cast<double> (x - wave.getX()) / static_cast<double> (std::max (1.0f, wave.getWidth()));
        return std::clamp (viewStart + rel * viewSpan(), 0.0, 1.0);
    }

    bool isSlicerOn() const noexcept
    {
        return (slicerOnRaw != nullptr) && (slicerOnRaw->load (std::memory_order_relaxed) > 0.5f);
    }

    int getSlicerMode() const noexcept
    {
        return (slModeRaw != nullptr) ? std::clamp (static_cast<int> (slModeRaw->load (std::memory_order_relaxed)), 0, 1) : 0;
    }

    int getSlicerBase() const noexcept
    {
        return (slBaseRaw != nullptr) ? std::clamp (juce::roundToInt (slBaseRaw->load (std::memory_order_relaxed)), 0, 108) : 60;
    }

    float currentPlayhead01() const noexcept
    {
        if (sliceSlot != nullptr)
        {
            const float aph = sliceSlot->auditionPlayhead01.load (std::memory_order_relaxed);
            if (aph >= 0.0f && aph <= 1.0f)
                return aph;
        }
        if (playhead01 != nullptr)
            return playhead01->load (std::memory_order_relaxed);
        return -1.0f;
    }

    int currentActiveSlice() const noexcept
    {
        if (sliceSlot != nullptr)
        {
            const int as = sliceSlot->auditionActiveSlice.load (std::memory_order_relaxed);
            if (as >= 0)
                return as;
        }
        if (activeSlice != nullptr)
            return activeSlice->load (std::memory_order_relaxed);
        return -1;
    }

    int getValidSelectedSlice() const noexcept
    {
        if (sliceSlot == nullptr)
            return -1;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur) || cur.count < SliceTable::kMinSlices)
            return -1;
        const int sel = sliceSlot->selectedSlice.load (std::memory_order_relaxed);
        if (sel >= 0 && sel < cur.count)
            return sel;
        return 0;
    }

    static int findSliceAtNorm (const SliceTable& cur, float norm) noexcept
    {
        if (cur.count < SliceTable::kMinSlices)
            return -1;
        const float p = std::clamp (norm, 0.0f, 1.0f);
        for (int i = 0; i < cur.count; ++i)
        {
            if (p < cur.markers[static_cast<size_t> (i + 1)])
                return i;
        }
        return cur.count - 1;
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
        setupCustomKnob (k.slider, k.label, text, accent);
        k.attach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, paramID, k.slider);
    }

    void setupCustomKnob (juce::Slider& s, juce::Label& lbl, const juce::String& text, juce::Colour accent)
    {
        s.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 68, 16);
        s.setColour (juce::Slider::rotarySliderFillColourId, accent);
        s.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
        s.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
        s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        s.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.88f));
        addAndMakeVisible (s);

        lbl.setText (text, juce::dontSendNotification);
        lbl.setJustificationType (juce::Justification::centred);
        lbl.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
        lbl.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (lbl);
    }

    static void placeKnob (MiniKnob& k, int x, int y, int w, int sliderH)
    {
        placeCustomKnob (k.slider, k.label, x, y, w, sliderH);
    }

    static void placeCustomKnob (juce::Slider& s, juce::Label& lbl, int x, int y, int w, int sliderH)
    {
        lbl.setBounds (x, y, w, 16);
        s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, w - 2, 15);
        s.setBounds (x, y + 15, w, sliderH);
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
            const float mx = normToX (static_cast<double> (cur.markers[static_cast<size_t> (i)]), wave);
            const float d = std::abs (x - mx);
            if (d < bestDist)
            {
                bestDist = d;
                bestIdx = i;
            }
        }
        return bestIdx;
    }

    void addSliceAt (float norm, bool allowSnap)
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur) || cur.count >= SliceTable::kMaxSlices)
            return;

        const auto data = getSamplerData ? getSamplerData() : nullptr;
        const bool useSnap = allowSnap && sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed);
        if (useSnap && data != nullptr)
            norm = slicer::snapToZeroCrossing (data.get(), norm, 0.008f);

        int seg = -1;
        for (int i = 0; i < cur.count; ++i)
        {
            if (norm > cur.markers[static_cast<size_t> (i)] && norm < cur.markers[static_cast<size_t> (i + 1)])
            {
                seg = i;
                break;
            }
        }
        if (seg < 0)
            return;

        const float minGap = slicer::minGapNormalized (data.get(), cur.count + 1);
        if (norm - cur.markers[static_cast<size_t> (seg)] < minGap
            || cur.markers[static_cast<size_t> (seg + 1)] - norm < minGap)
            return;

        const int insertAt = seg + 1;
        for (int i = cur.count; i > insertAt; --i)
            cur.markers[static_cast<size_t> (i)] = cur.markers[static_cast<size_t> (i - 1)];
        cur.markers[static_cast<size_t> (insertAt)] = norm;

        for (int i = cur.count - 1; i >= insertAt; --i)
            cur.meta[static_cast<size_t> (i + 1)] = cur.meta[static_cast<size_t> (i)];
        cur.meta[static_cast<size_t> (insertAt)] = { 0.0f, 0.0f };

        ++cur.count;
        cur.isCustom = true;
        onSlicesChanged (cur, true);
        syncSliceInspector();
        repaint();
    }

    void deleteDivider (int idx)
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur))
            return;
        if (cur.count <= SliceTable::kMinSlices || idx < 1 || idx >= cur.count)
            return;

        for (int i = idx; i < cur.count; ++i)
            cur.markers[static_cast<size_t> (i)] = cur.markers[static_cast<size_t> (i + 1)];
        for (int i = idx; i < cur.count - 1; ++i)
            cur.meta[static_cast<size_t> (i)] = cur.meta[static_cast<size_t> (i + 1)];
        cur.meta[static_cast<size_t> (cur.count - 1)] = { 0.0f, 0.0f };

        --cur.count;
        cur.isCustom = true;
        hoverDivider = -1;
        const int sel = sliceSlot->selectedSlice.load (std::memory_order_relaxed);
        if (sel >= cur.count)
            sliceSlot->selectedSlice.store (cur.count - 1, std::memory_order_relaxed);

        onSlicesChanged (cur, true);
        syncSliceInspector();
        repaint();
    }

    void resetSliceMeta (int sliceIdx)
    {
        if (sliceSlot == nullptr || ! onSlicesChanged || sliceIdx < 0)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur) || sliceIdx >= cur.count)
            return;
        cur.meta[static_cast<size_t> (sliceIdx)] = { 0.0f, 0.0f };
        onSlicesChanged (cur, false);
        syncSliceInspector();
        repaint();
    }

    void showContextMenu (double normPos)
    {
        SliceTable cur;
        const bool ok = (sliceSlot != nullptr) && sliceSlot->copyCurrent (cur);
        const bool canAdd = ok && (cur.count < SliceTable::kMaxSlices);
        const int sliceIdx = ok ? findSliceAtNorm (cur, static_cast<float> (normPos)) : -1;

        juce::PopupMenu menu;
        menu.addItem (1, "Play slice", sliceIdx >= 0);
        menu.addItem (2, "Add slice here", canAdd);
        menu.addItem (3, "Reset slice TUNE / PAN", sliceIdx >= 0);
        menu.addSeparator();
        menu.addItem (4, "Auto-detect slices", true);
        menu.addItem (5, "Reset zoom (1x)", zoom > 1.01);

        juce::Component::SafePointer<SamplerBigView> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                            [safe, normPos, sliceIdx] (int res)
        {
            if (safe == nullptr)
                return;
            if (res == 1 && sliceIdx >= 0 && safe->sliceSlot != nullptr)
            {
                safe->sliceSlot->selectedSlice.store (sliceIdx, std::memory_order_relaxed);
                safe->sliceSlot->audition.requestSlice (sliceIdx);
                safe->syncSliceInspector();
                safe->repaint();
            }
            else if (res == 2)
                safe->addSliceAt (static_cast<float> (normPos), true);
            else if (res == 3 && sliceIdx >= 0)
                safe->resetSliceMeta (sliceIdx);
            else if (res == 4 && safe->onAutoReslice)
                safe->onAutoReslice();
            else if (res == 5)
                safe->setZoom (1.0, 0.0);
        });
    }

    void showDirMenu()
    {
        const int cur = (dirRaw != nullptr) ? static_cast<int> (dirRaw->load (std::memory_order_relaxed)) : 0;
        juce::PopupMenu menu;
        menu.addItem (1, "FORWARD",       true, cur == 0);
        menu.addItem (2, "REVERSE (BWD)", true, cur == 1);
        menu.addItem (3, "PING-PONG",     true, cur == 2);

        juce::Component::SafePointer<SamplerBigView> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&dirBtn),
                            [safe] (int res)
        {
            if (safe == nullptr || res <= 0 || safe->dirParam == nullptr)
                return;
            safe->dirParam->beginChangeGesture();
            safe->dirParam->setValueNotifyingHost (safe->dirParam->convertTo0to1 (static_cast<float> (res - 1)));
            safe->dirParam->endChangeGesture();
        });
    }

    void showPitchModeMenu()
    {
        if (sliceSlot == nullptr)
            return;
        const int cur = std::clamp (sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2);
        juce::PopupMenu menu;
        menu.addItem (1, "STRETCH (Clean pitch)",   true, cur == 0);
        menu.addItem (2, "LOCK (Preserve formants)", true, cur == 1);
        menu.addItem (3, "REPITCH (Tape / Classic)", true, cur == 2);

        juce::Component::SafePointer<SamplerBigView> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&pitchModeBtn),
                            [safe] (int res)
        {
            if (safe == nullptr || res <= 0 || safe->sliceSlot == nullptr)
                return;
            const int mode = std::clamp (res - 1, 0, 2);
            safe->sliceSlot->pitchMode.store (mode, std::memory_order_relaxed);
            safe->pitchModeBtn.setButtonText (slicer::pitchModeName (mode));
            safe->repaint();
        });
    }

    void drawTimeRuler (juce::Graphics& g, const juce::Rectangle<float>& ruler,
                        const std::shared_ptr<const SamplerData>& data) const
    {
        if (data == nullptr || data->numSamples < 8)
            return;

        const double lenSec = (data->lengthSec > 0.0)
                                  ? data->lengthSec
                                  : (static_cast<double> (data->numSamples) / std::max (1.0, data->sampleRate));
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
                                     const SamplerData& data, double vStart, double vEnd,
                                     float gainLin)
    {
        const int widthPx = juce::jmax (1, juce::roundToInt (wave.getWidth()));
        const int n = data.numSamples;
        if (n < 2 || data.ch0.empty())
            return;

        const float* c0 = data.ch0.data();
        const float* c1 = (data.numChannels > 1 && static_cast<int> (data.ch1.size()) >= n) ? data.ch1.data() : nullptr;

        const float cy = wave.getCentreY();
        const float halfH = wave.getHeight() * 0.45f;
        const double sStart = std::clamp (vStart, 0.0, 1.0) * static_cast<double> (n - 1);
        const double sEnd   = std::clamp (vEnd,   0.0, 1.0) * static_cast<double> (n - 1);
        const double samplesPerPx = (sEnd - sStart) / static_cast<double> (widthPx);

        const juce::Colour peakCol (0xfff2ba49);
        const juce::Colour rmsCol  (0xffffe08c);
        const juce::Colour clipCol (0xffff6b6b);

        if (samplesPerPx <= 1.5)
        {
            juce::Path p;
            bool started = false;
            bool anyHot = false;
            for (int px = 0; px <= widthPx; ++px)
            {
                const int idx = std::clamp (juce::roundToInt (sStart + static_cast<double> (px) * samplesPerPx), 0, n - 1);
                float v = c0[idx];
                if (c1 != nullptr)
                    v = 0.5f * (v + c1[idx]);
                const float rawV = v * gainLin;
                if (std::abs (rawV) > 1.0f)
                    anyHot = true;
                const float scaledV = std::clamp (rawV, -1.0f, 1.0f);
                const float x = wave.getX() + static_cast<float> (px);
                const float y = cy - scaledV * halfH;
                if (! started) { p.startNewSubPath (x, y); started = true; }
                else p.lineTo (x, y);
            }
            g.setColour ((anyHot ? clipCol : peakCol).withAlpha (0.95f));
            g.strokePath (p, juce::PathStrokeType (1.4f));
            return;
        }

        for (int px = 0; px < widthPx; ++px)
        {
            const int i0 = std::clamp (static_cast<int> (std::floor (sStart + static_cast<double> (px) * samplesPerPx)), 0, n - 1);
            const int i1 = std::clamp (std::max (i0 + 1, static_cast<int> (std::ceil (sStart + static_cast<double> (px + 1) * samplesPerPx))), i0 + 1, n);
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
                sumSq += static_cast<double> (v * v);
                ++cnt;
            }

            const float rawMax = mx * gainLin;
            const float rawMin = mn * gainLin;
            const bool isHot = (std::abs (rawMax) > 1.0f || std::abs (rawMin) > 1.0f);

            const float scaledMax = std::clamp (rawMax, -1.0f, 1.0f);
            const float scaledMin = std::clamp (rawMin, -1.0f, 1.0f);

            const float x = wave.getX() + static_cast<float> (px);
            const float yTop = cy - scaledMax * halfH;
            const float yBot = cy - scaledMin * halfH;
            g.setColour ((isHot ? clipCol : peakCol).withAlpha (0.82f));
            g.drawVerticalLine (juce::roundToInt (x), yTop, std::max (yTop + 1.0f, yBot));

            if (cnt > 0)
            {
                const float rms = std::clamp (static_cast<float> (std::sqrt (sumSq / static_cast<double> (cnt))) * gainLin, 0.0f, 1.0f);
                g.setColour ((isHot ? clipCol : rmsCol).withAlpha (0.40f));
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

    void syncGainFromSlot()
    {
        if (sliceSlot == nullptr)
            return;
        const float db = std::clamp (sliceSlot->sampleGainDb.load (std::memory_order_relaxed), -12.0f, 24.0f);
        syncingGainControl = true;
        gainSlider.setValue (static_cast<double> (db), juce::dontSendNotification);
        gainSlider.updateText();
        syncingGainControl = false;
        lastGainDb = db;
    }

    void syncSliceInspector()
    {
        const int sel = getValidSelectedSlice();
        SliceTable cur;
        const bool ok = (sel >= 0 && sliceSlot != nullptr && sliceSlot->copyCurrent (cur) && sel < cur.count);
        const auto data = getSamplerData ? getSamplerData() : nullptr;

        if (! ok)
        {
            sliceInfoLabel.setText ("No slice selected", juce::dontSendNotification);
            syncingSliceControls = true;
            tuneSlider.setValue (0.0, juce::dontSendNotification);
            panSlider.setValue (0.0, juce::dontSendNotification);
            tuneSlider.updateText();
            panSlider.updateText();
            syncingSliceControls = false;
            return;
        }

        const double lenSec = (data != nullptr && data->lengthSec > 0.0) ? data->lengthSec : 0.0;
        const double durMs = (cur.markers[static_cast<size_t> (sel + 1)] - cur.markers[static_cast<size_t> (sel)]) * lenSec * 1000.0;
        juce::String info = "#" + juce::String (sel + 1);
        if (getSlicerMode() == 1)
            info << "  " << slicer::noteNameFromMidi (getSlicerBase() + sel);
        if (durMs > 0.1)
            info << "  " << juce::String (juce::roundToInt (durMs)) << "ms";
        sliceInfoLabel.setText (info, juce::dontSendNotification);

        const auto& m = cur.meta[static_cast<size_t> (sel)];
        syncingSliceControls = true;
        tuneSlider.setValue (std::round (std::clamp (m.tuneSemis, -12.0f, 12.0f)), juce::dontSendNotification);
        panSlider.setValue (std::round (std::clamp (m.pan, -1.0f, 1.0f) * 100.0f), juce::dontSendNotification);
        tuneSlider.updateText();
        panSlider.updateText();
        syncingSliceControls = false;
    }

    void syncControlVisibility()
    {
        const bool isSlicer = isSlicerOn();
        const int sMode = getSlicerMode();
        const bool isChoke = (slChokeRaw == nullptr) || (slChokeRaw->load (std::memory_order_relaxed) > 0.5f);

        modeBox.setVisible (isSlicer);
        chokeBtn.setVisible (isSlicer);
        autoBtn.setVisible (isSlicer);
        dirBtn.setVisible (true); // Disponible tanto en Slicer como en Sampler clasico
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
        resetSliceBtn.setVisible (isSlicer);
        tuneSlider.setVisible (isSlicer);
        tuneLabel.setVisible (isSlicer);
        panSlider.setVisible (isSlicer);
        panLabel.setVisible (isSlicer);
        snapBtn.setVisible (isSlicer);
        pitchModeBtn.setVisible (isSlicer);

        if (sliceSlot != nullptr)
        {
            snapBtn.setToggleState (sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed), juce::dontSendNotification);
            pitchModeBtn.setButtonText (slicer::pitchModeName (sliceSlot->pitchMode.load (std::memory_order_relaxed)));
        }

        // GAIN siempre visible en ambos modos
        gainSlider.setVisible (true);
        gainLabel.setVisible (true);
        const auto card = getCardBounds().toNearestInt();
        const int botY = card.getBottom() - 78;
        if (isSlicer)
            placeCustomKnob (gainSlider, gainLabel, card.getRight() - 182, botY, 68, 40);
        else
            placeCustomKnob (gainSlider, gainLabel, card.getX() + 98, botY, 72, 40);

        startKnob.slider.setVisible (! isSlicer);
        startKnob.label.setVisible (! isSlicer);
        hintLabel.setVisible (! isSlicer);

        hintLabel.setText ("Drag S / L1 / L2 markers   |   Wheel: zoom   |   Shift + wheel: scroll   |   Esc: close",
                           juce::dontSendNotification);
    }

    void timerCallback() override
    {
        if (! isVisible())
            return;

        const bool sl  = isSlicerOn();
        const int sm   = getSlicerMode();
        const bool ch  = (slChokeRaw == nullptr) || (slChokeRaw->load (std::memory_order_relaxed) > 0.5f);
        const int sb   = getSlicerBase();
        const int sc   = (slCountRaw != nullptr) ? juce::roundToInt (slCountRaw->load (std::memory_order_relaxed)) : 16;
        const int dir  = (dirRaw != nullptr) ? static_cast<int> (dirRaw->load (std::memory_order_relaxed)) : 0;

        if (dir != lastDir)
        {
            lastDir = dir;
            static const char* const dirShort[] = { "FWD", "BWD", "P-P" };
            dirBtn.setButtonText (dirShort[juce::jlimit (0, 2, dir)]);
        }

        if (sl != lastSlicer || sm != lastMode || ch != lastChoke || sb != lastBase || sc != lastCount)
        {
            lastSlicer = sl;
            lastMode   = sm;
            lastChoke  = ch;
            lastBase   = sb;
            lastCount  = sc;
            syncControlVisibility();
            syncSliceInspector();
            repaint();
            return;
        }

        const float ph      = currentPlayhead01();
        const int as        = currentActiveSlice();
        const int sel       = getValidSelectedSlice();
        const int pm        = (sliceSlot != nullptr) ? std::clamp (sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2) : 0;
        const bool sn       = (sliceSlot != nullptr) ? sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed) : true;
        const float gainDb  = (sliceSlot != nullptr) ? sliceSlot->sampleGainDb.load (std::memory_order_relaxed) : 0.0f;
        const float s01     = (startRaw != nullptr) ? startRaw->load (std::memory_order_relaxed) : 0.0f;
        const float ls      = (lStartRaw != nullptr) ? lStartRaw->load (std::memory_order_relaxed) : 0.0f;
        const float le      = (lEndRaw != nullptr)   ? lEndRaw->load (std::memory_order_relaxed) : 1.0f;
        const bool lo       = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);
        const auto* dp      = getSamplerData ? getSamplerData().get() : nullptr;
        const auto* sp      = (sliceSlot != nullptr) ? sliceSlot->load() : nullptr;

        if (std::abs (gainDb - lastGainDb) > 0.05f)
            syncGainFromSlot();

        if (sel != lastSelSlice || sp != lastSlicePtr || dp != lastDataPtr)
        {
            lastSelSlice = sel;
            lastSlicePtr = sp;
            syncSliceInspector();
        }

        if (pm != lastPitchMode)
        {
            lastPitchMode = pm;
            pitchModeBtn.setButtonText (slicer::pitchModeName (pm));
        }

        if (sn != lastSnap)
        {
            lastSnap = sn;
            snapBtn.setToggleState (sn, juce::dontSendNotification);
        }

        if (std::abs (ph - lastPh) > 0.0005f || as != lastActiveSlice || s01 != lastS || ls != lastLs
            || le != lastLe || lo != lastLoop || dp != lastDataPtr || sp != lastSlicePtr
            || std::abs (gainDb - lastGainDb) > 0.05f)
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
    FlatPillButton playSliceBtn  { "PLAY",    juce::Colour (0xfff2ba49), juce::Colour (0xff1a1206) };
    FlatPillButton resetSliceBtn { "RST",     juce::Colour (0xff343c4d), juce::Colours::white };
    FlatPillButton snapBtn       { "SNAP",    juce::Colour (0xff89eb36), juce::Colour (0xff0d1806) };
    FlatPillButton pitchModeBtn  { "STRETCH", juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    juce::ComboBox modeBox;
    juce::ScrollBar hScroll { false };
    juce::Label hintLabel, sliceInfoLabel;

    MiniKnob baseKnob, countKnob, decayKnob, startKnob;
    juce::Slider tuneSlider, panSlider, gainSlider;
    juce::Label tuneLabel, panLabel, gainLabel;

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
    bool syncingSliceControls = false;
    bool syncingGainControl = false;
    bool dragHover = false;
    bool auditioningFromMouse = false;

    int dragDivider = -1;
    int hoverDivider = -1;
    SliceTable draftTable {};
    DragTarget dragTarget = DragTarget::None;

    bool lastSlicer = false, lastChoke = true, lastLoop = false, lastSnap = true;
    int lastMode = -1, lastBase = -1, lastCount = -1, lastDir = -1, lastActiveSlice = -1;
    int lastSelSlice = -2, lastPitchMode = -1;
    float lastPh = -1.0f, lastS = -1.0f, lastLs = -1.0f, lastLe = -1.0f, lastGainDb = 0.0f;
    const SamplerData* lastDataPtr = nullptr;
    const SliceTable* lastSlicePtr = nullptr;
};
