#include "PluginEditor.h"

namespace
{
    constexpr int kDesignW = 1000;
    constexpr int kDesignH = 540;
    constexpr int kTop = 62;
    constexpr int kKnobW = 80;
    constexpr int kDialH = 96;

    constexpr int kTuningY = 93;
    constexpr int kMidY = 251;
    constexpr int kBottomY = 411;
    constexpr int kRowLineY = 380;

    constexpr int kLfoBlockH = 236;
    constexpr float kStartScale = 0.8f;

    const juce::Colour kAmber  (0xffe9b44c);
    const juce::Colour kOrange (0xfff08a5d);
    const juce::Colour kCyan   (0xff3fd0d4);
    const juce::Colour kGreen  (0xff8be04e);
    const juce::Colour kPink   (0xffe0679f);

    void fillCombo (juce::AudioProcessorValueTreeState& apvts, juce::ComboBox& box, const juce::String& paramID)
    {
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (paramID)))
            box.addItemList (choice->choices, 1);
    }
}

MiSinteEditor::MiSinteEditor (MiSinteProcessor& p)
    : AudioProcessorEditor (&p), proc (p),
      waveDisplay (p.apvts,
                   &p.getWtDisplay().pos,
                   &p.getWtDisplay().warp,
                   &p.getWtDisplay().activeVoices,
                   [this] { return proc.getWavetable(); },
                   [this] (const juce::File& f) { loadWavetableFile (f); }),
      filterDisplay (p.apvts, p.getFilterDisplay()),
      effectsPage (p.apvts, p.getEffectChain())
{
    waveRaw    = proc.apvts.getRawParameterValue ("wave");
    syncRaw    = proc.apvts.getRawParameterValue ("oscsync");
    modeRaw    = proc.apvts.getRawParameterValue ("umode");
    oscTypeRaw = proc.apvts.getRawParameterValue ("oscType");
    vaOnRaw    = proc.apvts.getRawParameterValue ("vaOn");
    wtOnRaw    = proc.apvts.getRawParameterValue ("wtOn");
    wtMorphRaw = proc.apvts.getRawParameterValue ("wtMorphMode");
    wtWarpRaw  = proc.apvts.getRawParameterValue ("wtWarpMode");

    oscTypeParam = proc.apvts.getParameter ("oscType");
    wtMorphParam = proc.apvts.getParameter ("wtMorphMode");
    wtWarpParam  = proc.apvts.getParameter ("wtWarpMode");
    cachedWtName = proc.getWavetableName();

    // --- Pestanas ---
    pageOscBtn.setButtonText ("OSC");
    pageLfoBtn.setButtonText ("LFOs");
    pageFxBtn.setButtonText ("EFFECTS");
    for (auto* b : { &pageOscBtn, &pageLfoBtn, &pageFxBtn })
    {
        b->setClickingTogglesState (true);
        b->setRadioGroupId (1001);
        b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff3a6ea5));
        addAndMakeVisible (*b);
    }
    pageOscBtn.setToggleState (true, juce::dontSendNotification);
    pageOscBtn.onClick = [this] { showPage (0); };
    pageLfoBtn.onClick = [this] { showPage (1); };
    pageFxBtn.onClick  = [this] { showPage (2); };

    // --- LEDs ON/OFF y Selector VA / WT sobre el WaveDisplay ---
    addToPage (0, vaLedBtn);
    addToPage (0, wtLedBtn);
    vaOnAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "vaOn", vaLedBtn);
    wtOnAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "wtOn", wtLedBtn);

    addToPage (0, oscVaBtn);
    addToPage (0, oscWtBtn);
    oscVaBtn.onClick = [this]
    {
        if (oscTypeParam != nullptr)
        {
            oscTypeParam->beginChangeGesture();
            oscTypeParam->setValueNotifyingHost (oscTypeParam->convertTo0to1 (0.0f));
            oscTypeParam->endChangeGesture();
        }
    };
    oscWtBtn.onClick = [this]
    {
        if (oscTypeParam != nullptr)
        {
            oscTypeParam->beginChangeGesture();
            oscTypeParam->setValueNotifyingHost (oscTypeParam->convertTo0to1 (1.0f));
            oscTypeParam->endChangeGesture();
        }
    };

    // --- Oscilador ---
    addToPage (0, waveDisplay);

    oscVolLabel.setText ("VOL", juce::dontSendNotification);
    oscVolLabel.setJustificationType (juce::Justification::centredLeft);
    oscVolLabel.setColour (juce::Label::textColourId, kOrange);
    oscVolLabel.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
    addToPage (0, oscVolLabel);

    oscVolSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    oscVolSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    oscVolSlider.setColour (juce::Slider::trackColourId, kOrange);
    oscVolSlider.setColour (juce::Slider::thumbColourId, kOrange.brighter (0.35f));
    oscVolSlider.setColour (juce::Slider::backgroundColourId, juce::Colour (0xff3a3a46));
    addToPage (0, oscVolSlider);

    syncBtn.setClickingTogglesState (true);
    resetBtn.setClickingTogglesState (true);
    addToPage (0, syncBtn);
    addToPage (0, resetBtn);
    syncA  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "oscsync", syncBtn);
    resetA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "oscreset", resetBtn);

    setupKnob (pulseWidth, "PW",    "pw",       KnobFormat::Percent, kOrange);
    setupKnob (syncFreq,   "FREQ",  "syncfreq", KnobFormat::Percent, kOrange);

    // --- Controles Wavetable (limpios, compactos, sin cajas) ---
    setupKnob (wtPos,     "POS",    "wtPos",     KnobFormat::Percent, kCyan);
    setupKnob (wtInterp,  "INTERP", "wtInterp",  KnobFormat::Percent, kCyan);
    setupKnob (wtWarpAmt, "WARP",   "wtWarpAmt", KnobFormat::Percent, kCyan);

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
    wtOneShotAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, "wtOneShot", wtOneShotBtn);

    wtHqBtn.setClickingTogglesState (true);
    addToPage (0, wtHqBtn);
    wtHqAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
        proc.apvts, "wtHighQuality", wtHqBtn);

    setupKnob (octave, "OCT",    "octave", KnobFormat::Discrete, kAmber);
    setupKnob (semi,   "SEMI",   "semi",   KnobFormat::Discrete, kAmber);
    setupKnob (fine,   "FINE",   "fine",   KnobFormat::Bipolar,  kAmber);
    setupKnob (glide,  "GLIDE",  "glide",  KnobFormat::Percent,  kAmber);
    setupKnob (drift,  "DRIFT",  "drift",  KnobFormat::Percent,  kAmber);
    setupKnob (volume, "VOLUME", "volume", KnobFormat::Percent,  kGreen);

    // --- Unison ---
    fillCombo (proc.apvts, unisonModeBox, "umode");
    addToPage (0, unisonModeBox);
    unisonModeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, "umode", unisonModeBox);

    setupKnob (unisonVoices, "VOICES", "unison",  KnobFormat::Discrete, kCyan);
    setupKnob (unisonDetune, "DETUNE", "udetune", KnobFormat::Percent,  kCyan);
    setupKnob (unisonSpread, "SPREAD", "ustereo", KnobFormat::Percent,  kCyan);
    setupKnob (harmTilt,     "TILT",   "uharm",   KnobFormat::Percent,  kCyan);

    // --- CHORD (USER) ---
    captureBtn.setButtonText ("CAPTURE");
    captureBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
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
    fillCombo (proc.apvts, filterBox, "ftype");
    addToPage (0, filterBox);
    filterAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
        proc.apvts, "ftype", filterBox);

    addToPage (0, filterDisplay);

    setupKnob (cutoff,   "CUTOFF",  "cutoff",    KnobFormat::Percent, kOrange);
    setupKnob (reso,     "RESO",    "resonance", KnobFormat::Percent, kOrange);
    setupKnob (envAmt,   "ENV AMT", "envamt",    KnobFormat::Bipolar, kOrange);

    // --- Envolvente del filtro ---
    setupKnob (fAttack,  "ATTACK",  "fattack",   KnobFormat::Percent, kPink);
    setupKnob (fDecay,   "DECAY",   "fdecay",    KnobFormat::Percent, kPink);
    setupKnob (fSustain, "SUSTAIN", "fsustain",  KnobFormat::Percent, kPink);
    setupKnob (fRelease, "RELEASE", "frelease",  KnobFormat::Percent, kPink);

    // --- Envolvente de amplitud ---
    setupKnob (attack,  "ATTACK",  "attack",  KnobFormat::Percent, kGreen);
    setupKnob (decay,   "DECAY",   "decay",   KnobFormat::Percent, kGreen);
    setupKnob (sustain, "SUSTAIN", "sustain", KnobFormat::Percent, kGreen);
    setupKnob (release, "RELEASE", "release", KnobFormat::Percent, kGreen);

    // --- LFOs ---
    for (int i = 0; i < kNumLfos; ++i)
        setupLfo (lfoUI[i], i);

    // --- Pagina EFFECTS ---
    addToPage (2, effectsPage);

    showPage (0);

    setResizable (true, true);
    setResizeLimits ((int) (kDesignW * 0.5f), (int) (kDesignH * 0.5f),
                     (int) (kDesignW * 2.0f), (int) (kDesignH * 2.0f));
    getConstrainer()->setFixedAspectRatio ((double) kDesignW / (double) kDesignH);

    setSize ((int) (kDesignW * kStartScale), (int) (kDesignH * kStartScale));

    timerCallback();
    startTimerHz (15);
}

