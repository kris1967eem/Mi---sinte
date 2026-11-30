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

    // Logo vectorial DIFFRAKT con la K prismatica cian/magenta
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

        // Sombra suave y gradiente metalico plateado en DIFFRA y T
        juce::ColourGradient metal (juce::Colour (0xfff4f7ff), startX, y,
                                    juce::Colour (0xff97a4bc), startX, y + h, false);
        g.setGradientFill (metal);
        g.drawText (leftPart, juce::roundToInt (startX), juce::roundToInt (y),
                    juce::roundToInt (leftW + 4.0f), juce::roundToInt (h), juce::Justification::centredLeft);
        g.drawText (rightPart, juce::roundToInt (startX + leftW + kW + 1.0f), juce::roundToInt (y),
                    juce::roundToInt (rightW + 4.0f), juce::roundToInt (h), juce::Justification::centredLeft);

        // K estilizada con destello prismatico (cian -> blanco -> magenta)
        const float kx = startX + leftW + 1.5f;
        const float ky = y + h * 0.16f;
        const float kh = h * 0.68f;
        const float kw = kW * 0.78f;

        // Palo vertical de la K
        g.setGradientFill (metal);
        g.fillRoundedRectangle (kx, ky, 3.0f, kh, 1.0f);

        // Haz prismatico diagonal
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

    // --- Pestanas principales ---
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

    // --- Slider global OUTPUT arriba a la derecha ---
    outputVolSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    outputVolSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    outputVolSlider.setColour (juce::Slider::trackColourId, kPink);
    addAndMakeVisible (outputVolSlider);
    outputVolAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, "volume", outputVolSlider);

    // --- LEDs ON/OFF y selector de generadores (VA | WT | FM | GRA | N/S) ---
    for (int k = 0; k < diffrakt::kNumOscKinds; ++k)
        addToPage (0, oscLedBtn[k]);

    for (auto* b : { &oscVaBtn, &oscWtBtn, &oscFmBtn, &oscGraBtn, &oscNsBtn })
        addToPage (0, *b);

    oscVaBtn.onClick  = [this] { selectOscKind (0); };
    oscWtBtn.onClick  = [this] { selectOscKind (1); };
    oscFmBtn.onClick  = [this] { selectOscKind (2); };
    oscGraBtn.onClick = [this] { selectOscKind (3); };
    oscNsBtn.onClick  = [this] { selectOscKind (4); };

    // --- Oscilador ---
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

    // --- Tuning: OCT, SEMI, FINE, DRIFT, GLIDE ---
    setupKnob (octave, "OCT",   defP + "oct",   KnobFormat::Discrete, kAmber);
    setupKnob (semi,   "SEMI",  defP + "semi",  KnobFormat::Discrete, kAmber);
    setupKnob (fine,   "FINE",  defP + "fine",  KnobFormat::Bipolar,  kAmber);
    setupKnob (drift,  "DRIFT", defP + "drift", KnobFormat::Percent,  kAmber);
    setupKnob (glide,  "GLIDE", defP + "glide", KnobFormat::Percent,  kAmber);

    // --- Unison ---
    fillCombo (proc.apvts, unisonModeBox, defP + "umode");
    addToPage (0, unisonModeBox);

    setupKnob (unisonVoices, "VOICES", defP + "unison",  KnobFormat::Discrete, kCyan);
    setupKnob (unisonDetune, "DETUNE", defP + "udetune", KnobFormat::Percent,  kCyan);
    setupKnob (unisonSpread, "SPREAD", defP + "ustereo", KnobFormat::Percent,  kCyan);
    setupKnob (harmTilt,     "TILT",   defP + "uharm",   KnobFormat::Percent,  kCyan);

    // --- CHORD (USER) ---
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

    // --- Filtro ---
    fillCombo (proc.apvts, filterBox, defP + "ftype");
    addToPage (0, filterBox);
    addToPage (0, filterDisplay);

    setupKnob (cutoff,   "CUTOFF",  defP + "cutoff",    KnobFormat::Percent, kOrange);
    setupKnob (reso,     "RESO",    defP + "resonance", KnobFormat::Percent, kOrange);
    setupKnob (envAmt,   "ENV AMT", defP + "envamt",    KnobFormat::Bipolar, kOrange);

    // --- Envolventes ---
    setupKnob (attack,  "ATTACK",  defP + "attack",  KnobFormat::Percent, kGreen);
    setupKnob (decay,   "DECAY",   defP + "decay",   KnobFormat::Percent, kGreen);
    setupKnob (sustain, "SUSTAIN", defP + "sustain", KnobFormat::Percent, kGreen);
    setupKnob (release, "RELEASE", defP + "release", KnobFormat::Percent, kGreen);

    setupKnob (fAttack,  "ATTACK",  defP + "fattack",   KnobFormat::Percent, kPink);
    setupKnob (fDecay,   "DECAY",   defP + "fdecay",    KnobFormat::Percent, kPink);
    setupKnob (fSustain, "SUSTAIN", defP + "fsustain",  KnobFormat::Percent, kPink);
    setupKnob (fRelease, "RELEASE", defP + "frelease",  KnobFormat::Percent, kPink);

    // --- Bloque Central Inferior: Voices & Limiter ---
    addToPage (0, softClipBtn);
    softClipAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "softClip", softClipBtn);

    polyLabel.setText ("MAX VOICES", juce::dontSendNotification);
    polyLabel.setJustificationType (juce::Justification::centred);
    polyLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.68f));
    addToPage (0, polyLabel);

    fillCombo (proc.apvts, polyBox, "polyphony");
    addToPage (0, polyBox);
    polyAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "polyphony", polyBox);

    // --- LFOs & Effects ---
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
    const int o = juce::jlimit (0, 4, oscKind);
    if (o != activeOscTab)
    {
        activeOscTab = o;
        rebindActiveUnit();
        repaint();
    }
}

