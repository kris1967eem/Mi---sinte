#include "PluginEditor.h"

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
      pmDisplay (p.apvts),
      waveDisplay (p.apvts,
                   [this] (int layer) -> const WtDisplayState& { return proc.getWtDisplay (layer); },
                   [this] (int layer) { return proc.getWavetable (layer); },
                   [this] (int layer, const juce::File& f) { loadWavetableFile (layer, f); }),
      filterDisplay (p.apvts, p.getFilterDisplays()),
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

    for (auto* b : { &oscVaBtn, &oscWtBtn, &oscFmBtn, &oscGraBtn, &oscPmBtn, &oscNsBtn })
        addToPage (0, *b);

    oscVaBtn.onClick  = [this] { selectOscKind (0); };
    oscWtBtn.onClick  = [this] { selectOscKind (1); };
    oscFmBtn.onClick  = [this] { selectOscKind (2); };
    oscGraBtn.onClick = [this] { selectOscKind (3); };
    oscPmBtn.onClick  = [this] { selectOscKind (diffrakt::OscPM); };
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

    // Rotulos de los selectores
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

    // --- Motor de MODELADO FISICO ---
    addToPage (0, pmDisplay);
    const auto defPm = diffrakt::unitPrefix (0, diffrakt::OscPM);
    fillCombo (proc.apvts, pmModelBox,   defPm + "pm_model");
    fillCombo (proc.apvts, pmExciterBox, defPm + "pm_exciter");
    addToPage (0, pmModelBox);
    addToPage (0, pmExciterBox);

    const juce::Colour kPm = diffrakt::oscAccent (diffrakt::OscPM);
    setupKnob (pmPos,   "POSITION", defPm + "pm_pos",   KnobFormat::Percent, kPm);
    setupKnob (pmHard,  "HARDNESS", defPm + "pm_hard",  KnobFormat::Percent, kPm);
    setupKnob (pmForce, "FORCE",    defPm + "pm_force", KnobFormat::Percent, kPm);
    setupKnob (pmNoise, "NOISE",    defPm + "pm_noise", KnobFormat::Percent, kPm);
    setupKnob (pmDecay, "DECAY",    defPm + "pm_decay", KnobFormat::Percent, kPm);
    setupKnob (pmDamp,  "DAMPING",  defPm + "pm_damp",  KnobFormat::Percent, kPm);
    setupKnob (pmStiff, "STIFF",    defPm + "pm_stiff", KnobFormat::Percent, kPm);
    setupKnob (pmBody,  "BODY",     defPm + "pm_body",  KnobFormat::Percent, kPm);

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
    addToPage (0, filterBox);
    addToPage (0, filterDisplay);

    setupKnob (cutoff,      "CUTOFF",    defP + "cutoff",    KnobFormat::Percent, kOrange);
    setupKnob (reso,        "RESO",      defP + "resonance", KnobFormat::Percent, kOrange);
    setupKnob (envAmt,      "ENV AMT",   defP + "envamt",    KnobFormat::Bipolar, kOrange);
    setupKnob (keyTrack,    "KEY TRACK", defP + "keytrack",  KnobFormat::Percent, kOrange);
    setupKnob (filterDrive, "DRIVE",     defP + "drive",     KnobFormat::Decibels, kOrange);

    setupKnob (attack,  "ATTACK",  defP + "attack",  KnobFormat::Percent, kGreen);
    setupKnob (decay,   "DECAY",   defP + "decay",   KnobFormat::Percent, kGreen);
    setupKnob (sustain, "SUSTAIN", defP + "sustain", KnobFormat::Percent, kGreen);
    setupKnob (release, "RELEASE", defP + "release", KnobFormat::Percent, kGreen);

    setupKnob (fAttack,  "ATTACK",  defP + "fattack",   KnobFormat::Percent, kPink);
    setupKnob (fDecay,   "DECAY",   defP + "fdecay",    KnobFormat::Percent, kPink);
    setupKnob (fSustain, "SUSTAIN", defP + "fsustain",  KnobFormat::Percent, kPink);
    setupKnob (fRelease, "RELEASE", defP + "frelease",  KnobFormat::Percent, kPink);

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

