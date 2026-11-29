#pragma once
#include "PluginProcessor.h"
#include "WaveformDisplay.h"
#include "FilterResponseDisplay.h"
#include "EffectsPage.h"

// Boton redondo tipo LED (naranja encendido / gris apagado) sin caja alrededor
class RoundLedButton final : public juce::Button
{
public:
    explicit RoundLedButton (const juce::String& labelText = {}) : juce::Button (labelText)
    {
        setClickingTogglesState (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void paintButton (juce::Graphics& g, bool isOver, bool) override
    {
        const float w = (float) getWidth();
        const float h = (float) getHeight();
        const float d = juce::jmin (h * 0.68f, 11.5f);
        const float cy = h * 0.5f;
        const bool hasText = getButtonText().isNotEmpty();
        const float cx = hasText ? (d * 0.5f + 1.0f) : (w * 0.5f);

        const bool on = getToggleState();
        const juce::Colour ledCol = on ? juce::Colour (0xffe9843a)
                                       : (isOver ? juce::Colour (0xff727280) : juce::Colour (0xff565664));

        if (on)
        {
            g.setColour (ledCol.withAlpha (0.28f));
            g.fillEllipse (cx - d * 0.72f, cy - d * 0.72f, d * 1.44f, d * 1.44f);
        }

        g.setColour (ledCol);
        g.fillEllipse (cx - d * 0.5f, cy - d * 0.5f, d, d);

        if (hasText)
        {
            g.setColour (on ? juce::Colours::white.withAlpha (0.95f)
                            : juce::Colours::white.withAlpha (isOver ? 0.85f : 0.6f));
            g.setFont (juce::Font (juce::FontOptions (juce::jmax (9.5f, h * 0.58f), juce::Font::bold)));
            const int tx = juce::roundToInt (cx + d * 0.5f + 5.0f);
            g.drawText (getButtonText(), tx, 0, getWidth() - tx, getHeight(),
                        juce::Justification::centredLeft);
        }
    }
};

// Boton plano y compacto sin bordes ni cajas pesadas
class FlatPillButton final : public juce::Button
{
public:
    explicit FlatPillButton (const juce::String& text = {},
                             juce::Colour activeCol = juce::Colour (0xff3fd0d4),
                             juce::Colour activeTxt = juce::Colour (0xff10181a))
        : juce::Button (text), onColour (activeCol), onTextColour (activeTxt)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void setOnColour (juce::Colour col, juce::Colour txt)
    {
        onColour = col;
        onTextColour = txt;
        repaint();
    }

    void paintButton (juce::Graphics& g, bool isOver, bool) override
    {
        const auto r = getLocalBounds().toFloat();
        const float corner = r.getHeight() * 0.48f;
        const bool on = getToggleState();

        g.setColour (on ? onColour
                        : (isOver ? juce::Colour (0xff343542) : juce::Colour (0xff272832)));
        g.fillRoundedRectangle (r, corner);

        g.setColour (on ? onTextColour : juce::Colours::white.withAlpha (isOver ? 0.9f : 0.65f));
        g.setFont (juce::Font (juce::FontOptions (juce::jmax (9.5f, r.getHeight() * 0.56f), juce::Font::bold)));
        g.drawText (getButtonText(), getLocalBounds(), juce::Justification::centred);
    }

private:
    juce::Colour onColour;
    juce::Colour onTextColour;
};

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
    void loadWavetableFile (const juce::File& file);
    void showWarpMenu();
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

    // --- Selector de tipo de oscilador (VA / WT) y sus LEDs ON/OFF ---
    RoundLedButton vaLedBtn { "" };
    RoundLedButton wtLedBtn { "" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> vaOnAttach, wtOnAttach;

    FlatPillButton oscVaBtn { "VA", juce::Colour (0xffe9843a), juce::Colour (0xff1a1208) };
    FlatPillButton oscWtBtn { "WT", juce::Colour (0xffe9843a), juce::Colour (0xff1a1208) };
    juce::RangedAudioParameter* oscTypeParam = nullptr;
    juce::RangedAudioParameter* wtMorphParam = nullptr;
    juce::RangedAudioParameter* wtWarpParam  = nullptr;

    // --- Pagina OSC: oscilador ---
    WaveformDisplay waveDisplay;
    FilterResponseDisplay filterDisplay;
    juce::Slider oscVolSlider;
    juce::Label oscVolLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> oscVolAttach;
    int attachedVolType = -1;

    FlatPillButton syncBtn  { "SYNC",  juce::Colour (0xffe9843a), juce::Colour (0xff1a1208) };
    FlatPillButton resetBtn { "RESET", juce::Colour (0xffe9843a), juce::Colour (0xff1a1208) };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> syncA, resetA;
    Knob pulseWidth, syncFreq, octave, semi, fine, glide, drift, volume;

    // Controles Wavetable (compactos, sin cajas)
    Knob wtPos, wtInterp, wtWarpAmt;
    FlatPillButton wtWarpModeBtn { "OFF",  juce::Colour (0xff3fd0d4), juce::Colour (0xff10181a) };
    FlatPillButton wtMorphBtn    { "SPEC", juce::Colour (0xff3fd0d4), juce::Colour (0xff10181a) };
    FlatPillButton wtHqBtn       { "HQ",   juce::Colour (0xff3fd0d4), juce::Colour (0xff10181a) };
    RoundLedButton wtOneShotBtn  { "1-SHOT" };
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
    std::atomic<float>* vaOnRaw = nullptr;
    std::atomic<float>* wtOnRaw = nullptr;
    std::atomic<float>* wtMorphRaw = nullptr;
    std::atomic<float>* wtWarpRaw = nullptr;
    int cachedWave = -1;
    int cachedMode = -1;
    int cachedOscType = -1;
    int cachedWtMorph = -1;
    int cachedWtWarp = -1;
    int cachedChordVersion = -1;
    bool cachedSync = false;
    bool cachedVaOn = true;
    bool cachedWtOn = false;
    bool cachedValid = false;
    juce::String cachedWtName;
};