void MiSinteEditor::rebindActiveUnit()
{
    const int unitOsc = (activeOscTab < diffrakt::kNumOscKinds) ? activeOscTab : diffrakt::OscVA;
    const auto p = diffrakt::unitPrefix (activeLayer, unitOsc);

    layerABtn.setToggleState (activeLayer == 0, juce::dontSendNotification);
    layerBBtn.setToggleState (activeLayer == 1, juce::dontSendNotification);

    oscVaBtn.setToggleState  (activeOscTab == 0, juce::dontSendNotification);
    oscWtBtn.setToggleState  (activeOscTab == 1, juce::dontSendNotification);
    oscFmBtn.setToggleState  (activeOscTab == 2, juce::dontSendNotification);
    oscGraBtn.setToggleState (activeOscTab == 3, juce::dontSendNotification);
    oscNsBtn.setToggleState  (activeOscTab == 4, juce::dontSendNotification);

    for (int k = 0; k < diffrakt::kNumOscKinds; ++k)
    {
        oscOnAttach[k].reset();
        oscOnAttach[k] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
            proc.apvts, diffrakt::unitPrefix (activeLayer, k) + "on", oscLedBtn[k]);
    }

    oscVolAttach.reset();
    oscVolAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, p + "vol", oscVolSlider);

    resetA.reset();
    resetA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, p + "reset", resetBtn);

    rebindKnob (octave, p + "oct");
    rebindKnob (semi,   p + "semi");
    rebindKnob (fine,   p + "fine");
    rebindKnob (drift,  p + "drift");
    rebindKnob (glide,  p + "glide");

    unisonModeAttach.reset();
    unisonModeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, p + "umode", unisonModeBox);

    rebindKnob (unisonVoices, p + "unison");
    rebindKnob (unisonDetune, p + "udetune");
    rebindKnob (unisonSpread, p + "ustereo");
    rebindKnob (harmTilt,     p + "uharm");

    filterAttach.reset();
    filterAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, p + "ftype", filterBox);

    rebindKnob (cutoff, p + "cutoff");
    rebindKnob (reso,   p + "resonance");
    rebindKnob (envAmt, p + "envamt");

    rebindKnob (attack,  p + "attack");
    rebindKnob (decay,   p + "decay");
    rebindKnob (sustain, p + "sustain");
    rebindKnob (release, p + "release");

    rebindKnob (fAttack,  p + "fattack");
    rebindKnob (fDecay,   p + "fdecay");
    rebindKnob (fSustain, p + "fsustain");
    rebindKnob (fRelease, p + "frelease");

    syncA.reset();
    wtOneShotAttach.reset();
    wtHqAttach.reset();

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

    const auto vaP = diffrakt::unitPrefix (activeLayer, diffrakt::OscVA);
    const auto wtP = diffrakt::unitPrefix (activeLayer, diffrakt::OscWT);

    unitOnRaw  = proc.apvts.getRawParameterValue (p + "on");
    waveRaw    = proc.apvts.getRawParameterValue (vaP + "wave");
    syncRaw    = proc.apvts.getRawParameterValue (vaP + "oscsync");
    modeRaw    = proc.apvts.getRawParameterValue (p + "umode");
    wtMorphRaw = proc.apvts.getRawParameterValue (wtP + "wtMorphMode");
    wtWarpRaw  = proc.apvts.getRawParameterValue (wtP + "wtWarpMode");
    wtMorphParam = proc.apvts.getParameter (wtP + "wtMorphMode");
    wtWarpParam  = proc.apvts.getParameter (wtP + "wtWarpMode");

    waveDisplay.setActiveUnit (activeLayer, activeOscTab < 4 ? activeOscTab : 2);
    filterDisplay.setActiveUnit (activeLayer, unitOsc);

    cachedWtName = proc.getWavetableName (activeLayer);
    cachedValid = false;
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