// ------------------------------------------------------------------------------------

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

void MiSinteEditor::loadWavetableFile (const juce::File& file)
{
    if (proc.loadWavetable (file))
    {
        cachedWtName = proc.getWavetableName();
        if (oscTypeParam != nullptr)
        {
            oscTypeParam->beginChangeGesture();
            oscTypeParam->setValueNotifyingHost (oscTypeParam->convertTo0to1 (1.0f));
            oscTypeParam->endChangeGesture();
        }
        repaint();
    }
}

void MiSinteEditor::timerCallback()
{
    const int w   = (int) waveRaw->load();
    const bool sy = syncRaw->load() > 0.5f;
    const int m   = (int) modeRaw->load();
    const int ot  = (oscTypeRaw != nullptr) ? (int) oscTypeRaw->load() : 0;
    const bool vo = (vaOnRaw == nullptr) || (vaOnRaw->load() > 0.5f);
    const bool wo = (wtOnRaw != nullptr) && (wtOnRaw->load() > 0.5f);
    const int mm  = (wtMorphRaw != nullptr) ? (int) wtMorphRaw->load() : 0;
    const int wm  = (wtWarpRaw != nullptr)  ? (int) wtWarpRaw->load() : 0;

    if (! cachedValid || w != cachedWave || sy != cachedSync || m != cachedMode
        || ot != cachedOscType || vo != cachedVaOn || wo != cachedWtOn
        || mm != cachedWtMorph || wm != cachedWtWarp)
    {
        cachedValid = true;
        cachedWave = w;
        cachedSync = sy;
        cachedMode = m;
        cachedOscType = ot;
        cachedVaOn = vo;
        cachedWtOn = wo;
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

    updateOscTypeControls();
    updateChordControls();
}

void MiSinteEditor::updateOscModeLayout()
{
    const float s = (float) getWidth() / (float) kDesignW;
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

    if (cachedOscType == 1)
    {
        resetBtn.setOnColour (kCyan, juce::Colour (0xff10181a));
        resetBtn.setBounds (S (244), S (347), S (58), S (17));
    }
    else
    {
        resetBtn.setOnColour (juce::Colour (0xffe9843a), juce::Colour (0xff1a1208));
        resetBtn.setBounds (S (217), S (313), S (57), S (22));
    }
}

void MiSinteEditor::updateOscTypeControls()
{
    const bool isWt = (cachedOscType == 1);
    oscVaBtn.setToggleState (! isWt, juce::dontSendNotification);
    oscWtBtn.setToggleState (isWt,   juce::dontSendNotification);

    // Conectar el slider VOL al volumen independiente del oscilador seleccionado
    const int targetVolType = isWt ? 1 : 0;
    if (attachedVolType != targetVolType)
    {
        oscVolAttach.reset();
        oscVolAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
            proc.apvts, isWt ? "wtVol" : "vaVol", oscVolSlider);
        attachedVolType = targetVolType;
    }

    const juce::Colour volCol = isWt ? kCyan : kOrange;
    const bool currentOscOn = isWt ? cachedWtOn : cachedVaOn;
    oscVolLabel.setColour (juce::Label::textColourId, volCol.withAlpha (currentOscOn ? 1.0f : 0.45f));
    oscVolSlider.setColour (juce::Slider::trackColourId, volCol);
    oscVolSlider.setColour (juce::Slider::thumbColourId, volCol.brighter (0.35f));
    oscVolSlider.setAlpha (currentOscOn ? 1.0f : 0.45f);

    const bool onOscPage = (currentPage == 0);
    setKnobVisible (pulseWidth, onOscPage && ! isWt);
    setKnobVisible (syncFreq,   onOscPage && ! isWt);
    syncBtn.setVisible (onOscPage && ! isWt);

    setKnobVisible (wtPos,     onOscPage && isWt);
    setKnobVisible (wtInterp,  onOscPage && isWt);
    setKnobVisible (wtWarpAmt, onOscPage && isWt);
    wtWarpModeBtn.setVisible (onOscPage && isWt);
    wtMorphBtn.setVisible    (onOscPage && isWt);
    wtOneShotBtn.setVisible  (onOscPage && isWt);
    wtHqBtn.setVisible       (onOscPage && isWt);

    updateOscModeLayout();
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

    pageOscBtn.setToggleState (page == 0, juce::dontSendNotification);
    pageLfoBtn.setToggleState (page == 1, juce::dontSendNotification);
    pageFxBtn.setToggleState (page == 2, juce::dontSendNotification);
    updateOscTypeControls();
    updateChordControls();
    repaint();
}

