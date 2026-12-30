#include "PluginEditor.h"
#include "Wavetable/WTParams.h"

namespace
{
    constexpr int kDesignW = 1000;
    constexpr int kDesignH = 656;
    constexpr int kSubTop  = 76;
    constexpr int kKnobW   = 78;
    constexpr int kDialH   = 92;

    constexpr int kMidY      = 244;
    constexpr int kBottomY   = 412;
    constexpr int kLfoTop    = 78;
    constexpr int kLfoBlockH = 236;
    constexpr float kStartScale = 0.85f;

    const juce::Colour kAmber  (0xfff2ba49);
    const juce::Colour kOrange (0xfff5842a);
    const juce::Colour kCyan   (0xff36d8e6);
    const juce::Colour kGreen  (0xff89eb36);
    const juce::Colour kPink   (0xffe85ca8);
    const juce::Colour kBlue   (0xff1e7bf0);

    void fillCombo (juce::AudioProcessorValueTreeState& apvts, juce::ComboBox& box, const juce::String& paramID)
    {
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (paramID)))
            box.addItemList (choice->choices, 1);
    }

    void configureLfoAmtSlider (juce::Slider& s, bool unipolar)
    {
        // Reset value inside the overlap of both ranges before setRange so JUCE never clamps or notifies.
        s.setValue (0.0, juce::dontSendNotification);

        if (unipolar)
        {
            s.getProperties().remove ("bipolarArc");
            s.setRange (0.0, 100.0, 0.0);
            s.setDoubleClickReturnValue (true, 0.0);
            s.textFromValueFunction = [] (double val)
            {
                return juce::String (juce::roundToInt (juce::jlimit (0.0, 100.0, val)));
            };
            s.valueFromTextFunction = [] (const juce::String& str)
            {
                return juce::jlimit (0.0, 100.0, str.getDoubleValue());
            };
        }
        else
        {
            s.getProperties().set ("bipolarArc", true);
            s.setRange (-100.0, 100.0, 0.0);
            s.setDoubleClickReturnValue (true, 0.0);
            s.textFromValueFunction = [] (double val)
            {
                const int pct = juce::roundToInt (juce::jlimit (-100.0, 100.0, val));
                return juce::String (pct == 0 ? 0 : pct);
            };
            s.valueFromTextFunction = [] (const juce::String& str)
            {
                return juce::jlimit (-100.0, 100.0, str.getDoubleValue());
            };
        }

        s.updateText();
        s.repaint();
    }

    void syncLfoAmtSliderFromParam (juce::Slider& s, juce::RangedAudioParameter* amtParam, bool unipolar)
    {
        if (amtParam == nullptr)
            return;

        const double norm = juce::jlimit (0.0, 1.0, (double) amtParam->getValue());
        const double target = unipolar ? (norm * 100.0) : ((norm * 2.0 - 1.0) * 100.0);
        if (std::abs (s.getValue() - target) > 0.01)
        {
            s.setValue (target, juce::dontSendNotification);
            s.updateText();
        }
    }

    void drawDiffraktLogo (juce::Graphics& g, float rightX, float y, float h)
    {
        const float fontH = h * 0.92f;
        juce::Font logoFont (juce::FontOptions (fontH, juce::Font::bold));
        g.setFont (logoFont);

        const juce::String leftPart  ("DIFFRA");
        const juce::String rightPart ("T");
        const float leftW  = logoFont.getStringWidthFloat (leftPart);
        const float kW     = fontH * 0.68f;
        const float rightW = logoFont.getStringWidthFloat (rightPart);
        const float totalW = leftW + kW + rightW + 4.0f;
        const float startX = rightX - totalW;

        juce::ColourGradient metal (juce::Colour (0xfff4f7ff), startX, y,
                                    juce::Colour (0xff97a4bc), startX, y + h, false);
        g.setGradientFill (metal);
        g.drawText (leftPart, juce::roundToInt (startX), juce::roundToInt (y),
                    juce::roundToInt (leftW + 4.0f), juce::roundToInt (h), juce::Justification::centredLeft);
        g.drawText (rightPart, juce::roundToInt (startX + leftW + kW + 1.0f), juce::roundToInt (y),
                    juce::roundToInt (rightW + 4.0f), juce::roundToInt (h), juce::Justification::centredLeft);

        const float kx = startX + leftW + 1.5f;
        const float ky = y + h * 0.16f;
        const float kh = h * 0.68f;
        const float kw = kW * 0.78f;

        g.setGradientFill (metal);
        g.fillRoundedRectangle (kx, ky, 3.0f, kh, 1.0f);

        const float cx = kx + kw * 0.35f;
        const float cy = ky + kh * 0.50f;
        g.setColour (juce::Colour (0xff38e8ff).withAlpha (0.28f));
        g.fillEllipse (cx - 9.0f, cy - 9.0f, 18.0f, 18.0f);
        g.setColour (juce::Colour (0xffff4fd8).withAlpha (0.24f));
        g.fillEllipse (cx - 5.0f, cy - 7.0f, 16.0f, 14.0f);

        juce::Path upperLeg;
        upperLeg.startNewSubPath (kx + 2.8f, cy);
        upperLeg.lineTo (kx + kw, ky);
        juce::ColourGradient prismUp (juce::Colour (0xff38e8ff), kx + 3.0f, cy,
                                      juce::Colour (0xffffffff), kx + kw, ky, false);
        g.setGradientFill (prismUp);
        g.strokePath (upperLeg, juce::PathStrokeType (2.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        juce::Path lowerLeg;
        lowerLeg.startNewSubPath (kx + 2.8f, cy);
        lowerLeg.lineTo (kx + kw, ky + kh);
        juce::ColourGradient prismDown (juce::Colour (0xffff4fd8), kx + 3.0f, cy,
                                        juce::Colour (0xffc9d6f0), kx + kw, ky + kh, false);
        g.setGradientFill (prismDown);
        g.strokePath (lowerLeg, juce::PathStrokeType (2.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
}

MiSinteEditor::MiSinteEditor (MiSinteProcessor& p)
    : AudioProcessorEditor (&p), proc (p),
      noiseScopeDisplay (p.getNoiseScopeBuffer()),
      samplerDisplay (p.apvts,
                      p.getSamplerPlayheadPtr(),
                      p.getSamplerActiveSlicePtr(),
                      &p.getSamplerSliceSlot(),
                      [this] { return proc.getSamplerData(); },
                      [this] (const juce::File& f) { loadSamplerFile (f); },
                      [this] (const SliceTable& t, bool syncCount) { proc.publishSamplerSlices (t, syncCount); },
                      [this]
                      {
                          int cnt = 16;
                          if (auto* r = proc.apvts.getRawParameterValue ("smp_sl_count"))
                              cnt = juce::jlimit (SliceTable::kMinSlices, SliceTable::kMaxSlices,
                                                  juce::roundToInt (r->load (std::memory_order_relaxed)));
                          proc.rebuildSamplerSlices (cnt);
                      }),
      smpBig (p.apvts,
              p.getSamplerPlayheadPtr(),
              p.getSamplerActiveSlicePtr(),
              &p.getSamplerSliceSlot(),
              [this] { return proc.getSamplerData(); },
              [this] (const juce::File& f) { loadSamplerFile (f); },
              [this] (const SliceTable& t, bool syncCount) { proc.publishSamplerSlices (t, syncCount); },
              [this]
              {
                  int cnt = 16;
                  if (auto* r = proc.apvts.getRawParameterValue ("smp_sl_count"))
                      cnt = juce::jlimit (SliceTable::kMinSlices, SliceTable::kMaxSlices,
                                          juce::roundToInt (r->load (std::memory_order_relaxed)));
                  proc.rebuildSamplerSlices (cnt);
              },
              [this] { closeSamplerEditor(); }),
      multiPanel (p),
      granDisplay (p.apvts,
                   [this] (int l) { return proc.getGranularData (l); },
                   [this] (int l) -> const granular::GranularDisplayState& { return proc.getGranularDisplay (l); },
                   [this] (int l, const juce::File& f) { loadGranularFile (l, f); }),
      fmAlgoPanel (p.apvts, [this] (int opIdx) { selectFmOperator (opIdx); }),
      fmOperatorsPanel (p.apvts, [this] (int opIdx) { selectFmOperator (opIdx); }),
      spDisplay (p.apvts),
      spBig (p, [this] { return activeLayer; }, [this] { closeSpectralEditor(); }),
      frkDisplay (p.apvts),
      frkBig (p.apvts,
              [this] { return activeLayer; },
              [this] (int l) { return &proc.getFrakmentsStore (l); },
              [this] { chooseFrakmentsFile(); },
              [this] { closeFrakmentsEditor(); }),
      kldDisplay (p.apvts),
      kldBig (p.apvts,
              [this] { return activeLayer; },
              [this] (int l) { return &proc.getKloudsStore (l); },
              [this] { chooseKloudsFile(); },
              [this] { closeKloudsEditor(); }),
      waveDisplay (p.apvts,
                   [this] (int layer) -> const WtDisplayState& { return proc.getWtDisplay (layer); },
                   [this] (int layer) { return proc.getWavetable (layer); },
                   [this] (int layer, const juce::File& f) { loadWavetableFile (layer, f); }),
      filterDisplay (p.apvts, p.getFilterDisplays()),
      ampAdsrDisplay (p.apvts),
      filterAdsrDisplay (p.apvts),
      effectsPage (p.apvts, p.getEffectChain()),
      msegPage (p.apvts, p.getMsegEngine()),
      arpsPage (p.apvts, p.getArpSystem()),
      keyboardBar (p.getKeyboardState())
{
    setLookAndFeel (&lookAndFeel);
    for (int l = 0; l < diffrakt::kNumLayers; ++l)
        for (int o = 0; o < diffrakt::kNumOscKinds; ++o)
            allOnRaws[(size_t) l][(size_t) o] = proc.apvts.getRawParameterValue (diffrakt::unitPrefix (l, o) + "on");

    noiseTypeParam = proc.apvts.getParameter ("noise_type");
    noiseTypeRaw   = proc.apvts.getRawParameterValue ("noise_type");
    noiseOnRaw     = proc.apvts.getRawParameterValue ("noise_on");
    smpOnRaw       = proc.apvts.getRawParameterValue ("smp_on");
    smpWarpRaw     = proc.apvts.getRawParameterValue ("smp_warp");
    smpWarpModeRaw = proc.apvts.getRawParameterValue ("smp_wmode");
    smpSlicerRaw   = proc.apvts.getRawParameterValue ("smp_slicer");
    smpMultiRaw    = proc.apvts.getRawParameterValue ("smp_multi");
    smpSlModeRaw   = proc.apvts.getRawParameterValue ("smp_sl_mode");
    smpSlChokeRaw  = proc.apvts.getRawParameterValue ("smp_sl_choke");

    // --- Cabecera DIFFRAKT ---
    for (auto* b : { &layerABtn, &layerBBtn, &saveBtn, &initBtn, &undoBtn, &redoBtn,
                     &prevPresetBtn, &nextPresetBtn, &settingsBtn })
        addAndMakeVisible (*b);

    layerABtn.setClickingTogglesState (false);
    layerBBtn.setClickingTogglesState (false);
    layerABtn.onClick = [this] { selectLayer (0); };
    layerBBtn.onClick = [this] { selectLayer (1); };

    saveBtn.onClick = [this]
    {
        juce::AlertWindow::showMessageBoxAsync (
            juce::MessageBoxIconType::InfoIcon, "DIFFRAKT Presets",
            "The preset browser with categories arrives in Phase 4.");
    };
    initBtn.onClick = [this]
    {
        proc.initPatch();
        rebindActiveUnit();
        repaint();
    };
    undoBtn.onClick = [this] { proc.undoManager.undo(); repaint(); };
    redoBtn.onClick = [this] { proc.undoManager.redo(); repaint(); };
    settingsBtn.onClick = [this] { showPage (currentPage == 6 ? 0 : 6); };

    // --- Pestanas principales + Slider global OUTPUT ---
    for (auto* b : { &pageOscBtn, &pageLfoBtn, &pageFxBtn, &pageMsegBtn, &pageMatrixBtn, &pageArpBtn })
    {
        b->setOnColour (kBlue, juce::Colours::white);
        addAndMakeVisible (*b);
    }
    pageOscBtn.onClick    = [this] { showPage (0); };
    pageLfoBtn.onClick    = [this] { showPage (1); };
    pageFxBtn.onClick     = [this] { showPage (2); };
    pageMsegBtn.onClick   = [this] { showPage (3); };
    pageMatrixBtn.onClick = [this] { showPage (4); };
    pageArpBtn.onClick    = [this] { showPage (5); };

    outputVolSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    outputVolSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    outputVolSlider.setColour (juce::Slider::trackColourId, kPink);
    addAndMakeVisible (outputVolSlider);
    outputVolAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, "volume", outputVolSlider);

    // --- Panel ROUTING (9 Effects + 4 ARPs por unidad) ---
    routingFxLabel.setText ("EFFECTS", juce::dontSendNotification);
    routingFxLabel.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
    routingFxLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.62f));
    routingFxLabel.setJustificationType (juce::Justification::centredLeft);
    addToPage (0, routingFxLabel);

    static const juce::Colour kInitFxColours[10] = {
        juce::Colour (0xfff08a5d), // 0: DST
        juce::Colour (0xff3fd0d4), // 1: EQ
        juce::Colour (0xff8be04e), // 2: CHR
        juce::Colour (0xffe0679f), // 3: PHS
        juce::Colour (0xffe9b44c), // 4: FLG
        juce::Colour (0xffb48cff), // 5: RNG (Violeta)
        juce::Colour (0xff3fd0d4), // 6: DLY
        juce::Colour (0xff8be04e), // 7: REV
        juce::Colour (0xffe9b44c), // 8: CMP
        juce::Colour (0xffff5c6c)  // 9: STU
    };

    for (int i = 0; i < 10; ++i)
    {
        const auto fxCol = kInitFxColours[i];
        const auto fxTxt = fxCol.getPerceivedBrightness() > 0.55f ? juce::Colour (0xff0c0e14) : juce::Colours::white;
        routeFxBtn[i].setOnColour (fxCol, fxTxt);
        addToPage (0, routeFxBtn[i]);

        routeFxBtn[i].setClickingTogglesState (false);   // el encendido se decide en clickRouteFx
        routeFxBtn[i].onClick = [this, i] { clickRouteFx (i); };

        routeFxMix[i].setSliderStyle (juce::Slider::RotaryVerticalDrag);
        routeFxMix[i].setTextBoxStyle (juce::Slider::TextBoxBelow, false, 56, 16);
        routeFxMix[i].setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        routeFxMix[i].setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.85f));
        routeFxMix[i].setColour (juce::Slider::rotarySliderFillColourId, fxCol);
        routeFxMix[i].setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
        routeFxMix[i].setColour (juce::Slider::thumbColourId, fxCol.brighter (0.5f));
        addToPage (0, routeFxMix[i]);
    }

    routeFxMixLabel.setJustificationType (juce::Justification::centred);
    addToPage (0, routeFxMixLabel);

    routingArpLabel.setText ("ARPs", juce::dontSendNotification);
    routingArpLabel.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
    routingArpLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.62f));
    routingArpLabel.setJustificationType (juce::Justification::centredLeft);
    addToPage (0, routingArpLabel);

    for (int i = 0; i < 4; ++i)
    {
        const auto arpCol = arp_core::arpColour (i);
        const auto arpTxt = arpCol.getPerceivedBrightness() > 0.55f ? juce::Colour (0xff0c0e14) : juce::Colours::white;
        routeArpBtn[i].setOnColour (arpCol, arpTxt);
        routeArpBtn[i].setClickingTogglesState (false);   // seleccion exclusiva en clickRouteArp
        routeArpBtn[i].onClick = [this, i] { clickRouteArp (i); };
        addToPage (0, routeArpBtn[i]);
    }

    // --- Selector de generadores + LEDs ON/OFF ---
    for (int k = 0; k < diffrakt::kNumOscKinds; ++k)
        addToPage (0, oscLedBtn[k]);

    for (auto* b : { &oscVaBtn, &oscWtBtn, &oscFmBtn, &oscGraBtn, &oscSpBtn, &oscFrkBtn, &oscKldBtn, &oscNsBtn })
        addToPage (0, *b);

    oscVaBtn.onClick  = [this] { selectOscKind (0); };
    oscWtBtn.onClick  = [this] { selectOscKind (1); };
    oscFmBtn.onClick  = [this] { selectOscKind (2); };
    oscGraBtn.onClick = [this] { selectOscKind (3); };
    oscSpBtn.onClick  = [this] { selectOscKind (diffrakt::OscSP); };
    oscFrkBtn.onClick = [this] { selectOscKind (diffrakt::OscFRK); };
    oscKldBtn.onClick = [this] { selectOscKind (diffrakt::OscKLD); };
    oscNsBtn.onClick  = [this] { selectOscKind (kTabNs); };

    // --- Sub-conmutador N/S: NOISE / SAMPLER ---
    addToPage (0, nsNoiseLedBtn);
    addToPage (0, nsSmpLedBtn);
    noiseOnAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "noise_on", nsNoiseLedBtn);
    smpOnAttach   = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "smp_on",   nsSmpLedBtn);

    addToPage (0, nsNoiseBtn);
    addToPage (0, nsSmpBtn);
    nsNoiseBtn.onClick = [this] { selectNsSubTab (0); };
    nsSmpBtn.onClick   = [this] { selectNsSubTab (1); };

    addToPage (0, noiseScopeDisplay);
    noiseScopeFreezeBtn.setTooltip ("Congelar / reanudar osciloscopio (0% CPU pausado)");
    noiseScopeFreezeBtn.onClick = [this]
    {
        noiseScopeDisplay.setFrozen (! noiseScopeFreezeBtn.getToggleState());
    };
    addToPage (0, noiseScopeFreezeBtn);

    for (int i = 0; i < 6; ++i)
    {
        addToPage (0, noiseTypeBtn[i]);
        noiseTypeBtn[i].onClick = [this, i]
        {
            if (noiseTypeParam != nullptr)
            {
                noiseTypeParam->beginChangeGesture();
                noiseTypeParam->setValueNotifyingHost (noiseTypeParam->convertTo0to1 ((float) i));
                noiseTypeParam->endChangeGesture();
            }
        };
    }

    setupKnob (noiseLp,    "LOWPASS",  "noise_lp",    KnobFormat::Percent, kAmber);
    setupKnob (noiseHp,    "HIGHPASS", "noise_hp",    KnobFormat::Percent, kAmber);
    setupKnob (noiseWidth, "WIDTH",    "noise_width", KnobFormat::Percent, kAmber);
    setupKnob (noiseRate,  "RATE",     "noise_rate",  KnobFormat::Percent, kOrange);

    for (auto* nk : { &noiseLp, &noiseHp, &noiseWidth, &noiseRate })
    {
        nk->accent = kAmber;
        nk->label.setColour (juce::Label::textColourId, kAmber);
        nk->slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        nk->slider.setVelocityBasedMode (false);
        nk->slider.setMouseDragSensitivity (260);
        nk->slider.setScrollWheelEnabled (true);
        nk->slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white);
        nk->slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        nk->slider.setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        nk->slider.setLookAndFeel (&noiseValueLAF);
        nk->slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 90, 22);
        nk->slider.setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    }

    addToPage (0, samplerDisplay);
    setupKnob (smpStart,    "START",    "smp_start",    KnobFormat::Percent, kGreen);
    setupKnob (smpFormants, "FORMANTS", "smp_formants", KnobFormat::Percent, kCyan);
    smpWarpBtn.setClickingTogglesState (true);
    addToPage (0, smpWarpBtn);
    smpWarpAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "smp_warp", smpWarpBtn);

    fillCombo (proc.apvts, smpWarpModeBox, "smp_wmode");
    addToPage (0, smpWarpModeBox);
    smpWarpModeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "smp_wmode", smpWarpModeBox);

    smpSyncBtn.setClickingTogglesState (true);
    addToPage (0, smpSyncBtn);
    smpSyncAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "smp_sync", smpSyncBtn);

    smpWarpInfoLabel.setJustificationType (juce::Justification::topLeft);
    smpWarpInfoLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.72f));
    smpWarpInfoLabel.setBorderSize (juce::BorderSize<int> (0));
    smpWarpInfoLabel.setInterceptsMouseClicks (false, false);
    addToPage (0, smpWarpInfoLabel);

    smpSlicerBtn.setClickingTogglesState (true);
    addToPage (0, smpSlicerBtn);
    smpSlicerAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "smp_slicer", smpSlicerBtn);

    smpSlChokeBtn.setClickingTogglesState (true);
    addToPage (0, smpSlChokeBtn);
    smpSlChokeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "smp_sl_choke", smpSlChokeBtn);

    fillCombo (proc.apvts, smpSlModeBox, "smp_sl_mode");
    addToPage (0, smpSlModeBox);
    smpSlModeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "smp_sl_mode", smpSlModeBox);

    smpSlResetBtn.setTooltip ("Auto-detect slices from transients");
    smpSlResetBtn.onClick = [this]
    {
        int cnt = 16;
        if (auto* r = proc.apvts.getRawParameterValue ("smp_sl_count"))
            cnt = juce::jlimit (SliceTable::kMinSlices, SliceTable::kMaxSlices,
                                juce::roundToInt (r->load (std::memory_order_relaxed)));
        proc.rebuildSamplerSlices (cnt);
    };
    addToPage (0, smpSlResetBtn);

    smpExpandBtn.setClickingTogglesState (false);
    smpExpandBtn.setTooltip ("Edit: Sampler / Slicer editor or Multisample zones");
    smpExpandBtn.onClick = [this]
    {
        if (cachedSmpMulti)
            multiOpenBtn.triggerClick();
        else
            openSamplerEditor();
    };
    addToPage (0, smpExpandBtn);
    addChildComponent (smpBig);

    multiOpenBtn.setTooltip ("Open Multisample window");
    multiOpenBtn.onClick = [this]
    {
        multiPanel.setVisible (true);
        multiPanel.toFront (true);
    };
    addToPage (0, multiOpenBtn);
    addChildComponent (multiPanel);

    // Menu unico de modos del Sampler (usa los parametros existentes)
    smpModeBox.addItem ("Sampler", 1);
    smpModeBox.addItem ("Slicer - Sync", 2);
    smpModeBox.addItem ("Slicer - Keys", 3);
    smpModeBox.addItem ("Multisample", 4);
    smpModeBox.onChange = [this]
    {
        const int id = smpModeBox.getSelectedId();
        if (id == 0)
            return;
        auto set = [this] (const char* paramID, float value)
        {
            if (auto* p = proc.apvts.getParameter (paramID))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->convertTo0to1 (value));
                p->endChangeGesture();
            }
        };
        set ("smp_multi", id == 4 ? 1.0f : 0.0f);
        set ("smp_slicer", (id == 2 || id == 3) ? 1.0f : 0.0f);
        if (id == 2 || id == 3)
            set ("smp_sl_mode", id == 3 ? 1.0f : 0.0f);
        if (id == 4 && proc.getMultisample() == nullptr)
            multiOpenBtn.triggerClick();
    };
    addToPage (0, smpModeBox);

    smpMultiInfoLabel.setJustificationType (juce::Justification::centred);
    smpMultiInfoLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.8f));
    smpMultiInfoLabel.setColour (juce::Label::outlineColourId, juce::Colours::white.withAlpha (0.15f));
    addToPage (0, smpMultiInfoLabel);

    smpSlHintLabel.setText ("2x: ADD | R: DEL", juce::dontSendNotification);
    smpSlHintLabel.setJustificationType (juce::Justification::centred);
    smpSlHintLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.48f));
    smpSlHintLabel.setBorderSize (juce::BorderSize<int> (0));
    smpSlHintLabel.setInterceptsMouseClicks (false, false);
    addToPage (0, smpSlHintLabel);

    setupKnob (smpSlBase, "BASE", "smp_sl_base", KnobFormat::Discrete, kCyan);
    smpSlBase.slider.textFromValueFunction = [] (double val)
    {
        return slicer::noteNameFromMidi (juce::jlimit (0, 108, juce::roundToInt (val)));
    };
    smpSlBase.slider.valueFromTextFunction = [] (const juce::String& str)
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
    smpSlBase.slider.updateText();

    setupKnob (smpSlCount, "SLICES", "smp_sl_count", KnobFormat::Discrete, kAmber);

    setupKnob (smpSlDecay, "DECAY", "smp_sl_decay", KnobFormat::Percent, kGreen);
    smpSlDecay.slider.textFromValueFunction = [&s = smpSlDecay.slider] (double val)
    {
        if (val >= 0.995)
            return juce::String ("FULL");
        const int pct = juce::roundToInt (juce::jlimit (0.0, 1.0, s.valueToProportionOfLength (val)) * 100.0);
        return juce::String (juce::jlimit (0, 99, pct));
    };
    smpSlDecay.slider.valueFromTextFunction = [&s = smpSlDecay.slider] (const juce::String& str)
    {
        const auto t = str.trim().toUpperCase();
        if (t == "FULL" || t == "100")
            return 1.0;
        const double pct = juce::jlimit (0.0, 100.0, t.getDoubleValue());
        return s.proportionOfLengthToValue (pct / 100.0);
    };
    smpSlDecay.slider.updateText();

    // --- Motor GRANULAR ---
    addToPage (0, granDisplay);

    const auto defGra = diffrakt::unitPrefix (0, diffrakt::OscGRA);
    setupKnob (granPos,     "POSITION", defGra + "pos",    KnobFormat::Percent, kPink);
    setupKnob (granScan,    "SCAN",     defGra + "scan",   KnobFormat::Bipolar, kPink);
    setupKnob (granSize,    "SIZE",     defGra + "size",   KnobFormat::Percent, kPink);
    setupKnob (granDens,    "DENSITY",  defGra + "dens",   KnobFormat::GrainCount, kPink);
    setupKnob (granJitter,  "JITTER",   defGra + "jitter", KnobFormat::Percent, kPink);
    setupKnob (granSpray,   "SPRAY",    defGra + "spray",  KnobFormat::Percent, kPink);
    setupKnob (granPSpray,  "P.SPRAY",  defGra + "pspray", KnobFormat::Percent, kPink);
    setupKnob (granReverse, "REVERSE",  defGra + "rev",    KnobFormat::Percent, kPink);
    setupKnob (granSpread,  "SPREAD",   defGra + "spread", KnobFormat::Percent, kPink);
    setupKnob (granGain,    "GAIN",     defGra + "gain",   KnobFormat::Decibels, kPink);

    fillCombo (proc.apvts, granShapeBox, defGra + "shape");
    fillCombo (proc.apvts, granDivBox,   defGra + "div");
    fillCombo (proc.apvts, granQuantBox, defGra + "pquant");
    fillCombo (proc.apvts, granModeBox,  defGra + "mode");
    fillCombo (proc.apvts, granLinkBox,  defGra + "link");
    addToPage (0, granShapeBox);
    addToPage (0, granDivBox);
    addToPage (0, granQuantBox);
    addToPage (0, granModeBox);
    addToPage (0, granLinkBox);

    const std::pair<juce::Label*, const char*> graCaps[] =
    {
        { &granShapeCap, "SHAPE" }, { &granModeCap, "PLAY MODE" }, { &granLinkCap, "SCAN LINK" },
        { &granQuantCap, "PITCH QUANTIZE" }, { &granDivCap, "DIV" }
    };
    for (const auto& c : graCaps)
    {
        c.first->setText (c.second, juce::dontSendNotification);
        c.first->setFont (juce::Font (juce::FontOptions (9.0f, juce::Font::bold)));
        c.first->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.55f));
        c.first->setJustificationType (juce::Justification::bottomLeft);
        c.first->setBorderSize (juce::BorderSize<int> (0));
        c.first->setInterceptsMouseClicks (false, false);
        addToPage (0, *c.first);
    }

    granInfoLabel.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
    granInfoLabel.setColour (juce::Label::textColourId, kPink.withAlpha (0.85f));
    granInfoLabel.setJustificationType (juce::Justification::centredLeft);
    granInfoLabel.setBorderSize (juce::BorderSize<int> (0));
    granInfoLabel.setInterceptsMouseClicks (false, false);
    addToPage (0, granInfoLabel);

    granAutoBtn.setButtonText ("AUTO");
    granAutoBtn.setTooltip ("Clean natural playback: SCAN 1x linked to pitch, no randomness, integer grain overlap");
    granAutoBtn.onClick = [this] { applyGranularNatural(); };
    addToPage (0, granAutoBtn);

    granSyncBtn.setClickingTogglesState (true);
    granKeyBtn.setClickingTogglesState (true);
    addToPage (0, granSyncBtn);
    addToPage (0, granKeyBtn);

    granLoadBtn.setButtonText ("LOAD");
    granLoadBtn.onClick = [this] { chooseGranularFile(); };
    addToPage (0, granLoadBtn);

    // --- Motor FM ---
    addToPage (0, fmAlgoPanel);
    addToPage (0, fmOperatorsPanel);
    addToPage (0, fmSubOpsBtn);
    addToPage (0, fmSubTuneBtn);
    fmSubOpsBtn.onClick  = [this] { selectFmSubTab (0); };
    fmSubTuneBtn.onClick = [this] { selectFmSubTab (1); };

    // --- Oscilador ESPECTRAL ---
    addToPage (0, spDisplay);
    spDisplay.onAudioFile = [this] (const juce::File& f)
    {
        if (proc.loadSpectralFile (activeLayer, f))
            spDisplay.setAnalysis (proc.getSpectralData (activeLayer));
    };
    addToPage (0, spABtn);
    addToPage (0, spBBtn);
    addToPage (0, spRndBtn);
    spAudioBtn.setClickingTogglesState (true);
    spAudioBtn.onClick = [this]
    {
        if (spAudioBtn.getToggleState() && ! proc.getSpectrumStore (activeLayer).hasAudio())
            chooseSpectralFile();
    };
    addToPage (0, spAudioBtn);
    addToPage (0, spPresetBox);

    for (int i = 0; i < spectral::kNumPresets; ++i)
        spPresetBox.addItem (spectral::presetNames()[i], i + 1);
    spPresetBox.addItem ("Load audio file...", 100);
    spPresetBox.setTextWhenNothingSelected ("PRESET");
    auto selectSpSlot = [this] (int slot)
    {
        spEditSlot = slot;
        spDisplay.setEditSlot (slot);
        spABtn.setToggleState (slot == 0, juce::dontSendNotification);
        spBBtn.setToggleState (slot == 1, juce::dontSendNotification);
    };
    spABtn.onClick = [selectSpSlot] { selectSpSlot (0); };
    spBBtn.onClick = [selectSpSlot] { selectSpSlot (1); };
    spABtn.setToggleState (true, juce::dontSendNotification);

    spPresetBox.onChange = [this]
    {
        const int id = spPresetBox.getSelectedId();
        if (id == 100)
        {
            spPresetBox.setSelectedId (0, juce::dontSendNotification);
            chooseSpectralFile();
        }
        else if (id > 0)
        {
            proc.getSpectrumStore (activeLayer).setPreset (spEditSlot, id - 1);
            spPresetBox.setSelectedId (0, juce::dontSendNotification);
        }
    };
    spRndBtn.onClick = [this]
    {
        proc.getSpectrumStore (activeLayer).randomize (spEditSlot, (uint32_t) juce::Time::getMillisecondCounter());
    };

    const auto defSp = diffrakt::unitPrefix (0, diffrakt::OscSP);
    const juce::Colour kSp = diffrakt::oscAccent (diffrakt::OscSP);
    addToPage (0, spModeBox);
    addToPage (0, spFTypeBox);
    addToPage (0, spLoadBtn);
    spLoadBtn.setButtonText ("LOAD");
    addToPage (0, spLoopBtn);
    addToPage (0, spExpandBtn);
    spLoopBtn.setClickingTogglesState (true);
    spExpandBtn.onClick = [this] { openSpectralEditor(); };
    spDisplay.onExpand  = [this] { openSpectralEditor(); };
    addChildComponent (spBig);
    fillCombo (proc.apvts, spModeBox,  defSp + "sp_mode");
    fillCombo (proc.apvts, spFTypeBox, defSp + "sp_ftype");
    spModeBox.onChange = [this] { updateOscVisibility(); };
    spLoadBtn.onClick  = [this] { chooseSpectralFile(); };
    setupKnob (spRPos,   "POSITION",  defSp + "sp_rpos",   KnobFormat::Percent, kSp);
    setupKnob (spRSpeed, "SPEED",     defSp + "sp_rspeed", KnobFormat::Bipolar, kSp);
    setupKnob (spRCoh,   "COHERENCE", defSp + "sp_rcoh",   KnobFormat::Percent, kSp);
    setupKnob (spRTilt,  "TILT",      defSp + "sp_rtilt",  KnobFormat::Bipolar, kSp);
    setupKnob (spRBlur,  "BLUR",      defSp + "sp_rblur",  KnobFormat::Percent, kSp);
    setupKnob (spRShift, "SHIFT",     defSp + "sp_rshift", KnobFormat::Bipolar, kSp);
    setupKnob (spFCut,   "CUTOFF",    defSp + "sp_fcut",   KnobFormat::Percent, kSp);
    setupKnob (spFWid,   "F.WIDTH",   defSp + "sp_fwid",   KnobFormat::Percent, kSp);
    setupKnob (spGain,   "GAIN",      defSp + "sp_rgain",  KnobFormat::Decibels, kSp);
    setupKnob (spStereo, "STEREO",    defSp + "sp_width",  KnobFormat::Percent, kSp);
    setupKnob (spScan,    "SCAN",    defSp + "sp_scan",  KnobFormat::Percent, kSp);
    setupKnob (spMorph,   "MORPH",   defSp + "sp_morph", KnobFormat::Percent, kSp);
    setupKnob (spTilt,    "TILT",    defSp + "sp_tilt",  KnobFormat::Bipolar, kSp);
    setupKnob (spFormPos, "FORMANT", defSp + "sp_fpos",  KnobFormat::Percent, kSp);
    setupKnob (spFormAmt, "FORM AMT", defSp + "sp_famt", KnobFormat::Percent, kSp);
    setupKnob (spComb,    "COMB",    defSp + "sp_comb",  KnobFormat::Bipolar, kSp);
    setupKnob (spBlur,    "BLUR",    defSp + "sp_blur",  KnobFormat::Percent, kSp);
    setupKnob (spShift,   "SHIFT",   defSp + "sp_shift", KnobFormat::Bipolar, kSp);
    setupKnob (spPhase,   "PHASE",   defSp + "sp_phase", KnobFormat::Percent, kSp);

    // --- Oscilador FRAKMENTS ---
    addToPage (0, frkDisplay);
    frkDisplay.onAudioFile = [this] (const juce::File& f)
    {
        if (proc.loadFrakmentsFile (activeLayer, f))
        {
            frkDisplay.setStore (&proc.getFrakmentsStore (activeLayer), diffrakt::unitPrefix (activeLayer, diffrakt::OscFRK), false);
            syncFrkNodeKnobs();
            repaint();
        }
    };
    frkDisplay.onSelectionChanged = [this] { syncFrkNodeKnobs(); };
    frkDisplay.onExpand           = [this] { openFrakmentsEditor(); };

    addChildComponent (frkBig);
    frkBig.setAudioDropCallback ([this] (const juce::File& f)
    {
        if (proc.loadFrakmentsFile (activeLayer, f))
        {
            frkDisplay.setStore (&proc.getFrakmentsStore (activeLayer), diffrakt::unitPrefix (activeLayer, diffrakt::OscFRK), false);
            frkBig.refresh();
            syncFrkNodeKnobs();
            repaint();
        }
    });
    frkBig.onNodeEditedFromBig = [this] { syncFrkNodeKnobs(); };

    addToPage (0, frkLoadBtn);
    addToPage (0, frkAutoBtn);
    addToPage (0, frkRndBtn);
    addToPage (0, frkExpandBtn);

    frkLoadBtn.onClick   = [this] { chooseFrakmentsFile(); };
    frkAutoBtn.onClick   = [this] { proc.getFrakmentsStore (activeLayer).autoPopulateFour(); syncFrkNodeKnobs(); };
    frkRndBtn.onClick    = [this] { proc.getFrakmentsStore (activeLayer).randomizeTimeline ((uint32_t) juce::Time::getMillisecondCounter()); syncFrkNodeKnobs(); };
    frkExpandBtn.onClick = [this] { openFrakmentsEditor(); };

    frkGrainLabel.setJustificationType (juce::Justification::centredRight);
    frkGrainLabel.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
    frkGrainLabel.setColour (juce::Label::textColourId, diffrakt::oscAccent (diffrakt::OscFRK));
    addToPage (0, frkGrainLabel);

    const auto defFrk = diffrakt::unitPrefix (0, diffrakt::OscFRK);
    const juce::Colour kFrk = diffrakt::oscAccent (diffrakt::OscFRK);
    setupKnob (frkPos,      "POS",        defFrk + "frk_pos",      KnobFormat::Percent, kFrk);
    setupKnob (frkStraight, "STRAIGHTEN", defFrk + "frk_straight", KnobFormat::Percent, kCyan);
    setupKnob (frkDetail,   "DETAIL",     defFrk + "frk_detail",   KnobFormat::Percent, kGreen);
    setupKnob (frkNoise,    "NOISE",      defFrk + "frk_noise",    KnobFormat::Percent, kPink);
    setupKnob (frkOrganic,  "ORGANIC",    defFrk + "frk_organic",  KnobFormat::Percent, juce::Colour (0xffb48cff));
    setupKnob (frkSpread,   "SPREAD",     defFrk + "frk_spread",   KnobFormat::Percent, juce::Colour (0xff56b4ff));
    setupKnob (frkFmAmt,    "FM AMT",     defFrk + "frk_fmamt",    KnobFormat::Percent, kOrange);
    setupKnob (frkFmRatio,  "FM RATIO",   defFrk + "frk_fmratio",  KnobFormat::Ratio,   kAmber);

    setupFrkNodeKnob (frkNodeLevel, "LEVEL",   0.0,   1.5, 1.0, false, false, kFrk);
    setupFrkNodeKnob (frkNodePitch, "PITCH", -24.0,  24.0, 0.0, true,  true,  kAmber);
    setupFrkNodeKnob (frkNodePan,   "PAN",    -1.0,   1.0, 0.0, true,  false, juce::Colour (0xff56b4ff), true);
    setupFrkNodeKnob (frkGain,      "GAIN",    0.1,   6.0, 1.0, false, false, kAmber);
    frkGain.slider.setRange (0.1, 6.0, 0.01);
    frkGain.slider.textFromValueFunction = [] (double val) { return juce::String (val, 2) + "x"; };
    frkGain.slider.valueFromTextFunction = [] (const juce::String& str) { return (double) juce::jlimit (0.1f, 6.0f, str.getFloatValue()); };
    frkGain.slider.onValueChange = [this]
    {
        if (frkSyncingKnobs) return;
        auto& store = proc.getFrakmentsStore (activeLayer);
        store.setMasterGain ((float) frkGain.slider.getValue());
        frkDisplay.repaint();
        if (frkBig.isVisible()) frkBig.syncNodeKnobsFromStore();
    };

    // --- Oscilador KLOUDS ---
    addToPage (0, kldDisplay);
    kldDisplay.onAudioFile = [this] (const juce::File& f)
    {
        if (proc.loadKloudsFile (activeLayer, f))
        {
            kldDisplay.setStore (&proc.getKloudsStore (activeLayer), diffrakt::unitPrefix (activeLayer, diffrakt::OscKLD), false);
            syncKldNodeKnobs();
            repaint();
        }
    };
    kldDisplay.onSelectionChanged = [this] { syncKldNodeKnobs(); };
    kldDisplay.onExpand           = [this] { openKloudsEditor(); };

    addChildComponent (kldBig);
    kldBig.setAudioDropCallback ([this] (const juce::File& f)
    {
        if (proc.loadKloudsFile (activeLayer, f))
        {
            kldDisplay.setStore (&proc.getKloudsStore (activeLayer), diffrakt::unitPrefix (activeLayer, diffrakt::OscKLD), false);
            kldBig.setUnitPrefix (diffrakt::unitPrefix (activeLayer, diffrakt::OscKLD));
            syncKldNodeKnobs();
            repaint();
        }
    });
    kldBig.onNodeEditedFromBig = [this] { syncKldNodeKnobs(); };

    addToPage (0, kldLoadBtn);
    addToPage (0, kldSliceMinusBtn);
    addToPage (0, kldSlicePlusBtn);
    addToPage (0, kldAutoBtn);
    addToPage (0, kldExpandBtn);

    kldLoadBtn.onClick       = [this] { chooseKloudsFile(); };
    kldSliceMinusBtn.onClick = [this] { changeKldSliceCount (-2); };
    kldSlicePlusBtn.onClick  = [this] { changeKldSliceCount (+2); };
    kldAutoBtn.onClick       = [this] { proc.getKloudsStore (activeLayer).autoPopulateAllSlices(); syncKldNodeKnobs(); };
    kldExpandBtn.onClick     = [this] { openKloudsEditor(); };

    const auto defKld = diffrakt::unitPrefix (0, diffrakt::OscKLD);
    const juce::Colour kKld = diffrakt::oscAccent (diffrakt::OscKLD);
    kldGrainLabel.setJustificationType (juce::Justification::centredRight);
    kldGrainLabel.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
    kldGrainLabel.setColour (juce::Label::textColourId, kKld);
    addToPage (0, kldGrainLabel);

    setupKnob (kldPos, "POS", defKld + "kld_pos", KnobFormat::Percent, kKld);

    setupKldNodeKnob (kldNodePitch,   "PITCH",  -24.0,  24.0,   0.0, 1.0,  true,  kAmber,
                      [] (double v) { const int st = juce::roundToInt (v); return (st > 0 ? "+" : "") + juce::String (st) + " st"; },
                      [] (const juce::String& s) { return (double) juce::jlimit (-24, 24, s.getIntValue()); });
    setupKldNodeKnob (kldNodeSize,    "SIZE",    15.0, 600.0, 150.0, 1.0,  false, kCyan,
                      [] (double v) { return juce::String (juce::roundToInt (v)) + " ms"; },
                      [] (const juce::String& s) { return (double) juce::jlimit (15, 600, s.getIntValue()); });
    setupKldNodeKnob (kldNodeDensity, "DENSITY",  1.0,  80.0,  22.0, 0.5,  false, juce::Colour (0xff2ee6a6),
                      [] (double v) { return juce::String (v, 1) + " Hz"; },
                      [] (const juce::String& s) { return (double) juce::jlimit (1.0f, 80.0f, s.getFloatValue()); });
    setupKldNodeKnob (kldNodeSpray,   "SPRAY",    0.0,   1.0,  0.20, 0.01, false, kOrange);
    setupKldNodeKnob (kldNodeSpread,  "SPREAD",   0.0,   1.0,  0.45, 0.01, false, juce::Colour (0xff56b4ff));
    setupKldNodeKnob (kldNodeDetail,  "DETAIL",   0.0,   1.0,  1.00, 0.01, false, kGreen);
    setupKldNodeKnob (kldNodeNoise,   "NOISE",    0.0,   1.0,  0.00, 0.01, false, kPink);
    setupKldNodeKnob (kldNodePan,     "PAN",     -1.0,   1.0,  0.00, 0.01, true,  juce::Colour (0xffb48cff),
                      [] (double v)
                      {
                          if (std::abs (v) < 0.015) return juce::String ("C");
                          return (v < 0.0 ? "L" : "R") + juce::String (juce::roundToInt (std::abs (v) * 100.0));
                      },
                      [] (const juce::String& s)
                      {
                          const auto t = s.trim().toUpperCase();
                          if (t == "C" || t == "0") return 0.0;
                          if (t.startsWithChar ('L')) return -juce::jlimit (0.0, 100.0, t.substring (1).getDoubleValue()) / 100.0;
                          if (t.startsWithChar ('R')) return juce::jlimit (0.0, 100.0, t.substring (1).getDoubleValue()) / 100.0;
                          return juce::jlimit (-1.0, 1.0, t.getDoubleValue() / 100.0);
                      });
    setupKldNodeKnob (kldNodeLevel,   "LEVEL",    0.0,   1.5,  1.00, 0.01, false, kKld);

    // --- Oscilador VA / WT ---
    addToPage (0, waveDisplay);

    oscVolLabel.setText ("VOL", juce::dontSendNotification);
    oscVolLabel.setJustificationType (juce::Justification::centredLeft);
    oscVolLabel.setMinimumHorizontalScale (1.0f);
    oscVolLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
    oscVolLabel.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
    addToPage (0, oscVolLabel);

    oscVolSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    oscVolSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    oscVolSlider.setColour (juce::Slider::trackColourId, kOrange);
    oscVolSlider.getProperties().set ("orbSlider", true);
    oscVolSlider.setPopupDisplayEnabled (true, false, this);   // valor solo al hacer clic o arrastrar
    addToPage (0, oscVolSlider);

    oscPanSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    oscPanSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    oscPanSlider.setColour (juce::Slider::trackColourId, kOrange);
    oscPanSlider.getProperties().set ("orbSlider", true);
    oscPanSlider.setPopupDisplayEnabled (true, false, this);
    setColour (juce::BubbleComponent::backgroundColourId, juce::Colour (0xff15171c));
    setColour (juce::BubbleComponent::outlineColourId,    juce::Colour (0xff3a3e48));
    setColour (juce::TooltipWindow::textColourId,         juce::Colours::white);
    addToPage (0, oscPanSlider);

    oscPanLabel.setText ("PAN", juce::dontSendNotification);
    oscPanLeftLabel.setText ("L", juce::dontSendNotification);
    oscPanRightLabel.setText ("R", juce::dontSendNotification);
    for (auto* l : { &oscPanLabel, &oscPanLeftLabel, &oscPanRightLabel })
    {
        l->setJustificationType (juce::Justification::centred);
        l->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addToPage (0, *l);
    }

    syncBtn.setClickingTogglesState (true);
    resetBtn.setClickingTogglesState (true);
    addToPage (0, syncBtn);
    addToPage (0, resetBtn);

    const auto defP = diffrakt::unitPrefix (0, 0);
    setupKnob (pulseWidth, "PW",    defP + "pw",       KnobFormat::Percent, kOrange);
    setupKnob (syncFreq,   "FREQ",  defP + "syncfreq", KnobFormat::Percent, kOrange);
    setupKnob (vaTiltKnob, "TILT",  defP + "uharm",    KnobFormat::Percent, kOrange);

    const auto defWt = diffrakt::unitPrefix (0, 1);
    setupKnob (wtPos,     "POS",    defWt + "wtPos",     KnobFormat::Percent, kCyan);
    setupKnob (wtInterp,  "INTERP", defWt + "wtInterp",  KnobFormat::Percent, kCyan);
    setupKnob (wtWarpAmt, "WARP",   defWt + "wtWarpAmt", KnobFormat::Percent, kCyan);

    wtWarpModeBtn.onClick = [this] { showWarpMenu(); };
    addToPage (0, wtWarpModeBtn);

    wtMorphBtn.onClick = [this]
    {
        if (wtMorphParam != nullptr)
        {
            const int next = (cachedWtMorph == 1) ? 0 : 1;
            wtMorphParam->beginChangeGesture();
            wtMorphParam->setValueNotifyingHost (wtMorphParam->convertTo0to1 (static_cast<float> (next)));
            wtMorphParam->endChangeGesture();
        }
    };
    addToPage (0, wtMorphBtn);

    addToPage (0, wtOneShotBtn);
    wtHqBtn.setClickingTogglesState (true);
    addToPage (0, wtHqBtn);

    octCtrl.setup   (proc.apvts, "OCT",   defP + "oct",   DraggableValueControl::Format::Discrete, kAmber);
    semiCtrl.setup  (proc.apvts, "SEMI",  defP + "semi",  DraggableValueControl::Format::Discrete, kAmber);
    fineCtrl.setup  (proc.apvts, "FINE",  defP + "fine",  DraggableValueControl::Format::Bipolar, kAmber);
    driftCtrl.setup (proc.apvts, "DRIFT", defP + "drift", DraggableValueControl::Format::Percent, kAmber);
    glideCtrl.setup (proc.apvts, "GLIDE", defP + "glide", DraggableValueControl::Format::Percent, kAmber);

    for (auto* c : { &octCtrl, &semiCtrl, &fineCtrl, &driftCtrl, &glideCtrl })
        addToPage (0, *c);

    fillCombo (proc.apvts, unisonModeBox, defP + "umode");
    addToPage (0, unisonModeBox);

    unisonVoicesCtrl.setup (proc.apvts, "VOICES", defP + "unison",  DraggableValueControl::Format::Discrete, kCyan);
    unisonDetuneCtrl.setup (proc.apvts, "DETUNE", defP + "udetune", DraggableValueControl::Format::Percent, kCyan);
    unisonSpreadCtrl.setup (proc.apvts, "SPREAD", defP + "ustereo", DraggableValueControl::Format::Percent, kCyan);
    harmTiltCtrl.setup     (proc.apvts, "TILT",   defP + "uharm",   DraggableValueControl::Format::Percent, kCyan);

    for (auto* c : { &unisonVoicesCtrl, &unisonDetuneCtrl, &unisonSpreadCtrl, &harmTiltCtrl })
        addToPage (0, *c);

    captureBtn.setButtonText ("CAPTURE");
    captureBtn.setColour (juce::TextButton::buttonOnColourId, kOrange);
    captureBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
    captureBtn.onClick = [this]
    {
        if (proc.isChordCaptureArmed())
            proc.cancelChordCapture();
        else
            proc.armChordCapture();
    };
    addToPage (0, captureBtn);

    loadChordBtn.setButtonText ("LOAD");
    loadChordBtn.onClick = [this] { chooseChordFile(); };
    addToPage (0, loadChordBtn);

    chordLabel.setJustificationType (juce::Justification::centredLeft);
    chordLabel.setColour (juce::Label::textColourId, kAmber);
    chordLabel.setMinimumHorizontalScale (0.6f);
    addToPage (0, chordLabel);

    fillCombo (proc.apvts, filterBox, defP + "ftype");
    filterBox.getProperties().set ("borderlessBox", true);
    filterBox.onChange = [this] { updateOscVisibility(); };
    addToPage (0, filterBox);
    addToPage (0, filterDisplay);

    for (auto* b : { &filterSlotABtn, &filterSlotBBtn, &filterRstBtn, &filterToolsBtn })
        addToPage (0, *b);

    filterSlotABtn.onClick = [this]
    {
        filterDisplay.setEditSlot (0);
        filterSlotABtn.setToggleState (true, juce::dontSendNotification);
        filterSlotBBtn.setToggleState (false, juce::dontSendNotification);
    };
    filterSlotBBtn.onClick = [this]
    {
        filterDisplay.setEditSlot (1);
        filterSlotABtn.setToggleState (false, juce::dontSendNotification);
        filterSlotBBtn.setToggleState (true, juce::dontSendNotification);
    };
    filterRstBtn.onClick   = [this] { filterDisplay.resetCurrentSlot(); };
    filterToolsBtn.onClick = [this] { filterDisplay.openToolsMenu(); };

    keyTrackCtrl.setup    (proc.apvts, "KEY TRACK", defP + "keytrack",  DraggableValueControl::Format::Percent,  kOrange);
    filterDriveCtrl.setup (proc.apvts, "DRIVE",     defP + "drive",     DraggableValueControl::Format::Decibels, kOrange);
    filterMorphCtrl.setup (proc.apvts, "MORPH",     defP + "cf_morph",  DraggableValueControl::Format::Percent,  kOrange);
    cutoffCtrl.setup      (proc.apvts, "CUTOFF",    defP + "cutoff",    DraggableValueControl::Format::Percent,  kOrange);
    resoCtrl.setup        (proc.apvts, "RESO",      defP + "resonance", DraggableValueControl::Format::Percent,  kOrange);
    envAmtCtrl.setup      (proc.apvts, "ENV AMT",   defP + "envamt",    DraggableValueControl::Format::Bipolar,  kOrange);

    for (auto* c : { &keyTrackCtrl, &filterDriveCtrl, &filterMorphCtrl, &cutoffCtrl, &resoCtrl, &envAmtCtrl })
        addToPage (0, *c);

    addToPage (0, ampAdsrDisplay);
    addToPage (0, filterAdsrDisplay);

    addToPage (0, softClipBtn);
    softClipAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "softClip", softClipBtn);

    polyLabel.setText ("MAX VOICES", juce::dontSendNotification);
    polyLabel.setJustificationType (juce::Justification::centred);
    polyLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.68f));
    addToPage (0, polyLabel);

    fillCombo (proc.apvts, polyBox, "polyphony");
    addToPage (0, polyBox);
    polyAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "polyphony", polyBox);

    for (int i = 0; i < kNumLfos; ++i)
        setupLfo (lfoUI[i], i);

    addToPage (2, effectsPage);
    addChildComponent (msegPage);
    addChildComponent (arpsPage);

    placeholderLabel.setJustificationType (juce::Justification::centred);
    placeholderLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.68f));
    placeholderLabel.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)));
    addChildComponent (placeholderLabel);

    keyboardBar.pbWheel.onValueChanged = [this] (float v) { proc.queuePitchWheelFromUI (v); };
    keyboardBar.mwWheel.onValueChanged = [this] (float v) { proc.queueModWheelFromUI (v); };
    addAndMakeVisible (keyboardBar);

    rebindActiveUnit();
    showPage (0);

    setResizable (true, true);
    setResizeLimits ((int) (kDesignW * 0.55f), (int) (kDesignH * 0.55f),
                     (int) (kDesignW * 2.0f), (int) (kDesignH * 2.0f));
    getConstrainer()->setFixedAspectRatio ((double) kDesignW / (double) kDesignH);
    setSize ((int) (kDesignW * kStartScale), (int) (kDesignH * kStartScale));

    timerCallback();
    startTimerHz (24);
}