void MiSinteEditor::timerCallback()
{
    const int w   = (waveRaw != nullptr)    ? (int) waveRaw->load() : 0;
    const bool sy = (syncRaw != nullptr)    && (syncRaw->load() > 0.5f);
    const int m   = (modeRaw != nullptr)    ? (int) modeRaw->load() : 0;
    const bool uo = (unitOnRaw != nullptr)  && (unitOnRaw->load (std::memory_order_relaxed) > 0.5f);
    const int mm  = (wtMorphRaw != nullptr) ? (int) wtMorphRaw->load() : 0;
    const int wm  = (wtWarpRaw != nullptr)  ? (int) wtWarpRaw->load() : 0;

    if (! cachedValid || w != cachedWave || sy != cachedSync || m != cachedMode
        || uo != cachedUnitOn || mm != cachedWtMorph || wm != cachedWtWarp)
    {
        cachedValid = true;
        cachedWave = w;
        cachedSync = sy;
        cachedMode = m;
        cachedUnitOn = uo;
        cachedWtMorph = mm;
        cachedWtWarp = wm;
        applyEnabledStates();
        repaint();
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

    static const char* warpShort[] = { "OFF", "BEND+", "BEND-", "SYNC", "SQUZ" };
    wtWarpModeBtn.setButtonText (warpShort[juce::jlimit (0, 4, cachedWtWarp)]);
    wtWarpModeBtn.setToggleState (cachedWtWarp != 0, juce::dontSendNotification);
    wtMorphBtn.setToggleState (cachedWtMorph == 1, juce::dontSendNotification);

    updateOscVisibility();
    updateChordControls();
}

void MiSinteEditor::updateOscVisibility()
{
    const bool onOsc = (currentPage == 0);
    const bool isVa  = (activeOscTab == diffrakt::OscVA);
    const bool isWt  = (activeOscTab == diffrakt::OscWT);

    const juce::Colour accent = diffrakt::oscAccent (juce::jmin (3, activeOscTab));
    oscVolSlider.setColour (juce::Slider::trackColourId, accent);
    oscVolSlider.setAlpha (cachedUnitOn ? 1.0f : 0.45f);
    oscVolLabel.setAlpha (cachedUnitOn ? 0.85f : 0.45f);
    oscVolLabel.setVisible (onOsc && (isVa || isWt));
    oscVolSlider.setVisible (onOsc && (isVa || isWt));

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

    resetBtn.setVisible (onOsc && (isVa || isWt));
    const float s = (float) getWidth() / (float) kDesignW;
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };
    if (isWt)
    {
        resetBtn.setOnColour (kCyan, juce::Colour (0xff0b181c));
        resetBtn.setBounds (S (242), S (342), S (68), S (17));
    }
    else
    {
        resetBtn.setOnColour (kOrange, juce::Colour (0xff1a1006));
        resetBtn.setBounds (S (222), S (304), S (66), S (22));
    }
}

