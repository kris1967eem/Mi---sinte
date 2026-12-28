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
//   - Zoom real 1x..16x y desplazamiento horizontal
//   - Seleccion + clic para audicionar slices (tambien con tecla Espacio)
//   - Inspector de slice seleccionada: PLAY, TUNE (-12..+12 en pasos enteros tipo SEMI), PAN, RST
//   - SNAP a cruce por cero (Shift para desactivar temporalmente) y modo STRETCH / LOCK / REPITCH
//   - Linea de transporte (playhead) en vivo a 60 Hz en la onda y en la regla superior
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

        // --- Controles inferiores globales ---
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

        // --- Inspector de Slice seleccionada ---
        sliceInfoLabel.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
        sliceInfoLabel.setColour (juce::Label::textColourId, juce::Colour (0xff9af4ff));
        sliceInfoLabel.setJustificationType (juce::Justification::centredLeft);
        sliceInfoLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (sliceInfoLabel);

        playSliceBtn.setClickingTogglesState (false);
        playSliceBtn.setTooltip ("Audition selected slice (Space)");
        playSliceBtn.onClick = [this] { auditionSelectedSlice(); };
        addAndMakeVisible (playSliceBtn);

        resetSliceBtn.setClickingTogglesState (false);
        resetSliceBtn.setTooltip ("Reset selected slice Tune and Pan to 0 / C");
        resetSliceBtn.onClick = [this] { resetSliceMeta (getSelectedSlice()); };
        addAndMakeVisible (resetSliceBtn);

        // TUNE estilo SEMI de oscilador: 0 al centro, pasos enteros -12..+12
        setupLocalKnob (tuneSlider, tuneLabel, "TUNE", -12.0, 12.0, 1.0, 0.0, juce::Colour (0xfff2ba49));
        tuneSlider.setNumDecimalPlacesToDisplay (0);
        tuneSlider.setTooltip ("Per-slice Tune in integer semitones (-12 to +12, double-click for 0)");
        tuneSlider.textFromValueFunction = [] (double val) { return formatTuneIntLabel ((float) val); };
        tuneSlider.valueFromTextFunction = [] (const juce::String& str)
        {
            const juce::String cleaned = str.trim().toLowerCase().replace ("st", "").trim();
            return (double) juce::jlimit (-12, 12, juce::roundToInt (cleaned.getDoubleValue()));
        };
        tuneSlider.onValueChange = [this]
        {
            if (syncingMetaControls)
                return;
            applySelectedSliceMeta ((float) tuneSlider.getValue(), (float) (panSlider.getValue() / 100.0));
        };
        tuneSlider.updateText();

        // PAN por slice: L100 .. C .. R100
        setupLocalKnob (panSlider, panLabel, "PAN", -100.0, 100.0, 1.0, 0.0, juce::Colour (0xff36d8e6));
        panSlider.setNumDecimalPlacesToDisplay (0);
        panSlider.setTooltip ("Per-slice Pan (L100 to R100, double-click for C)");
        panSlider.textFromValueFunction = [] (double val) { return formatPanLabel ((float) (val / 100.0)); };
        panSlider.valueFromTextFunction = [] (const juce::String& str)
        {
            const juce::String t = str.trim().toUpperCase();
            if (t == "C" || t == "0" || t.isEmpty())
                return 0.0;
            if (t.startsWithChar ('L'))
                return (double) juce::jlimit (-100, 100, -std::abs (juce::roundToInt (t.substring (1).getDoubleValue())));
            if (t.startsWithChar ('R'))
                return (double) juce::jlimit (-100, 100,  std::abs (juce::roundToInt (t.substring (1).getDoubleValue())));
            return (double) juce::jlimit (-100, 100, juce::roundToInt (t.getDoubleValue()));
        };
        panSlider.onValueChange = [this]
        {
            if (syncingMetaControls)
                return;
            applySelectedSliceMeta ((float) tuneSlider.getValue(), (float) (panSlider.getValue() / 100.0));
        };
        panSlider.updateText();

        // --- Botones derechos: SNAP y PitchMode (STRETCH / LOCK / REPITCH) ---
        snapBtn.setClickingTogglesState (true);
        snapBtn.setTooltip ("Snap slice markers to zero-crossings (hold Shift to bypass)");
        snapBtn.setToggleState (sliceSlot == nullptr || sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed),
                                juce::dontSendNotification);
        snapBtn.onClick = [this]
        {
            if (sliceSlot != nullptr)
                sliceSlot->snapZeroCrossing.store (snapBtn.getToggleState(), std::memory_order_relaxed);
            repaint();
        };
        addAndMakeVisible (snapBtn);

        pitchModeBtn.setClickingTogglesState (false);
        pitchModeBtn.setTooltip ("Cycle slicer pitch engine: STRETCH / LOCK / REPITCH");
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

        hintLabel.setJustificationType (juce::Justification::centred);
        hintLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.50f));
        hintLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (hintLabel);

        syncControlVisibility();
        syncSelectedSliceControls();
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
        if (key == juce::KeyPress::spaceKey && isSlicerOn())
        {
            auditionSelectedSlice();
            return true;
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

        // Izquierda: knobs globales del Slicer / clasico
        placeKnob (baseKnob,  card.getX() + 16,  botY, 62, 42);
        placeKnob (countKnob, card.getX() + 84,  botY, 62, 42);
        placeKnob (decayKnob, card.getX() + 152, botY, 62, 42);
        placeKnob (startKnob, card.getX() + 16,  botY, 72, 42);

        // Centro: inspector de la slice seleccionada
        const int inspX = card.getX() + 236;
        sliceInfoLabel.setBounds (inspX, botY, 180, 16);
        playSliceBtn.setBounds   (inspX, botY + 22, 66, 26);
        resetSliceBtn.setBounds  (inspX + 72, botY + 22, 44, 26);

        tuneLabel.setBounds  (inspX + 126, botY, 66, 14);
        tuneSlider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 62, 14);
        tuneSlider.setBounds (inspX + 126, botY + 13, 66, 44);

        panLabel.setBounds   (inspX + 198, botY, 66, 14);
        panSlider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 62, 14);
        panSlider.setBounds  (inspX + 198, botY + 13, 66, 44);

        // Derecha: SNAP y selector de motor de pitch
        const int modeX = card.getRight() - 152;
        snapBtn.setBounds      (modeX, botY + 22, 58, 26);
        pitchModeBtn.setBounds (modeX + 64, botY + 22, 76, 26);

        hintLabel.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        hintLabel.setBounds (card.getX() + 14, card.getBottom() - 20, juce::jmax (120, card.getWidth() - 28), 16);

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

        // Separador inferior y titulo del bloque derecho en modo Slicer
        if (isSlicer)
        {
            const float botY = card.getBottom() - 82.0f;
            g.setColour (juce::Colours::white.withAlpha (0.10f));
            g.drawVerticalLine (juce::roundToInt (card.getX() + 226.0f), botY + 4.0f, botY + 52.0f);
            g.drawVerticalLine (juce::roundToInt (card.getRight() - 162.0f), botY + 4.0f, botY + 52.0f);

            g.setColour (juce::Colours::white.withAlpha (0.58f));
            g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
            g.drawText ("SNAP  /  PITCH ENGINE",
                        juce::roundToInt (card.getRight() - 152.0f),
                        juce::roundToInt (botY),
                        140, 16, juce::Justification::centredLeft, false);
        }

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
        const int playingSlice = getEffectiveActiveSlice();
        const int selSlice = getSelectedSlice();
        const float ph = getEffectivePlayhead();

        // Tick de playhead en la regla superior de tiempo
        if (ph >= 0.0f && ph <= 1.0f && (double) ph >= vStart && (double) ph <= vEnd)
        {
            const float rpx = normToX ((double) ph, ruler);
            g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.55f));
            g.fillRect (rpx - 1.5f, ruler.getY(), 3.0f, ruler.getHeight());
            g.setColour (juce::Colours::white);
            g.fillRect (rpx - 0.75f, ruler.getY(), 1.5f, ruler.getHeight());
            juce::Path rTri;
            rTri.addTriangle (rpx - 4.5f, ruler.getBottom() - 6.0f,
                              rpx + 4.5f, ruler.getBottom() - 6.0f,
                              rpx,        ruler.getBottom());
            g.fillPath (rTri);
        }

        {
            juce::Graphics::ScopedSaveState clipState (g);
            g.reduceClipRegion (wave.toNearestInt());

            // 1. Sombreado de cortes (Slicer) o zona de Loop (clasico)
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
                        g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.24f));
                        g.fillRect (x0, wave.getY(), sw, wave.getHeight());
                        g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.95f));
                        g.fillRect (x0, wave.getY(), sw, 3.0f);
                    }
                    else if (i == selSlice)
                    {
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.12f));
                        g.fillRect (x0, wave.getY(), sw, wave.getHeight());
                    }
                    else
                    {
                        const bool even = (i % 2 == 0);
                        g.setColour (even ? juce::Colours::white.withAlpha (0.025f)
                                          : juce::Colour (0xff36d8e6).withAlpha (0.045f));
                        g.fillRect (x0, wave.getY(), sw, wave.getHeight());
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

            // 2. Forma de onda en alta resolucion desde ch0/ch1
            drawHighResWaveform (g, wave, *data, vStart, vEnd);

            // 3. Borde de seleccion, etiquetas, badges TUNE/PAN y divisores (Slicer) o marcadores clasicos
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
                    const float sw = x1 - x0;

                    if (i == selSlice)
                    {
                        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.85f));
                        g.drawRect (x0 + 0.5f, wave.getY() + 0.5f, std::max (1.0f, sw - 1.0f), wave.getHeight() - 1.0f, 1.5f);
                    }

                    if (sw >= 22.0f)
                    {
                        juce::String tag = "#" + juce::String (i + 1);
                        if (sMode == 1 && sw >= 48.0f)
                            tag << " " << slicer::noteNameFromMidi (baseMidi + i);
                        g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
                        g.setColour (i == playingSlice ? juce::Colour (0xffffdf80)
                                                       : (i == selSlice ? juce::Colour (0xff9af4ff)
                                                                        : juce::Colours::white.withAlpha (0.72f)));
                        g.drawText (tag, juce::roundToInt (x0 + 5.0f), juce::roundToInt (wave.getY() + 4.0f),
                                    juce::roundToInt (sw - 8.0f), 16, juce::Justification::centredLeft, false);
                    }

                    // Badges de TUNE (enteros) y PAN + barra de balance L/R
                    if (i < SliceTable::kMaxSlices && sw >= 30.0f)
                    {
                        const auto& meta = curSlices.meta[(size_t) i];
                        const juce::String tuneTxt = formatTuneShort (meta.tuneSemis);
                        const juce::String panTxt  = formatPanShort (meta.pan);

                        if (tuneTxt.isNotEmpty() || panTxt.isNotEmpty())
                        {
                            juce::String badge = tuneTxt;
                            if (badge.isNotEmpty() && panTxt.isNotEmpty() && sw >= 64.0f)
                                badge << "  " << panTxt;
                            else if (badge.isEmpty())
                                badge = panTxt;

                            g.setFont (juce::Font (juce::FontOptions (9.0f, juce::Font::bold)));
                            const float bw = std::min (sw - 8.0f, (float) (badge.length() * 6 + 10));
                            const juce::Rectangle<float> pill (x0 + 4.0f, wave.getBottom() - 22.0f, bw, 16.0f);
                            g.setColour (juce::Colour (0xff0a101a).withAlpha (0.86f));
                            g.fillRoundedRectangle (pill, 3.0f);
                            g.setColour (tuneTxt.isNotEmpty() ? juce::Colour (0xfff2ba49).withAlpha (0.65f)
                                                              : juce::Colour (0xff36d8e6).withAlpha (0.65f));
                            g.drawRoundedRectangle (pill, 3.0f, 0.9f);
                            g.setColour (tuneTxt.isNotEmpty() ? juce::Colour (0xfff2ba49) : juce::Colour (0xff36d8e6));
                            g.drawText (badge, pill.toNearestInt(), juce::Justification::centred, false);
                        }

                        if (panTxt.isNotEmpty() && sw >= 42.0f)
                        {
                            const float barW = std::min (sw - 12.0f, 80.0f);
                            const float bx = x0 + (sw - barW) * 0.5f;
                            const float by = wave.getBottom() - 4.0f;
                            const float mid = bx + barW * 0.5f;
                            const float endX = mid + std::clamp (meta.pan, -1.0f, 1.0f) * (barW * 0.5f);
                            g.setColour (juce::Colours::white.withAlpha (0.16f));
                            g.fillRect (bx, by, barW, 2.0f);
                            g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.9f));
                            g.fillRect (std::min (mid, endX), by, std::max (2.0f, std::abs (endX - mid)), 2.0f);
                        }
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

                // Etiqueta de tiempo exacto mientras se arrastra un divisor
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

            // 4. Linea de transporte (playhead) en vivo con halo + nucleo de 2px + triangulo superior
            if (ph >= 0.0f && ph <= 1.0f && (double) ph >= vStart && (double) ph <= vEnd)
            {
                const float px = normToX ((double) ph, wave);
                g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.28f));
                g.fillRect (px - 3.0f, wave.getY(), 6.0f, wave.getHeight());
                g.setColour (juce::Colours::white.withAlpha (0.45f));
                g.fillRect (px - 1.75f, wave.getY(), 3.5f, wave.getHeight());
                g.setColour (juce::Colours::white.withAlpha (0.98f));
                g.fillRect (px - 1.0f, wave.getY(), 2.0f, wave.getHeight());

                juce::Path tri;
                tri.addTriangle (px - 5.0f, wave.getY(),
                                 px + 5.0f, wave.getY(),
                                 px,        wave.getY() + 8.0f);
                g.setColour (juce::Colours::white);
                g.fillPath (tri);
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
            setMouseCursor (found >= 1 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor);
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
            const int found = findDividerNear (e.position.x, wave);
            const float norm = (float) xToNorm (e.position.x, wave);

            if (e.mods.isRightButtonDown())
            {
                if (found >= 1)
                {
                    deleteDivider (found);
                    return;
                }
                showContextMenu (norm, e.getScreenPosition());
                return;
            }

            if (found >= 1 && sliceSlot != nullptr && sliceSlot->copyCurrent (draftTable))
            {
                dragDivider = found;
                repaint();
                return;
            }

            // Clic izquierdo en cuerpo de slice: seleccionar y audicionar
            if (sliceSlot != nullptr)
            {
                SliceTable cur;
                if (sliceSlot->copyCurrent (cur))
                {
                    const int sIdx = findSliceAtNorm (cur, norm);
                    if (sIdx >= 0)
                    {
                        sliceSlot->selectedSlice.store (sIdx, std::memory_order_relaxed);
                        sliceSlot->audition.trigger (sIdx, 0.92f);
                        syncSelectedSliceControls();
                        repaint();
                    }
                }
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
            float norm = (float) xToNorm (e.position.x, wave);

            const bool snapOn = (sliceSlot != nullptr)
                                && sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed)
                                && ! e.mods.isShiftDown();
            if (snapOn)
                norm = snapNormToZeroCrossing (data.get(), norm);

            const float minGap = slicer::minGapNormalized (data.get(), draftTable.count);
            const float minM = draftTable.markers[(size_t) (dragDivider - 1)] + minGap;
            const float maxM = draftTable.markers[(size_t) (dragDivider + 1)] - minGap;
            if (minM >= maxM)
                return;

            const float target = std::clamp (norm, minM, maxM);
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

    static juce::String formatTuneIntLabel (float tuneSemis)
    {
        const int st = std::clamp (juce::roundToInt (tuneSemis), -12, 12);
        if (st == 0)
            return "0";
        return (st > 0 ? "+" : "") + juce::String (st);
    }

    static juce::String formatTuneShort (float tuneSemis)
    {
        const int st = std::clamp (juce::roundToInt (tuneSemis), -12, 12);
        if (st == 0)
            return {};
        return (st > 0 ? "+" : "") + juce::String (st) + "st";
    }

    static juce::String formatPanLabel (float pan)
    {
        const int pct = std::clamp (juce::roundToInt (pan * 100.0f), -100, 100);
        if (std::abs (pct) < 1)
            return "C";
        return (pct < 0 ? "L" : "R") + juce::String (std::abs (pct));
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

    int getSelectedSlice() const noexcept
    {
        if (sliceSlot == nullptr)
            return 0;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur) || cur.count <= 0)
            return 0;
        return std::clamp (sliceSlot->selectedSlice.load (std::memory_order_relaxed), 0, cur.count - 1);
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
        if (activeSlice != nullptr)
        {
            const int a = activeSlice->load (std::memory_order_relaxed);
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
        k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 14);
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

    void setupLocalKnob (juce::Slider& slider, juce::Label& label, const juce::String& text,
                         double minVal, double maxVal, double step, double defaultVal, juce::Colour accent)
    {
        slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        slider.setRange (minVal, maxVal, step);
        slider.setValue (defaultVal, juce::dontSendNotification);
        slider.setDoubleClickReturnValue (true, defaultVal);
        slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 14);
        slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
        slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
        slider.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
        slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.92f));
        addAndMakeVisible (slider);

        label.setText (text, juce::dontSendNotification);
        label.setJustificationType (juce::Justification::centred);
        label.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        label.setColour (juce::Label::textColourId, accent.withAlpha (0.92f));
        addAndMakeVisible (label);
    }

    static void placeKnob (MiniKnob& k, int x, int y, int w, int sliderH)
    {
        k.label.setBounds (x, y, w, 14);
        k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, w - 4, 14);
        k.slider.setBounds (x, y + 13, w, sliderH);
    }

    void auditionSelectedSlice()
    {
        if (sliceSlot == nullptr)
            return;
        const int sel = getSelectedSlice();
        sliceSlot->selectedSlice.store (sel, std::memory_order_relaxed);
        sliceSlot->audition.trigger (sel, 0.92f);
    }

    void applySelectedSliceMeta (float tuneSemis, float pan)
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur) || cur.count <= 0)
            return;

        const int sel = std::clamp (sliceSlot->selectedSlice.load (std::memory_order_relaxed), 0, cur.count - 1);
        const float qTune = std::clamp (std::round (tuneSemis), -12.0f, 12.0f);
        const float qPan  = std::clamp (pan, -1.0f, 1.0f);
        cur.meta[(size_t) sel].tuneSemis = qTune;
        cur.meta[(size_t) sel].pan       = qPan;
        cur.isCustom = true;
        lastTune = qTune;
        lastPan  = qPan;
        onSlicesChanged (cur, false);
        repaint();
    }

    void resetSliceMeta (int idx)
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur) || idx < 0 || idx >= cur.count)
            return;
        cur.meta[(size_t) idx].tuneSemis = 0.0f;
        cur.meta[(size_t) idx].pan       = 0.0f;
        cur.isCustom = true;
        onSlicesChanged (cur, false);
        syncSelectedSliceControls();
        repaint();
    }

    void copyMetaToAllSlices (int srcIdx)
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur) || srcIdx < 0 || srcIdx >= cur.count)
            return;
        const auto m = cur.meta[(size_t) srcIdx];
        for (int i = 0; i < SliceTable::kMaxSlices; ++i)
            cur.meta[(size_t) i] = m;
        cur.isCustom = true;
        onSlicesChanged (cur, false);
        repaint();
    }

    void resetAllSliceMeta()
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur))
            return;
        for (int i = 0; i < SliceTable::kMaxSlices; ++i)
        {
            cur.meta[(size_t) i].tuneSemis = 0.0f;
            cur.meta[(size_t) i].pan       = 0.0f;
        }
        cur.isCustom = true;
        onSlicesChanged (cur, false);
        syncSelectedSliceControls();
        repaint();
    }

    void updatePitchModeButton()
    {
        const int pm = (sliceSlot != nullptr)
                           ? std::clamp (sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2)
                           : 0;
        lastPitchMode = pm;
        switch (pm)
        {
            case 0:
                pitchModeBtn.setButtonText ("STRETCH");
                pitchModeBtn.setOnColour (juce::Colour (0xfff2ba49), juce::Colour (0xff1a1206));
                break;
            case 1:
                pitchModeBtn.setButtonText ("LOCK");
                pitchModeBtn.setOnColour (juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c));
                break;
            default:
                pitchModeBtn.setButtonText ("REPITCH");
                pitchModeBtn.setOnColour (juce::Colour (0xff89eb36), juce::Colour (0xff0d1806));
                break;
        }
        pitchModeBtn.setToggleState (true, juce::dontSendNotification);
        pitchModeBtn.repaint();
    }

    void syncSelectedSliceControls()
    {
        SliceTable cur;
        const bool ok = (sliceSlot != nullptr) && sliceSlot->copyCurrent (cur) && cur.count > 0;
        const int sel = ok ? std::clamp (sliceSlot->selectedSlice.load (std::memory_order_relaxed), 0, cur.count - 1) : 0;
        const int baseMidi = getSlicerBase();

        juce::String lbl = "SLICE --";
        float tVal = 0.0f;
        float pVal = 0.0f;
        if (ok)
        {
            lbl = "SLICE #" + juce::String (sel + 1).paddedLeft ('0', 2);
            if (getSlicerMode() == 1)
                lbl << "  ·  " << slicer::noteNameFromMidi (baseMidi + sel);
            tVal = (float) std::clamp (juce::roundToInt (cur.meta[(size_t) sel].tuneSemis), -12, 12);
            pVal = std::clamp (cur.meta[(size_t) sel].pan, -1.0f, 1.0f);
        }

        sliceInfoLabel.setText (lbl, juce::dontSendNotification);
        syncingMetaControls = true;
        tuneSlider.setValue ((double) juce::jlimit (-12, 12, juce::roundToInt (tVal)), juce::dontSendNotification);
        tuneSlider.updateText();
        panSlider.setValue ((double) juce::jlimit (-100, 100, juce::roundToInt (pVal * 100.0f)), juce::dontSendNotification);
        panSlider.updateText();
        syncingMetaControls = false;

        lastSelectedSlice = sel;
        lastTune = tVal;
        lastPan = pVal;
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

    void addSliceAt (float norm, bool allowSnap)
    {
        if (sliceSlot == nullptr || ! onSlicesChanged)
            return;
        SliceTable cur;
        if (! sliceSlot->copyCurrent (cur) || cur.count >= SliceTable::kMaxSlices)
            return;

        const auto data = getSamplerData ? getSamplerData() : nullptr;
        if (allowSnap && sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed))
            norm = snapNormToZeroCrossing (data.get(), norm);

        int seg = -1;
        for (int i = 0; i < cur.count; ++i)
        {
            if (norm > cur.markers[(size_t) i] && norm < cur.markers[(size_t) (i + 1)])
            {
                seg = i;
                break;
            }
        }
        if (seg < 0)
            return;

        const float minGap = slicer::minGapNormalized (data.get(), cur.count + 1);
        if (norm - cur.markers[(size_t) seg] < minGap || cur.markers[(size_t) (seg + 1)] - norm < minGap)
            return;

        SliceTable next;
        next.count = cur.count + 1;
        next.isCustom = true;
        for (int i = 0; i <= seg; ++i)
            next.markers[(size_t) i] = cur.markers[(size_t) i];
        next.markers[(size_t) (seg + 1)] = norm;
        for (int i = seg + 1; i <= cur.count; ++i)
            next.markers[(size_t) (i + 1)] = cur.markers[(size_t) i];

        // Mantener metadatos (la nueva mitad hereda TUNE y PAN)
        for (int i = 0; i <= seg; ++i)
            next.meta[(size_t) i] = cur.meta[(size_t) i];
        next.meta[(size_t) (seg + 1)] = cur.meta[(size_t) seg];
        for (int i = seg + 1; i < cur.count; ++i)
            next.meta[(size_t) (i + 1)] = cur.meta[(size_t) i];

        sliceSlot->selectedSlice.store (seg + 1, std::memory_order_relaxed);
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
        if (cur.count <= SliceTable::kMinSlices || idx < 1 || idx >= cur.count)
            return;

        SliceTable next;
        next.count = cur.count - 1;
        next.isCustom = true;
        for (int i = 0; i < idx; ++i)
            next.markers[(size_t) i] = cur.markers[(size_t) i];
        for (int i = idx + 1; i <= cur.count; ++i)
            next.markers[(size_t) (i - 1)] = cur.markers[(size_t) i];

        for (int i = 0; i < idx; ++i)
            next.meta[(size_t) i] = cur.meta[(size_t) i];
        for (int i = idx + 1; i < cur.count; ++i)
            next.meta[(size_t) (i - 1)] = cur.meta[(size_t) i];

        const int curSel = sliceSlot->selectedSlice.load (std::memory_order_relaxed);
        sliceSlot->selectedSlice.store (std::clamp (curSel, 0, next.count - 1), std::memory_order_relaxed);

        hoverDivider = -1;
        onSlicesChanged (next, true);
        syncSelectedSliceControls();
        repaint();
    }

    void showContextMenu (float normPos, juce::Point<int> screenPos)
    {
        SliceTable cur;
        const bool ok = (sliceSlot != nullptr) && sliceSlot->copyCurrent (cur);
        const int sIdx = ok ? findSliceAtNorm (cur, normPos) : -1;
        const bool canAdd = ok && (cur.count < SliceTable::kMaxSlices);
        const bool canDel = ok && (cur.count > SliceTable::kMinSlices);

        if (sIdx >= 0 && sliceSlot != nullptr)
        {
            sliceSlot->selectedSlice.store (sIdx, std::memory_order_relaxed);
            syncSelectedSliceControls();
        }

        juce::PopupMenu menu;
        menu.addItem (1, "Audition Slice", sIdx >= 0);
        menu.addItem (2, "Add Slice Here", canAdd);
        menu.addSeparator();
        menu.addItem (3, "Reset Slice Tune & Pan", sIdx >= 0);
        menu.addItem (4, "Copy Tune & Pan to All Slices", sIdx >= 0);
        menu.addItem (5, "Reset All Slices Tune & Pan", ok);
        menu.addSeparator();
        menu.addItem (6, "Delete Left Divider", canDel && sIdx > 0);
        menu.addItem (7, "Delete Right Divider", canDel && sIdx >= 0 && sIdx < cur.count - 1);
        menu.addSeparator();
        menu.addItem (8, "Auto-detect Slices", true);
        menu.addItem (9, "Reset Zoom (1x)", zoom > 1.01);

        juce::Component::SafePointer<SamplerBigView> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea ({ screenPos.x, screenPos.y, 1, 1 }),
                            [safe, normPos, sIdx] (int res)
        {
            if (safe == nullptr)
                return;
            switch (res)
            {
                case 1:
                    if (safe->sliceSlot != nullptr && sIdx >= 0)
                        safe->sliceSlot->audition.trigger (sIdx, 0.92f);
                    break;
                case 2: safe->addSliceAt (normPos, true); break;
                case 3: safe->resetSliceMeta (sIdx); break;
                case 4: safe->copyMetaToAllSlices (sIdx); break;
                case 5: safe->resetAllSliceMeta(); break;
                case 6: safe->deleteDivider (sIdx); break;
                case 7: safe->deleteDivider (sIdx + 1); break;
                case 8: if (safe->onAutoReslice) { safe->onAutoReslice(); safe->syncSelectedSliceControls(); } break;
                case 9: safe->setZoom (1.0, 0.0); break;
                default: break;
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

        startKnob.slider.setVisible (! isSlicer);
        startKnob.label.setVisible (! isSlicer);

        sliceInfoLabel.setVisible (isSlicer);
        playSliceBtn.setVisible (isSlicer);
        resetSliceBtn.setVisible (isSlicer);
        tuneSlider.setVisible (isSlicer);
        tuneLabel.setVisible (isSlicer);
        panSlider.setVisible (isSlicer);
        panLabel.setVisible (isSlicer);
        snapBtn.setVisible (isSlicer);
        pitchModeBtn.setVisible (isSlicer);

        hintLabel.setText (isSlicer
            ? "Click slice: select & play  |  Space: play  |  Drag line: move (Shift: free)  |  TUNE: -12..+12 semi (double-click: 0)  |  Right-click: menu  |  Esc: close"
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
        const int pm = (sliceSlot != nullptr) ? std::clamp (sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2) : 0;
        const bool sn = (sliceSlot == nullptr) || sliceSlot->snapZeroCrossing.load (std::memory_order_relaxed);

        if (dir != lastDir)
        {
            lastDir = dir;
            static const char* const dirShort[] = { "FWD", "BWD", "P-P" };
            dirBtn.setButtonText (dirShort[juce::jlimit (0, 2, dir)]);
        }

        if (pm != lastPitchMode)
            updatePitchModeButton();

        if (snapBtn.getToggleState() != sn)
            snapBtn.setToggleState (sn, juce::dontSendNotification);

        if (sl != lastSlicer || sm != lastMode || ch != lastChoke || sb != lastBase || sc != lastCount)
        {
            lastSlicer = sl;
            lastMode   = sm;
            lastChoke  = ch;
            lastBase   = sb;
            lastCount  = sc;
            syncControlVisibility();
            syncSelectedSliceControls();
            repaint();
            return;
        }

        bool needRepaint = false;

        if (sliceSlot != nullptr)
        {
            const int sel = getSelectedSlice();
            SliceTable cur;
            float tVal = 0.0f;
            float pVal = 0.0f;
            if (sliceSlot->copyCurrent (cur) && sel >= 0 && sel < cur.count)
            {
                tVal = (float) std::clamp (juce::roundToInt (cur.meta[(size_t) sel].tuneSemis), -12, 12);
                pVal = std::clamp (cur.meta[(size_t) sel].pan, -1.0f, 1.0f);
            }
            if (sel != lastSelectedSlice || std::abs (tVal - lastTune) > 0.01f || std::abs (pVal - lastPan) > 0.005f)
            {
                syncSelectedSliceControls();
                needRepaint = true;
            }
        }

        const float ph = getEffectivePlayhead();
        const int as = getEffectiveActiveSlice();
        const float s01 = (startRaw != nullptr) ? startRaw->load (std::memory_order_relaxed) : 0.0f;
        const float ls  = (lStartRaw != nullptr) ? lStartRaw->load (std::memory_order_relaxed) : 0.0f;
        const float le  = (lEndRaw != nullptr)   ? lEndRaw->load (std::memory_order_relaxed) : 1.0f;
        const bool lo   = (loopOnRaw != nullptr) && (loopOnRaw->load (std::memory_order_relaxed) > 0.5f);
        const auto* dp  = getSamplerData ? getSamplerData().get() : nullptr;

        if (needRepaint || std::abs (ph - lastPh) > 0.0005f || as != lastActiveSlice
            || s01 != lastS || ls != lastLs || le != lastLe || lo != lastLoop || dp != lastDataPtr)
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

    FlatPillButton playSliceBtn  { "PLAY",    juce::Colour (0xff89eb36), juce::Colour (0xff0d1806) };
    FlatPillButton resetSliceBtn { "RST",     juce::Colour (0xfff2ba49), juce::Colour (0xff1a1206) };
    FlatPillButton snapBtn       { "SNAP",    juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton pitchModeBtn  { "STRETCH", juce::Colour (0xfff2ba49), juce::Colour (0xff1a1206) };

    juce::ComboBox modeBox;
    juce::ScrollBar hScroll { false };
    juce::Label sliceInfoLabel, hintLabel;

    MiniKnob baseKnob, countKnob, decayKnob, startKnob;
    juce::Slider tuneSlider, panSlider;
    juce::Label tuneLabel, panLabel;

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
    bool syncingMetaControls = false;
    bool dragHover = false;

    int dragDivider = -1;
    int hoverDivider = -1;
    SliceTable draftTable {};
    DragTarget dragTarget = DragTarget::None;

    bool lastSlicer = false, lastChoke = true, lastLoop = false;
    int lastMode = -1, lastBase = -1, lastCount = -1, lastDir = -1, lastActiveSlice = -2;
    int lastSelectedSlice = -2, lastPitchMode = -1;
    float lastPh = -1.0f, lastS = -1.0f, lastLs = -1.0f, lastLe = -1.0f;
    float lastTune = 999.0f, lastPan = 999.0f;
    const SamplerData* lastDataPtr = nullptr;
};
