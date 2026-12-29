#pragma once
#include "PluginProcessor.h"
#include "DiffraktParams.h"
#include "KeyboardBar.h"
#include "NoiseIconsData.h"
#include <array>
#include "WaveformDisplay.h"
#include "SamplerWaveDisplay.h"
#include "GranularWaveDisplay.h"
#include "LfoWaveDisplay.h"
#include "FilterResponseDisplay.h"
#include "FM/FMDisplayComponents.h"
#include "EffectsPage.h"
#include "SpectralDisplay.h"


// Visual-only selector for the six Noise types. Audio parameter handling remains
// in MiSinteEditor and continues to use the existing "noise_type" parameter.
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
        if (! e.mouseWasDraggedSinceMouseDown() && getLocalBounds().contains (e.getPosition()))
            if (onClick) onClick();
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        const auto& icon = getTintedIcon (type, selected);
        if (icon.isValid())
        {
            const float maxW = juce::jmax (1.0f, area.getWidth() - 8.0f);
            const float maxH = juce::jmax (1.0f, area.getHeight() - 16.0f);
            const float scale = juce::jmin (maxW / float (icon.getWidth()),
                                            maxH / float (icon.getHeight()));
            const int drawW = juce::roundToInt (float (icon.getWidth()) * scale);
            const int drawH = juce::roundToInt (float (icon.getHeight()) * scale);
            g.drawImage (icon, juce::Rectangle<float> ((getWidth() - drawW) * 0.5f, 0.0f,
                                                       (float) drawW, (float) drawH));
        }

        g.setColour (selected ? juce::Colours::white : juce::Colour (0xff85858b).withAlpha (0.55f));
        g.setFont (juce::Font (juce::FontOptions (juce::jmin (13.0f, area.getHeight() * 0.31f))));
        static const char* names[] = { "WHITE", "PINK", "BROWN", "BLUE", "VINYL", "S&H" };
        g.drawFittedText (names[type], getLocalBounds().withTop (getHeight() - 15),
                          juce::Justification::centred, 1);
    }