MiSinteEditor::~MiSinteEditor()
{
    setLookAndFeel (nullptr);
}
void MiSinteEditor::setupFrkNodeKnob (Knob& k, const juce::String& text, double minV, double maxV, double defV,
                                      bool bipolar, bool isPitch, juce::Colour accent, bool isPan)
{
    k.accent = accent;
    k.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
    k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 16);
    k.slider.setRange (minV, maxV, isPitch ? 1.0 : 0.01);
    k.slider.setValue (defV, juce::dontSendNotification);
    k.slider.setDoubleClickReturnValue (true, defV);
    k.slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
    k.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
    k.slider.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
    k.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    k.slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.85f));
    if (bipolar)
        k.slider.getProperties().set ("bipolarArc", true);

    if (isPitch)
    {
        k.slider.textFromValueFunction = [] (double val)
        {
            const int st = juce::roundToInt (val);
            return (st > 0 ? "+" : "") + juce::String (st) + " st";
        };
        k.slider.valueFromTextFunction = [] (const juce::String& str)
        {
            return (double) juce::jlimit (-24, 24, str.getIntValue());
        };
    }
    else if (isPan)
    {
        k.slider.textFromValueFunction = [] (double val)
        {
            if (std::abs (val) < 0.015)
                return juce::String ("C");
            const int pct = juce::roundToInt (std::abs (val) * 100.0);
            return (val < 0.0 ? "L" : "R") + juce::String (pct);
        };
        k.slider.valueFromTextFunction = [] (const juce::String& str)
        {
            const auto t = str.trim().toUpperCase();
            if (t == "C" || t == "0")
                return 0.0;
            if (t.startsWithChar ('L'))
                return -juce::jlimit (0.0, 100.0, t.substring (1).getDoubleValue()) / 100.0;
            if (t.startsWithChar ('R'))
                return juce::jlimit (0.0, 100.0, t.substring (1).getDoubleValue()) / 100.0;
            return juce::jlimit (-1.0, 1.0, t.getDoubleValue() / 100.0);
        };
    }
    else
    {
        k.slider.textFromValueFunction = [&s = k.slider] (double val)
        {
            return juce::String (juce::roundToInt (s.valueToProportionOfLength (val) * 100.0));
        };
        k.slider.valueFromTextFunction = [&s = k.slider] (const juce::String& str)
        {
            return s.proportionOfLengthToValue (juce::jlimit (0.0, 100.0, str.getDoubleValue()) / 100.0);
        };
    }

    k.slider.onValueChange = [this] { pushFrkNodeKnobs(); };
    addToPage (0, k.slider);

    k.label.setText (text, juce::dontSendNotification);
    k.label.setJustificationType (juce::Justification::centred);
    k.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.74f));
    addToPage (0, k.label);
}