void MiSinteEditor::updateChordControls()
{
    const bool show = (currentPage == 0) && (cachedMode == 9);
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

    u.waveL.setText ("WAVE", juce::dontSendNotification);
    u.destL.setText ("DESTINATION", juce::dontSendNotification);
    u.syncL.setText ("SYNC", juce::dontSendNotification);
    for (auto* l : { &u.waveL, &u.destL, &u.syncL })
    {
        l->setJustificationType (juce::Justification::centredRight);
        l->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addToPage (1, *l);
    }

    fillCombo (proc.apvts, u.wave, "lfo" + n + "wave");
    fillCombo (proc.apvts, u.dest, "lfo" + n + "dest");
    fillCombo (proc.apvts, u.sync, "lfo" + n + "sync");
    addToPage (1, u.wave);
    addToPage (1, u.dest);
    addToPage (1, u.sync);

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

    u.waveA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, "lfo" + n + "wave", u.wave);
    u.destA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, "lfo" + n + "dest", u.dest);
    u.syncA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, "lfo" + n + "sync", u.sync);
    u.retrigA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, "lfo" + n + "retrig", u.retrig);
    u.polyA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, "lfo" + n + "poly", u.poly);

    setupKnob (u.rate,  "RATE",    "lfo" + n + "rate",  KnobFormat::Percent, kCyan, 1);
    setupKnob (u.amt,   "AMOUNT",  "lfo" + n + "amt",   KnobFormat::Bipolar, kCyan, 1);
    setupKnob (u.fade,  "FADE IN", "lfo" + n + "fade",  KnobFormat::Percent, kCyan, 1);
    setupKnob (u.phase, "PHASE",   "lfo" + n + "phase", KnobFormat::Percent, kCyan, 1);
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
        if (! file.existsAsFile())
            return;

        auto& ui = safe->lfoUI[index];
        if (safe->proc.loadLfoWave (index, file))
        {
            ui.waveName.setText ("USER WAVE: " + safe->proc.getLfoWaveName (index),
                                 juce::dontSendNotification);
            ui.wave.setSelectedId (6, juce::sendNotificationSync);
        }
        else
        {
            ui.waveName.setText ("COULD NOT LOAD FILE", juce::dontSendNotification);
        }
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

    scaleLabel (u.waveL, s);
    scaleLabel (u.destL, s);
    scaleLabel (u.syncL, s);
    u.waveName.setFont (juce::Font (juce::FontOptions (12.0f * s)));

    u.waveL.setBounds (S (bx), S (by + 38), S (88), S (26));
    u.wave.setBounds (S (bx + 92), S (by + 38), S (100), S (26));
    u.destL.setBounds (S (bx), S (by + 74), S (88), S (26));
    u.dest.setBounds (S (bx + 92), S (by + 74), S (100), S (26));
    u.syncL.setBounds (S (bx), S (by + 110), S (88), S (26));
    u.sync.setBounds (S (bx + 92), S (by + 110), S (100), S (26));
    u.waveName.setBounds (S (bx), S (by + 152), S (200), S (20));

    int x = bx + 200;
    for (auto* k : { &u.rate, &u.amt, &u.fade, &u.phase })
    {
        placeKnob (*k, x, by + 38, 66, 120, s);
        x += 66;
    }
}

// ------------------------------------------------------------------------------------

