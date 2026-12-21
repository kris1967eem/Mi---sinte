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
      samplerDisplay (p.apvts,
                      p.getSamplerPlayheadPtr(),
                      [this] { return proc.getSamplerData(); },
                      [this] (const juce::File& f) { loadSamplerFile (f); }),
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
      filterAdsrDisplay (p.apvts),
      effectsPage (p.apvts, p.getEffectChain()),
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
            "El navegador y guardado de presets por categorias llega en la Fase 4.");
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
    oscVolLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
    oscVolLabel.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
    addToPage (0, oscVolLabel);

    oscVolSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    oscVolSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    oscVolSlider.setColour (juce::Slider::trackColourId, kOrange);
    addToPage (0, oscVolSlider);

    syncBtn.setClickingTogglesState (true);
    resetBtn.setClickingTogglesState (true);
    addToPage (0, syncBtn);
    addToPage (0, resetBtn);

    const auto defP = diffrakt::unitPrefix (0, 0);
    setupKnob (pulseWidth, "PW",    defP + "pw",       KnobFormat::Percent, kOrange);
    setupKnob (syncFreq,   "FREQ",  defP + "syncfreq", KnobFormat::Percent, kOrange);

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

    setupKnob (octave, "OCT",   defP + "oct",   KnobFormat::Discrete, kAmber);
    setupKnob (semi,   "SEMI",  defP + "semi",  KnobFormat::Discrete, kAmber);
    setupKnob (fine,   "FINE",  defP + "fine",  KnobFormat::Bipolar,  kAmber);
    setupKnob (drift,  "DRIFT", defP + "drift", KnobFormat::Percent,  kAmber);
    setupKnob (glide,  "GLIDE", defP + "glide", KnobFormat::Percent,  kAmber);

    fillCombo (proc.apvts, unisonModeBox, defP + "umode");
    addToPage (0, unisonModeBox);

    setupKnob (unisonVoices, "VOICES", defP + "unison",  KnobFormat::Discrete, kCyan);
    setupKnob (unisonDetune, "DETUNE", defP + "udetune", KnobFormat::Percent,  kCyan);
    setupKnob (unisonSpread, "SPREAD", defP + "ustereo", KnobFormat::Percent,  kCyan);
    setupKnob (harmTilt,     "TILT",   defP + "uharm",   KnobFormat::Percent,  kCyan);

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

    setupKnob (attack,  "ATTACK",  defP + "attack",  KnobFormat::Percent, kGreen);
    setupKnob (decay,   "DECAY",   defP + "decay",   KnobFormat::Percent, kGreen);
    setupKnob (sustain, "SUSTAIN", defP + "sustain", KnobFormat::Percent, kGreen);
    setupKnob (release, "RELEASE", defP + "release", KnobFormat::Percent, kGreen);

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
            rebindKnob (attack,  opP + "a");
            rebindKnob (decay,   opP + "d");
            rebindKnob (sustain, opP + "s");
            rebindKnob (release, opP + "r");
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

    if (isFm)
    {
        const juce::String opP = p + "op" + juce::String (selectedFmOp + 1) + "_";
        rebindKnob (attack,  opP + "a");
        rebindKnob (decay,   opP + "d");
        rebindKnob (sustain, opP + "s");
        rebindKnob (release, opP + "r");
    }
    else
    {
        rebindKnob (attack,  p + "attack");
        rebindKnob (decay,   p + "decay");
        rebindKnob (sustain, p + "sustain");
        rebindKnob (release, p + "release");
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
        rebindKnob (octave, p + "oct");
        rebindKnob (semi,   p + "semi");
        rebindKnob (fine,   p + "fine");
    }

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
        rebindKnob (drift, p + "drift");
        rebindKnob (glide, p + "glide");

        unisonModeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
            proc.apvts, p + "umode", unisonModeBox);

        rebindKnob (unisonVoices, p + "unison");
        rebindKnob (unisonDetune, p + "udetune");
        rebindKnob (unisonSpread, p + "ustereo");
        rebindKnob (harmTilt,     p + "uharm");

        if (unitOsc == diffrakt::OscVA)
        {
            syncA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, p + "oscsync", syncBtn);
            rebindKnob (pulseWidth, p + "pw");
            rebindKnob (syncFreq,   p + "syncfreq");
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
            "Arrastra .WAV o .MP3 al visor.\nActiva WARP para mantener la duracion al cambiar de nota.",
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
    const int w    = (waveRaw != nullptr)        ? (int) waveRaw->load() : 0;
    const bool sy  = (syncRaw != nullptr)        && (syncRaw->load() > 0.5f);
    const int m    = (modeRaw != nullptr)        ? (int) modeRaw->load() : 0;
    const bool uo  = (unitOnRaw != nullptr)      && (unitOnRaw->load (std::memory_order_relaxed) > 0.5f);
    const int mm   = (wtMorphRaw != nullptr)     ? (int) wtMorphRaw->load() : 0;
    const int wm   = (wtWarpRaw != nullptr)      ? juce::roundToInt (wtWarpRaw->load()) : 0;
    const int nt   = (noiseTypeRaw != nullptr)   ? (int) noiseTypeRaw->load() : 0;
    const bool no  = (noiseOnRaw != nullptr)     && (noiseOnRaw->load (std::memory_order_relaxed) > 0.5f);
    const bool so  = (smpOnRaw != nullptr)       && (smpOnRaw->load (std::memory_order_relaxed) > 0.5f);
    const bool sw  = (smpWarpRaw != nullptr)     && (smpWarpRaw->load (std::memory_order_relaxed) > 0.5f);
    const int swm  = (smpWarpModeRaw != nullptr) ? (int) smpWarpModeRaw->load (std::memory_order_relaxed) : 2;
    const bool gs  = (graSyncRaw != nullptr)     && (graSyncRaw->load (std::memory_order_relaxed) > 0.5f);

    if (! cachedValid || gs != cachedGraSync || w != cachedWave || sy != cachedSync || m != cachedMode
        || uo != cachedUnitOn || mm != cachedWtMorph || wm != cachedWtWarp
        || nt != cachedNoiseType || no != cachedNoiseOn || so != cachedSmpOn
        || sw != cachedSmpWarp || swm != cachedSmpWarpMode)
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

    if (midiLedAlpha > 0.02f || outMeterLevel > 0.01f)
        repaint (0, 0, getWidth(), juce::roundToInt (80.0f * (float) getWidth() / (float) kDesignW));
}