void MiSinteEditor::syncFrkNodeKnobs()
{
    auto& store = proc.getFrakmentsStore (activeLayer);
    frkSyncingKnobs = true;
    frkGain.slider.setValue (store.getMasterGain(), juce::dontSendNotification);
    if (const auto* n = store.getSelectedNode())
    {
        frkNodeLevel.slider.setValue (n->level,      juce::dontSendNotification);
        frkNodePitch.slider.setValue (n->pitchSemis, juce::dontSendNotification);
        frkNodePan.slider.setValue   (n->pan,        juce::dontSendNotification);
        frkSyncingKnobs = false;

        frkGrainLabel.setText ("GRAIN #" + juce::String (store.getSelectedNodeIndex() + 1)
                               + "  @ " + juce::String (juce::roundToInt (n->timelinePos * 100.0f)) + "%",
                               juce::dontSendNotification);
        frkGrainLabel.setColour (juce::Label::textColourId, n->colour);
    }
    else
    {
        frkSyncingKnobs = false;
        frkGrainLabel.setText ("NO GRAIN", juce::dontSendNotification);
    }
}

void MiSinteEditor::pushFrkNodeKnobs()
{
    if (frkSyncingKnobs)
        return;

    auto& store = proc.getFrakmentsStore (activeLayer);
    store.updateSelectedNode ((float) frkNodeLevel.slider.getValue(),
                              (float) frkNodePitch.slider.getValue(),
                              (float) frkNodePan.slider.getValue());
    if (frkBig.isVisible())
        frkBig.syncNodeKnobsFromStore();
}
void MiSinteEditor::setupKldNodeKnob (Knob& k, const juce::String& text, double minV, double maxV, double defV,
                                      double step, bool bipolar, juce::Colour accent,
                                      std::function<juce::String (double)> fmtFn,
                                      std::function<double (const juce::String&)> parseFn)
{
    k.accent = accent;
    k.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
    k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 16);
    k.slider.setRange (minV, maxV, step);
    k.slider.setValue (defV, juce::dontSendNotification);
    k.slider.setDoubleClickReturnValue (true, defV);
    k.slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
    k.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
    k.slider.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
    k.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    k.slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.85f));
    if (bipolar)
        k.slider.getProperties().set ("bipolarArc", true);

    if (fmtFn)
        k.slider.textFromValueFunction = std::move (fmtFn);
    else
        k.slider.textFromValueFunction = [&s = k.slider] (double val)
        {
            return juce::String (juce::roundToInt (s.valueToProportionOfLength (val) * 100.0));
        };

    if (parseFn)
        k.slider.valueFromTextFunction = std::move (parseFn);
    else
        k.slider.valueFromTextFunction = [&s = k.slider] (const juce::String& str)
        {
            return s.proportionOfLengthToValue (juce::jlimit (0.0, 100.0, str.getDoubleValue()) / 100.0);
        };

    k.slider.onValueChange = [this] { pushKldNodeKnobs(); };
    addToPage (0, k.slider);

    k.label.setText (text, juce::dontSendNotification);
    k.label.setJustificationType (juce::Justification::centred);
    k.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.74f));
    addToPage (0, k.label);
}
void MiSinteEditor::syncKldNodeKnobs()
{
    auto& store = proc.getKloudsStore (activeLayer);
    if (const auto* n = store.getSelectedNode())
    {
        kldSyncingKnobs = true;
        kldNodeLevel.slider.setValue   (n->level,      juce::dontSendNotification);
        kldNodePitch.slider.setValue   (n->pitchSemis, juce::dontSendNotification);
        kldNodeSize.slider.setValue    (n->sizeMs,     juce::dontSendNotification);
        kldNodeDensity.slider.setValue (n->densityHz,  juce::dontSendNotification);
        kldNodeSpray.slider.setValue   (n->spray,      juce::dontSendNotification);
        kldNodeSpread.slider.setValue  (n->spread,     juce::dontSendNotification);
        kldNodeDetail.slider.setValue  (n->detail,     juce::dontSendNotification);
        kldNodeNoise.slider.setValue   (n->noise,      juce::dontSendNotification);
        kldNodePan.slider.setValue     (n->pan,        juce::dontSendNotification);
        kldSyncingKnobs = false;

        kldGrainLabel.setText ("NODE #" + juce::String (store.getSelectedNodeIndex() + 1)
                               + " (" + n->name + ") @ "
                               + juce::String (juce::roundToInt (n->timelinePos * 100.0f)) + "%",
                               juce::dontSendNotification);
        kldGrainLabel.setColour (juce::Label::textColourId, n->colour);
    }
    else
    {
        kldGrainLabel.setText ("NO NODE (" + juce::String (store.getSliceCount()) + " SLICES)", juce::dontSendNotification);
    }
}