void MiSinteEditor::paint (juce::Graphics& g)
{
    const float s = (float) getWidth() / (float) kDesignW;
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

    // Fondo espacial oscuro azulado DIFFRAKT
    juce::ColourGradient bgGrad (juce::Colour (0xff090c14), 0.0f, 0.0f,
                                 juce::Colour (0xff0e1422), 0.0f, (float) getHeight(), false);
    g.setGradientFill (bgGrad);
    g.fillAll();

    // Resplandor ambiental sutil cian/azul detras de los paneles
    juce::ColourGradient ambientGlow (juce::Colour (0xff1c5b96).withAlpha (0.20f),
                                      (float) getWidth() * 0.5f, (float) S (240),
                                      juce::Colours::transparentBlack,
                                      (float) getWidth() * 0.5f, (float) S (550), true);
    g.setGradientFill (ambientGlow);
    g.fillRect (0, 0, getWidth(), getHeight());

    // Cabecera superior
    g.setColour (juce::Colour (0xff0c1019).withAlpha (0.88f));
    g.fillRect (0, 0, getWidth(), S (kSubTop));
    g.setColour (juce::Colour (0xff274770).withAlpha (0.75f));
    g.drawHorizontalLine (S (39), 0.0f, (float) getWidth());
    g.drawHorizontalLine (S (kSubTop - 1), 0.0f, (float) getWidth());

    // VOICES y mini LEDs por capa
    g.setColour (juce::Colours::white.withAlpha (0.60f));
    g.setFont (juce::Font (juce::FontOptions (10.5f * s, juce::Font::bold)));
    g.drawText ("VOICES", S (12), S (11), S (46), S (18), juce::Justification::left);

    bool layerHasActive[2] = { false, false };
    for (int layer = 0; layer < 2; ++layer)
    {
        const int baseX = (layer == 0) ? 60 : 94;
        for (int o = 0; o < 4; ++o)
        {
            const bool on = (allOnRaws[(size_t) layer][(size_t) o] != nullptr)
                            && (allOnRaws[(size_t) layer][(size_t) o]->load (std::memory_order_relaxed) > 0.5f);
            if (on)
                layerHasActive[layer] = true;
            g.setColour (on ? diffrakt::oscAccent (o) : juce::Colour (0xff2c3346));
            g.fillEllipse ((float) S (baseX + o * 6), (float) S (32), 3.4f * s, 3.4f * s);
        }
    }

    // Caja de preset ancha oscura (con flechas < > integradas a la derecha)
    const auto presetRect = juce::Rectangle<float> ((float) S (266), (float) S (6), (float) S (278), (float) S (26));
    g.setColour (juce::Colour (0xff070a10));
    g.fillRoundedRectangle (presetRect, 5.0f * s);
    g.setColour (juce::Colour (0xff2a4870));
    g.drawRoundedRectangle (presetRect, 5.0f * s, 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.85f));
    g.setFont (juce::Font (juce::FontOptions (11.5f * s)));
    g.drawText ("Default Init", S (276), S (6), S (212), S (26), juce::Justification::centredLeft);

    // Logo DIFFRAKT vectorial
    drawDiffraktLogo (g, (float) S (930), (float) S (4), 30.0f * s);

    // Sub-barra: OSCILLATOR + 2 orbes luminosos (Capa A y Capa B)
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

    // MIDI IN orbe rosa luminoso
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

    // OUTPUT etiqueta debajo del slider global
    g.drawText ("OUTPUT", S (820), S (60), S (160), S (12), juce::Justification::centred);

    // Paneles de cristal biselado con halo neón azulado
    auto drawGlassPanel = [&] (int x, int y, int w, int h, const juce::String& title)
    {
        const auto r = juce::Rectangle<float> ((float) S (x), (float) S (y), (float) S (w), (float) S (h));
        const float rad = 9.0f * s;

        // Halo exterior azul cian sutil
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
            g.drawText (title, S (x + 12), S (y + 6), S (150), S (16), juce::Justification::left);
        }
    };

    if (currentPage == 0)
    {
        drawGlassPanel (12,  82, 316, 294, {});
        drawGlassPanel (336, 82, 372, 110, "TUNING");
        drawGlassPanel (336, 198, 372, 178, "UNISON");
        drawGlassPanel (716, 82, 272, 294, "FILTER");

        drawGlassPanel (12,  384, 316, 162, "AMP ENV");
        drawGlassPanel (336, 384, 328, 162, "VOICES & MASTER");
        drawGlassPanel (672, 384, 316, 162, "FILTER ENV");

        g.setColour (activeOscTab == 1 ? kCyan.withAlpha (0.82f) : juce::Colours::white.withAlpha (0.42f));
        g.setFont (juce::Font (juce::FontOptions (10.5f * s)));
        const juce::String cap = (activeOscTab == 1)
            ? (cachedWtName.isNotEmpty() ? cachedWtName : juce::String ("Default Init"))
            : (activeOscTab == 0 ? juce::String ("WAVEFORM") : juce::String ("FASE 2"));
        g.drawText (cap, S (22), S (204), S (294), S (14), juce::Justification::centred);
    }
    else if (currentPage == 1)
    {
        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawVerticalLine (S (500), (float) S (kSubTop + 10), (float) S (548));
        g.drawHorizontalLine (S (kLfoTop + 6 + kLfoBlockH - 12), (float) S (20), (float) S (kDesignW - 20));
    }

    // Fondo barra inferior teclado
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
    drawX (harmTilt);
}