void MiSinteEditor::setKnobEnabled (Knob& k, bool enabled)
{
    k.slider.setEnabled (enabled);
    k.slider.setAlpha (enabled ? 1.0f : 0.4f);
    k.label.setAlpha (enabled ? 1.0f : 0.4f);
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
    setKnobEnabled (wtWarpAmt,  cachedWtWarp != 0);
    setKnobEnabled (harmTilt,   cachedMode == 8);
    setKnobEnabled (noiseRate,  cachedNoiseType >= 4);
    setKnobEnabled (granDens,   true);
    granDens.label.setText (cachedGraSync ? "GRAINS" : "DENSITY", juce::dontSendNotification);
    granDens.slider.updateText();
    granDivBox.setEnabled (cachedGraSync);
    granDivBox.setAlpha (cachedGraSync ? 1.0f : 0.4f);

    smpWarpModeBox.setEnabled (cachedSmpWarp);
    smpWarpModeBox.setAlpha (cachedSmpWarp ? 1.0f : 0.4f);
    smpSyncBtn.setEnabled (cachedSmpWarp);
    smpSyncBtn.setAlpha (cachedSmpWarp ? 1.0f : 0.4f);
    setKnobEnabled (smpFormants, cachedSmpWarp && cachedSmpWarpMode == 2);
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
    oscVolSlider.setAlpha (cachedUnitOn ? 1.0f : 0.45f);
    oscVolLabel.setAlpha (cachedUnitOn ? 0.85f : 0.45f);
    const bool showVol = onOsc && (isVa || isWt || isFm || isGra || isSp || isFrk || isKld || isNoise || isSampler);
    oscVolLabel.setVisible (showVol);
    oscVolSlider.setVisible (showVol);

    if (isNoise)
    {
        oscVolLabel.setBounds  (S (22), S (198), S (30),  S (16));
        oscVolSlider.setBounds (S (54), S (197), S (262), S (18));
    }
    else if (isSampler || isFm || isGra || isSp || isFrk || isKld)
    {
        oscVolLabel.setBounds  (S (22), S (344), S (30),  S (16));
        oscVolSlider.setBounds (S (54), S (343), S (262), S (18));
    }
    else
    {
        oscVolLabel.setBounds  (S (22), S (221), S (30),  S (16));
        oscVolSlider.setBounds (S (54), S (220), S (262), S (18));
    }

    waveDisplay.setVisible (onOsc && ! isNs && ! isFm && ! isGra && ! isSp && ! isFrk && ! isKld);

    // Controles del oscilador KLOUDS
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

    // Controles del oscilador FRAKMENTS
    frkDisplay.setVisible    (onOsc && isFrk);
    frkLoadBtn.setVisible    (onOsc && isFrk);
    frkAutoBtn.setVisible    (onOsc && isFrk);
    frkRndBtn.setVisible     (onOsc && isFrk);
    frkExpandBtn.setVisible  (onOsc && isFrk);
    frkGrainLabel.setVisible (onOsc && isFrk);
    for (auto* k : { &frkPos, &frkStraight, &frkDetail, &frkNoise, &frkOrganic, &frkSpread,
                     &frkFmAmt, &frkFmRatio, &frkNodeLevel, &frkNodePitch, &frkNodePan, &frkGain })
        setKnobVisible (*k, onOsc && isFrk);
    // Controles del oscilador espectral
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

    // Controles Granular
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

    // Sub-conmutador N/S
    nsNoiseLedBtn.setVisible (onOsc && isNs);
    nsNoiseBtn.setVisible    (onOsc && isNs);
    nsSmpLedBtn.setVisible   (onOsc && isNs);
    nsSmpBtn.setVisible      (onOsc && isNs);

    // Controles Noise
    for (int i = 0; i < 6; ++i)
        noiseTypeBtn[i].setVisible (onOsc && isNoise);
    setKnobVisible (noiseLp,    onOsc && isNoise);
    setKnobVisible (noiseHp,    onOsc && isNoise);
    setKnobVisible (noiseWidth, onOsc && isNoise);
    setKnobVisible (noiseRate,  onOsc && isNoise);

    // Controles Sampler
    samplerDisplay.setVisible   (onOsc && isSampler);
    setKnobVisible (smpStart,    onOsc && isSampler);
    setKnobVisible (smpFormants, onOsc && isSampler);
    smpWarpBtn.setVisible       (onOsc && isSampler);
    smpWarpModeBox.setVisible   (onOsc && isSampler);
    smpSyncBtn.setVisible       (onOsc && isSampler);
    smpWarpInfoLabel.setVisible (onOsc && isSampler);

    // Controles FM
    fmAlgoPanel.setVisible      (onOsc && isFm);
    fmSubOpsBtn.setVisible      (onOsc && isFm);
    fmSubTuneBtn.setVisible     (onOsc && isFm);
    fmOperatorsPanel.setVisible (onOsc && isFmOps);
    fmSubOpsBtn.setToggleState  (fmSubTab == 0, juce::dontSendNotification);
    fmSubTuneBtn.setToggleState (fmSubTab == 1, juce::dontSendNotification);

    // Controles VA / WT
    setKnobVisible (pulseWidth, onOsc && isVa);
    setKnobVisible (syncFreq,   onOsc && isVa);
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
        resetBtn.setBounds (S (242), S (342), S (68), S (17));
    }
    else if (isFm)
    {
        resetBtn.setOnColour (kGreen, juce::Colour (0xff0d1808));
        resetBtn.setBounds (S (242), S (282), S (68), S (22));
    }
    else
    {
        resetBtn.setOnColour (kOrange, juce::Colour (0xff1a1006));
        resetBtn.setBounds (S (222), S (304), S (66), S (22));
    }

    const bool showTune = onOsc && ! isNoise && ! isFmOps;
    setKnobVisible (octave, showTune);
    setKnobVisible (semi,   showTune);
    setKnobVisible (fine,   showTune);
    setKnobVisible (drift,  onOsc && ! isNs && ! isFmOps && ! isGra);
    setKnobVisible (glide,  onOsc && ! isNs && ! isFmOps);

    const bool showUnison = onOsc && ! isNs && ! isFmOps && ! isGra;
    unisonModeBox.setVisible (showUnison);
    setKnobVisible (unisonVoices, showUnison);
    setKnobVisible (unisonDetune, showUnison);
    setKnobVisible (unisonSpread, showUnison);
    setKnobVisible (harmTilt,     showUnison);

    if (isSp || isFrk || isKld)
    {
        unisonModeBox.setBounds (S (20),  S (240), S (110), S (20));
        captureBtn.setBounds    (S (134), S (240), S (66),  S (20));
        loadChordBtn.setBounds  (S (204), S (240), S (44),  S (20));
        chordLabel.setBounds    (S (252), S (240), S (66),  S (20));
        placeKnob (unisonVoices, 22,  262, 70, 60, s);
        placeKnob (unisonDetune, 96,  262, 70, 60, s);
        placeKnob (unisonSpread, 170, 262, 70, 60, s);
        placeKnob (harmTilt,     244, 262, 70, 60, s);
    }
    else
    {
        unisonModeBox.setBounds (S (416), S (204), S (118), S (22));
        captureBtn.setBounds    (S (538), S (204), S (66),  S (22));
        loadChordBtn.setBounds  (S (608), S (204), S (44),  S (22));
        chordLabel.setBounds    (S (655), S (204), S (48),  S (22));
        placeKnob (unisonVoices, 352, kMidY, kKnobW, kDialH, s);
        placeKnob (unisonDetune, 440, kMidY, kKnobW, kDialH, s);
        placeKnob (unisonSpread, 528, kMidY, kKnobW, kDialH, s);
        placeKnob (harmTilt,     616, kMidY, kKnobW, kDialH, s);
    }
}

