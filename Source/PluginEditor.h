#pragma once
#include "PluginProcessor.h"
#include "WaveformDisplay.h"
#include "FilterResponseDisplay.h"
#include "EffectsPage.h"

class MiSinteEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit MiSinteEditor (MiSinteProcessor&);
    ~MiSinteEditor() override = default;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

private:
    enum class KnobFormat
    {
        Discrete,
        Percent,
        Bipolar
    };

    struct Knob
    {
        juce::Slider slider;
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach;
    };

    struct LfoUI
    {
        juce::Label title, waveL, destL, syncL, waveName;
        juce::ComboBox wave, dest, sync;
        juce::ToggleButton retrig, poly;
        juce::TextButton loadBtn;
        Knob rate, amt, fade, phase;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> waveA, destA, syncA;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> retrigA, polyA;
    };

    void timerCallback() override;
    void addToPage (int page, juce::Component& c);
    void setupKnob (Knob& k, const juce::String& text, const juce::String& paramID,
                    KnobFormat format, juce::Colour accent = juce::Colour (0xffe9b44c), int page = 0);
    void setupLfo (LfoUI& u, int index);
    void chooseLfoWave (int index);
    void chooseWavetableFile();
    void loadWavetableFile (const juce::File& file);
    void placeKnob (Knob& k, int x, int y, int w, int sliderH, float s);
    void layoutLfo (LfoUI& u, int index, float s);
    void showPage (int page);
    void applyEnabledStates();
    void updateOscTypeControls();
    void updateOscModeLayout();
    void updateChordControls();
    void chooseChordFile();
    static void setKnobEnabled (Knob& k, bool enabled);
    static void setKnobVisible (Knob& k, bool visible);
    static void scaleLabel (juce::Label& l, float s);

    MiSinteProcessor& proc;
    int currentPage = 0;
    std::vector<juce::Component*> pages[3];
    std::unique_ptr<juce::FileChooser> chooser;

    juce::TextButton pageOscBtn, pageLfoBtn, pageFxBtn;

    // --- Selector de tipo de oscilador (VA / WT) y carga de Wavetable ---
    juce::TextButton oscVaBtn, oscWtBtn, wtLoadBtn;
    juce::RangedAudioParameter* oscTypeParam = nullptr;

    // --- Pagina OSC: oscilador ---
    WaveformDisplay waveDisplay;
    FilterResponseDisplay filterDisplay;
    juce::Slider oscVolSlider;
    juce::Label oscVolLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> oscVolAttach;
    juce::TextButton syncBtn, resetBtn;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> syncA, resetA;
    Knob pulseWidth, syncFreq, octave, semi, fine, glide, drift, volume;

    // Controles del Wavetable (visibles cuando WT esta activo)
    Knob wtPos, wtInterp, wtWarpAmt;
    juce::ComboBox wtMorphBox, wtWarpBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> wtMorphAttach, wtWarpAttach;
    juce::TextButton wtOneShotBtn, wtHqBtn;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> wtOneShotAttach, wtHqAttach;

    // Unison
    Knob unisonVoices, unisonDetune, unisonSpread, harmTilt;

    // Modo CHORD (USER)
    juce::TextButton captureBtn, loadChordBtn;
    juce::Label chordLabel;
    juce::ComboBox unisonModeBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> unisonModeAttach;

    // Filtro (con su envolvente)
    juce::ComboBox filterBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> filterAttach;
    Knob cutoff, reso, envAmt, fAttack, fDecay, fSustain, fRelease;

    // Envolvente de amplitud
    Knob attack, decay, sustain, release;

    // --- Pagina LFOs ---
    LfoUI lfoUI[kNumLfos];

    // --- Pagina EFFECTS ---
    EffectsPage effectsPage;

    // Estado cacheado
    std::atomic<float>* waveRaw = nullptr;
    std::atomic<float>* syncRaw = nullptr;
    std::atomic<float>* modeRaw = nullptr;
    std::atomic<float>* oscTypeRaw = nullptr;
    std::atomic<float>* wtWarpRaw = nullptr;
    int cachedWave = -1;
    int cachedMode = -1;
    int cachedOscType = -1;
    int cachedWtWarp = -1;
    int cachedChordVersion = -1;
    bool cachedSync = false;
    bool cachedValid = false;
    juce::String cachedWtName;
};