void MiSinteEditor::resized()
{
    const float s = (float) getWidth() / (float) kDesignW;
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

    // Cabecera superior estilo DIFFRAKT (A/B + 2x2 SAVE/INIT/UNDO/REDO + Preset < > + SET)
    layerABtn.setBounds     (S (60),  S (7),  S (28), S (22));
    layerBBtn.setBounds     (S (92),  S (7),  S (28), S (22));
    saveBtn.setBounds       (S (146), S (4),  S (48), S (16));
    initBtn.setBounds       (S (198), S (4),  S (48), S (16));
    undoBtn.setBounds       (S (146), S (21), S (48), S (16));
    redoBtn.setBounds       (S (198), S (21), S (48), S (16));
    prevPresetBtn.setBounds (S (492), S (9),  S (22), S (20));
    nextPresetBtn.setBounds (S (516), S (9),  S (22), S (20));
    settingsBtn.setBounds   (S (944), S (8),  S (44), S (22));

    // Sub-barra: 6 pestanas + slider global OUTPUT
    pageOscBtn.setBounds    (S (200), S (44), S (68), S (24));
    pageLfoBtn.setBounds    (S (274), S (44), S (68), S (24));
    pageFxBtn.setBounds     (S (348), S (44), S (82), S (24));
    pageMsegBtn.setBounds   (S (436), S (44), S (76), S (24));
    pageMatrixBtn.setBounds (S (518), S (44), S (78), S (24));
    pageArpBtn.setBounds    (S (602), S (44), S (68), S (24));
    outputVolSlider.setBounds (S (816), S (42), S (168), S (18));

    // Generadores y LEDs ON/OFF
    oscLedBtn[0].setBounds (S (20),  S (90), S (14), S (18));
    oscVaBtn.setBounds     (S (35),  S (89), S (38), S (20));
    oscLedBtn[1].setBounds (S (78),  S (90), S (14), S (18));
    oscWtBtn.setBounds     (S (93),  S (89), S (38), S (20));
    oscLedBtn[2].setBounds (S (136), S (90), S (14), S (18));
    oscFmBtn.setBounds     (S (151), S (89), S (38), S (20));
    oscLedBtn[3].setBounds (S (194), S (90), S (14), S (18));
    oscGraBtn.setBounds    (S (209), S (89), S (42), S (20));
    oscNsBtn.setBounds     (S (258), S (89), S (58), S (20));

    waveDisplay.setBounds (S (22), S (116), S (294), S (86));
    oscVolLabel.setBounds (S (22), S (221), S (30),  S (16));
    oscVolLabel.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
    oscVolSlider.setBounds (S (54), S (220), S (262), S (18));

    // Controles VA
    placeKnob (pulseWidth, 38,  kMidY, 78, 92, s);
    placeKnob (syncFreq,   126, kMidY, 78, 92, s);
    syncBtn.setBounds (S (222), S (272), S (66), S (22));

    // Controles WT
    placeKnob (wtPos,     20,  kMidY, 68, 90, s);
    placeKnob (wtInterp,  92,  kMidY, 68, 90, s);
    placeKnob (wtWarpAmt, 164, kMidY, 68, 90, s);
    wtWarpModeBtn.setBounds (S (242), S (250), S (68), S (17));
    wtMorphBtn.setBounds    (S (242), S (273), S (68), S (17));
    wtOneShotBtn.setBounds  (S (242), S (296), S (68), S (17));
    wtHqBtn.setBounds       (S (242), S (319), S (68), S (17));

    // Tuning: OCT, SEMI, FINE, DRIFT, GLIDE
    placeKnob (octave, 344, 100, 70, 72, s);
    placeKnob (semi,   416, 100, 70, 72, s);
    placeKnob (fine,   488, 100, 70, 72, s);
    placeKnob (drift,  560, 100, 70, 72, s);
    placeKnob (glide,  632, 100, 70, 72, s);

    // Unison
    unisonModeBox.setBounds (S (416), S (204), S (118), S (22));
    captureBtn.setBounds    (S (538), S (204), S (66),  S (22));
    loadChordBtn.setBounds  (S (608), S (204), S (44),  S (22));
    chordLabel.setBounds    (S (655), S (204), S (48),  S (22));
    chordLabel.setFont (juce::Font (juce::FontOptions (11.5f * s)));
    placeKnob (unisonVoices, 352, kMidY, kKnobW, kDialH, s);
    placeKnob (unisonDetune, 440, kMidY, kKnobW, kDialH, s);
    placeKnob (unisonSpread, 528, kMidY, kKnobW, kDialH, s);
    placeKnob (harmTilt,     616, kMidY, kKnobW, kDialH, s);

    // Filtro
    filterBox.setBounds     (S (784), S (88),  S (126), S (22));
    filterDisplay.setBounds (S (728), S (116), S (248), S (86));
    placeKnob (cutoff, 730, kMidY, kKnobW, kDialH, s);
    placeKnob (reso,   812, kMidY, kKnobW, kDialH, s);
    placeKnob (envAmt, 894, kMidY, kKnobW, kDialH, s);

    // Envolventes
    placeKnob (attack,  20,  kBottomY, 72, 92, s);
    placeKnob (decay,   96,  kBottomY, 72, 92, s);
    placeKnob (sustain, 172, kBottomY, 72, 92, s);
    placeKnob (release, 248, kBottomY, 72, 92, s);

    // Centro inferior: Polifonia + Limiter
    polyLabel.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
    polyLabel.setBounds   (S (390), S (430), S (110), S (18));
    polyBox.setBounds     (S (390), S (452), S (110), S (24));
    softClipBtn.setBounds (S (524), S (454), S (100), S (22));

    placeKnob (fAttack,  680, kBottomY, 72, 92, s);
    placeKnob (fDecay,   756, kBottomY, 72, 92, s);
    placeKnob (fSustain, 832, kBottomY, 72, 92, s);
    placeKnob (fRelease, 908, kBottomY, 72, 92, s);

    for (int i = 0; i < kNumLfos; ++i)
        layoutLfo (lfoUI[i], i, s);

    effectsPage.setBounds (0, S (kSubTop), S (1000), S (EffectsPage::kDesignH));
    placeholderLabel.setBounds (0, S (kSubTop), getWidth(), S (EffectsPage::kDesignH));
    keyboardBar.setBounds (0, S (556), getWidth(), getHeight() - S (556));

    updateOscVisibility();
}