void MiSinteEditor::pushKldNodeKnobs()
{
    if (kldSyncingKnobs)
        return;

    auto& store = proc.getKloudsStore (activeLayer);
    store.updateSelectedNode ((float) kldNodeLevel.slider.getValue(),
                              (float) kldNodePitch.slider.getValue(),
                              (float) kldNodeSize.slider.getValue(),
                              (float) kldNodeDensity.slider.getValue(),
                              (float) kldNodeSpray.slider.getValue(),
                              (float) kldNodeSpread.slider.getValue(),
                              (float) kldNodeDetail.slider.getValue(),
                              (float) kldNodeNoise.slider.getValue(),
                              (float) kldNodePan.slider.getValue());
    if (kldBig.isVisible())
        kldBig.syncNodeKnobsFromStore();
}

void MiSinteEditor::changeKldSliceCount (int delta)
{
    auto& store = proc.getKloudsStore (activeLayer);
    const int next = juce::jlimit (2, klouds::kMaxSlices, store.getSliceCount() + delta);
    store.reslice (next);
    if (auto* prm = proc.apvts.getParameter (diffrakt::unitPrefix (activeLayer, diffrakt::OscKLD) + "kld_slices"))
    {
        prm->beginChangeGesture();
        prm->setValueNotifyingHost (prm->convertTo0to1 ((float) next));
        prm->endChangeGesture();
    }
    syncKldNodeKnobs();
}
void MiSinteEditor::openFrakmentsEditor()
{
    frkBig.setBounds (getLocalBounds());
    frkBig.refresh();
    frkBig.setVisible (true);
    frkBig.toFront (true);
    frkBig.grabKeyboardFocus();
}

void MiSinteEditor::closeFrakmentsEditor()
{
    frkBig.setVisible (false);
    frkDisplay.setStore (&proc.getFrakmentsStore (activeLayer),
                         diffrakt::unitPrefix (activeLayer, diffrakt::OscFRK), false);
    syncFrkNodeKnobs();
}

void MiSinteEditor::chooseFrakmentsFile()
{
    chooser = std::make_unique<juce::FileChooser> (
        "Choose an audio sample or .frkgrain for FRAKMENTS",
        frakments::FrakmentsStore::getGrainsDirectory(),
        "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.frkgrain");

    juce::Component::SafePointer<MiSinteEditor> safe (this);
    const int layer = activeLayer;

    chooser->launchAsync (juce::FileBrowserComponent::openMode
                              | juce::FileBrowserComponent::canSelectFiles,
                          [safe, layer] (const juce::FileChooser& fc)
    {
        if (safe == nullptr)
            return;

        const auto file = fc.getResult();
        if (! file.existsAsFile())
            return;

        bool loaded = false;
        if (file.getFileExtension().equalsIgnoreCase (".frkgrain"))
        {
            auto& store = safe->proc.getFrakmentsStore (layer);
            const float pos01 = store.getNodes().empty()
                ? 0.5f
                : juce::jlimit (0.0f, 1.0f, (float) store.getNodes().size() * 0.12f);
            loaded = store.loadGrainFile (file, pos01);
        }
        else
        {
            loaded = safe->proc.loadFrakmentsFile (layer, file);
        }

        if (loaded)
        {
            safe->activeLayer = layer;
            safe->activeOscTab = diffrakt::OscFRK;
            safe->rebindActiveUnit();
            if (safe->frkBig.isVisible())
                safe->frkBig.refresh();
            safe->repaint();
        }
    });
}

void MiSinteEditor::openKloudsEditor()
{
    kldBig.setBounds (getLocalBounds());
    kldBig.setUnitPrefix (diffrakt::unitPrefix (activeLayer, diffrakt::OscKLD));
    kldBig.setVisible (true);
    kldBig.toFront (true);
    kldBig.grabKeyboardFocus();
}

void MiSinteEditor::closeKloudsEditor()
{
    kldBig.setVisible (false);
    kldDisplay.setStore (&proc.getKloudsStore (activeLayer),
                         diffrakt::unitPrefix (activeLayer, diffrakt::OscKLD), false);
    syncKldNodeKnobs();
}

void MiSinteEditor::chooseKloudsFile()
{
    chooser = std::make_unique<juce::FileChooser> (
        "Choose an audio sample or .kldgrain for KLOUDS",
        klouds::getDefaultGrainsFolder(),
        "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.kldgrain");

    juce::Component::SafePointer<MiSinteEditor> safe (this);
    const int layer = activeLayer;

    chooser->launchAsync (juce::FileBrowserComponent::openMode
                              | juce::FileBrowserComponent::canSelectFiles,
                          [safe, layer] (const juce::FileChooser& fc)
    {
        if (safe == nullptr)
            return;

        const auto file = fc.getResult();
        if (! file.existsAsFile())
            return;

        bool loaded = false;
        if (file.getFileExtension().equalsIgnoreCase (".kldgrain"))
        {
            auto& store = safe->proc.getKloudsStore (layer);
            const float pos01 = store.getNodes().empty()
                ? 0.5f
                : juce::jlimit (0.0f, 1.0f, (float) store.getNodes().size() * 0.12f);
            loaded = (store.loadGrainFileAtPos (file, pos01) >= 0);
        }
        else
        {
            loaded = safe->proc.loadKloudsFile (layer, file);
        }

        if (loaded)
        {
            safe->activeLayer = layer;
            safe->activeOscTab = diffrakt::OscKLD;
            safe->rebindActiveUnit();
            if (safe->kldBig.isVisible())
                safe->kldBig.setUnitPrefix (diffrakt::unitPrefix (layer, diffrakt::OscKLD));
            safe->repaint();
        }
    });
}
void MiSinteEditor::selectLayer (int layer)
{
    const int l = juce::jlimit (0, diffrakt::kNumLayers - 1, layer);
    if (l != activeLayer)
    {
        activeLayer = l;
        rebindActiveUnit();
        repaint();
    }
}

void MiSinteEditor::selectOscKind (int oscKind)
{
    const int o = juce::jlimit (0, kTabNs, oscKind);
    if (o != activeOscTab)
    {
        activeOscTab = o;
        rebindActiveUnit();
        repaint();
    }
}

void MiSinteEditor::selectNsSubTab (int sub)
{
    const int s = juce::jlimit (0, 1, sub);
    if (s != nsSubTab || activeOscTab != kTabNs)
    {
        nsSubTab = s;
        activeOscTab = kTabNs;
        rebindActiveUnit();
        repaint();
    }
}

void MiSinteEditor::selectFmSubTab (int sub)
{
    const int s = juce::jlimit (0, 1, sub);
    if (s != fmSubTab || activeOscTab != diffrakt::OscFM)
    {
        fmSubTab = s;
        activeOscTab = diffrakt::OscFM;
        updateOscVisibility();
        updateChordControls();
        repaint();
    }
}

void MiSinteEditor::selectFmOperator (int opIdx)
{
    const int clamped = juce::jlimit (0, fm_synth::kNumOperators - 1, opIdx);
    if (selectedFmOp != clamped)
    {
        selectedFmOp = clamped;
        fmAlgoPanel.setSelectedOperator (selectedFmOp);
        fmOperatorsPanel.setSelectedOperator (selectedFmOp);
        if (activeOscTab == diffrakt::OscFM)
        {
            const auto p = diffrakt::unitPrefix (activeLayer, diffrakt::OscFM);
            const juce::String opP = p + "op" + juce::String (selectedFmOp + 1) + "_";
            ampAdsrDisplay.setParamIds (opP + "a", opP + "d", opP + "s", opP + "r",
                                        diffrakt::oscAccent (diffrakt::OscFM));
            repaint();
        }
    }
}

void MiSinteEditor::rebindActiveUnit()
{
    const bool isNs      = (activeOscTab == kTabNs);
    const bool isNoise   = isNs && (nsSubTab == 0);
    const bool isSampler = isNs && (nsSubTab == 1);
    const int unitOsc    = (! isNs && activeOscTab < diffrakt::kNumOscKinds) ? activeOscTab : diffrakt::OscVA;
    const bool isFm      = (! isNs && unitOsc == diffrakt::OscFM);

    const juce::String p = isNoise ? "noise_" : (isSampler ? "smp_" : diffrakt::unitPrefix (activeLayer, unitOsc));

    layerABtn.setToggleState (activeLayer == 0, juce::dontSendNotification);
    layerBBtn.setToggleState (activeLayer == 1, juce::dontSendNotification);

    oscVaBtn.setToggleState  (activeOscTab == 0, juce::dontSendNotification);
    oscWtBtn.setToggleState  (activeOscTab == 1, juce::dontSendNotification);
    oscFmBtn.setToggleState  (activeOscTab == 2, juce::dontSendNotification);
    oscGraBtn.setToggleState (activeOscTab == 3, juce::dontSendNotification);
    oscSpBtn.setToggleState  (activeOscTab == diffrakt::OscSP, juce::dontSendNotification);
    oscFrkBtn.setToggleState (activeOscTab == diffrakt::OscFRK, juce::dontSendNotification);
    oscKldBtn.setToggleState (activeOscTab == diffrakt::OscKLD, juce::dontSendNotification);
    oscNsBtn.setToggleState  (activeOscTab == kTabNs, juce::dontSendNotification);

    nsNoiseBtn.setToggleState (nsSubTab == 0, juce::dontSendNotification);
    nsSmpBtn.setToggleState   (nsSubTab == 1, juce::dontSendNotification);

    for (int k = 0; k < diffrakt::kNumOscKinds; ++k)
    {
        oscOnAttach[k].reset();
        oscOnAttach[k] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
            proc.apvts, diffrakt::unitPrefix (activeLayer, k) + "on", oscLedBtn[k]);
    }
    oscVolAttach.reset();
    oscVolAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, p + "vol", oscVolSlider);
    oscPanAttach.reset();
    oscPanAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, p + "pan", oscPanSlider);

    // Despues de crear los enlaces, que si no sobrescriben el formato
    oscVolSlider.textFromValueFunction = [] (double v)
    {
        return juce::String (juce::roundToInt (v * 100.0));
    };
    oscPanSlider.textFromValueFunction = [] (double v)
    {
        const int pan = juce::roundToInt (v * 100.0);
        return (pan > 0 ? "+" : "") + juce::String (pan);
    };

    filterAttach.reset();
    filterAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, p + "ftype", filterBox);

    cutoffCtrl.rebind      (p + "cutoff");
    resoCtrl.rebind        (p + "resonance");
    envAmtCtrl.rebind      (p + "envamt");
    keyTrackCtrl.rebind    (p + "keytrack");
    filterDriveCtrl.rebind (p + "drive");
    filterMorphCtrl.rebind (p + "cf_morph");

    const juce::Colour unitAccent = isNs ? kAmber : diffrakt::oscAccent (unitOsc);
    for (auto* fc : { &cutoffCtrl, &resoCtrl, &envAmtCtrl, &keyTrackCtrl, &filterDriveCtrl, &filterMorphCtrl })
        fc->setAccentColour (unitAccent);

    const juce::Colour darkTxt = unitAccent.getPerceivedBrightness() > 0.55f ? juce::Colour (0xff0c0e14) : juce::Colours::white;
    filterSlotABtn.setOnColour (unitAccent, darkTxt);
    filterSlotBBtn.setOnColour (unitAccent, darkTxt);
    filterSlotABtn.setToggleState (filterDisplay.getEditSlot() == 0, juce::dontSendNotification);
    filterSlotBBtn.setToggleState (filterDisplay.getEditSlot() == 1, juce::dontSendNotification);

    static const juce::Colour kFxRouteColours[10] = {
        juce::Colour (0xfff08a5d), // 0: DST
        juce::Colour (0xff3fd0d4), // 1: EQ
        juce::Colour (0xff8be04e), // 2: CHR
        juce::Colour (0xffe0679f), // 3: PHS
        juce::Colour (0xffe9b44c), // 4: FLG
        juce::Colour (0xffb48cff), // 5: RNG (Violeta)
        juce::Colour (0xff3fd0d4), // 6: DLY
        juce::Colour (0xff8be04e), // 7: REV
        juce::Colour (0xffe9b44c), // 8: CMP
        juce::Colour (0xffff5c6c)  // 9: STU
    };
    for (int fx = 0; fx < 10; ++fx)
    {
        routeFxAttach[fx].reset();
        const auto fxCol = kFxRouteColours[fx];
        const auto fxTxt = fxCol.getPerceivedBrightness() > 0.55f ? juce::Colour (0xff0c0e14) : juce::Colours::white;
        routeFxBtn[fx].setOnColour (fxCol, fxTxt);
        // Actualiza el boton sin disparar onClick (asi solo cuentan los clics del usuario)
        routeFxAttach[fx] = std::make_unique<juce::ParameterAttachment> (
            *proc.apvts.getParameter (p + "fx" + juce::String (fx)),
            [this, fx] (float v)
            {
                routeFxBtn[fx].setToggleState (v > 0.5f, juce::dontSendNotification);
                routeFxBtn[fx].repaint();
                refreshRouteMix();
            },
            proc.apvts.undoManager);
        routeFxAttach[fx]->sendInitialUpdate();

        routeFxMixAttach[fx].reset();
        routeFxMixAttach[fx] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
            proc.apvts, p + "fxmix" + juce::String (fx), routeFxMix[fx]);
        routeFxMix[fx].textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)); };
        routeFxMix[fx].updateText();
    }
    for (int arp = 0; arp < 4; ++arp)
    {
        routeArpAttach[arp].reset();
        const auto arpCol = arp_core::arpColour (arp);
        const auto arpTxt = arpCol.getPerceivedBrightness() > 0.55f ? juce::Colour (0xff0c0e14) : juce::Colours::white;
        routeArpBtn[arp].setOnColour (arpCol, arpTxt);
        routeArpAttach[arp] = std::make_unique<juce::ParameterAttachment> (
            *proc.apvts.getParameter (p + "arp" + juce::String (arp + 1)),
            [this, arp] (float v)
            {
                routeArpBtn[arp].setToggleState (v > 0.5f, juce::dontSendNotification);
                routeArpBtn[arp].repaint();
            },
            proc.apvts.undoManager);
        routeArpAttach[arp]->sendInitialUpdate();
    }

    refreshRouteMix();

    if (isFm)
    {
        const juce::String opP = p + "op" + juce::String (selectedFmOp + 1) + "_";
        ampAdsrDisplay.setParamIds (opP + "a", opP + "d", opP + "s", opP + "r", unitAccent);
    }
    else
    {
        ampAdsrDisplay.setUnitPrefix (p, unitAccent);
    }

    filterAdsrDisplay.setUnitPrefix (p, unitAccent);

    if (isNoise)
    {
        filterDisplay.setAccentColour (unitAccent);
        filterDisplay.setCustomPrefix ("noise_", proc.getNoiseFilterDisplay(), &proc.getNoiseCustomFilter());
    }
    else if (isSampler)
    {
        filterDisplay.setAccentColour (unitAccent);
        filterDisplay.setCustomPrefix ("smp_", proc.getSamplerFilterDisplay(), &proc.getSamplerCustomFilter());
    }
    else
    {
        filterDisplay.setActiveUnit (activeLayer, unitOsc);
        filterDisplay.setCustomStore (&proc.getUnitCustomFilter (activeLayer, unitOsc));
    }

    if (! isNoise)
    {
        octCtrl.rebind  (p + "oct");
        semiCtrl.rebind (p + "semi");
        fineCtrl.rebind (p + "fine");
    }
    for (auto* tc : { &octCtrl, &semiCtrl, &fineCtrl, &driftCtrl, &glideCtrl })
        tc->setAccentColour (unitAccent);

    syncA.reset();
    resetA.reset();
    wtOneShotAttach.reset();
    wtHqAttach.reset();
    unisonModeAttach.reset();
    granShapeA.reset();
    granDivA.reset();
    granQuantA.reset();
    granSyncA.reset();
    granKeyA.reset();
    granModeA.reset();
    granLinkA.reset();
    spAudioA.reset();
    spModeA.reset();
    spFTypeA.reset();
    spLoopA.reset();

    if (! isNs)
    {
        resetA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, p + "reset", resetBtn);
        driftCtrl.rebind (p + "drift");
        glideCtrl.rebind (p + "glide");

        unisonModeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
            proc.apvts, p + "umode", unisonModeBox);

        unisonVoicesCtrl.rebind (p + "unison");
        unisonDetuneCtrl.rebind (p + "udetune");
        unisonSpreadCtrl.rebind (p + "ustereo");
        harmTiltCtrl.rebind     (p + "uharm");
        for (auto* uc : { &unisonVoicesCtrl, &unisonDetuneCtrl, &unisonSpreadCtrl, &harmTiltCtrl })
            uc->setAccentColour (unitAccent);

        if (unitOsc == diffrakt::OscVA)
        {
            syncA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, p + "oscsync", syncBtn);
            rebindKnob (pulseWidth, p + "pw");
            rebindKnob (syncFreq,   p + "syncfreq");
            rebindKnob (vaTiltKnob, p + "uharm");
        }
        else if (unitOsc == diffrakt::OscWT)
        {
            rebindKnob (wtPos,     p + "wtPos");
            rebindKnob (wtInterp,  p + "wtInterp");
            rebindKnob (wtWarpAmt, p + "wtWarpAmt");
            wtOneShotAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, p + "wtOneShot", wtOneShotBtn);
            wtHqAttach      = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, p + "wtHighQuality", wtHqBtn);
        }
        else if (unitOsc == diffrakt::OscSP)
        {
            rebindKnob (spScan,    p + "sp_scan");
            rebindKnob (spMorph,   p + "sp_morph");
            spAudioA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, p + "sp_audio", spAudioBtn);
            rebindKnob (spTilt,    p + "sp_tilt");
            rebindKnob (spFormPos, p + "sp_fpos");
            rebindKnob (spFormAmt, p + "sp_famt");
            rebindKnob (spComb,    p + "sp_comb");
            rebindKnob (spBlur,    p + "sp_blur");
            rebindKnob (spShift,   p + "sp_shift");
            rebindKnob (spPhase,   p + "sp_phase");
            spDisplay.setUnit (&proc.getSpectrumStore (activeLayer), p);
            spDisplay.setEditSlot (spEditSlot);

            rebindKnob (spRPos,   p + "sp_rpos");
            rebindKnob (spRSpeed, p + "sp_rspeed");
            rebindKnob (spRCoh,   p + "sp_rcoh");
            rebindKnob (spRTilt,  p + "sp_rtilt");
            rebindKnob (spRBlur,  p + "sp_rblur");
            rebindKnob (spRShift, p + "sp_rshift");
            rebindKnob (spFCut,   p + "sp_fcut");
            rebindKnob (spFWid,   p + "sp_fwid");
            rebindKnob (spGain,   p + "sp_rgain");
            rebindKnob (spStereo, p + "sp_width");
            spLoopA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, p + "sp_loop", spLoopBtn);
            spModeA  = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, p + "sp_mode",  spModeBox);
            spFTypeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, p + "sp_ftype", spFTypeBox);
            spDisplay.setAnalysis (proc.getSpectralData (activeLayer));
        }
        else if (unitOsc == diffrakt::OscFRK)
        {
            rebindKnob (frkPos,      p + "frk_pos");
            rebindKnob (frkStraight, p + "frk_straight");
            rebindKnob (frkDetail,   p + "frk_detail");
            rebindKnob (frkNoise,    p + "frk_noise");
            rebindKnob (frkOrganic,  p + "frk_organic");
            rebindKnob (frkSpread,   p + "frk_spread");
            rebindKnob (frkFmAmt,    p + "frk_fmamt");
            rebindKnob (frkFmRatio,  p + "frk_fmratio");
            frkDisplay.setStore (&proc.getFrakmentsStore (activeLayer), p, false);
            syncFrkNodeKnobs();
            if (frkBig.isVisible())
                frkBig.refresh();
        }
        else if (unitOsc == diffrakt::OscKLD)
        {
            rebindKnob (kldPos, p + "kld_pos");
            kldDisplay.setStore (&proc.getKloudsStore (activeLayer), p, false);
            syncKldNodeKnobs();
            if (kldBig.isVisible())
                kldBig.setUnitPrefix (p);
        }
        else if (unitOsc == diffrakt::OscFM)
        {
            fmAlgoPanel.setUnitPrefix (p);
            fmOperatorsPanel.setUnitPrefix (p);
            fmAlgoPanel.setSelectedOperator (selectedFmOp);
            fmOperatorsPanel.setSelectedOperator (selectedFmOp);
            fmSubOpsBtn.setToggleState  (fmSubTab == 0, juce::dontSendNotification);
            fmSubTuneBtn.setToggleState (fmSubTab == 1, juce::dontSendNotification);
        }
        else if (unitOsc == diffrakt::OscGRA)
        {
            rebindKnob (granPos,     p + "pos");
            rebindKnob (granScan,    p + "scan");
            rebindKnob (granSize,    p + "size");
            rebindKnob (granDens,    p + "dens");
            rebindKnob (granJitter,  p + "jitter");
            rebindKnob (granSpray,   p + "spray");
            rebindKnob (granPSpray,  p + "pspray");
            rebindKnob (granReverse, p + "rev");
            rebindKnob (granSpread,  p + "spread");
            rebindKnob (granGain,    p + "gain");

            granShapeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, p + "shape",  granShapeBox);
            granDivA   = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, p + "div",    granDivBox);
            granQuantA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, p + "pquant", granQuantBox);
            granSyncA  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>   (proc.apvts, p + "sync",   granSyncBtn);
            granKeyA   = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>   (proc.apvts, p + "keytrk", granKeyBtn);
            granModeA  = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, p + "mode",   granModeBox);
            granLinkA  = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, p + "link",   granLinkBox);
            granDisplay.setActiveLayer (activeLayer);
            updateGranularInfo();
        }
    }

    const auto vaP = diffrakt::unitPrefix (activeLayer, diffrakt::OscVA);
    const auto wtP = diffrakt::unitPrefix (activeLayer, diffrakt::OscWT);

    unitOnRaw    = proc.apvts.getRawParameterValue (p + "on");
    waveRaw      = proc.apvts.getRawParameterValue (vaP + "wave");
    syncRaw      = proc.apvts.getRawParameterValue (vaP + "oscsync");
    modeRaw      = proc.apvts.getRawParameterValue (isNs ? (vaP + "umode") : (p + "umode"));
    wtMorphRaw   = proc.apvts.getRawParameterValue (wtP + "wtMorphMode");
    wtWarpRaw    = proc.apvts.getRawParameterValue (wtP + "wtWarpMode");
    wtMorphParam = proc.apvts.getParameter (wtP + "wtMorphMode");
    wtWarpParam  = proc.apvts.getParameter (wtP + "wtWarpMode");
    graSyncRaw   = proc.apvts.getRawParameterValue (diffrakt::unitPrefix (activeLayer, diffrakt::OscGRA) + "sync");

    if (! isNs && unitOsc != diffrakt::OscFM && unitOsc != diffrakt::OscGRA && unitOsc != diffrakt::OscSP && unitOsc != diffrakt::OscFRK && unitOsc != diffrakt::OscKLD)
        waveDisplay.setActiveUnit (activeLayer, activeOscTab);

    cachedWtName = proc.getWavetableName (activeLayer);
    cachedValid = false;
    updateSamplerWarpInfo();
    timerCallback();
}

