#pragma once
#include "PluginProcessor.h"
#include "DiffraktParams.h"
#include "KeyboardBar.h"
#include "WaveformDisplay.h"
#include "SamplerWaveDisplay.h"
#include "SamplerBigView.h"
#include "GranularWaveDisplay.h"
#include "LfoWaveDisplay.h"
#include "FilterResponseDisplay.h"
#include "FilterAdsrDisplay.h"
#include "AmpAdsrDisplay.h"
#include "DraggableValueControl.h"
#include "FM/FMDisplayComponents.h"
#include "EffectsPage.h"
#include "MsegPage.h"
#include "Arp/ArpsPage.h"
#include "SpectralDisplay.h"
#include "SpectralBigView.h"
#include "FrakmentsDisplay.h"
#include "FrakmentsBigView.h"
#include "KloudsDisplay.h"
#include "KloudsBigView.h"
#include "NoiseIconsData.h"
#include <array>


// Compact visual selector for the six Noise colours.  This component only
// replaces the old text buttons; it does not own or modify any audio state.
class NoiseTypeSelector final : public juce::Component
{
public:
    explicit NoiseTypeSelector (int typeIndex = 0) : type (typeIndex) {}

    void setSelected (bool shouldBeSelected)
    {
        if (selected != shouldBeSelected)
        {
            selected = shouldBeSelected;
            repaint();
        }
    }

    void setOnClick (std::function<void()> callback) { onClick = std::move (callback); }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown() || ! getLocalBounds().contains (e.getPosition()))
            return;
        if (onClick) onClick();
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        const float maxW = area.getWidth() - 8.0f;
        const float maxH = area.getHeight() - 16.0f;
        const auto& icon = getIcon (type);
        if (icon.isValid())
        {
            const float scale = juce::jmin (maxW / float (icon.getWidth()), maxH / float (icon.getHeight()));
            const int drawW = juce::roundToInt (float (icon.getWidth()) * scale);
            const int drawH = juce::roundToInt (float (icon.getHeight()) * scale);
            const juce::Rectangle<int> destination ((getWidth() - drawW) / 2, 0, drawW, drawH);
            const auto ink = selected ? juce::Colours::white
                                      : juce::Colour (0xff85858b).withAlpha (0.48f);
            g.fillAlphaMap (icon, destination, ink);
        }

        g.setColour (selected ? juce::Colours::white
                              : juce::Colour (0xff85858b).withAlpha (0.55f));
        g.setFont (juce::Font (juce::jmin (13.0f, area.getHeight() * 0.31f), juce::Font::plain));
        static const char* names[] = { "WHITE", "PINK", "BROWN", "BLUE", "VINYL", "S&H" };
        g.drawFittedText (names[type], getLocalBounds().withTop (getHeight() - 15), juce::Justification::centred, 1);
    }

private:
    static const juce::Image& getIcon (int index)
    {
        static const std::array<juce::Image, 6> icons = []
        {
            std::array<juce::Image, 6> result;
            const unsigned char* data[] = { diffrakt_noise_icons::White, diffrakt_noise_icons::Pink,
                                            diffrakt_noise_icons::Brown, diffrakt_noise_icons::Blue,
                                            diffrakt_noise_icons::Vinyl, diffrakt_noise_icons::SH };
            const std::size_t sizes[] = { diffrakt_noise_icons::WhiteSize, diffrakt_noise_icons::PinkSize,
                                          diffrakt_noise_icons::BrownSize, diffrakt_noise_icons::BlueSize,
                                          diffrakt_noise_icons::VinylSize, diffrakt_noise_icons::SHSize };
            juce::PNGImageFormat decoder;
            for (int i = 0; i < 6; ++i)
            {
                juce::MemoryInputStream stream (data[i], sizes[i], false);
                result[(std::size_t) i] = decoder.decodeImage (stream);
            }
            return result;
        }();
        return icons[(std::size_t) juce::jlimit (0, 5, index)];
    }

    int type = 0;
    bool selected = false;
    std::function<void()> onClick;
};

class MiSinteEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit MiSinteEditor (MiSinteProcessor&);
    ~MiSinteEditor() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

private:
    enum class KnobFormat
    {
        Discrete,
        Percent,
        Bipolar,
        Decibels,
        GrainCount,
        Ratio
    };

    struct Knob
    {
        juce::Slider slider;
        juce::Label label;
        KnobFormat format = KnobFormat::Percent;
        juce::Colour accent { 0xffe9b44c };
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach;
    };
    struct LfoUI
    {
        juce::Label title, destL, syncL, waveName;
        LfoWaveDisplay waveDisplay;
        juce::ComboBox dest;
        FlatPillButton syncBtn { "FREE", juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
        FlatPillButton amtUniBtn { "BI", juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
        juce::ToggleButton retrig, poly;
        juce::TextButton loadBtn;
        Knob rate, amt, fade, phase;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> destA;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> syncA, retrigA, polyA, amtUniA;
    };

    void timerCallback() override;
    void addToPage (int page, juce::Component& c);
    void setupKnob (Knob& k, const juce::String& text, const juce::String& paramID,
                    KnobFormat format, juce::Colour accent = juce::Colour (0xffe9b44c), int page = 0);
    void setupFrkNodeKnob (Knob& k, const juce::String& text, double minV, double maxV, double defV,
                           bool bipolar, bool isPitch, juce::Colour accent, bool isPan = false);
    void syncFrkNodeKnobs();
    void pushFrkNodeKnobs();
    void setupKldNodeKnob (Knob& k, const juce::String& text, double minV, double maxV, double defV,
                           double step, bool bipolar, juce::Colour accent,
                           std::function<juce::String (double)> fmtFn = nullptr,
                           std::function<double (const juce::String&)> parseFn = nullptr);
    void syncKldNodeKnobs();
    void pushKldNodeKnobs();
    void changeKldSliceCount (int delta);
    void rebindKnob (Knob& k, const juce::String& paramID);
    void applyKnobFormat (Knob& k);

    void setupLfo (LfoUI& u, int index);
    void chooseLfoWave (int index);
    void loadLfoWaveFile (int index, const juce::File& file);
    void loadWavetableFile (int layer, const juce::File& file);
    void loadSamplerFile (const juce::File& file);
    void loadGranularFile (int layer, const juce::File& file);
    void chooseGranularFile();
    void chooseSpectralFile();
    void openSpectralEditor();
    void closeSpectralEditor();
    void chooseFrakmentsFile();
    void openFrakmentsEditor();
    void closeFrakmentsEditor();
    void chooseKloudsFile();
    void openKloudsEditor();
    void closeKloudsEditor();
    void openSamplerEditor();
    void closeSamplerEditor();
    void setGranularParam (const juce::String& idSuffix, float value);
    void applyGranularNatural();
    void updateGranularInfo();
    void updateSamplerWarpInfo();
    void showWarpMenu();
    void placeKnob (Knob& k, int x, int y, int w, int sliderH, float s);
    void layoutLfo (LfoUI& u, int index, float s);
    void selectLayer (int layer);
    void selectOscKind (int oscKind);
    void selectNsSubTab (int sub);
    void selectFmSubTab (int sub);
    void selectFmOperator (int opIdx);
    void rebindActiveUnit();
    void showPage (int page);
    void applyEnabledStates();
    void updateOscVisibility();
    void updateChordControls();
    void chooseChordFile();
    static void setKnobEnabled (Knob& k, bool enabled);
    static void setKnobVisible (Knob& k, bool visible);
    static void scaleLabel (juce::Label& l, float s);
    MiSinteProcessor& proc;
    DiffraktLookAndFeel lookAndFeel;
    static constexpr int kTabNs = diffrakt::kNumOscKinds;
    int currentPage = 0;
    int activeLayer = 0;
    int activeOscTab = 0;
    int nsSubTab = 0;
    int fmSubTab = 0;
    int selectedFmOp = 0;
    std::vector<juce::Component*> pages[7];
    std::unique_ptr<juce::FileChooser> chooser;

    // --- Cabecera DIFFRAKT ---
    FlatPillButton layerABtn { "A", juce::Colour (0xff89eb36), juce::Colour (0xff0e1a06) };
    FlatPillButton layerBBtn { "B", juce::Colour (0xff9b7dff), juce::Colour (0xff120c20) };
    FlatPillButton saveBtn   { "SAVE" }, initBtn { "INIT" }, undoBtn { "UNDO" }, redoBtn { "REDO" };
    FlatPillButton prevPresetBtn { "<" }, nextPresetBtn { ">" };
    FlatPillButton settingsBtn { "SET" };

    // --- Pestanas principales + Slider global OUTPUT ---
    FlatPillButton pageOscBtn    { "OSC" };
    FlatPillButton pageLfoBtn    { "LFOs" };
    FlatPillButton pageFxBtn     { "EFFECTS" };
    FlatPillButton pageMsegBtn   { "MSEGs" };
    FlatPillButton pageMatrixBtn { "MATRIX" };
    FlatPillButton pageArpBtn    { "ARPs" };

    juce::Slider outputVolSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> outputVolAttach;

    // --- Panel izquierdo ROUTING (9 Effects + 4 ARPs por unidad) ---
    juce::Label routingFxLabel, routingArpLabel;
    FlatPillButton routeFxBtn[10] {
        FlatPillButton ("DST"), FlatPillButton ("EQ"),  FlatPillButton ("CHR"),
        FlatPillButton ("PHS"), FlatPillButton ("FLG"), FlatPillButton ("RNG"),
        FlatPillButton ("DLY"), FlatPillButton ("REV"), FlatPillButton ("CMP"),
        FlatPillButton ("STU")
    };
    std::unique_ptr<juce::ParameterAttachment> routeFxAttach[10];

    FlatPillButton routeArpBtn[4] {
        FlatPillButton ("1"), FlatPillButton ("2"), FlatPillButton ("3"), FlatPillButton ("4")
    };
    std::unique_ptr<juce::ParameterAttachment> routeArpAttach[4];
    void clickRouteArp (int arp);
    juce::Slider routeFxMix[10];   // un mix por efecto, todos en el mismo sitio
    juce::Label routeFxMixLabel;
    int selectedRouteFx = 0;      // efecto cuyo knob se esta mostrando
    void clickRouteFx (int fx);
    void refreshRouteMix();
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> routeFxMixAttach[10];

    // --- Selector de generadores + LEDs ON/OFF ---
    RoundLedButton oscLedBtn[diffrakt::kNumOscKinds] {
        RoundLedButton ("", juce::Colour (0xfff5842a)),
        RoundLedButton ("", juce::Colour (0xff36d8e6)),
        RoundLedButton ("", juce::Colour (0xff8be04e)),
        RoundLedButton ("", juce::Colour (0xffe85ca8)),
        RoundLedButton ("", juce::Colour (0xffb48cff)),
        RoundLedButton ("", juce::Colour (0xff2ee6a6)),
        RoundLedButton ("", juce::Colour (0xff38bdf8))
    };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> oscOnAttach[diffrakt::kNumOscKinds];

    FlatPillButton oscVaBtn  { "VA",  juce::Colour (0xfff5842a), juce::Colour (0xff1a1006) };
    FlatPillButton oscWtBtn  { "WT",  juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton oscFmBtn  { "FM",  juce::Colour (0xff8be04e), juce::Colour (0xff0d1808) };
    FlatPillButton oscGraBtn { "GRA", juce::Colour (0xffe85ca8), juce::Colour (0xff1c0c14) };
    FlatPillButton oscSpBtn  { "SP",  juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    FlatPillButton oscFrkBtn { "FRK", juce::Colour (0xff2ee6a6), juce::Colour (0xff081814) };
    FlatPillButton oscKldBtn { "KLD", juce::Colour (0xff38bdf8), juce::Colour (0xff07131d) };
    FlatPillButton oscNsBtn  { "N/S", juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };
    // --- Sub-conmutador NOISE / SAMPLER dentro de N/S ---
    RoundLedButton nsNoiseLedBtn { "", juce::Colour (0xfff2ba49) };
    RoundLedButton nsSmpLedBtn   { "", juce::Colour (0xfff2ba49) };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> noiseOnAttach, smpOnAttach;
    FlatPillButton nsNoiseBtn { "NOISE",   juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };
    FlatPillButton nsSmpBtn   { "SAMPLER", juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };

    // --- Controles de NOISE ---
    NoiseTypeSelector noiseTypeBtn[6] {
        NoiseTypeSelector (0), NoiseTypeSelector (1), NoiseTypeSelector (2),
        NoiseTypeSelector (3), NoiseTypeSelector (4), NoiseTypeSelector (5)
    };
    juce::RangedAudioParameter* noiseTypeParam = nullptr;
    Knob noiseLp, noiseHp, noiseWidth, noiseRate;

    // --- Controles de SAMPLER ---
    SamplerWaveDisplay samplerDisplay;
    SamplerBigView smpBig;
    Knob smpStart, smpFormants;
    FlatPillButton smpWarpBtn    { "WARP",     juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };
    FlatPillButton smpSyncBtn    { "BPM SYNC", juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton smpSlicerBtn  { "SLICER",   juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };
    FlatPillButton smpSlChokeBtn { "CHOKE",    juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton smpSlResetBtn { "AUTO",     juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };
    FlatPillButton smpExpandBtn  { "EXPAND",   juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };
    juce::ComboBox smpWarpModeBox, smpSlModeBox;
    juce::Label smpWarpInfoLabel, smpSlHintLabel;
    Knob smpSlBase, smpSlCount, smpSlDecay;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> smpWarpAttach, smpSyncAttach, smpSlicerAttach, smpSlChokeAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> smpWarpModeAttach, smpSlModeAttach;

    // --- Controles de GRANULAR ---
    GranularWaveDisplay granDisplay;
    Knob granPos, granScan, granSize, granDens, granJitter, granSpray, granPSpray, granReverse, granSpread, granGain;
    juce::ComboBox granShapeBox, granDivBox, granQuantBox, granModeBox, granLinkBox;
    juce::Label granShapeCap, granModeCap, granLinkCap, granQuantCap, granDivCap, granInfoLabel;
    juce::TextButton granAutoBtn;
    FlatPillButton granSyncBtn { "SYNC",    juce::Colour (0xffe85ca8), juce::Colour (0xff1c0c14) };
    FlatPillButton granKeyBtn  { "KEY TRK", juce::Colour (0xffe85ca8), juce::Colour (0xff1c0c14) };
    juce::TextButton granLoadBtn;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> granShapeA, granDivA, granQuantA, granModeA, granLinkA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> granSyncA, granKeyA;

    // --- Controles de FM ---
    FlatPillButton fmSubOpsBtn  { "OPERATORS",  juce::Colour (0xff8be04e), juce::Colour (0xff0d1808) };
    FlatPillButton fmSubTuneBtn { "TUNE & UNI", juce::Colour (0xff8be04e), juce::Colour (0xff0d1808) };
    fm_ui::FMAlgoPanel      fmAlgoPanel;
    fm_ui::FMOperatorsPanel fmOperatorsPanel;

    // --- Controles del oscilador ESPECTRAL ---
    SpectralDisplay spDisplay;
    SpectralBigView spBig;
    FlatPillButton spLoopBtn   { "LOOP",   juce::Colour (0xffffd24a), juce::Colour (0xff1c1606) };
    FlatPillButton spExpandBtn { "EXPAND", juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> spLoopA;
    Knob spGain, spStereo;
    FlatPillButton spABtn   { "A",   juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    FlatPillButton spBBtn   { "B",   juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    FlatPillButton spRndBtn { "RND", juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    FlatPillButton spAudioBtn { "AUDIO", juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> spAudioA;
    juce::ComboBox spPresetBox;
    juce::ComboBox spModeBox, spFTypeBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> spModeA, spFTypeA;
    FlatPillButton spLoadBtn { "LOAD AUDIO", juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    Knob spRPos, spRSpeed, spRCoh, spRTilt, spRBlur, spRShift, spFCut, spFWid;
    Knob spScan, spMorph, spTilt, spFormPos, spFormAmt, spComb, spBlur, spShift, spPhase;
    int spEditSlot = 0;

    // --- Controles del oscilador FRAKMENTS ---
    FrakmentsDisplay frkDisplay;
    FrakmentsBigView frkBig;
    FlatPillButton frkLoadBtn   { "LOAD",   juce::Colour (0xff2ee6a6), juce::Colour (0xff081814) };
    FlatPillButton frkAutoBtn   { "AUTO 4", juce::Colour (0xff2ee6a6), juce::Colour (0xff081814) };
    FlatPillButton frkRndBtn    { "RND",    juce::Colour (0xff2ee6a6), juce::Colour (0xff081814) };
    FlatPillButton frkExpandBtn { "EXPAND", juce::Colour (0xff2ee6a6), juce::Colour (0xff081814) };
    juce::Label frkGrainLabel;
    Knob frkPos, frkStraight, frkDetail, frkNoise, frkOrganic, frkSpread, frkFmAmt, frkFmRatio;
    Knob frkNodeLevel, frkNodePitch, frkNodePan, frkGain;
    bool frkSyncingKnobs = false;

    // --- Controles del oscilador KLOUDS ---
    KloudsDisplay kldDisplay;
    KloudsBigView kldBig;
    FlatPillButton kldLoadBtn       { "LOAD",   juce::Colour (0xff38bdf8), juce::Colour (0xff07131d) };
    FlatPillButton kldSliceMinusBtn { "SL -",   juce::Colour (0xff38bdf8), juce::Colour (0xff07131d) };
    FlatPillButton kldSlicePlusBtn  { "SL +",   juce::Colour (0xff38bdf8), juce::Colour (0xff07131d) };
    FlatPillButton kldAutoBtn       { "AUTO",   juce::Colour (0xff38bdf8), juce::Colour (0xff07131d) };
    FlatPillButton kldExpandBtn     { "EXPAND", juce::Colour (0xff38bdf8), juce::Colour (0xff07131d) };
    juce::Label kldGrainLabel;
    Knob kldPos;
    Knob kldNodePitch, kldNodeSize, kldNodeDensity, kldNodeSpray, kldNodeSpread;
    Knob kldNodeDetail, kldNodeNoise, kldNodePan, kldNodeLevel;
    bool kldSyncingKnobs = false;

    // --- Pagina OSC comun (nueva distribucion v2) ---
    WaveformDisplay waveDisplay;
    FilterResponseDisplay filterDisplay;
    AmpAdsrDisplay ampAdsrDisplay;
    FilterAdsrDisplay filterAdsrDisplay;

    juce::Slider oscVolSlider;
    juce::Label oscVolLabel;
    juce::Slider oscPanSlider;
    juce::Label oscPanLabel, oscPanLeftLabel, oscPanRightLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> oscPanAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> oscVolAttach;

    FlatPillButton syncBtn  { "SYNC",  juce::Colour (0xfff5842a), juce::Colour (0xff1a1006) };
    FlatPillButton resetBtn { "RESET", juce::Colour (0xfff5842a), juce::Colour (0xff1a1006) };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> syncA, resetA;
    Knob pulseWidth, syncFreq, vaTiltKnob;

    DraggableValueControl octCtrl, semiCtrl, fineCtrl, driftCtrl, glideCtrl;

    Knob wtPos, wtInterp, wtWarpAmt;
    FlatPillButton wtWarpModeBtn { "OFF",  juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton wtMorphBtn    { "SPEC", juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton wtHqBtn       { "HQ",   juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    RoundLedButton wtOneShotBtn  { "1-SHOT" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> wtOneShotAttach, wtHqAttach;
    juce::RangedAudioParameter* wtMorphParam = nullptr;
    juce::RangedAudioParameter* wtWarpParam  = nullptr;

    DraggableValueControl unisonVoicesCtrl, unisonDetuneCtrl, unisonSpreadCtrl, harmTiltCtrl;
    juce::TextButton captureBtn, loadChordBtn;
    juce::Label chordLabel;
    juce::ComboBox unisonModeBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> unisonModeAttach;

    juce::ComboBox filterBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> filterAttach;
    FlatPillButton filterSlotABtn { "A" }, filterSlotBBtn { "B" };
    FlatPillButton filterRstBtn   { "RST" }, filterToolsBtn { "TOOLS" };
    DraggableValueControl cutoffCtrl, resoCtrl, envAmtCtrl, keyTrackCtrl, filterDriveCtrl, filterMorphCtrl;

    RoundLedButton softClipBtn { "LIMITER", juce::Colour (0xff89eb36) };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> softClipAttach;
    juce::ComboBox polyBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> polyAttach;
    juce::Label polyLabel;

    LfoUI lfoUI[kNumLfos];
    EffectsPage effectsPage;
    MsegPage msegPage;
    ArpsPage arpsPage;
    juce::Label placeholderLabel;

    KeyboardBar keyboardBar;

    std::atomic<float>* unitOnRaw = nullptr;
    std::atomic<float>* waveRaw = nullptr;
    std::atomic<float>* syncRaw = nullptr;
    std::atomic<float>* modeRaw = nullptr;
    std::atomic<float>* wtMorphRaw = nullptr;
    std::atomic<float>* wtWarpRaw = nullptr;
    std::atomic<float>* noiseTypeRaw = nullptr;
    std::atomic<float>* noiseOnRaw = nullptr;
    std::atomic<float>* smpOnRaw = nullptr;
    std::atomic<float>* smpWarpRaw = nullptr;
    std::atomic<float>* smpWarpModeRaw = nullptr;
    std::atomic<float>* smpSlicerRaw = nullptr;
    std::atomic<float>* smpSlModeRaw = nullptr;
    std::atomic<float>* smpSlChokeRaw = nullptr;
    std::atomic<float>* graSyncRaw = nullptr;

    std::array<std::atomic<float>*, kNumLfos> lfoSyncRaw {};
    std::array<bool, kNumLfos> cachedLfoSync {};
    std::array<std::atomic<float>*, kNumLfos> lfoAmtUniRaw {};
    std::array<bool, kNumLfos> cachedLfoAmtUni {};

    std::array<std::array<std::atomic<float>*, diffrakt::kNumOscKinds>, diffrakt::kNumLayers> allOnRaws {};
    int lastMidiPulse = 0;
    float midiLedAlpha = 0.0f;
    float outMeterLevel = 0.0f;

    int cachedWave = -1, cachedMode = -1, cachedWtMorph = -1, cachedWtWarp = -1, cachedNoiseType = -1, cachedChordVersion = -1;
    int cachedSmpWarpMode = -1, cachedSmpSlMode = -1;
    bool cachedSync = false, cachedUnitOn = true, cachedNoiseOn = false, cachedSmpOn = false, cachedValid = false, cachedGraSync = false, cachedSmpWarp = false;
    bool cachedSmpSlicer = false, cachedSmpSlChoke = true;
    juce::String cachedWtName;
};