void MiSinteEditor::updateChordControls()
{
    const bool show = (currentPage == 0)
                   && (activeOscTab < kTabNs)
                   && (activeOscTab != diffrakt::OscGRA)
                   && ! (activeOscTab == diffrakt::OscFM && fmSubTab == 0)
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

    const bool isPlaceholder = (page >= 3);
    placeholderLabel.setVisible (isPlaceholder);
    if (page == 3)      placeholderLabel.setText ("MSEGs (4 Envolventes Multisegmento) - Fase 3", juce::dontSendNotification);
    else if (page == 4) placeholderLabel.setText ("MODULATION MATRIX - Fase 3", juce::dontSendNotification);
    else if (page == 5) placeholderLabel.setText ("ARPs (4 Arpegiadores) - Fase 4", juce::dontSendNotification);
    else if (page == 6) placeholderLabel.setText ("SETTINGS (Asignacion Global) - Fase 4", juce::dontSendNotification);

    updateOscVisibility();
    updateChordControls();
    repaint();
}

void MiSinteEditor::setupKnob (Knob& k, const juce::String& text, const juce::String& paramID,
                               KnobFormat format, juce::Colour accent, int page)
{
    k.format = format;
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

    juce::ColourGradient bgGrad (juce::Colour (0xff090c14), 0.0f, 0.0f,
                                 juce::Colour (0xff0e1422), 0.0f, (float) getHeight(), false);
    g.setGradientFill (bgGrad);
    g.fillAll();

    juce::ColourGradient ambientGlow (juce::Colour (0xff1c5b96).withAlpha (0.20f),
                                      (float) getWidth() * 0.5f, (float) S (240),
                                      juce::Colours::transparentBlack,
                                      (float) getWidth() * 0.5f, (float) S (550), true);
    g.setGradientFill (ambientGlow);
    g.fillRect (0, 0, getWidth(), getHeight());

    g.setColour (juce::Colour (0xff0c1019).withAlpha (0.88f));
    g.fillRect (0, 0, getWidth(), S (kSubTop));
    g.setColour (juce::Colour (0xff274770).withAlpha (0.75f));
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
            g.setColour (on ? diffrakt::oscAccent (o) : juce::Colour (0xff2c3346));
            g.fillEllipse ((float) S (baseX + o * 5), (float) S (32), 3.0f * s, 3.0f * s);
        }
    }

    const auto presetRect = juce::Rectangle<float> ((float) S (266), (float) S (6), (float) S (278), (float) S (26));
    g.setColour (juce::Colour (0xff070a10));
    g.fillRoundedRectangle (presetRect, 5.0f * s);
    g.setColour (juce::Colour (0xff2a4870));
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
        const juce::Colour orbCol = lit ? kOrange : juce::Colour (0xff2f3648);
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

    const float midX = (float) S (746);
    const float midY = (float) S (46);
    const float midD = 12.0f * s;
    const auto midiCol = juce::Colour (0xffff4eb5).interpolatedWith (juce::Colour (0xff662952), 1.0f - midiLedAlpha * 0.85f);
    g.setColour (midiCol.withAlpha (0.28f + 0.32f * midiLedAlpha));
    g.fillEllipse (midX - 4.0f * s, midY - 4.0f * s, midD + 8.0f * s, midD + 8.0f * s);
    g.setColour (midiCol);
    g.fillEllipse (midX, midY, midD, midD);
    g.setColour (juce::Colours::white.withAlpha (0.72f));
    g.fillEllipse (midX + midD * 0.28f, midY + midD * 0.22f, midD * 0.44f, midD * 0.44f);

    g.setColour (juce::Colours::white.withAlpha (0.60f));
    g.setFont (juce::Font (juce::FontOptions (8.5f * s, juce::Font::bold)));
    g.drawText ("MIDI IN", S (728), S (60), S (48), S (12), juce::Justification::centred);
    g.drawText ("OUTPUT",  S (820), S (60), S (160), S (12), juce::Justification::centred);

    auto drawGlassPanel = [&] (int x, int y, int w, int h, const juce::String& title)
    {
        const auto r = juce::Rectangle<float> ((float) S (x), (float) S (y), (float) S (w), (float) S (h));
        const float rad = 9.0f * s;

        g.setColour (juce::Colour (0xff2b88d8).withAlpha (0.09f));
        g.drawRoundedRectangle (r.expanded (2.0f), rad + 2.0f, 3.0f);
        g.setColour (juce::Colour (0xff3aaeff).withAlpha (0.14f));
        g.drawRoundedRectangle (r.expanded (0.8f), rad + 0.8f, 1.5f);

        juce::ColourGradient glass (juce::Colour (0xff131926).withAlpha (0.94f), r.getX(), r.getY(),
                                    juce::Colour (0xff0b0f18).withAlpha (0.96f), r.getX(), r.getBottom(), false);
        g.setGradientFill (glass);
        g.fillRoundedRectangle (r, rad);

        juce::ColourGradient rim (juce::Colour (0xff3b7bb8).withAlpha (0.75f), r.getX(), r.getY(),
                                  juce::Colour (0xff1f3654).withAlpha (0.55f), r.getX(), r.getBottom(), false);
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
        const bool isFmOps   = isFm && (fmSubTab == 0);
        const bool isGra     = (activeOscTab == diffrakt::OscGRA);

        drawGlassPanel (12, 82, 316, 294, {});

        if (cachedNoiseOn || cachedSmpOn)
        {
            g.setColour (kOrange);
            g.fillEllipse ((float) S (312), (float) S (87), 4.5f * s, 4.5f * s);
        }

        if (isNoise)
        {
            drawGlassPanel (336, 82, 372, 294, "GLOBAL NOISE");
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            g.setFont (juce::Font (juce::FontOptions (11.5f * s)));
            g.drawText ("Sin Tuning ni Unison\nUsa el Filtro y las Envolventes propias",
                        S (350), S (150), S (344), S (120), juce::Justification::centred);
        }
        else if (isSampler)
        {
            drawGlassPanel (336, 82, 372, 110, "SAMPLER TUNING");
            drawGlassPanel (336, 198, 372, 178, "GLOBAL SAMPLER");
        }
        else if (isFmOps)
        {
            drawGlassPanel (336, 82, 372, 294, "FM OPERATORS");
        }
        else
        {
            drawGlassPanel (336, 82, 372, 110, "TUNING");
            drawGlassPanel (336, 198, 372, 178, isGra ? "GRAIN ENGINE"
                                            : (activeOscTab == diffrakt::OscSP ? "SPECTRAL ENGINE"
                                            : (activeOscTab == diffrakt::OscFRK ? "FRAKMENTS ENGINE"
                                            : (activeOscTab == diffrakt::OscKLD ? "KLOUDS ENGINE" : "UNISON"))));
        }

        drawGlassPanel (716, 82, 272, 294, isNoise ? "NOISE FILTER" : (isSampler ? "SAMPLER FILTER" : "FILTER"));

        const juce::String ampEnvTitle = isFm
            ? ("OP " + juce::String (selectedFmOp + 1) + " ADSR")
            : (isNoise ? "NOISE AMP ENV" : (isSampler ? "SAMPLER AMP ENV" : "AMP ENV"));
        drawGlassPanel (12, 384, 316, 162, ampEnvTitle);

        drawGlassPanel (336, 384, 372, 162, "VOICES & MASTER");
        drawGlassPanel (716, 384, 272, 162, isNoise ? "NOISE FILTER ENV" : (isSampler ? "SAMPLER FILTER ENV" : "FILTER ENV"));

        if (! isNs && ! isFm && ! isGra && activeOscTab != diffrakt::OscSP && activeOscTab != diffrakt::OscFRK && activeOscTab != diffrakt::OscKLD)
        {
            g.setColour (activeOscTab == 1 ? kCyan.withAlpha (0.82f) : juce::Colours::white.withAlpha (0.42f));
            g.setFont (juce::Font (juce::FontOptions (10.5f * s)));
            const juce::String cap = (activeOscTab == 1)
                ? (cachedWtName.isNotEmpty() ? cachedWtName : juce::String ("DROP WAV / AIFF"))
                : (activeOscTab == 0 ? juce::String ("WAVEFORM") : juce::String ("FASE 2"));
            g.drawText (cap, S (22), S (204), S (294), S (14), juce::Justification::centred);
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
void MiSinteEditor::paintOverChildren (juce::Graphics& g)
{
    if (currentPage != 0)
        return;

    const float s = (float) getWidth() / (float) kDesignW;

    auto drawX = [&] (const Knob& k)
    {
        if (! k.slider.isVisible() || k.slider.isEnabled())
            return;

        const auto area = k.slider.getBounds().toFloat().withTrimmedBottom (16.0f * s);
        const auto c = area.getCentre();
        const float r = juce::jmin (area.getWidth(), area.getHeight()) * 0.2f;

        g.setColour (juce::Colours::white.withAlpha (0.50f));
        g.drawEllipse (c.x - r * 1.5f, c.y - r * 1.5f, r * 3.0f, r * 3.0f, 1.2f);
        g.drawLine (c.x - r * 0.7f, c.y - r * 0.7f, c.x + r * 0.7f, c.y + r * 0.7f, 1.6f);
        g.drawLine (c.x - r * 0.7f, c.y + r * 0.7f, c.x + r * 0.7f, c.y - r * 0.7f, 1.6f);
    };

    drawX (pulseWidth);
    drawX (syncFreq);
    drawX (wtWarpAmt);
    if (activeOscTab != diffrakt::OscKLD && activeOscTab != diffrakt::OscFRK && activeOscTab != diffrakt::OscSP)
    {
        if (harmTilt.slider.isVisible() && ! harmTilt.slider.isEnabled())
            drawX (harmTilt);
    }
    drawX (noiseRate);
    drawX (smpFormants);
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
    pageLfoBtn.setBounds    (S (274), S (44), S (68), S (24));
    pageFxBtn.setBounds     (S (348), S (44), S (82), S (24));
    pageMsegBtn.setBounds   (S (436), S (44), S (76), S (24));
    pageMatrixBtn.setBounds (S (518), S (44), S (78), S (24));
    pageArpBtn.setBounds    (S (602), S (44), S (68), S (24));
    outputVolSlider.setBounds (S (816), S (42), S (168), S (18));

    oscLedBtn[0].setBounds (S (14),  S (90), S (10), S (18));
    oscVaBtn.setBounds     (S (24),  S (89), S (24), S (20));
    oscLedBtn[1].setBounds (S (50),  S (90), S (10), S (18));
    oscWtBtn.setBounds     (S (60),  S (89), S (24), S (20));
    oscLedBtn[2].setBounds (S (86),  S (90), S (10), S (18));
    oscFmBtn.setBounds     (S (96),  S (89), S (24), S (20));
    oscLedBtn[3].setBounds (S (122), S (90), S (10), S (18));
    oscGraBtn.setBounds    (S (132), S (89), S (28), S (20));
    oscLedBtn[4].setBounds (S (162), S (90), S (10), S (18));
    oscSpBtn.setBounds     (S (172), S (89), S (24), S (20));
    oscLedBtn[5].setBounds (S (198), S (90), S (10), S (18));
    oscFrkBtn.setBounds    (S (208), S (89), S (28), S (20));
    oscLedBtn[6].setBounds (S (238), S (90), S (10), S (18));
    oscKldBtn.setBounds    (S (248), S (89), S (28), S (20));
    oscNsBtn.setBounds     (S (280), S (89), S (42), S (20));

    // Sub-conmutador N/S
    nsNoiseLedBtn.setBounds (S (28),  S (115), S (14), S (18));
    nsNoiseBtn.setBounds    (S (44),  S (114), S (92), S (20));
    nsSmpLedBtn.setBounds   (S (168), S (115), S (14), S (18));
    nsSmpBtn.setBounds      (S (184), S (114), S (104), S (20));

    // Controles Noise (3x2 tipos + 4 knobs)
    for (int i = 0; i < 6; ++i)
    {
        const int col = i % 3;
        const int row = i / 3;
        noiseTypeBtn[i].setBounds (S (22 + col * 100), S (142 + row * 24), S (94), S (20));
    }
    placeKnob (noiseLp,    22,  238, 70, 88, s);
    placeKnob (noiseHp,    96,  238, 70, 88, s);
    placeKnob (noiseWidth, 170, 238, 70, 88, s);
    placeKnob (noiseRate,  244, 238, 70, 88, s);

    // Visor gigante de Sampler + controles de WARP en GLOBAL SAMPLER
    samplerDisplay.setBounds (S (20),  S (140), S (298), S (192));
    smpWarpBtn.setBounds     (S (352), S (232), S (78),  S (24));
    smpWarpModeBox.setBounds (S (438), S (232), S (124), S (24));
    smpSyncBtn.setBounds     (S (570), S (232), S (116), S (24));
    placeKnob (smpFormants, 352, 268, 78, 84, s);
    smpWarpInfoLabel.setFont (juce::Font (juce::FontOptions (11.0f * s)));
    smpWarpInfoLabel.setBounds (S (442), S (272), S (250), S (92));
    // Motor FM
    fmAlgoPanel.setBounds      (S (18),  S (114), S (304), S (226));
    fmSubOpsBtn.setBounds      (S (524), S (87),  S (86),  S (18));
    fmSubTuneBtn.setBounds     (S (614), S (87),  S (86),  S (18));
    fmOperatorsPanel.setBounds (S (342), S (108), S (360), S (262));

    // Motor GRANULAR
    granDisplay.setBounds   (S (20),  S (112), S (298), S (126));

    granShapeCap.setBounds  (S (20),  S (240), S (84),  S (10));
    granModeCap.setBounds   (S (108), S (240), S (100), S (10));
    granLinkCap.setBounds   (S (212), S (240), S (106), S (10));
    granShapeBox.setBounds  (S (20),  S (251), S (84),  S (20));
    granModeBox.setBounds   (S (108), S (251), S (100), S (20));
    granLinkBox.setBounds   (S (212), S (251), S (106), S (20));

    granQuantCap.setBounds  (S (20),  S (275), S (112), S (10));
    granDivCap.setBounds    (S (136), S (275), S (62),  S (10));
    granQuantBox.setBounds  (S (20),  S (286), S (112), S (20));
    granDivBox.setBounds    (S (136), S (286), S (62),  S (20));
    granSyncBtn.setBounds   (S (202), S (286), S (44),  S (20));
    granKeyBtn.setBounds    (S (250), S (286), S (68),  S (20));

    granLoadBtn.setBounds   (S (20),  S (312), S (52),  S (20));
    granAutoBtn.setBounds   (S (76),  S (312), S (52),  S (20));
    granInfoLabel.setBounds (S (136), S (312), S (182), S (20));

    placeKnob (granPos,     340, 222, 70, 56, s);
    placeKnob (granScan,    412, 222, 70, 56, s);
    placeKnob (granSize,    484, 222, 70, 56, s);
    placeKnob (granDens,    556, 222, 70, 56, s);
    placeKnob (granJitter,  628, 222, 70, 56, s);
    placeKnob (granSpray,   340, 298, 70, 56, s);
    placeKnob (granPSpray,  412, 298, 70, 56, s);
    placeKnob (granReverse, 484, 298, 70, 56, s);
    placeKnob (granSpread,  556, 298, 70, 56, s);
    placeKnob (granGain,    628, 298, 70, 56, s);

    // Oscilador espectral
    spDisplay.setBounds    (S (20),  S (114), S (298), S (120));
    spModeBox.setBounds    (S (24),  S (116), S (92),  S (17));
    spFTypeBox.setBounds   (S (458), S (202), S (92),  S (20));
    spLoadBtn.setBounds    (S (552), S (202), S (50),  S (20));
    spLoopBtn.setBounds    (S (606), S (202), S (42),  S (20));
    spExpandBtn.setBounds  (S (650), S (202), S (56),  S (20));
    placeKnob (spGain,   546, 298, 66, 54, s);
    placeKnob (spStereo, 614, 298, 66, 54, s);
    spBig.setBounds (getLocalBounds());
    placeKnob (spRPos,   342, 224, 66, 54, s);
    placeKnob (spRSpeed, 410, 224, 66, 54, s);
    placeKnob (spRCoh,   478, 224, 66, 54, s);
    placeKnob (spRTilt,  546, 224, 66, 54, s);
    placeKnob (spRBlur,  614, 224, 66, 54, s);
    placeKnob (spRShift, 342, 298, 66, 54, s);
    placeKnob (spFCut,   410, 298, 66, 54, s);
    placeKnob (spFWid,   478, 298, 66, 54, s);
    spABtn.setBounds       (S (458), S (202), S (26),  S (20));
    spBBtn.setBounds       (S (488), S (202), S (26),  S (20));
    spPresetBox.setBounds  (S (518), S (202), S (92),  S (20));
    spRndBtn.setBounds     (S (614), S (202), S (36),  S (20));
    spAudioBtn.setBounds   (S (654), S (202), S (50),  S (20));
    placeKnob (spMorph,   342, 224, 66, 54, s);
    placeKnob (spScan,    410, 224, 66, 54, s);
    placeKnob (spTilt,    478, 224, 66, 54, s);
    placeKnob (spFormPos, 546, 224, 66, 54, s);
    placeKnob (spFormAmt, 614, 224, 66, 54, s);
    placeKnob (spComb,    342, 298, 66, 54, s);
    placeKnob (spBlur,    410, 298, 66, 54, s);
    placeKnob (spShift,   478, 298, 66, 54, s);
    placeKnob (spPhase,   546, 298, 66, 54, s);

    // Oscilador FRAKMENTS
    frkDisplay.setBounds    (S (20),  S (114), S (298), S (100));
    frkLoadBtn.setBounds    (S (20),  S (217), S (70),  S (19));
    frkAutoBtn.setBounds    (S (96),  S (217), S (70),  S (19));
    frkRndBtn.setBounds     (S (172), S (217), S (62),  S (19));
    frkExpandBtn.setBounds  (S (240), S (217), S (78),  S (19));
    frkGrainLabel.setFont   (juce::Font (juce::FontOptions (10.5f * s, juce::Font::bold)));
    frkGrainLabel.setBounds (S (495), S (203), S (205), S (18));
    frkBig.setBounds        (getLocalBounds());

    placeKnob (frkPos,       342, 224, 58, 54, s);
    placeKnob (frkStraight,  402, 224, 58, 54, s);
    placeKnob (frkDetail,    462, 224, 58, 54, s);
    placeKnob (frkNoise,     522, 224, 58, 54, s);
    placeKnob (frkOrganic,   582, 224, 58, 54, s);
    placeKnob (frkSpread,    642, 224, 58, 54, s);
    placeKnob (frkFmAmt,     342, 298, 58, 54, s);
    placeKnob (frkFmRatio,   402, 298, 58, 54, s);
    placeKnob (frkNodeLevel, 462, 298, 58, 54, s);
    placeKnob (frkNodePitch, 522, 298, 58, 54, s);
    placeKnob (frkNodePan,   582, 298, 58, 54, s);
    placeKnob (frkGain,      642, 298, 58, 54, s);

    // Oscilador KLOUDS
    kldDisplay.setBounds       (S (20),  S (114), S (298), S (100));
    kldLoadBtn.setBounds       (S (20),  S (217), S (56),  S (19));
    kldSliceMinusBtn.setBounds (S (80),  S (217), S (46),  S (19));
    kldSlicePlusBtn.setBounds  (S (130), S (217), S (46),  S (19));
    kldAutoBtn.setBounds       (S (180), S (217), S (54),  S (19));
    kldExpandBtn.setBounds     (S (238), S (217), S (80),  S (19));
    kldGrainLabel.setFont      (juce::Font (juce::FontOptions (10.5f * s, juce::Font::bold)));
    kldGrainLabel.setBounds    (S (458), S (203), S (242), S (18));
    kldBig.setBounds           (getLocalBounds());

    placeKnob (kldPos,         342, 224, 68, 54, s);
    placeKnob (kldNodePitch,   414, 224, 68, 54, s);
    placeKnob (kldNodeSize,    486, 224, 68, 54, s);
    placeKnob (kldNodeDensity, 558, 224, 68, 54, s);
    placeKnob (kldNodeSpray,   630, 224, 68, 54, s);
    placeKnob (kldNodeSpread,  342, 298, 68, 54, s);
    placeKnob (kldNodeDetail,  414, 298, 68, 54, s);
    placeKnob (kldNodeNoise,   486, 298, 68, 54, s);
    placeKnob (kldNodePan,     558, 298, 68, 54, s);
    placeKnob (kldNodeLevel,   630, 298, 68, 54, s);
    waveDisplay.setBounds (S (22), S (116), S (294), S (86));
    oscVolLabel.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));

    placeKnob (pulseWidth, 38,  kMidY, 78, 92, s);
    placeKnob (syncFreq,   126, kMidY, 78, 92, s);
    syncBtn.setBounds (S (222), S (272), S (66), S (22));

    placeKnob (wtPos,     20,  kMidY, 68, 90, s);
    placeKnob (wtInterp,  92,  kMidY, 68, 90, s);
    placeKnob (wtWarpAmt, 164, kMidY, 68, 90, s);
    wtWarpModeBtn.setBounds (S (242), S (250), S (68), S (17));
    wtMorphBtn.setBounds    (S (242), S (273), S (68), S (17));
    wtOneShotBtn.setBounds  (S (242), S (296), S (68), S (17));
    wtHqBtn.setBounds       (S (242), S (319), S (68), S (17));

    placeKnob (octave,   344, 100, 70, 72, s);
    placeKnob (semi,     416, 100, 70, 72, s);
    placeKnob (fine,     488, 100, 70, 72, s);
    placeKnob (drift,    560, 100, 70, 72, s);
    placeKnob (glide,    632, 100, 70, 72, s);
    placeKnob (smpStart, 560, 100, 70, 72, s);

    unisonModeBox.setBounds (S (416), S (204), S (118), S (22));
    captureBtn.setBounds    (S (538), S (204), S (66),  S (22));
    loadChordBtn.setBounds  (S (608), S (204), S (44),  S (22));
    chordLabel.setBounds    (S (655), S (204), S (48),  S (22));
    chordLabel.setFont (juce::Font (juce::FontOptions (11.5f * s)));
    placeKnob (unisonVoices, 352, kMidY, kKnobW, kDialH, s);
    placeKnob (unisonDetune, 440, kMidY, kKnobW, kDialH, s);
    placeKnob (unisonSpread, 528, kMidY, kKnobW, kDialH, s);
    placeKnob (harmTilt,     616, kMidY, kKnobW, kDialH, s);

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

    placeKnob (attack,  20,  kBottomY, 72, 92, s);
    placeKnob (decay,   96,  kBottomY, 72, 92, s);
    placeKnob (sustain, 172, kBottomY, 72, 92, s);
    placeKnob (release, 248, kBottomY, 72, 92, s);

    polyLabel.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
    polyLabel.setBounds   (S (412), S (430), S (110), S (18));
    polyBox.setBounds     (S (412), S (452), S (110), S (24));
    softClipBtn.setBounds (S (546), S (454), S (100), S (22));

    filterAdsrDisplay.setBounds (S (726), S (408), S (252), S (128));

    for (int i = 0; i < kNumLfos; ++i)
        layoutLfo (lfoUI[i], i, s);

    effectsPage.setBounds (0, S (kSubTop), S (1000), S (EffectsPage::kDesignH));
    placeholderLabel.setBounds (0, S (kSubTop), getWidth(), S (EffectsPage::kDesignH));
    keyboardBar.setBounds (0, S (556), getWidth(), getHeight() - S (556));

    updateOscVisibility();
}