void MiSinteEditor::showWarpMenu()
{
    juce::PopupMenu menu;
    for (const auto& spec : wavetable::getWarpModeSpecs())
        menu.addItem (spec.mode + 1, spec.menuLabel, true, cachedWtWarp == spec.mode);

    juce::Component::SafePointer<MiSinteEditor> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&wtWarpModeBtn),
                        [safe] (int result)
    {
        if (safe == nullptr || result <= 0 || safe->wtWarpParam == nullptr)
            return;

        safe->wtWarpParam->beginChangeGesture();
        safe->wtWarpParam->setValueNotifyingHost (safe->wtWarpParam->convertTo0to1 (static_cast<float> (result - 1)));
        safe->wtWarpParam->endChangeGesture();
    });
}

void MiSinteEditor::loadWavetableFile (int layer, const juce::File& file)
{
    if (proc.loadWavetable (layer, file))
    {
        cachedWtName = proc.getWavetableName (activeLayer);
        activeLayer = layer;
        activeOscTab = diffrakt::OscWT;
        rebindActiveUnit();
        repaint();
    }
}

void MiSinteEditor::loadSamplerFile (const juce::File& file)
{
    if (proc.loadSamplerFile (file))
    {
        activeOscTab = kTabNs;
        nsSubTab = 1;
        rebindActiveUnit();
        updateSamplerWarpInfo();
        repaint();
    }
}

void MiSinteEditor::updateSamplerWarpInfo()
{
    const auto data = proc.getSamplerData();
    if (data == nullptr || data->numSamples < 8)
    {
        smpWarpInfoLabel.setText (
            "Drop a .WAV or .MP3 on the display.\nEnable WARP to keep the length across notes.",
            juce::dontSendNotification);
        return;
    }

    juce::String info;
    if (data->detectedBpm > 0.0f)
    {
        info << juce::String (data->detectedBpm, 1) << " BPM";
        if (data->detectedBeats > 0)
            info << "  |  " << juce::String (data->detectedBeats) << " beats";
        info << "\n";
    }
    else
    {
        info << juce::String (data->lengthSec, 2) << " s  |  Sin tempo detectado\n";
    }

    if (! cachedSmpWarp)
        info << "WARP OFF: modo clasico (0% CPU extra)";
    else if (cachedSmpWarpMode == 0)
        info << "BEATS: transitorios intactos (CPU bajo)";
    else if (cachedSmpWarpMode == 1)
        info << "TONES: armonicos limpios (CPU bajo)";
    else
        info << "PRO: Signalsmith + formantes naturales";

    smpWarpInfoLabel.setText (info, juce::dontSendNotification);
}

void MiSinteEditor::loadGranularFile (int layer, const juce::File& file)
{
    if (proc.loadGranularFile (layer, file))
    {
        activeLayer = layer;
        activeOscTab = diffrakt::OscGRA;

        rebindActiveUnit();
        updateGranularInfo();
        repaint();
    }
}

void MiSinteEditor::setGranularParam (const juce::String& idSuffix, float value)
{
    if (auto* prm = proc.apvts.getParameter (diffrakt::unitPrefix (activeLayer, diffrakt::OscGRA) + idSuffix))
    {
        prm->beginChangeGesture();
        prm->setValueNotifyingHost (prm->convertTo0to1 (value));
        prm->endChangeGesture();
    }
}

void MiSinteEditor::applyGranularNatural()
{
    setGranularParam ("scan",   1.0f);
    setGranularParam ("link",   1.0f);
    setGranularParam ("mode",   0.0f);
    setGranularParam ("sync",   0.0f);
    setGranularParam ("shape",  0.0f);
    setGranularParam ("size",   100.0f);
    setGranularParam ("dens",   40.0f);
    setGranularParam ("spray",  0.0f);
    setGranularParam ("jitter", 0.0f);
    setGranularParam ("pspray", 0.0f);
    setGranularParam ("pquant", 0.0f);
    setGranularParam ("rev",    0.0f);
    setGranularParam ("spread", 0.0f);
    updateGranularInfo();
}
void MiSinteEditor::updateGranularInfo()
{
    const auto& info = proc.getGranularInfo (activeLayer);
    const float bpm = info.bpm.load();
    const int beats = info.beats.load();

    juce::String t;
    if (bpm > 0.0f)
    {
        t = juce::String (bpm, 1) + " BPM";
        if (beats > 0)
            t << "  |  " << juce::String (beats) << " beats";
    }
    else
    {
        t = "No tempo detected";
    }
    granInfoLabel.setText (t, juce::dontSendNotification);
}