void MiSinteEditor::setupKnob (Knob& k, const juce::String& text, const juce::String& paramID,
                               KnobFormat format, juce::Colour accent, int page)
{
    k.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
    k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 18);
    k.slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
    k.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff3a3a46));
    k.slider.setColour (juce::Slider::thumbColourId, accent.brighter (0.4f));
    k.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    addToPage (page, k.slider);

    k.label.setText (text, juce::dontSendNotification);
    k.label.setJustificationType (juce::Justification::centred);
    k.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
    addToPage (page, k.label);

    k.attach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        proc.apvts, paramID, k.slider);

    if (format == KnobFormat::Discrete)
    {
        k.slider.setNumDecimalPlacesToDisplay (0);
        k.slider.textFromValueFunction = [] (double val)
        {
            return juce::String (juce::roundToInt (val));
        };
    }
    else if (format == KnobFormat::Bipolar)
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
    l.setFont (juce::Font (juce::FontOptions (13.0f * s)));
}

void MiSinteEditor::placeKnob (Knob& k, int x, int y, int w, int sliderH, float s)
{
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

    scaleLabel (k.label, s);
    k.label.setBounds (S (x), S (y), S (w), S (22));

    k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, S (w - 8), S (18));
    k.slider.setBounds (S (x), S (y + 24), S (w), S (sliderH));
}