private:
    static const juce::Image& getTintedIcon (int index, bool isSelected)
    {
        static const std::array<std::array<juce::Image, 6>, 2> icons = []
        {
            std::array<std::array<juce::Image, 6>, 2> result;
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
                const auto source = decoder.decodeImage (stream);
                if (! source.isValid())
                    continue;

                for (int state = 0; state < 2; ++state)
                {
                    auto tinted = juce::Image (juce::Image::ARGB, source.getWidth(), source.getHeight(), true);
                    juce::Image::BitmapData src (source, juce::Image::BitmapData::readOnly);
                    juce::Image::BitmapData dst (tinted, juce::Image::BitmapData::writeOnly);
                    const auto ink = state == 1 ? juce::Colours::white : juce::Colour (0xff85858b);
                    for (int y = 0; y < source.getHeight(); ++y)
                        for (int x = 0; x < source.getWidth(); ++x)
                        {
                            const auto pixel = src.getPixelColour (x, y);
                            dst.setPixelColour (x, y, ink.withAlpha (pixel.getAlpha() / 255.0f));
                        }
                    result[(std::size_t) state][(std::size_t) i] = tinted;
                }
            }
            return result;
        }();

        return icons[isSelected ? 1u : 0u][(std::size_t) juce::jlimit (0, 5, index)];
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
        Decibels,      // muestra el valor real en dB (GAIN del granular)
        GrainCount     // DENSITY del granular: % en modo libre, granos por paso en Tempo Sync
    };

    struct Knob
    {
        juce::Slider slider;
        juce::Label label;
        KnobFormat format = KnobFormat::Percent;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach;
    };

    struct LfoUI
    {
        juce::Label title, destL, syncL, waveName;
        LfoWaveDisplay waveDisplay;
        juce::ComboBox dest;
        FlatPillButton syncBtn { "FREE", juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
        juce::ToggleButton retrig, poly;
        juce::TextButton loadBtn;
        Knob rate, amt, fade, phase;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> destA;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> syncA, retrigA, polyA;
    };

    void timerCallback() override;
    void addToPage (int page, juce::Component& c);
    void setupKnob (Knob& k, const juce::String& text, const juce::String& paramID,
                    KnobFormat format, juce::Colour accent = juce::Colour (0xffe9b44c), int page = 0);
    void rebindKnob (Knob& k, const juce::String& paramID);
    void applyKnobFormat (Knob& k);

    void setupLfo (LfoUI& u, int index);
    void chooseLfoWave (int index);
    void loadLfoWaveFile (int index, const juce::File& file);
    void loadWavetableFile (int layer, const juce::File& file);
    void loadSamplerFile (const juce::File& file);
    void loadGranularFile (int layer, const juce::File& file);
    void chooseGranularFile();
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
    // La pestana N/S va despues de los osciladores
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

    // --- Selector de generadores + LEDs ON/OFF ---
    RoundLedButton oscLedBtn[diffrakt::kNumOscKinds] {
        RoundLedButton ("", juce::Colour (0xfff5842a)),
        RoundLedButton ("", juce::Colour (0xfff5842a)),
        RoundLedButton ("", juce::Colour (0xfff5842a)),
        RoundLedButton ("", juce::Colour (0xfff5842a)),
        RoundLedButton ("", juce::Colour (0xfff5842a))
    };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> oscOnAttach[diffrakt::kNumOscKinds];

    FlatPillButton oscVaBtn  { "VA",  juce::Colour (0xfff5842a), juce::Colour (0xff1a1006) };
    FlatPillButton oscWtBtn  { "WT",  juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton oscFmBtn  { "FM",  juce::Colour (0xff8be04e), juce::Colour (0xff0d1808) };
    FlatPillButton oscGraBtn { "GRA", juce::Colour (0xffe85ca8), juce::Colour (0xff1c0c14) };
    FlatPillButton oscSpBtn  { "SP",  juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    FlatPillButton oscNsBtn  { "N/S", juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };

    // --- Sub-conmutador NOISE / SAMPLER dentro de N/S ---
    RoundLedButton nsNoiseLedBtn { "", juce::Colour (0xfff5842a) };
    RoundLedButton nsSmpLedBtn   { "", juce::Colour (0xfff5842a) };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> noiseOnAttach, smpOnAttach;
    FlatPillButton nsNoiseBtn { "NOISE",   juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };
    FlatPillButton nsSmpBtn   { "SAMPLER", juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };

    // --- Controles de NOISE ---
    NoiseTypeSelector noiseTypeBtn[6] { NoiseTypeSelector (0), NoiseTypeSelector (1), NoiseTypeSelector (2),
                                            NoiseTypeSelector (3), NoiseTypeSelector (4), NoiseTypeSelector (5) };    juce::RangedAudioParameter* noiseTypeParam = nullptr;
    Knob noiseLp, noiseHp, noiseWidth, noiseRate;

    // --- Controles de SAMPLER ---
    SamplerWaveDisplay samplerDisplay;
    Knob smpStart, smpFormants;
    FlatPillButton smpWarpBtn { "WARP",     juce::Colour (0xfff2ba49), juce::Colour (0xff1a1408) };
    FlatPillButton smpSyncBtn { "BPM SYNC", juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    juce::ComboBox smpWarpModeBox;
    juce::Label smpWarpInfoLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> smpWarpAttach, smpSyncAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> smpWarpModeAttach;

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
    FlatPillButton spABtn   { "A",   juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    FlatPillButton spBBtn   { "B",   juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    FlatPillButton spRndBtn { "RND", juce::Colour (0xffb48cff), juce::Colour (0xff140e22) };
    juce::ComboBox spPresetBox;
    Knob spMorph, spTilt, spFormPos, spFormAmt, spComb, spBlur, spShift, spPhase;
    int spEditSlot = 0;

    // --- Pagina OSC comun ---
    WaveformDisplay waveDisplay;
    FilterResponseDisplay filterDisplay;
    juce::Slider oscVolSlider, oscPanSlider;
    juce::Label  oscVolLabel,  oscPanLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> oscVolAttach, oscPanAttach;

    FlatPillButton syncBtn  { "SYNC",  juce::Colour (0xfff5842a), juce::Colour (0xff1a1006) };
    FlatPillButton resetBtn { "RESET", juce::Colour (0xfff5842a), juce::Colour (0xff1a1006) };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> syncA, resetA;
    Knob pulseWidth, syncFreq;

    Knob octave, semi, fine, drift, glide;

    Knob wtPos, wtInterp, wtWarpAmt;
    FlatPillButton wtWarpModeBtn { "OFF",  juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton wtMorphBtn    { "SPEC", juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    FlatPillButton wtHqBtn       { "HQ",   juce::Colour (0xff36d8e6), juce::Colour (0xff0b181c) };
    RoundLedButton wtOneShotBtn  { "1-SHOT" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> wtOneShotAttach, wtHqAttach;
    juce::RangedAudioParameter* wtMorphParam = nullptr;
    juce::RangedAudioParameter* wtWarpParam  = nullptr;

    Knob unisonVoices, unisonDetune, unisonSpread, harmTilt;
    juce::TextButton captureBtn, loadChordBtn;
    juce::Label chordLabel;
    juce::ComboBox unisonModeBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> unisonModeAttach;

    juce::ComboBox filterBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> filterAttach;
    Knob cutoff, reso, envAmt, keyTrack, filterDrive, fAttack, fDecay, fSustain, fRelease;
    Knob attack, decay, sustain, release;

    RoundLedButton softClipBtn { "LIMITER", juce::Colour (0xff89eb36) };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> softClipAttach;
    juce::ComboBox polyBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> polyAttach;
    juce::Label polyLabel;

    LfoUI lfoUI[kNumLfos];
    EffectsPage effectsPage;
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
    std::atomic<float>* graSyncRaw = nullptr;

    std::array<std::atomic<float>*, kNumLfos> lfoSyncRaw {};
    std::array<bool, kNumLfos> cachedLfoSync {};

    std::array<std::array<std::atomic<float>*, diffrakt::kNumOscKinds>, diffrakt::kNumLayers> allOnRaws {};
    int lastMidiPulse = 0;
    float midiLedAlpha = 0.0f;
    float outMeterLevel = 0.0f;

    int cachedWave = -1, cachedMode = -1, cachedWtMorph = -1, cachedWtWarp = -1, cachedNoiseType = -1, cachedChordVersion = -1;
    int cachedSmpWarpMode = -1;
    bool cachedSync = false, cachedUnitOn = true, cachedNoiseOn = false, cachedSmpOn = false, cachedValid = false, cachedGraSync = false, cachedSmpWarp = false;
    juce::String cachedWtName;
};