void MiSinteEditor::chooseGranularFile()
{
    chooser = std::make_unique<juce::FileChooser> (
        "Choose an audio file for the granular oscillator",
        juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3");

    juce::Component::SafePointer<MiSinteEditor> safe (this);
    const int layer = activeLayer;

    chooser->launchAsync (juce::FileBrowserComponent::openMode
                              | juce::FileBrowserComponent::canSelectFiles,
                          [safe, layer] (const juce::FileChooser& fc)
    {
        if (safe == nullptr)
            return;

        const auto file = fc.getResult();
        if (file.existsAsFile())
            safe->loadGranularFile (layer, file);
    });
}

void MiSinteEditor::openSpectralEditor()
{
    spBig.setBounds (getLocalBounds());
    spBig.refresh();
    spBig.setVisible (true);
    spBig.toFront (true);
    spBig.grabKeyboardFocus();
}

void MiSinteEditor::closeSpectralEditor()
{
    spBig.setVisible (false);
    spDisplay.setAnalysis (proc.getSpectralData (activeLayer));
}

void MiSinteEditor::chooseSpectralFile()
{
    chooser = std::make_unique<juce::FileChooser> (
        "Choose an audio file to analyse for the spectral oscillator",
        juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3");

    juce::Component::SafePointer<MiSinteEditor> safe (this);
    const int layer = activeLayer;

    chooser->launchAsync (juce::FileBrowserComponent::openMode
                              | juce::FileBrowserComponent::canSelectFiles,
                          [safe, layer] (const juce::FileChooser& fc)
    {
        if (safe == nullptr)
            return;

        const auto file = fc.getResult();
        if (file.existsAsFile() && safe->proc.loadSpectralFile (layer, file))
            safe->spDisplay.setAnalysis (safe->proc.getSpectralData (layer));
    });
}

void MiSinteEditor::timerCallback()
{
    const int w     = (waveRaw != nullptr)        ? (int) waveRaw->load() : 0;
    const bool sy   = (syncRaw != nullptr)        && (syncRaw->load() > 0.5f);
    const int m     = (modeRaw != nullptr)        ? (int) modeRaw->load() : 0;
    const bool uo   = (unitOnRaw != nullptr)      && (unitOnRaw->load (std::memory_order_relaxed) > 0.5f);
    const int mm    = (wtMorphRaw != nullptr)     ? (int) wtMorphRaw->load() : 0;
    const int wm    = (wtWarpRaw != nullptr)      ? juce::roundToInt (wtWarpRaw->load()) : 0;
    const int nt    = (noiseTypeRaw != nullptr)   ? (int) noiseTypeRaw->load() : 0;
    const bool no   = (noiseOnRaw != nullptr)     && (noiseOnRaw->load (std::memory_order_relaxed) > 0.5f);
    const bool so   = (smpOnRaw != nullptr)       && (smpOnRaw->load (std::memory_order_relaxed) > 0.5f);
    const bool sw   = (smpWarpRaw != nullptr)     && (smpWarpRaw->load (std::memory_order_relaxed) > 0.5f);
    const int swm   = (smpWarpModeRaw != nullptr) ? (int) smpWarpModeRaw->load (std::memory_order_relaxed) : 2;
    const bool ssl  = (smpSlicerRaw != nullptr)   && (smpSlicerRaw->load (std::memory_order_relaxed) > 0.5f);
    const bool smm  = (smpMultiRaw != nullptr)    && (smpMultiRaw->load (std::memory_order_relaxed) > 0.5f);
    if (smm)
    {
        const auto inst = proc.getMultisample();
        const juce::String name = inst != nullptr ? juce::String (inst->name) + "\n" : juce::String ("No instrument loaded\n");
        smpMultiInfoLabel.setText (name + proc.getMultisampleStatus(), juce::dontSendNotification);
    }
    const int ssm   = (smpSlModeRaw != nullptr)   ? (int) smpSlModeRaw->load (std::memory_order_relaxed) : 0;
    const bool ssch = (smpSlChokeRaw == nullptr)  || (smpSlChokeRaw->load (std::memory_order_relaxed) > 0.5f);
    const bool gs   = (graSyncRaw != nullptr)     && (graSyncRaw->load (std::memory_order_relaxed) > 0.5f);

    if (! cachedValid || gs != cachedGraSync || w != cachedWave || sy != cachedSync || m != cachedMode
        || uo != cachedUnitOn || mm != cachedWtMorph || wm != cachedWtWarp
        || nt != cachedNoiseType || no != cachedNoiseOn || so != cachedSmpOn
        || sw != cachedSmpWarp || swm != cachedSmpWarpMode
        || smm != cachedSmpMulti || ssl != cachedSmpSlicer || ssm != cachedSmpSlMode || ssch != cachedSmpSlChoke)
    {
        cachedValid = true;
        cachedWave = w;
        cachedSync = sy;
        cachedMode = m;
        cachedUnitOn = uo;
        cachedWtMorph = mm;
        cachedWtWarp = wm;
        cachedNoiseType = nt;
        cachedNoiseOn = no;
        cachedSmpOn = so;
        cachedSmpWarp = sw;
        cachedSmpWarpMode = swm;
        cachedSmpSlicer = ssl;
        cachedSmpMulti = smm;
        cachedSmpSlMode = ssm;
        cachedSmpSlChoke = ssch;
        cachedGraSync = gs;
        applyEnabledStates();
        repaint();
    }

    for (int i = 0; i < kNumLfos; ++i)
    {
        const bool lsync = (lfoSyncRaw[(size_t) i] != nullptr)
                        && (lfoSyncRaw[(size_t) i]->load (std::memory_order_relaxed) > 0.5f);
        if (lsync != cachedLfoSync[(size_t) i])
        {
            cachedLfoSync[(size_t) i] = lsync;
            lfoUI[i].syncBtn.setButtonText (lsync ? "SYNC" : "FREE");
            lfoUI[i].rate.slider.updateText();
        }

        const bool luni = (lfoAmtUniRaw[(size_t) i] != nullptr)
                       && (lfoAmtUniRaw[(size_t) i]->load (std::memory_order_relaxed) > 0.5f);
        auto* amtParam = proc.apvts.getParameter ("lfo" + juce::String (i + 1) + "amt");
        if (luni != cachedLfoAmtUni[(size_t) i])
        {
            cachedLfoAmtUni[(size_t) i] = luni;
            lfoUI[i].amtUniBtn.setButtonText (luni ? "UNI" : "BI");
            configureLfoAmtSlider (lfoUI[i].amt.slider, luni);
        }
        if (! lfoUI[i].amt.slider.isMouseButtonDown() && ! lfoUI[i].amt.slider.hasKeyboardFocus (true))
            syncLfoAmtSliderFromParam (lfoUI[i].amt.slider, amtParam, luni);
    }

    if (currentPage == 0 && activeOscTab == diffrakt::OscFM)
    {
        fmAlgoPanel.refresh();
        fmOperatorsPanel.refresh();
    }

    const int chordVersion = proc.getUserChord().getVersion();
    if (chordVersion != cachedChordVersion)
    {
        cachedChordVersion = chordVersion;
        chordLabel.setText (proc.getUserChord().toText(), juce::dontSendNotification);
    }

    const bool armed = proc.isChordCaptureArmed();
    if (armed != captureBtn.getToggleState())
        captureBtn.setToggleState (armed, juce::dontSendNotification);

    const int pulse = proc.getMidiInPulse();
    if (pulse != lastMidiPulse)
    {
        lastMidiPulse = pulse;
        midiLedAlpha = 1.0f;
    }
    else if (midiLedAlpha > 0.01f)
    {
        midiLedAlpha *= 0.78f;
    }

    const float pk = proc.getOutputPeak();
    outMeterLevel = pk > outMeterLevel ? pk : outMeterLevel * 0.85f;

    keyboardBar.pbWheel.setVisualValue (proc.getWheelPitch01());
    keyboardBar.mwWheel.setVisualValue (proc.getWheelMod01());
    proc.syncSamplerSlicesFromParam();
    proc.reclaimSamplerSlices();
    proc.getArpSystem().reclaimRetiredClips();

    if (midiLedAlpha > 0.02f || outMeterLevel > 0.01f)
        repaint();
}

void MiSinteEditor::setKnobEnabled (Knob& k, bool enabled)
{
    k.slider.setEnabled (enabled);
    k.slider.setAlpha (enabled ? 1.0f : 0.35f);
    k.label.setAlpha (enabled ? 1.0f : 0.35f);
    k.slider.setColour (juce::Slider::rotarySliderFillColourId,
                        enabled ? k.accent : juce::Colour (0xff3a4254));
    k.slider.setColour (juce::Slider::thumbColourId,
                        enabled ? k.accent.brighter (0.5f) : juce::Colour (0xff566075));
    k.slider.repaint();
}

void MiSinteEditor::setKnobVisible (Knob& k, bool visible)
{
    k.slider.setVisible (visible);
    k.label.setVisible (visible);
}
void MiSinteEditor::applyEnabledStates()
{
    setKnobEnabled (pulseWidth, cachedWave == 3);
    setKnobEnabled (syncFreq,   cachedSync);
    setKnobEnabled (vaTiltKnob, cachedMode == 8);
    setKnobEnabled (wtWarpAmt,  cachedWtWarp != 0);
    harmTiltCtrl.setEnabled (cachedMode == 8);
    setKnobEnabled (noiseRate,  cachedNoiseType >= 4);
    noiseRate.label.setColour (juce::Label::textColourId, kAmber);
    noiseRate.label.setAlpha (cachedNoiseType >= 4 ? 1.0f : 0.56f);
    setKnobEnabled (granDens,   true);
    granDens.label.setText (cachedGraSync ? "GRAINS" : "DENSITY", juce::dontSendNotification);
    granDens.slider.updateText();
    granDivBox.setEnabled (cachedGraSync);
    granDivBox.setAlpha (cachedGraSync ? 1.0f : 0.4f);

    smpModeBox.setSelectedId (cachedSmpMulti ? 4 : (cachedSmpSlicer ? (cachedSmpSlMode == 1 ? 3 : 2) : 1),
                              juce::dontSendNotification);

    smpWarpBtn.setEnabled (! cachedSmpSlicer);
    smpWarpBtn.setAlpha (cachedSmpSlicer ? 0.35f : 1.0f);
    const bool warpActive = cachedSmpWarp && ! cachedSmpSlicer;
    smpWarpModeBox.setEnabled (warpActive);
    smpWarpModeBox.setAlpha (warpActive ? 1.0f : 0.4f);
    smpSyncBtn.setEnabled (warpActive);
    smpSyncBtn.setAlpha (warpActive ? 1.0f : 0.4f);
    setKnobEnabled (smpFormants, warpActive && cachedSmpWarpMode == 2);

    smpSlChokeBtn.setButtonText (cachedSmpSlChoke ? "CHOKE" : "POLY");
    smpSlChokeBtn.setOnColour (cachedSmpSlChoke ? kCyan : kGreen, juce::Colour (0xff0b181c));
    smpSlChokeBtn.repaint();
    setKnobEnabled (smpSlBase, cachedSmpSlicer && cachedSmpSlMode == 1);
    updateSamplerWarpInfo();

    wtWarpModeBtn.setButtonText (wavetable::getWarpModeSpec (cachedWtWarp).shortLabel);
    wtWarpModeBtn.setToggleState (cachedWtWarp != 0, juce::dontSendNotification);
    wtMorphBtn.setToggleState (cachedWtMorph == 1, juce::dontSendNotification);

    for (int i = 0; i < 6; ++i)
        noiseTypeBtn[i].setToggleState (cachedNoiseType == i, juce::dontSendNotification);

    updateOscVisibility();
    updateChordControls();
}

void MiSinteEditor::updateOscVisibility()
{
    const bool onOsc     = (currentPage == 0);
    const bool isVa      = (activeOscTab == 0);
    const bool isWt      = (activeOscTab == 1);
    const bool isFm      = (activeOscTab == diffrakt::OscFM);
    const bool isFmOps   = isFm && (fmSubTab == 0);
    const bool isGra     = (activeOscTab == diffrakt::OscGRA);
    const bool isSp      = (activeOscTab == diffrakt::OscSP);
    const bool isFrk     = (activeOscTab == diffrakt::OscFRK);
    const bool isKld     = (activeOscTab == diffrakt::OscKLD);
    const bool isNs      = (activeOscTab == kTabNs);
    const bool isNoise   = isNs && (nsSubTab == 0);
    const bool isSampler = isNs && (nsSubTab == 1);

    const bool isCustomFilter = (filterBox.getSelectedItemIndex() == CreativeFilter::Custom);
    for (auto* c : { &keyTrackCtrl, &filterDriveCtrl, &cutoffCtrl, &resoCtrl, &envAmtCtrl })
        c->setVisible (onOsc);
    filterMorphCtrl.setVisible (onOsc && isCustomFilter);
    filterMorphCtrl.setEnabled (isCustomFilter);

    filterSlotABtn.setVisible (onOsc && isCustomFilter);
    filterSlotBBtn.setVisible (onOsc && isCustomFilter);
    filterRstBtn.setVisible   (onOsc && isCustomFilter);
    filterToolsBtn.setVisible (onOsc && isCustomFilter);

    const float s = (float) getWidth() / (float) kDesignW;
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

    const juce::Colour accent = isNs ? kAmber : diffrakt::oscAccent (juce::jmin (diffrakt::kNumOscKinds - 1, activeOscTab));
    oscVolSlider.setColour (juce::Slider::trackColourId, accent);
    oscVolSlider.setAlpha ((isNoise || cachedUnitOn) ? 1.0f : 0.45f);
    oscVolLabel.setAlpha (cachedUnitOn ? 0.85f : 0.45f);
    const bool showVol = onOsc && (isVa || isWt || isFm || isGra || isSp || isFrk || isKld || isNoise || isSampler);
    oscVolLabel.setVisible (showVol);
    oscVolSlider.setVisible (showVol);

    oscPanSlider.setColour (juce::Slider::trackColourId, accent);
    oscPanSlider.setAlpha ((isNoise || cachedUnitOn) ? 1.0f : 0.45f);
    oscPanSlider.setVisible (showVol);
    for (auto* l : { &oscPanLabel, &oscPanLeftLabel, &oscPanRightLabel })
    {
        l->setAlpha (cachedUnitOn ? 0.85f : 0.45f);
        l->setVisible (showVol);
    }
    oscVolSlider.repaint();
    oscPanSlider.repaint();

    routingFxLabel.setVisible  (onOsc);
    routingArpLabel.setVisible (onOsc);
    for (int i = 0; i < 10; ++i)
    {
        routeFxBtn[i].setVisible (onOsc);
        routeFxMix[i].setVisible (onOsc && i == selectedRouteFx);
    }
    routeFxMixLabel.setVisible (onOsc);
    for (int i = 0; i < 4; ++i)
        routeArpBtn[i].setVisible (onOsc);

    // Fila VOL + PAN (siempre en la parte inferior del panel central, mismo diseno que VA)
    const int rowY = 356;
    oscVolLabel.setBounds      (S (303), S (rowY - 8),  S (32),  S (16));
    oscVolSlider.setBounds     (S (337), S (rowY - 11), S (137), S (22));
    oscPanLabel.setBounds      (S (496), S (rowY - 8),  S (32),  S (16));
    oscPanSlider.setBounds     (S (530), S (rowY - 11), S (138), S (22));
    oscPanLeftLabel.setBounds  (S (534), S (rowY + 8),  S (14),  S (11));
    oscPanRightLabel.setBounds (S (650), S (rowY + 8),  S (14),  S (11));

    waveDisplay.setVisible (onOsc && ! isNs && ! isFm && ! isGra && ! isSp && ! isFrk && ! isKld);

    kldDisplay.setVisible       (onOsc && isKld);
    kldLoadBtn.setVisible       (onOsc && isKld);
    kldSliceMinusBtn.setVisible (onOsc && isKld);
    kldSlicePlusBtn.setVisible  (onOsc && isKld);
    kldAutoBtn.setVisible       (onOsc && isKld);
    kldExpandBtn.setVisible     (onOsc && isKld);
    kldGrainLabel.setVisible    (onOsc && isKld);
    for (auto* k : { &kldPos, &kldNodePitch, &kldNodeSize, &kldNodeDensity, &kldNodeSpray,
                     &kldNodeSpread, &kldNodeDetail, &kldNodeNoise, &kldNodePan, &kldNodeLevel })
        setKnobVisible (*k, onOsc && isKld);

    frkDisplay.setVisible    (onOsc && isFrk);
    frkLoadBtn.setVisible    (onOsc && isFrk);
    frkAutoBtn.setVisible    (onOsc && isFrk);
    frkRndBtn.setVisible     (onOsc && isFrk);
    frkExpandBtn.setVisible  (onOsc && isFrk);
    frkGrainLabel.setVisible (onOsc && isFrk);
    for (auto* k : { &frkPos, &frkStraight, &frkDetail, &frkNoise, &frkOrganic, &frkSpread,
                     &frkFmAmt, &frkFmRatio, &frkNodeLevel, &frkNodePitch, &frkNodePan, &frkGain })
        setKnobVisible (*k, onOsc && isFrk);

    const bool spRes = isSp && spModeBox.getSelectedItemIndex() == 1;
    const bool spHar = isSp && ! spRes;
    spDisplay.setVisible   (onOsc && isSp);
    spModeBox.setVisible   (onOsc && isSp);
    spABtn.setVisible      (onOsc && spHar);
    spBBtn.setVisible      (onOsc && spHar);
    spRndBtn.setVisible    (onOsc && spHar);
    spAudioBtn.setVisible  (onOsc && spHar);
    spPresetBox.setVisible (onOsc && spHar);
    spFTypeBox.setVisible  (onOsc && spRes);
    spLoadBtn.setVisible   (onOsc && spRes);
    spLoopBtn.setVisible   (onOsc && spRes);
    spExpandBtn.setVisible (onOsc && spRes);
    setKnobVisible (spStereo, onOsc && isSp);
    setKnobVisible (spGain,   onOsc && spRes);
    for (auto* k : { &spScan, &spMorph, &spTilt, &spFormPos, &spFormAmt, &spComb, &spBlur, &spShift, &spPhase })
        setKnobVisible (*k, onOsc && spHar);
    for (auto* k : { &spRPos, &spRSpeed, &spRCoh, &spRTilt, &spRBlur, &spRShift, &spFCut, &spFWid })
        setKnobVisible (*k, onOsc && spRes);
    granDisplay.setVisible (onOsc && isGra);
    for (auto* k : { &granPos, &granScan, &granSize, &granDens, &granJitter, &granSpray, &granPSpray, &granReverse, &granSpread, &granGain })
        setKnobVisible (*k, onOsc && isGra);
    granShapeBox.setVisible (onOsc && isGra);
    granModeBox.setVisible  (onOsc && isGra);
    granLinkBox.setVisible  (onOsc && isGra);
    for (auto* l : { &granShapeCap, &granModeCap, &granLinkCap, &granQuantCap, &granDivCap, &granInfoLabel })
        l->setVisible (onOsc && isGra);
    granAutoBtn.setVisible  (onOsc && isGra);
    granDivBox.setVisible   (onOsc && isGra);
    granQuantBox.setVisible (onOsc && isGra);
    granSyncBtn.setVisible  (onOsc && isGra);
    granKeyBtn.setVisible   (onOsc && isGra);
    granLoadBtn.setVisible  (onOsc && isGra);

    nsNoiseLedBtn.setVisible (onOsc && isNs);
    nsNoiseBtn.setVisible    (onOsc && isNs);
    nsSmpLedBtn.setVisible   (onOsc && isNs);
    nsSmpBtn.setVisible      (onOsc && isNs);

    noiseScopeDisplay.setVisible   (onOsc && isNoise);
    noiseScopeFreezeBtn.setVisible (onOsc && isNoise);
    for (int i = 0; i < 6; ++i)
        noiseTypeBtn[i].setVisible (onOsc && isNoise);
    setKnobVisible (noiseLp,    onOsc && isNoise);
    setKnobVisible (noiseHp,    onOsc && isNoise);
    setKnobVisible (noiseWidth, onOsc && isNoise);
    setKnobVisible (noiseRate,  onOsc && isNoise);

    const bool smpShown  = onOsc && isSampler;
    const bool smpMulti  = smpShown && cachedSmpMulti;
    const bool smpSingle = smpShown && ! cachedSmpMulti;
    const bool smpSlice  = smpSingle && cachedSmpSlicer;
    const bool smpPlain  = smpSingle && ! cachedSmpSlicer;

    smpModeBox.setVisible        (smpShown);
    samplerDisplay.setVisible    (smpSingle);
    setKnobVisible (smpStart,    smpPlain || smpMulti);
    setKnobVisible (smpFormants, smpPlain);
    smpWarpBtn.setVisible        (smpPlain);
    smpWarpModeBox.setVisible    (smpSingle);
    smpSyncBtn.setVisible        (smpSingle);
    smpWarpInfoLabel.setVisible  (smpPlain);
    smpExpandBtn.setVisible      (smpShown);

    smpSlicerBtn.setVisible      (false); // sustituido por smpModeBox
    smpSlModeBox.setVisible      (false);
    smpSlChokeBtn.setVisible     (smpSlice);
    smpSlResetBtn.setVisible     (smpSlice);
    smpSlHintLabel.setVisible    (smpSlice);
    setKnobVisible (smpSlBase,   smpSlice);
    setKnobVisible (smpSlCount,  smpSlice);
    setKnobVisible (smpSlDecay,  smpSlice);

    multiOpenBtn.setVisible      (false); // lo sustituye EDIT
    smpMultiInfoLabel.setVisible (smpMulti);

    const bool isFmAlgo = isFm && (fmSubTab == 1);
    fmSubOpsBtn.setButtonText   ("OPERATORS");
    fmSubTuneBtn.setButtonText  ("ALGO & FB");
    fmAlgoPanel.setVisible      (onOsc && isFmAlgo);
    fmSubOpsBtn.setVisible      (onOsc && isFm);
    fmSubTuneBtn.setVisible     (onOsc && isFm);
    fmOperatorsPanel.setVisible (onOsc && isFmOps);
    fmSubOpsBtn.setToggleState  (fmSubTab == 0, juce::dontSendNotification);
    fmSubTuneBtn.setToggleState (fmSubTab == 1, juce::dontSendNotification);

    setKnobVisible (pulseWidth, onOsc && isVa);
    setKnobVisible (syncFreq,   onOsc && isVa);
    setKnobVisible (vaTiltKnob, onOsc && isVa);
    syncBtn.setVisible (onOsc && isVa);

    setKnobVisible (wtPos,     onOsc && isWt);
    setKnobVisible (wtInterp,  onOsc && isWt);
    setKnobVisible (wtWarpAmt, onOsc && isWt);
    wtWarpModeBtn.setVisible (onOsc && isWt);
    wtMorphBtn.setVisible    (onOsc && isWt);
    wtOneShotBtn.setVisible  (onOsc && isWt);
    wtHqBtn.setVisible       (onOsc && isWt);

    resetBtn.setVisible (onOsc && (isVa || isWt || isFm));
    if (isWt)
    {
        resetBtn.setOnColour (kCyan, juce::Colour (0xff0b181c));
        resetBtn.setBounds (S (652), S (314), S (44), S (20));   // al lado de HQ
    }
    else if (isFm)
    {
        resetBtn.setOnColour (kGreen, juce::Colour (0xff0d1808));
        resetBtn.setBounds (S (622), S (314), S (74), S (20));
    }
    else
    {
        resetBtn.setOnColour (kOrange, juce::Colour (0xff1a1006));
        resetBtn.setBounds (S (492), S (294), S (74), S (22));
    }

    const bool showTune = onOsc && ! isNoise;
    octCtrl.setVisible   (showTune);
    semiCtrl.setVisible  (showTune);
    fineCtrl.setVisible  (showTune);
    driftCtrl.setVisible (onOsc && ! isNs && ! isGra);
    glideCtrl.setVisible (onOsc && ! isNs);

    const bool showUnison = onOsc && ! isNs && ! isGra;
    unisonModeBox.setVisible    (showUnison);
    unisonVoicesCtrl.setVisible (showUnison);
    unisonDetuneCtrl.setVisible (showUnison);
    unisonSpreadCtrl.setVisible (showUnison);
    harmTiltCtrl.setVisible     (showUnison);
}

void MiSinteEditor::updateChordControls()
{
    const bool show = (currentPage == 0)
                   && (activeOscTab < kTabNs)
                   && (activeOscTab != diffrakt::OscGRA)
                   && (cachedMode == 9);
    captureBtn.setVisible (show);
    loadChordBtn.setVisible (show);
    chordLabel.setVisible (show);
}
void MiSinteEditor::chooseChordFile()
{
    chooser = std::make_unique<juce::FileChooser> (
        "Choose a MIDI file with a chord", juce::File(), "*.mid;*.midi");

    juce::Component::SafePointer<MiSinteEditor> safe (this);

    chooser->launchAsync (juce::FileBrowserComponent::openMode
                              | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& fc)
    {
        if (safe == nullptr)
            return;

        const auto file = fc.getResult();
        if (! file.existsAsFile())
            return;

        if (safe->proc.loadChordFromMidi (file))
            safe->cachedChordVersion = -1;
        else
            safe->chordLabel.setText ("MIDI ERROR", juce::dontSendNotification);
    });
}

// Clic en cualquier boton de efecto: siempre alterna ON/OFF sobre el parametro real APVTS
// y selecciona su knob MIX.
void MiSinteEditor::clickRouteFx (int fx)
{
    if (fx < 0 || fx >= 10)
        return;

    const bool isNs      = (activeOscTab == kTabNs);
    const bool isNoise   = isNs && (nsSubTab == 0);
    const bool isSampler = isNs && (nsSubTab == 1);
    const int unitOsc    = (! isNs && activeOscTab < diffrakt::kNumOscKinds) ? activeOscTab : diffrakt::OscVA;
    const juce::String p = isNoise ? "noise_" : (isSampler ? "smp_" : diffrakt::unitPrefix (activeLayer, unitOsc));

    selectedRouteFx = fx;

    bool nextOn = ! routeFxBtn[fx].getToggleState();
    if (auto* param = proc.apvts.getParameter (p + "fx" + juce::String (fx)))
    {
        nextOn = ! (param->getValue() > 0.5f);
        if (routeFxAttach[fx] != nullptr)
        {
            routeFxAttach[fx]->setValueAsCompleteGesture (nextOn ? 1.0f : 0.0f);
        }
        else
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost (nextOn ? 1.0f : 0.0f);
            param->endChangeGesture();
        }
    }

    routeFxBtn[fx].setToggleState (nextOn, juce::dontSendNotification);
    routeFxBtn[fx].repaint();
    refreshRouteMix();
}

void MiSinteEditor::clickRouteArp (int arp)
{
    if (arp < 0 || arp >= 4)
        return;

    const bool isNs      = (activeOscTab == kTabNs);
    const bool isNoise   = isNs && (nsSubTab == 0);
    const bool isSampler = isNs && (nsSubTab == 1);
    const int unitOsc    = (! isNs && activeOscTab < diffrakt::kNumOscKinds) ? activeOscTab : diffrakt::OscVA;
    const juce::String p = isNoise ? "noise_" : (isSampler ? "smp_" : diffrakt::unitPrefix (activeLayer, unitOsc));

    bool alreadyOn = routeArpBtn[arp].getToggleState();
    if (auto* param = proc.apvts.getParameter (p + "arp" + juce::String (arp + 1)))
        alreadyOn = (param->getValue() > 0.5f);

    for (int i = 0; i < 4; ++i)
    {
        const bool targetOn = (i == arp && ! alreadyOn);
        if (routeArpAttach[i] != nullptr)
        {
            routeArpAttach[i]->setValueAsCompleteGesture (targetOn ? 1.0f : 0.0f);
        }
        else if (auto* param = proc.apvts.getParameter (p + "arp" + juce::String (i + 1)))
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost (targetOn ? 1.0f : 0.0f);
            param->endChangeGesture();
        }
        routeArpBtn[i].setToggleState (targetOn, juce::dontSendNotification);
        routeArpBtn[i].repaint();
    }
}

void MiSinteEditor::refreshRouteMix()
{
    static const char* const names[10] = { "DST", "EQ", "CHR", "PHS", "FLG", "RNG", "DLY", "REV", "CMP", "STU" };
    const auto col = routeFxMix[selectedRouteFx].findColour (juce::Slider::rotarySliderFillColourId);

    routeFxMixLabel.setText (juce::String (names[selectedRouteFx]) + " MIX", juce::dontSendNotification);
    routeFxMixLabel.setColour (juce::Label::textColourId, col);

    for (int i = 0; i < 10; ++i)
        routeFxMix[i].setVisible (currentPage == 0 && i == selectedRouteFx);

    // Atenuado si el envio esta apagado
    routeFxMix[selectedRouteFx].setAlpha (routeFxBtn[selectedRouteFx].getToggleState() ? 1.0f : 0.35f);
}

void MiSinteEditor::addToPage (int page, juce::Component& c)
{
    addAndMakeVisible (c);
    pages[page].push_back (&c);
}

void MiSinteEditor::showPage (int page)
{
    currentPage = page;
    for (int i = 0; i < 3; ++i)
        for (auto* c : pages[i])
            c->setVisible (i == page);

    pageOscBtn.setToggleState    (page == 0, juce::dontSendNotification);
    pageLfoBtn.setToggleState    (page == 1, juce::dontSendNotification);
    pageFxBtn.setToggleState     (page == 2, juce::dontSendNotification);
    pageMsegBtn.setToggleState   (page == 3, juce::dontSendNotification);
    pageMatrixBtn.setToggleState (page == 4, juce::dontSendNotification);
    pageArpBtn.setToggleState    (page == 5, juce::dontSendNotification);
    settingsBtn.setToggleState   (page == 6, juce::dontSendNotification);

    msegPage.setVisible (page == 3);
    arpsPage.setVisible (page == 5);
    const bool isPlaceholder = (page == 4 || page == 6);
    placeholderLabel.setVisible (isPlaceholder);
    if (page == 4) placeholderLabel.setText ("MODULATION MATRIX - Phase 3", juce::dontSendNotification);
    else if (page == 6) placeholderLabel.setText ("SETTINGS (Global Assignment) - Phase 4", juce::dontSendNotification);

    updateOscVisibility();
    updateChordControls();
    repaint();
}
void MiSinteEditor::setupKnob (Knob& k, const juce::String& text, const juce::String& paramID,
                               KnobFormat format, juce::Colour accent, int page)
{
    k.format = format;
    k.accent = accent;
    k.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
    k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 68, 16);
    k.slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
    k.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
    k.slider.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
    k.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    k.slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.85f));
    addToPage (page, k.slider);

    k.label.setText (text, juce::dontSendNotification);
    k.label.setJustificationType (juce::Justification::centred);
    k.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.74f));
    addToPage (page, k.label);

    rebindKnob (k, paramID);
}

void MiSinteEditor::rebindKnob (Knob& k, const juce::String& paramID)
{
    k.attach.reset();
    k.attach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, paramID, k.slider);
    applyKnobFormat (k);
}
void MiSinteEditor::applyKnobFormat (Knob& k)
{
    if (k.format == KnobFormat::Discrete)
    {
        k.slider.setNumDecimalPlacesToDisplay (0);
        k.slider.textFromValueFunction = [] (double val) { return juce::String (juce::roundToInt (val)); };
    }
    else if (k.format == KnobFormat::Ratio)
    {
        k.slider.textFromValueFunction = [] (double val) { return juce::String (val, 2) + "x"; };
        k.slider.valueFromTextFunction = [] (const juce::String& str) { return (double) juce::jlimit (0.25f, 12.0f, str.getFloatValue()); };
    }
    else if (k.format == KnobFormat::Decibels)
    {
        k.slider.textFromValueFunction = [] (double val) { return juce::String (juce::roundToInt (val)) + " dB"; };
        k.slider.valueFromTextFunction = [] (const juce::String& str) { return (double) juce::jlimit (-36.0f, 36.0f, str.getFloatValue()); };
    }
    else if (k.format == KnobFormat::GrainCount)
    {
        k.slider.textFromValueFunction = [this, &s = k.slider] (double val)
        {
            if (cachedGraSync)
                return juce::String (granular::grainsPerStep ((float) val));
            return juce::String (juce::roundToInt (s.valueToProportionOfLength (val) * 100.0));
        };
        k.slider.valueFromTextFunction = [this, &s = k.slider] (const juce::String& str)
        {
            if (cachedGraSync)
            {
                const int n = juce::jlimit (1, 8, str.getIntValue());
                return std::exp (std::log (100.0) * ((double) n - 0.5) / 8.0);
            }
            return s.proportionOfLengthToValue (juce::jlimit (0.0, 100.0, str.getDoubleValue()) / 100.0);
        };
    }
    else if (k.format == KnobFormat::Bipolar)
    {
        k.slider.setDoubleClickReturnValue (true, 0.0);
        k.slider.textFromValueFunction = [&s = k.slider] (double val)
        {
            const double norm = s.valueToProportionOfLength (val);
            const int pct = juce::roundToInt ((norm * 2.0 - 1.0) * 100.0);
            return juce::String (pct == 0 ? 0 : pct);
        };
        k.slider.valueFromTextFunction = [&s = k.slider] (const juce::String& str)
        {
            const double pct = juce::jlimit (-100.0, 100.0, str.getDoubleValue());
            const double norm = (pct / 100.0 + 1.0) * 0.5;
            return s.proportionOfLengthToValue (norm);
        };
    }
    else
    {
        k.slider.textFromValueFunction = [&s = k.slider] (double val)
        {
            const double norm = s.valueToProportionOfLength (val);
            const int pct = juce::roundToInt (norm * 100.0);
            return juce::String (pct);
        };
        k.slider.valueFromTextFunction = [&s = k.slider] (const juce::String& str)
        {
            const double pct = juce::jlimit (0.0, 100.0, str.getDoubleValue());
            return s.proportionOfLengthToValue (pct / 100.0);
        };
    }

    k.slider.updateText();
}