void MiSinteEditor::layoutLfo (LfoUI& u, int index, float s)
{
    auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

    const int bx = (index % 2 == 0) ? 24 : 512;
    const int by = kTop + 8 + (index / 2) * kLfoBlockH;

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

    const juce::Colour titleColour = juce::Colours::white.withAlpha (0.65f);
    const juce::Colour lineColour = juce::Colours::white.withAlpha (0.10f);

    g.fillAll (juce::Colour (0xff1b1c21));

    g.setColour (juce::Colour (0xff15161a));
    g.fillRect (0, 0, getWidth(), S (kTop - 1));
    g.setColour (juce::Colour (0xff101115));
    g.fillRoundedRectangle ((float) S (290), (float) S (10), (float) S (274), (float) S (33), 6.0f * s);
    g.setColour (lineColour);
    g.drawHorizontalLine (S (kTop - 1), 0.0f, (float) getWidth());

    auto caption = [&] (const juce::String& text, int x, int y, int w)
    {
        g.setColour (titleColour);
        g.setFont (juce::Font (juce::FontOptions (12.5f * s, juce::Font::bold)));
        g.drawText (text, S (x), S (y), S (w), S (18), juce::Justification::left);
    };

    if (currentPage == 0)
    {
        caption ("OSCILLATOR", 44, 70, 120);
        caption ("TUNING", 303, 69, 80);
        caption ("UNISON", 308, 227, 70);

        const juce::Rectangle<float> rFm ((float) S (170), (float) S (95), (float) S (40), (float) S (22));
        g.setColour (juce::Colour (0xff2c2c36));
        g.fillRoundedRectangle (rFm, 11.0f * s);
        g.setColour (juce::Colour (0xff6c6c78));
        g.setFont (juce::Font (juce::FontOptions (12.0f * s, juce::Font::bold)));
        g.drawText ("FM", rFm.toNearestInt(), juce::Justification::centred);

        g.setColour (cachedOscType == 1 ? kCyan.withAlpha (0.75f) : juce::Colours::white.withAlpha (0.35f));
        g.setFont (juce::Font (juce::FontOptions (11.0f * s)));
        const juce::String waveCaption = (cachedOscType == 1)
            ? (cachedWtName.isNotEmpty() ? cachedWtName : juce::String ("Default"))
            : juce::String ("WAVEFORM");
        g.drawText (waveCaption, S (44), S (213), S (228), S (16), juce::Justification::centred);

        caption ("FILTER", 729, 70, 60);

        g.setColour (lineColour);
        g.drawHorizontalLine (S (kRowLineY), 0.0f, (float) getWidth());

        caption ("AMP ENV", 12, 386, 100);
        caption ("OUTPUT", 447, 388, 100);
        caption ("FILTER ENV", 657, 386, 100);
    }
    else if (currentPage == 1)
    {
        g.setColour (lineColour);
        g.drawVerticalLine (S (500), (float) S (kTop + 10), (float) S (kDesignH - 20));
        g.drawHorizontalLine (S (kTop + 8 + kLfoBlockH - 14), (float) S (20), (float) S (kDesignW - 20));
    }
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

        const auto area = k.slider.getBounds().toFloat().withTrimmedBottom (18.0f * s);
        const auto c = area.getCentre();
        const float r = juce::jmin (area.getWidth(), area.getHeight()) * 0.2f;

        g.setColour (juce::Colours::white.withAlpha (0.5f));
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

    pageOscBtn.setBounds (S (297), S (13), S (79), S (26));
    pageLfoBtn.setBounds (S (382), S (13), S (80), S (26));
    pageFxBtn.setBounds (S (467), S (13), S (90), S (26));

    vaLedBtn.setBounds (S (44),  S (95), S (16), S (22));
    oscVaBtn.setBounds (S (61),  S (95), S (38), S (22));
    wtLedBtn.setBounds (S (107), S (95), S (16), S (22));
    oscWtBtn.setBounds (S (124), S (95), S (38), S (22));

    waveDisplay.setBounds (S (44), S (127), S (228), S (83));
    oscVolLabel.setBounds (S (44), S (232), S (30), S (17));
    oscVolLabel.setFont (juce::Font (juce::FontOptions (11.0f * s, juce::Font::bold)));
    oscVolSlider.setBounds (S (77), S (232), S (195), S (17));

    // Controles VA
    placeKnob (pulseWidth, 45,  kMidY, kKnobW, kDialH, s);
    placeKnob (syncFreq,   129, kMidY, kKnobW, kDialH, s);
    syncBtn.setBounds (S (217), S (279), S (57), S (22));

    // Controles WT (compactos y sin cajas)
    placeKnob (wtPos,     22,  kMidY, 68, 88, s);
    placeKnob (wtInterp,  94,  kMidY, 68, 88, s);
    placeKnob (wtWarpAmt, 166, kMidY, 68, 88, s);
    wtWarpModeBtn.setBounds (S (244), S (255), S (58), S (17));
    wtMorphBtn.setBounds    (S (244), S (278), S (58), S (17));
    wtOneShotBtn.setBounds  (S (244), S (301), S (58), S (17));
    wtHqBtn.setBounds       (S (244), S (324), S (58), S (17));

    updateOscModeLayout();

    placeKnob (octave, 304, kTuningY, kKnobW, kDialH, s);
    placeKnob (semi,   384, kTuningY, kKnobW, kDialH, s);
    placeKnob (fine,   464, kTuningY, kKnobW, kDialH, s);
    placeKnob (glide,  544, kTuningY, kKnobW, kDialH, s);
    placeKnob (drift,  624, kTuningY, kKnobW, kDialH, s);

    unisonModeBox.setBounds (S (413), S (224), S (130), S (24));
    captureBtn.setBounds (S (549), S (224), S (70), S (24));
    loadChordBtn.setBounds (S (623), S (224), S (46), S (24));
    chordLabel.setBounds (S (673), S (224), S (66), S (24));
    chordLabel.setFont (juce::Font (juce::FontOptions (12.0f * s)));
    placeKnob (unisonVoices, 349, kMidY, kKnobW, kDialH, s);
    placeKnob (unisonDetune, 429, kMidY, kKnobW, kDialH, s);
    placeKnob (unisonSpread, 509, kMidY, kKnobW, kDialH, s);
    placeKnob (harmTilt,     589, kMidY, kKnobW, kDialH, s);

    filterBox.setBounds (S (784), S (91), S (129), S (24));
    filterDisplay.setBounds (S (744), S (127), S (228), S (83));

    placeKnob (cutoff, 733, kMidY, kKnobW, kDialH, s);
    placeKnob (reso,   813, kMidY, kKnobW, kDialH, s);
    placeKnob (envAmt, 893, kMidY, kKnobW, kDialH, s);

    placeKnob (attack,  12,  kBottomY, kKnobW, kDialH, s);
    placeKnob (decay,   92,  kBottomY, kKnobW, kDialH, s);
    placeKnob (sustain, 172, kBottomY, kKnobW, kDialH, s);
    placeKnob (release, 252, kBottomY, kKnobW, kDialH, s);

    placeKnob (volume, 447, kBottomY, kKnobW, kDialH, s);

    placeKnob (fAttack,  657, kBottomY, kKnobW, kDialH, s);
    placeKnob (fDecay,   737, kBottomY, kKnobW, kDialH, s);
    placeKnob (fSustain, 817, kBottomY, kKnobW, kDialH, s);
    placeKnob (fRelease, 897, kBottomY, kKnobW, kDialH, s);

    for (int i = 0; i < kNumLfos; ++i)
        layoutLfo (lfoUI[i], i, s);

    effectsPage.setBounds (0, S (kTop), S (kDesignW), S (EffectsPage::kDesignH));
}