// ------------------------------------------------------------------------------------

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
    oscPmBtn.setToggleState  (activeOscTab == diffrakt::OscPM, juce::dontSendNotification);
    oscNsBtn.setToggleState  (activeOscTab == kTabNs, juce::dontSendNotification);

    nsNoiseBtn.setToggleState (nsSubTab == 0, juce::dontSendNotification);
    nsSmpBtn.setToggleState   (nsSubTab == 1, juce::dontSendNotification);

    for (int k = 0; k < diffrakt::kNumOscKinds; ++k)
    {
        oscOnAttach[k].reset();
        oscOnAttach[k] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
            proc.apvts, diffrakt::unitPrefix (activeLayer, k) + "on", oscLedBtn[k]);
    }

    // Volumen independiente (oscilador activo, Noise o Sampler)
    oscVolAttach.reset();
    oscVolAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, p + "vol", oscVolSlider);

    // Filtro, Amp Env y Filter Env propios del motor activo (incluidos Noise y Sampler)
    filterAttach.reset();
    filterAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, p + "ftype", filterBox);

    rebindKnob (cutoff, p + "cutoff");
    rebindKnob (reso,   p + "resonance");
    rebindKnob (envAmt, p + "envamt");
    rebindKnob (keyTrack, p + "keytrack");
    rebindKnob (filterDrive, p + "drive");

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

    rebindKnob (fAttack,  p + "fattack");
    rebindKnob (fDecay,   p + "fdecay");
    rebindKnob (fSustain, p + "fsustain");
    rebindKnob (fRelease, p + "frelease");

    if (isNoise)
        filterDisplay.setCustomPrefix ("noise_", proc.getNoiseFilterDisplay());
    else if (isSampler)
        filterDisplay.setCustomPrefix ("smp_", proc.getSamplerFilterDisplay());
    else
        filterDisplay.setActiveUnit (activeLayer, unitOsc);

    // Tuning (Sampler usa OCT, SEMI, FINE + START; Noise no usa Tuning)
    if (! isNoise)
    {
        rebindKnob (octave, p + "oct");
        rebindKnob (semi,   p + "semi");
        rebindKnob (fine,   p + "fine");
    }

    // Controles exclusivos de los 8 osciladores (VA/WT/FM/GRA)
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
    pmModelA.reset();
    pmExciterA.reset();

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
        else if (unitOsc == diffrakt::OscPM)
        {
            rebindKnob (pmPos,   p + "pm_pos");
            rebindKnob (pmHard,  p + "pm_hard");
            rebindKnob (pmForce, p + "pm_force");
            rebindKnob (pmNoise, p + "pm_noise");
            rebindKnob (pmDecay, p + "pm_decay");
            rebindKnob (pmDamp,  p + "pm_damp");
            rebindKnob (pmStiff, p + "pm_stiff");
            rebindKnob (pmBody,  p + "pm_body");
            pmModelA   = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, p + "pm_model",   pmModelBox);
            pmExciterA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, p + "pm_exciter", pmExciterBox);
            pmDisplay.setUnitPrefix (p);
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

    if (! isNs && unitOsc != diffrakt::OscFM && unitOsc != diffrakt::OscGRA && unitOsc != diffrakt::OscPM)
        waveDisplay.setActiveUnit (activeLayer, activeOscTab);

    cachedWtName = proc.getWavetableName (activeLayer);
    cachedValid = false;
    updateSamplerWarpInfo();
    timerCallback();
}

void MiSinteEditor::showWarpMenu()
{
    static const char* labels[] = { "OFF", "BEND+", "BEND-", "SYNC", "SQUZ" };
    juce::PopupMenu menu;
    for (int i = 0; i < 5; ++i)
        menu.addItem (i + 1, labels[i], true, cachedWtWarp == i);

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

// Ajuste de "reproduccion limpia": el sample suena fiel al original (sin flanger ni modulacion de amplitud)
void MiSinteEditor::applyGranularNatural()
{
    setGranularParam ("scan",   1.0f);     // velocidad natural
    setGranularParam ("link",   1.0f);     // SCAN LINK = Pitch: sigue al tono de cada nota
    setGranularParam ("mode",   0.0f);     // Forward
    setGranularParam ("sync",   0.0f);     // densidad libre
    setGranularParam ("shape",  0.0f);     // Hann
    setGranularParam ("size",   100.0f);   // 100 ms x 40 Hz = solape exacto de 4 granos (la suma de ventanas Hann es constante)
    setGranularParam ("dens",   40.0f);
    setGranularParam ("spray",  0.0f);     // sin aleatoriedad: todos los granos leen el mismo material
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

void MiSinteEditor::timerCallback()
{
    const int w    = (waveRaw != nullptr)        ? (int) waveRaw->load() : 0;
    const bool sy  = (syncRaw != nullptr)        && (syncRaw->load() > 0.5f);
    const int m    = (modeRaw != nullptr)        ? (int) modeRaw->load() : 0;
    const bool uo  = (unitOnRaw != nullptr)      && (unitOnRaw->load (std::memory_order_relaxed) > 0.5f);
    const int mm   = (wtMorphRaw != nullptr)     ? (int) wtMorphRaw->load() : 0;
    const int wm   = (wtWarpRaw != nullptr)      ? (int) wtWarpRaw->load() : 0;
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

    static const char* warpShort[] = { "OFF", "BEND+", "BEND-", "SYNC", "SQUZ" };
    wtWarpModeBtn.setButtonText (warpShort[juce::jlimit (0, 4, cachedWtWarp)]);
    wtWarpModeBtn.setToggleState (cachedWtWarp != 0, juce::dontSendNotification);
    wtMorphBtn.setToggleState (cachedWtMorph == 1, juce::dontSendNotification);

    for (int i = 0; i < 6; ++i)
        noiseTypeBtn[i].setToggleState (cachedNoiseType == i, juce::dontSendNotification);

    updateOscVisibility();
    updateChordControls();
}