void MiSinteEditor::setupLfo (LfoUI& u, int index)
{
    const juce::String n (index + 1);

    u.title.setText ("LFO " + n, juce::dontSendNotification);
    addToPage (1, u.title);

    u.waveDisplay.setup (
        proc.apvts, index,
        [this] (int idx) { return proc.getLfoTable (idx); },
        [this] (int idx) { return proc.isLfoWaveLoaded (idx); },
        [this] (int idx) { return proc.getLfoWaveName (idx); },
        [this] (int idx, const juce::File& file) { loadLfoWaveFile (idx, file); },
        [this] (int idx) { chooseLfoWave (idx); });
    addToPage (1, u.waveDisplay);

    u.destL.setText ("DESTINATION", juce::dontSendNotification);
    u.syncL.setText ("MODE", juce::dontSendNotification);
    for (auto* l : { &u.destL, &u.syncL })
    {
        l->setJustificationType (juce::Justification::centredRight);
        l->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addToPage (1, *l);
    }

    fillCombo (proc.apvts, u.dest, "lfo" + n + "dest");
    addToPage (1, u.dest);

    u.syncBtn.setClickingTogglesState (true);
    addToPage (1, u.syncBtn);

    u.amtUniBtn.setClickingTogglesState (true);
    u.amtUniBtn.setTooltip ("Toggle LFO range: BI (-1..+1) / UNI (0..+1)");
    addToPage (1, u.amtUniBtn);

    u.retrig.setButtonText ("RETRIG");
    addToPage (1, u.retrig);

    u.poly.setButtonText ("POLY");
    addToPage (1, u.poly);

    u.loadBtn.setButtonText ("LOAD...");
    u.loadBtn.onClick = [this, index] { chooseLfoWave (index); };
    addToPage (1, u.loadBtn);

    const auto loaded = proc.getLfoWaveName (index);
    u.waveName.setText (loaded.isNotEmpty() ? "USER WAVE: " + loaded : "USER WAVE: EMPTY",
                        juce::dontSendNotification);
    u.waveName.setJustificationType (juce::Justification::left);
    u.waveName.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.55f));
    addToPage (1, u.waveName);

    lfoSyncRaw[(size_t) index] = proc.apvts.getRawParameterValue ("lfo" + n + "sync");
    cachedLfoSync[(size_t) index] = (lfoSyncRaw[(size_t) index] != nullptr)
                                 && (lfoSyncRaw[(size_t) index]->load (std::memory_order_relaxed) > 0.5f);
    u.syncBtn.setButtonText (cachedLfoSync[(size_t) index] ? "SYNC" : "FREE");
    u.destA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, "lfo" + n + "dest", u.dest);
    u.syncA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, "lfo" + n + "sync", u.syncBtn);
    u.retrigA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, "lfo" + n + "retrig", u.retrig);
    u.polyA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, "lfo" + n + "poly", u.poly);

    lfoAmtUniRaw[(size_t) index] = proc.apvts.getRawParameterValue ("lfo" + n + "amtuni");
    cachedLfoAmtUni[(size_t) index] = (lfoAmtUniRaw[(size_t) index] != nullptr)
                                   && (lfoAmtUniRaw[(size_t) index]->load (std::memory_order_relaxed) > 0.5f);
    u.amtUniBtn.setButtonText (cachedLfoAmtUni[(size_t) index] ? "UNI" : "BI");
    u.amtUniA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, "lfo" + n + "amtuni", u.amtUniBtn);

    setupKnob (u.rate,  "RATE",    "lfo" + n + "rate",  KnobFormat::Percent, kCyan, 1);
    u.rate.slider.textFromValueFunction = [this, index, &s = u.rate.slider] (double val)
    {
        if (cachedLfoSync[(size_t) index])
        {
            const double norm = s.valueToProportionOfLength (val);
            const int divIdx = juce::jlimit (0, kNumLfoSyncDivs - 1,
                                             juce::roundToInt (norm * (double) (kNumLfoSyncDivs - 1)));
            return juce::String (kLfoSyncNames[divIdx]);
        }
        return juce::String (val, val >= 10.0 ? 1 : 2) + " Hz";
    };
    u.rate.slider.valueFromTextFunction = [this, index, &s = u.rate.slider] (const juce::String& str)
    {
        if (cachedLfoSync[(size_t) index])
        {
            const auto trimmed = str.trim();
            for (int d = 0; d < kNumLfoSyncDivs; ++d)
            {
                if (trimmed.equalsIgnoreCase (kLfoSyncNames[d]))
                {
                    const double norm = (double) d / (double) (kNumLfoSyncDivs - 1);
                    return s.proportionOfLengthToValue (norm);
                }
            }
        }
        return (double) juce::jlimit (0.01f, 20.0f, str.getFloatValue());
    };
    u.rate.slider.updateText();

    setupKnob (u.amt,   "AMOUNT",  "lfo" + n + "amt",   KnobFormat::Bipolar, kCyan, 1);
    u.amt.attach.reset();
    configureLfoAmtSlider (u.amt.slider, cachedLfoAmtUni[(size_t) index]);
    syncLfoAmtSliderFromParam (u.amt.slider,
                               proc.apvts.getParameter ("lfo" + n + "amt"),
                               cachedLfoAmtUni[(size_t) index]);

    auto draggingAmt = std::make_shared<bool> (false);
    u.amt.slider.onDragStart = [this, index, draggingAmt]
    {
        if (! *draggingAmt)
        {
            *draggingAmt = true;
            const juce::String ln (index + 1);
            if (auto* amtParam = proc.apvts.getParameter ("lfo" + ln + "amt"))
                amtParam->beginChangeGesture();
        }
    };
    u.amt.slider.onDragEnd = [this, index, draggingAmt]
    {
        if (*draggingAmt)
        {
            *draggingAmt = false;
            const juce::String ln (index + 1);
            if (auto* amtParam = proc.apvts.getParameter ("lfo" + ln + "amt"))
                amtParam->endChangeGesture();
        }
    };
    u.amt.slider.onValueChange = [this, index, draggingAmt]
    {
        const juce::String ln (index + 1);
        if (auto* amtParam = proc.apvts.getParameter ("lfo" + ln + "amt"))
        {
            const bool isUni = cachedLfoAmtUni[(size_t) index];
            const double val = lfoUI[index].amt.slider.getValue();
            const float norm = (float) juce::jlimit (0.0, 1.0,
                isUni ? (val / 100.0) : ((val / 100.0 + 1.0) * 0.5));
            if (! *draggingAmt)
                amtParam->beginChangeGesture();
            amtParam->setValueNotifyingHost (norm);
            if (! *draggingAmt)
                amtParam->endChangeGesture();
        }
    };

    u.amtUniBtn.onClick = [this, index]
    {
        const bool nowUni = lfoUI[index].amtUniBtn.getToggleState();
        const juce::String ln (index + 1);
        auto* amtParam = proc.apvts.getParameter ("lfo" + ln + "amt");
        if (amtParam != nullptr)
        {
            const float oldRaw = amtParam->convertFrom0to1 (amtParam->getValue());
            const float newRaw = nowUni
                ? ((oldRaw <= 0.0f) ? -1.0f : juce::jlimit (-1.0f, 1.0f, oldRaw * 2.0f - 1.0f))
                : juce::jlimit (-1.0f, 1.0f, (oldRaw + 1.0f) * 0.5f);
            amtParam->beginChangeGesture();
            amtParam->setValueNotifyingHost (amtParam->convertTo0to1 (newRaw));
            amtParam->endChangeGesture();
        }
        cachedLfoAmtUni[(size_t) index] = nowUni;
        lfoUI[index].amtUniBtn.setButtonText (nowUni ? "UNI" : "BI");
        configureLfoAmtSlider (lfoUI[index].amt.slider, nowUni);
        syncLfoAmtSliderFromParam (lfoUI[index].amt.slider, amtParam, nowUni);
    };
    setupKnob (u.fade,  "FADE IN", "lfo" + n + "fade",  KnobFormat::Percent, kCyan, 1);
    setupKnob (u.phase, "PHASE",   "lfo" + n + "phase", KnobFormat::Percent, kCyan, 1);
}

void MiSinteEditor::loadLfoWaveFile (int index, const juce::File& file)
{
    if (index < 0 || index >= kNumLfos || ! file.existsAsFile())
        return;

    auto& ui = lfoUI[index];
    if (proc.loadLfoWave (index, file))
    {
        ui.waveName.setText ("USER WAVE: " + proc.getLfoWaveName (index),
                             juce::dontSendNotification);
        if (auto* param = proc.apvts.getParameter ("lfo" + juce::String (index + 1) + "wave"))
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost (param->convertTo0to1 (5.0f));
            param->endChangeGesture();
        }
        ui.waveDisplay.refresh();
    }
    else
    {
        ui.waveName.setText ("COULD NOT LOAD FILE", juce::dontSendNotification);
    }
}

void MiSinteEditor::chooseLfoWave (int index)
{
    chooser = std::make_unique<juce::FileChooser> (
        "Choose a single-cycle waveform (WAV, AIFF or FLAC)",
        juce::File(), "*.wav;*.aif;*.aiff;*.flac");

    juce::Component::SafePointer<MiSinteEditor> safe (this);

    chooser->launchAsync (juce::FileBrowserComponent::openMode
                              | juce::FileBrowserComponent::canSelectFiles,
                          [safe, index] (const juce::FileChooser& fc)
    {
        if (safe == nullptr)
            return;

        const auto file = fc.getResult();
        if (file.existsAsFile())
            safe->loadLfoWaveFile (index, file);
    });
}

void MiSinteEditor::scaleLabel (juce::Label& l, float s)
{
    l.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
}

void MiSinteEditor::placeKnob (Knob& k, int x, int y, int w, int sliderH, float s)
{
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

    scaleLabel (k.label, s);
    k.label.setBounds (S (x), S (y), S (w), S (18));

    k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, S (w - 6), S (16));
    k.slider.setBounds (S (x), S (y + 18), S (w), S (sliderH));
}
void MiSinteEditor::layoutLfo (LfoUI& u, int index, float s)
{
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

    const int bx = (index % 2 == 0) ? 24 : 512;
    const int by = kLfoTop + 6 + (index / 2) * kLfoBlockH;

    u.title.setFont (juce::Font (juce::FontOptions (16.0f * s, juce::Font::bold)));
    u.title.setBounds (S (bx), S (by), S (60), S (26));
    u.retrig.setBounds (S (bx + 66), S (by), S (84), S (26));
    u.poly.setBounds (S (bx + 154), S (by), S (68), S (26));
    u.loadBtn.setBounds (S (bx + 228), S (by), S (70), S (26));

    u.waveDisplay.setBounds (S (bx), S (by + 34), S (194), S (68));

    scaleLabel (u.destL, s);
    scaleLabel (u.syncL, s);
    u.waveName.setFont (juce::Font (juce::FontOptions (12.0f * s)));

    u.destL.setBounds   (S (bx),      S (by + 110), S (88),  S (24));
    u.dest.setBounds    (S (bx + 92), S (by + 110), S (102), S (24));
    u.syncL.setBounds   (S (bx),      S (by + 140), S (88),  S (24));
    u.syncBtn.setBounds (S (bx + 92), S (by + 140), S (102), S (24));
    u.waveName.setBounds (S (bx), S (by + 172), S (200), S (20));

    int x = bx + 200;
    for (auto* k : { &u.rate, &u.amt, &u.fade, &u.phase })
    {
        placeKnob (*k, x, by + 34, 66, 124, s);
        x += 66;
    }
    u.amtUniBtn.setBounds (S (bx + 266 + 4), S (by + 180), S (58), S (20));
}

void MiSinteEditor::paint (juce::Graphics& g)
{
    const float s = (float) getWidth() / (float) kDesignW;
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

    juce::ColourGradient bgGrad (juce::Colour (0xff101114), 0.0f, 0.0f,
                                 juce::Colour (0xff14161a), 0.0f, (float) getHeight(), false);
    g.setGradientFill (bgGrad);
    g.fillAll();

    g.setColour (juce::Colour (0xff131519));
    g.fillRect (0, 0, getWidth(), S (kSubTop));
    g.setColour (juce::Colour (0xff2e323b));
    g.drawHorizontalLine (S (39), 0.0f, (float) getWidth());
    g.drawHorizontalLine (S (kSubTop - 1), 0.0f, (float) getWidth());

    g.setColour (juce::Colours::white.withAlpha (0.60f));
    g.setFont (juce::Font (juce::FontOptions (10.5f * s, juce::Font::bold)));
    g.drawText ("VOICES", S (12), S (11), S (46), S (18), juce::Justification::left);

    bool layerHasActive[2] = { false, false };
    for (int layer = 0; layer < 2; ++layer)
    {
        const int baseX = (layer == 0) ? 58 : 94;
        for (int o = 0; o < diffrakt::kNumOscKinds; ++o)
        {
            const bool on = (allOnRaws[(size_t) layer][(size_t) o] != nullptr)
                            && (allOnRaws[(size_t) layer][(size_t) o]->load (std::memory_order_relaxed) > 0.5f);
            if (on)
                layerHasActive[layer] = true;
            g.setColour (on ? diffrakt::oscAccent (o) : juce::Colour (0xff2c303a));
            g.fillEllipse ((float) S (baseX + o * 5), (float) S (32), 3.0f * s, 3.0f * s);
        }
    }

    const auto presetRect = juce::Rectangle<float> ((float) S (266), (float) S (6), (float) S (278), (float) S (26));
    g.setColour (juce::Colour (0xff0c0d10));
    g.fillRoundedRectangle (presetRect, 5.0f * s);
    g.setColour (juce::Colour (0xff343842));
    g.drawRoundedRectangle (presetRect, 5.0f * s, 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.85f));
    g.setFont (juce::Font (juce::FontOptions (11.5f * s)));
    g.drawText ("Default Init", S (276), S (6), S (212), S (26), juce::Justification::centredLeft);

    drawDiffraktLogo (g, (float) S (930), (float) S (4), 30.0f * s);

    g.setColour (juce::Colours::white.withAlpha (0.65f));
    g.setFont (juce::Font (juce::FontOptions (10.5f * s, juce::Font::bold)));
    g.drawText ("OSCILLATOR", S (12), S (47), S (78), S (18), juce::Justification::left);
    for (int l = 0; l < 2; ++l)
    {
        const float ox = (float) S (96 + l * 22);
        const float oy = (float) S (50);
        const float od = 11.0f * s;
        const bool lit = layerHasActive[l];
        const juce::Colour orbCol = lit ? kOrange : juce::Colour (0xff323640);
        if (lit)
        {
            g.setColour (orbCol.withAlpha (0.35f));
            g.fillEllipse (ox - 3.5f * s, oy - 3.5f * s, od + 7.0f * s, od + 7.0f * s);
        }
        g.setColour (orbCol);
        g.fillEllipse (ox, oy, od, od);
        if (l == activeLayer)
        {
            g.setColour (juce::Colours::white.withAlpha (0.75f));
            g.drawEllipse (ox - 1.5f * s, oy - 1.5f * s, od + 3.0f * s, od + 3.0f * s, 1.0f);
        }
    }

    g.setColour (juce::Colours::white.withAlpha (0.60f));
    g.setFont (juce::Font (juce::FontOptions (8.5f * s, juce::Font::bold)));
    g.drawText ("OUTPUT", S (820), S (60), S (160), S (12), juce::Justification::centred);

    auto drawGlassPanel = [&] (int x, int y, int w, int h, const juce::String& title)
    {
        const auto r = juce::Rectangle<float> ((float) S (x), (float) S (y), (float) S (w), (float) S (h));
        const float rad = 9.0f * s;

        g.setColour (juce::Colours::black.withAlpha (0.28f));
        g.drawRoundedRectangle (r.expanded (1.2f), rad + 1.2f, 2.0f);

        juce::ColourGradient glass (juce::Colour (0xff191b20), r.getX(), r.getY(),
                                    juce::Colour (0xff121418), r.getX(), r.getBottom(), false);
        g.setGradientFill (glass);
        g.fillRoundedRectangle (r, rad);

        juce::ColourGradient rim (juce::Colour (0xff3c404a), r.getX(), r.getY(),
                                  juce::Colour (0xff262930), r.getX(), r.getBottom(), false);
        g.setGradientFill (rim);
        g.drawRoundedRectangle (r, rad, 1.15f);

        if (title.isNotEmpty())
        {
            g.setColour (juce::Colours::white.withAlpha (0.72f));
            g.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
            g.drawText (title, S (x + 12), S (y + 6), S (220), S (16), juce::Justification::left);
        }
    };

    if (currentPage == 0)
    {
        const bool isNs      = (activeOscTab == kTabNs);
        const bool isNoise   = isNs && (nsSubTab == 0);
        const bool isSampler = isNs && (nsSubTab == 1);
        const bool isFm      = (activeOscTab == diffrakt::OscFM);

        // Columna izquierda: ROUTING arriba + TUNING abajo (x = 12, w = 272)
        drawGlassPanel (12, 82, 272, 140, "ROUTING");
        drawGlassPanel (12, 228, 272, 148, isNoise ? "NOISE" : "TUNING");
        if (! isNoise && ! isNs && activeOscTab != diffrakt::OscGRA)
        {
            g.setColour (juce::Colours::white.withAlpha (0.62f));
            g.setFont (juce::Font (juce::FontOptions (10.0f * s, juce::Font::bold)));
            g.drawText ("UNISON", S (24), S (294), S (70), S (16), juce::Justification::left);
        }

        // Columna central: visor y controles propios del oscilador (x = 292, w = 416)
        drawGlassPanel (292, 82, 416, 294, {});

        if (cachedNoiseOn || cachedSmpOn)
        {
            g.setColour (kOrange);
            g.fillEllipse ((float) S (700), (float) S (87), 4.5f * s, 4.5f * s);
        }

        // Columna derecha: FILTER (x = 716, w = 272)
        drawGlassPanel (716, 82, 272, 294, isNoise ? "NOISE FILTER" : (isSampler ? "SAMPLER FILTER" : "FILTER"));

        // Fila inferior (y = 384, h = 162)
        const juce::String ampEnvTitle = isFm
            ? ("OP " + juce::String (selectedFmOp + 1) + " ENV")
            : (isNoise ? "NOISE AMP ENV" : (isSampler ? "SAMPLER AMP ENV" : "AMP ENV"));
        drawGlassPanel (12, 384, 272, 162, ampEnvTitle);

        drawGlassPanel (292, 384, 416, 162, "VOICES & MASTER");

        // Indicador MIDI IN dentro de VOICES & MASTER
        const float midX = (float) S (616);
        const float midY = (float) S (454);
        const float midD = 12.0f * s;
        const auto midiCol = juce::Colour (0xffff4eb5).interpolatedWith (juce::Colour (0xff662952), 1.0f - midiLedAlpha * 0.85f);
        g.setColour (midiCol.withAlpha (0.28f + 0.32f * midiLedAlpha));
        g.fillEllipse (midX - 4.0f * s, midY - 4.0f * s, midD + 8.0f * s, midD + 8.0f * s);
        g.setColour (midiCol);
        g.fillEllipse (midX, midY, midD, midD);
        g.setColour (juce::Colours::white.withAlpha (0.72f));
        g.fillEllipse (midX + midD * 0.28f, midY + midD * 0.22f, midD * 0.44f, midD * 0.44f);
        g.setColour (juce::Colours::white.withAlpha (0.65f));
        g.setFont (juce::Font (juce::FontOptions (9.5f * s, juce::Font::bold)));
        g.drawText ("MIDI IN", S (598), S (470), S (48), S (14), juce::Justification::centred);

        drawGlassPanel (716, 384, 272, 162, isNoise ? "NOISE FILTER ENV" : (isSampler ? "SAMPLER FILTER ENV" : "FILTER ENV"));

        if (activeOscTab == 1 && cachedWtName.isNotEmpty())
        {
            g.setColour (kCyan.withAlpha (0.82f));
            g.setFont (juce::Font (juce::FontOptions (10.0f * s, juce::Font::bold)));
            g.drawText (cachedWtName, S (304), S (222), S (392), S (14), juce::Justification::centred);
        }
    }
    else if (currentPage == 1)
    {
        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawVerticalLine (S (500), (float) S (kSubTop + 10), (float) S (548));
        g.drawHorizontalLine (S (kLfoTop + 6 + kLfoBlockH - 12), (float) S (20), (float) S (kDesignW - 20));
    }

    g.setColour (juce::Colour (0xff080a10));
    g.fillRect (0, S (554), getWidth(), getHeight() - S (554));
    g.setColour (juce::Colour (0xff274770).withAlpha (0.75f));
    g.drawHorizontalLine (S (554), 0.0f, (float) getWidth());
}

void MiSinteEditor::paintOverChildren (juce::Graphics&)
{
}

void MiSinteEditor::resized()
{
    const float s = (float) getWidth() / (float) kDesignW;
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

    layerABtn.setBounds     (S (60),  S (7),  S (28), S (22));
    layerBBtn.setBounds     (S (92),  S (7),  S (28), S (22));
    saveBtn.setBounds       (S (146), S (4),  S (48), S (16));
    initBtn.setBounds       (S (198), S (4),  S (48), S (16));
    undoBtn.setBounds       (S (146), S (21), S (48), S (16));
    redoBtn.setBounds       (S (198), S (21), S (48), S (16));
    prevPresetBtn.setBounds (S (492), S (9),  S (22), S (20));
    nextPresetBtn.setBounds (S (516), S (9),  S (22), S (20));
    settingsBtn.setBounds   (S (944), S (8),  S (44), S (22));

    pageOscBtn.setBounds    (S (200), S (44), S (68), S (24));
    pageMsegBtn.setBounds   (S (274), S (44), S (76), S (24));
    pageLfoBtn.setBounds    (S (356), S (44), S (68), S (24));
    pageFxBtn.setBounds     (S (430), S (44), S (82), S (24));
    pageMatrixBtn.setBounds (S (518), S (44), S (78), S (24));
    pageArpBtn.setBounds    (S (602), S (44), S (68), S (24));
    outputVolSlider.setBounds (S (816), S (42), S (168), S (18));

    // --- Columna izquierda: ROUTING (9 Effects + 4 ARPs + Knob MIX) ---
    routingFxLabel.setBounds  (S (22), S (102), S (80), S (14));
    for (int i = 0; i < 10; ++i)
    {
        const int col = i % 5;
        const int row = i / 5;
        routeFxBtn[i].setBounds (S (22 + col * 38), S (118 + row * 23), S (35), S (19));
    }

    routingArpLabel.setBounds (S (22), S (168), S (60), S (14));
    for (int i = 0; i < 4; ++i)
        routeArpBtn[i].setBounds (S (22 + i * 47), S (184), S (44), S (22));

    // Un solo hueco para el knob MIX: los nueve se superponen
    scaleLabel (routeFxMixLabel, s);
    routeFxMixLabel.setBounds (S (214), S (108), S (62), S (18));
    for (auto& k : routeFxMix)
    {
        k.setTextBoxStyle (juce::Slider::TextBoxBelow, false, S (56), S (16));
        k.setBounds (S (214), S (126), S (62), S (76));
    }

    // --- Columna izquierda: TUNING & UNISON ---
    octCtrl.setBounds   (S (20),  S (248), S (50), S (42));
    semiCtrl.setBounds  (S (72),  S (248), S (50), S (42));
    fineCtrl.setBounds  (S (124), S (248), S (50), S (42));
    driftCtrl.setBounds (S (176), S (248), S (50), S (42));
    glideCtrl.setBounds (S (228), S (248), S (50), S (42));

    unisonModeBox.setBounds (S (80),  S (294), S (88), S (19));
    captureBtn.setBounds    (S (171), S (294), S (46), S (19));
    loadChordBtn.setBounds  (S (219), S (294), S (32), S (19));
    chordLabel.setBounds    (S (253), S (294), S (28), S (19));
    chordLabel.setFont (juce::Font (juce::FontOptions (10.0f * s)));

    unisonVoicesCtrl.setBounds (S (20),  S (320), S (62), S (44));
    unisonDetuneCtrl.setBounds (S (84),  S (320), S (62), S (44));
    unisonSpreadCtrl.setBounds (S (148), S (320), S (62), S (44));
    harmTiltCtrl.setBounds     (S (212), S (320), S (62), S (44));

    // --- Columna central: Pestanas de motor (x = 292, w = 416) ---
    oscLedBtn[0].setBounds (S (298), S (90), S (10), S (18));
    oscVaBtn.setBounds     (S (309), S (89), S (34), S (20));
    oscLedBtn[1].setBounds (S (346), S (90), S (10), S (18));
    oscWtBtn.setBounds     (S (357), S (89), S (34), S (20));
    oscLedBtn[2].setBounds (S (394), S (90), S (10), S (18));
    oscFmBtn.setBounds     (S (405), S (89), S (34), S (20));
    oscLedBtn[3].setBounds (S (442), S (90), S (10), S (18));
    oscGraBtn.setBounds    (S (453), S (89), S (38), S (20));
    oscLedBtn[4].setBounds (S (494), S (90), S (10), S (18));
    oscSpBtn.setBounds     (S (505), S (89), S (34), S (20));
    oscLedBtn[5].setBounds (S (542), S (90), S (10), S (18));
    oscFrkBtn.setBounds    (S (553), S (89), S (38), S (20));
    oscLedBtn[6].setBounds (S (594), S (90), S (10), S (18));
    oscKldBtn.setBounds    (S (605), S (89), S (38), S (20));
    oscNsBtn.setBounds     (S (648), S (89), S (52), S (20));

    // --- Sub-conmutador N/S en columna central ---
    nsNoiseLedBtn.setBounds (S (320), S (116), S (14), S (18));
    nsNoiseBtn.setBounds    (S (336), S (115), S (120), S (20));
    nsSmpLedBtn.setBounds   (S (504), S (116), S (14), S (18));
    nsSmpBtn.setBounds      (S (520), S (115), S (130), S (20));

    // Osciloscopio post-filtro en panel izquierdo NOISE + boton orb congelar/reanudar
    noiseScopeDisplay.setBounds   (S (22),  S (252), S (252), S (114));
    noiseScopeFreezeBtn.setBounds (S (256), S (231), S (18),  S (18));

    // Controles Noise en columna central (V3: iconos grandes con degradado + valores sin knob)
    for (int i = 0; i < 6; ++i)
    {
        const int col = i % 3;
        const int row = i / 3;
        noiseTypeBtn[i].setBounds (S (302 + col * 135), S (157 + row * 64), S (126), S (56));
    }
    auto placeNoiseValue = [&] (Knob& k, int x)
    {
        k.label.setFont (juce::Font (juce::FontOptions (10.5f * s, juce::Font::bold)));
        k.label.setBounds  (S (x), S (291), S (90), S (16));
        k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, S (90), S (22));
        k.slider.setBounds (S (x), S (307), S (90), S (22));
    };
    placeNoiseValue (noiseLp,    308);
    placeNoiseValue (noiseHp,    406);
    placeNoiseValue (noiseWidth, 504);
    placeNoiseValue (noiseRate,  602);

    // Visor y controles Sampler en columna central
    samplerDisplay.setBounds (S (304), S (140), S (392), S (116));
    smpModeBox.setBounds     (S (304), S (262), S (150), S (22));
    smpWarpBtn.setBounds     (S (458), S (262), S (62),  S (22));
    smpWarpModeBox.setBounds (S (524), S (262), S (86),  S (22));
    smpSyncBtn.setBounds     (S (614), S (262), S (82),  S (22));
    smpMultiInfoLabel.setBounds (S (304), S (140), S (392), S (116));
    smpSlicerBtn.setBounds   (S (538), S (262), S (76),  S (22));
    smpSlChokeBtn.setBounds  (S (304), S (292), S (82),  S (22));

    // Fila 2 clasica (Slicer OFF)
    placeKnob (smpStart,    306, 288, 64, 46, s);
    placeKnob (smpFormants, 374, 288, 64, 46, s);
    smpWarpInfoLabel.setFont (juce::Font (juce::FontOptions (10.0f * s)));
    smpWarpInfoLabel.setBounds (S (446), S (290), S (158), S (52));

    // Fila 2 Modo Slicer (Slicer ON)
    smpSlModeBox.setBounds   (S (304), S (292), S (82), S (22));
    smpSlHintLabel.setFont   (juce::Font (juce::FontOptions (8.5f * s)));
    smpSlHintLabel.setBounds (S (304), S (316), S (82), S (20));
    placeKnob (smpSlBase,  392, 286, 66, 36, s);
    placeKnob (smpSlCount, 464, 286, 66, 36, s);
    placeKnob (smpSlDecay, 536, 286, 66, 36, s);
    smpSlResetBtn.setBounds  (S (610), S (292), S (86), S (22));
    smpExpandBtn.setBounds   (S (610), S (316), S (86), S (20));
    smpBig.setBounds         (getLocalBounds());
    multiOpenBtn.setBounds   (S (586), S (292), S (110), S (22));
    multiPanel.setBounds     (0, 0, kDesignW, kDesignH);
    multiPanel.setTransform  (juce::AffineTransform::scale ((float) getWidth() / (float) kDesignW));

    // Motor FM en columna central
    fmSubOpsBtn.setBounds      (S (304), S (114), S (192), S (18));
    fmSubTuneBtn.setBounds     (S (504), S (114), S (192), S (18));
    fmAlgoPanel.setBounds      (S (304), S (136), S (392), S (206));
    fmOperatorsPanel.setBounds (S (304), S (136), S (392), S (206));

    // Motor GRANULAR en columna central
    granDisplay.setBounds   (S (304), S (114), S (392), S (84));
    granShapeCap.setBounds  (S (304), S (200), S (74),  S (9));
    granModeCap.setBounds   (S (382), S (200), S (86),  S (9));
    granLinkCap.setBounds   (S (472), S (200), S (86),  S (9));
    granQuantCap.setBounds  (S (562), S (200), S (80),  S (9));
    granDivCap.setBounds    (S (646), S (200), S (50),  S (9));
    granShapeBox.setBounds  (S (304), S (210), S (74),  S (18));
    granModeBox.setBounds   (S (382), S (210), S (86),  S (18));
    granLinkBox.setBounds   (S (472), S (210), S (86),  S (18));
    granQuantBox.setBounds  (S (562), S (210), S (80),  S (18));
    granDivBox.setBounds    (S (646), S (210), S (50),  S (18));

    granLoadBtn.setBounds   (S (304), S (231), S (46),  S (18));
    granAutoBtn.setBounds   (S (354), S (231), S (46),  S (18));
    granSyncBtn.setBounds   (S (404), S (231), S (44),  S (18));
    granKeyBtn.setBounds    (S (452), S (231), S (58),  S (18));
    granInfoLabel.setBounds (S (516), S (231), S (180), S (18));

    placeKnob (granPos,     304, 251, 76, 36, s);
    placeKnob (granScan,    383, 251, 76, 36, s);
    placeKnob (granSize,    462, 251, 76, 36, s);
    placeKnob (granDens,    541, 251, 76, 36, s);
    placeKnob (granJitter,  620, 251, 76, 36, s);
    placeKnob (granSpray,   304, 298, 76, 36, s);
    placeKnob (granPSpray,  383, 298, 76, 36, s);
    placeKnob (granReverse, 462, 298, 76, 36, s);
    placeKnob (granSpread,  541, 298, 76, 36, s);
    placeKnob (granGain,    620, 298, 76, 36, s);

    // Oscilador ESPECTRAL en columna central
    spDisplay.setBounds    (S (304), S (114), S (392), S (94));
    spModeBox.setBounds    (S (308), S (116), S (92),  S (17));
    spFTypeBox.setBounds   (S (304), S (212), S (104), S (19));
    spLoadBtn.setBounds    (S (414), S (212), S (74),  S (19));
    spLoopBtn.setBounds    (S (494), S (212), S (60),  S (19));
    spExpandBtn.setBounds  (S (622), S (212), S (74),  S (19));
    spABtn.setBounds       (S (304), S (212), S (32),  S (19));
    spBBtn.setBounds       (S (340), S (212), S (32),  S (19));
    spPresetBox.setBounds  (S (378), S (212), S (114), S (19));
    spRndBtn.setBounds     (S (498), S (212), S (46),  S (19));
    spAudioBtn.setBounds   (S (550), S (212), S (64),  S (19));
    spBig.setBounds (getLocalBounds());

    placeKnob (spRPos,   304, 234, 76, 40, s);
    placeKnob (spRSpeed, 383, 234, 76, 40, s);
    placeKnob (spRCoh,   462, 234, 76, 40, s);
    placeKnob (spRTilt,  541, 234, 76, 40, s);
    placeKnob (spRBlur,  620, 234, 76, 40, s);
    placeKnob (spRShift, 304, 292, 76, 40, s);
    placeKnob (spFCut,   383, 292, 76, 40, s);
    placeKnob (spFWid,   462, 292, 76, 40, s);
    placeKnob (spGain,   541, 292, 76, 40, s);
    placeKnob (spStereo, 620, 292, 76, 40, s);

    placeKnob (spMorph,   304, 234, 76, 40, s);
    placeKnob (spScan,    383, 234, 76, 40, s);
    placeKnob (spTilt,    462, 234, 76, 40, s);
    placeKnob (spFormPos, 541, 234, 76, 40, s);
    placeKnob (spFormAmt, 620, 234, 76, 40, s);
    placeKnob (spComb,    304, 292, 76, 40, s);
    placeKnob (spBlur,    383, 292, 76, 40, s);
    placeKnob (spShift,   462, 292, 76, 40, s);
    placeKnob (spPhase,   541, 292, 76, 40, s);

    // Oscilador FRAKMENTS en columna central
    frkDisplay.setBounds    (S (304), S (114), S (392), S (92));
    frkLoadBtn.setBounds    (S (304), S (209), S (58),  S (18));
    frkAutoBtn.setBounds    (S (366), S (209), S (58),  S (18));
    frkRndBtn.setBounds     (S (428), S (209), S (48),  S (18));
    frkExpandBtn.setBounds  (S (480), S (209), S (62),  S (18));
    frkGrainLabel.setFont   (juce::Font (juce::FontOptions (9.5f * s, juce::Font::bold)));
    frkGrainLabel.setBounds (S (546), S (209), S (150), S (18));
    frkBig.setBounds        (getLocalBounds());

    placeKnob (frkPos,       304, 230, 64, 42, s);
    placeKnob (frkStraight,  370, 230, 64, 42, s);
    placeKnob (frkDetail,    436, 230, 64, 42, s);
    placeKnob (frkNoise,     502, 230, 64, 42, s);
    placeKnob (frkOrganic,   568, 230, 64, 42, s);
    placeKnob (frkSpread,    634, 230, 64, 42, s);
    placeKnob (frkFmAmt,     304, 290, 64, 42, s);
    placeKnob (frkFmRatio,   370, 290, 64, 42, s);
    placeKnob (frkNodeLevel, 436, 290, 64, 42, s);
    placeKnob (frkNodePitch, 502, 290, 64, 42, s);
    placeKnob (frkNodePan,   568, 290, 64, 42, s);
    placeKnob (frkGain,      634, 290, 64, 42, s);

    // Oscilador KLOUDS en columna central
    kldDisplay.setBounds       (S (304), S (114), S (392), S (92));
    kldLoadBtn.setBounds       (S (304), S (209), S (48),  S (18));
    kldSliceMinusBtn.setBounds (S (356), S (209), S (40),  S (18));
    kldSlicePlusBtn.setBounds  (S (400), S (209), S (40),  S (18));
    kldAutoBtn.setBounds       (S (444), S (209), S (46),  S (18));
    kldExpandBtn.setBounds     (S (494), S (209), S (58),  S (18));
    kldGrainLabel.setFont      (juce::Font (juce::FontOptions (9.5f * s, juce::Font::bold)));
    kldGrainLabel.setBounds    (S (556), S (209), S (140), S (18));
    kldBig.setBounds           (getLocalBounds());

    placeKnob (kldPos,         304, 230, 76, 42, s);
    placeKnob (kldNodePitch,   383, 230, 76, 42, s);
    placeKnob (kldNodeSize,    462, 230, 76, 42, s);
    placeKnob (kldNodeDensity, 541, 230, 76, 42, s);
    placeKnob (kldNodeSpray,   620, 230, 76, 42, s);
    placeKnob (kldNodeSpread,  304, 290, 76, 42, s);
    placeKnob (kldNodeDetail,  383, 290, 76, 42, s);
    placeKnob (kldNodeNoise,   462, 290, 76, 42, s);
    placeKnob (kldNodePan,     541, 290, 76, 42, s);
    placeKnob (kldNodeLevel,   620, 290, 76, 42, s);

    // Visor principal VA / WT en columna central
    waveDisplay.setBounds (S (304), S (116), S (392), S (104));
    oscVolLabel.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
    oscPanLabel.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
    for (auto* l : { &oscPanLeftLabel, &oscPanRightLabel })
        l->setFont (juce::Font (juce::FontOptions (9.5f * s, juce::Font::bold)));

    // Controles VA debajo del visor
    placeKnob (pulseWidth, 316, 236, 80, 88, s);
    placeKnob (syncFreq,   404, 236, 80, 88, s);
    syncBtn.setBounds (S (492), S (262), S (74), S (22));
    placeKnob (vaTiltKnob, 594, 236, 80, 88, s);
    // Controles WT debajo del visor
    placeKnob (wtPos,     310, 236, 94, 88, s);
    placeKnob (wtInterp,  412, 236, 94, 88, s);
    placeKnob (wtWarpAmt, 514, 236, 94, 88, s);
    wtWarpModeBtn.setBounds (S (622), S (236), S (74), S (20));
    wtMorphBtn.setBounds    (S (622), S (262), S (74), S (20));
    wtOneShotBtn.setBounds  (S (622), S (288), S (74), S (20));
    wtHqBtn.setBounds       (S (622), S (314), S (28), S (20));
    // Columna derecha: FILTER
    filterDisplay.setBounds  (S (726), S (108), S (252), S (114));
    filterSlotABtn.setBounds (S (726), S (227), S (24),  S (20));
    filterSlotBBtn.setBounds (S (753), S (227), S (24),  S (20));
    filterBox.setBounds      (S (781), S (227), S (114), S (20));
    filterRstBtn.setBounds   (S (899), S (227), S (32),  S (20));
    filterToolsBtn.setBounds (S (934), S (227), S (44),  S (20));
    keyTrackCtrl.setBounds    (S (724), S (256), S (84), S (48));
    filterDriveCtrl.setBounds (S (810), S (256), S (84), S (48));
    filterMorphCtrl.setBounds (S (896), S (256), S (84), S (48));
    cutoffCtrl.setBounds      (S (724), S (312), S (84), S (48));
    resoCtrl.setBounds        (S (810), S (312), S (84), S (48));
    envAmtCtrl.setBounds      (S (896), S (312), S (84), S (48));
    // Fila inferior: AMP ENV grafico (izquierda) + VOICES & MASTER (centro) + FILTER ENV grafico (derecha)
    ampAdsrDisplay.setBounds (S (22), S (408), S (252), S (128));
    polyLabel.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
    polyLabel.setBounds   (S (330), S (430), S (110), S (18));
    polyBox.setBounds     (S (330), S (452), S (110), S (24));
    softClipBtn.setBounds (S (464), S (454), S (100), S (22));
    filterAdsrDisplay.setBounds (S (726), S (408), S (252), S (128));

    for (int i = 0; i < kNumLfos; ++i)
        layoutLfo (lfoUI[i], i, s);

    effectsPage.setBounds (0, S (kSubTop), S (1000), S (EffectsPage::kDesignH));
    msegPage.setBounds (0, S (kSubTop), S (1000), S (EffectsPage::kDesignH));
    arpsPage.setBounds (0, S (kSubTop), S (1000), S (EffectsPage::kDesignH));
    placeholderLabel.setBounds (0, S (kSubTop), getWidth(), S (EffectsPage::kDesignH));
    keyboardBar.setBounds (0, S (556), getWidth(), getHeight() - S (556));

    updateOscVisibility();
}

void MiSinteEditor::openSamplerEditor()
{
    smpBig.setBounds (getLocalBounds());
    smpBig.refresh();
    smpBig.setVisible (true);
    smpBig.toFront (true);
    smpBig.grabKeyboardFocus();
}

void MiSinteEditor::closeSamplerEditor()
{
    smpBig.setVisible (false);
    samplerDisplay.repaint();
    repaint();
}
