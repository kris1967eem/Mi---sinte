#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <memory>

#include "FxKnob.h"
#include "ReverbParameters.h"

// ============================================================================
//  ReverbEditorComponent
//  Interfaz de la Reverb (pestana EFFECTS): interruptor ON, selector de algoritmo (una lista desplegable: es un
//  selector del propio efecto, distinto del arrastre de fichas que reordena la cadena) y los controles generales
//  fijos arriba: PRE-DELAY, DECAY, DAMPING, DIFFUSION, WIDTH, MIX y OUTPUT.
//  Debajo, un panel contextual segun el algoritmo (creados una sola vez; solo cambia setVisible):
//    Gate     -> THRESHOLD, HOLD, RELEASE
//    Shimmer  -> SIZE, PITCH, CUTOFF, RESO
//    Clouds   -> seccion GRAIN (SIZE, DISTANCE, PITCH, POSITION, STRETCH, SCATTER, TAIL, FREEZE) y seccion FILTER
//                (tipo, CUTOFF, RESO, DRIVE). En Clouds se oculta DAMPING (el tono lo da el filtro).
//    resto    -> usan solo los controles generales
//  Los valores de los knobs se muestran de 0 a 100 (bipolares de -100 a 100; semitonos y dB en enteros).
//  Todo va enlazado al APVTS (automatizable). Espacio de diseno de 1000 x 330. Solo cabecera.
// ============================================================================
namespace ReverbUI
{
    inline const juce::Colour kGreen  { 0xff8be04e };
    inline const juce::Colour kCyan   { 0xff3fd0d4 };
    inline const juce::Colour kAmber  { 0xffe9b44c };
    inline const juce::Colour kPink   { 0xffe0679f };
    inline const juce::Colour kOrange { 0xfff08a5d };

    inline const char* getDescription (ReverbAlgo a) noexcept
    {
        switch (a)
        {
            case ReverbAlgo::Room:      return "Small space dominated by early reflections. Bright and tight.";
            case ReverbAlgo::Hall:      return "Concert hall: dense, wide tail with slow modulation.";
            case ReverbAlgo::Chamber:   return "Warm, dense chamber with a smooth decay.";
            case ReverbAlgo::Plate:     return "Bright, dense metal plate (Dattorro-style tank), no early reflections.";
            case ReverbAlgo::Spring:    return "Dispersive spring model: the classic drip and boing.";
            case ReverbAlgo::Ambience:  return "Very short, dense reflections to place a sound in a space.";
            case ReverbAlgo::Cathedral: return "Huge space: widely spaced reflections and a very long, dark tail.";
            case ReverbAlgo::Gate:      return "Dense room tail cut by a gate (Threshold, Hold, Release).";
            case ReverbAlgo::Shimmer:   return "Pitch shifter inside the reverb feedback loop, with a resonant filter.";
            case ReverbAlgo::Reverse:   return "Reverse swell that rises and cuts off. DECAY sets its length (0.2 to 3 s).";
            case ReverbAlgo::Clouds:    return "Granular reverb: a cloud of grains from a live buffer, filtered, feeding a huge tail.";
        }
        return "";
    }

    inline juce::Colour getAccent (ReverbAlgo a) noexcept
    {
        switch (a)
        {
            case ReverbAlgo::Gate:      return kOrange;
            case ReverbAlgo::Shimmer:   return kPink;
            case ReverbAlgo::Clouds:    return kCyan;
            default:                    return kGreen;
        }
    }

    class Panel : public juce::Component
    {
    public:
        static constexpr int kDesignW = 1000;
        static constexpr int kDesignH = 124;
        static constexpr int kKnobW = 80;
        static constexpr int kDialH = 96;

    protected:
        float scale() const noexcept { return (float) getWidth() / (float) kDesignW; }
    };

    class GatePanel final : public Panel
    {
    public:
        explicit GatePanel (juce::AudioProcessorValueTreeState& apvts)
        {
            using namespace FxUI;
            threshold.setup (*this, apvts, "THRESHOLD", ReverbParams::kGateThreshold, kOrange, Display::Unipolar);
            hold     .setup (*this, apvts, "HOLD",      ReverbParams::kGateHold,      kOrange, Display::Unipolar);
            release  .setup (*this, apvts, "RELEASE",   ReverbParams::kGateRelease,   kOrange, Display::Unipolar);
        }

        void resized() override
        {
            const float s = scale();
            threshold.place (15,  0, 90, kDialH, s);
            hold     .place (115, 0, kKnobW, kDialH, s);
            release  .place (205, 0, kKnobW, kDialH, s);
        }

    private:
        FxUI::Knob threshold, hold, release;
    };

    class ShimmerPanel final : public Panel
    {
    public:
        explicit ShimmerPanel (juce::AudioProcessorValueTreeState& apvts)
        {
            using namespace FxUI;
            size  .setup (*this, apvts, "SIZE",   ReverbParams::kShimSize,   kPink, Display::Unipolar);
            pitch .setup (*this, apvts, "PITCH",  ReverbParams::kShimPitch,  kPink, Display::Integer);
            cutoff.setup (*this, apvts, "CUTOFF", ReverbParams::kShimCutoff, kPink, Display::Unipolar);
            reso  .setup (*this, apvts, "RESO",   ReverbParams::kShimReso,   kPink, Display::Unipolar);
        }

        void resized() override
        {
            const float s = scale();
            size  .place (20,  0, kKnobW, kDialH, s);
            pitch .place (110, 0, kKnobW, kDialH, s);
            cutoff.place (200, 0, kKnobW, kDialH, s);
            reso  .place (290, 0, kKnobW, kDialH, s);
        }

    private:
        FxUI::Knob size, pitch, cutoff, reso;
    };

    // Reverb granular: dos secciones en una sola fila (GRAIN y FILTER), con knobs de 76 px en vez de 80
    class CloudsPanel final : public Panel
    {
    public:
        static constexpr int kDesignH = 150;      // mas alto que los demas: lleva los titulos de seccion dentro
        static constexpr int kW = 76;             // ancho de los knobs de esta pagina
        static constexpr int kStep = 80;
        static constexpr int kGrainX = 20;
        static constexpr int kFilterX = 700;

        explicit CloudsPanel (juce::AudioProcessorValueTreeState& apvts)
        {
            using namespace FxUI;
            size    .setup (*this, apvts, "SIZE",     ReverbParams::kGrainSize,    kCyan, Display::Unipolar);
            distance.setup (*this, apvts, "DISTANCE", ReverbParams::kGrainDist,    kCyan, Display::Unipolar);
            pitch   .setup (*this, apvts, "PITCH",    ReverbParams::kGrainPitch,   kCyan, Display::Integer);
            position.setup (*this, apvts, "POSITION", ReverbParams::kGrainPos,     kCyan, Display::Unipolar);
            stretch .setup (*this, apvts, "STRETCH",  ReverbParams::kGrainStretch, kCyan, Display::Unipolar);
            scatter .setup (*this, apvts, "SCATTER",  ReverbParams::kGrainScatter, kCyan, Display::Unipolar);
            tail    .setup (*this, apvts, "TAIL",     ReverbParams::kGrainTail,    kCyan, Display::Unipolar);

            cutoff.setup (*this, apvts, "CUTOFF", ReverbParams::kGFiltCutoff, kCyan, Display::Unipolar);
            reso  .setup (*this, apvts, "RESO",   ReverbParams::kGFiltReso,   kCyan, Display::Unipolar);
            drive .setup (*this, apvts, "DRIVE",  ReverbParams::kGFiltSat,    kCyan, Display::Unipolar);

            freezeBtn.setButtonText ("FREEZE");
            freezeBtn.setClickingTogglesState (true);
            freezeBtn.setColour (juce::TextButton::buttonOnColourId, kCyan);
            freezeBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff08181a));
            addAndMakeVisible (freezeBtn);
            freezeA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, ReverbParams::kGrainFreeze, freezeBtn);

            if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (ReverbParams::kGFiltType)))
                typeBox.addItemList (choice->choices, 1);
            addAndMakeVisible (typeBox);
            typeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, ReverbParams::kGFiltType, typeBox);
        }

        void paint (juce::Graphics& g) override
        {
            const float s = scale();
            auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

            g.setColour (juce::Colours::white.withAlpha (0.65f));
            g.setFont (juce::Font (juce::FontOptions (12.5f * s, juce::Font::bold)));
            g.drawText ("GRAIN", S (kGrainX), S (4), S (120), S (18), juce::Justification::left);
            g.drawText ("FILTER", S (kFilterX), S (4), S (60), S (18), juce::Justification::left);

            g.setColour (juce::Colours::white.withAlpha (0.10f));
            g.drawVerticalLine (S (kFilterX - 16), (float) S (8), (float) S (kDesignH - 8));
        }

        void resized() override
        {
            const float s = scale();
            auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

            const int y = 26;                 // la etiqueta de los knobs cae a la misma altura que en las demas paginas
            FxUI::Knob* grain[] = { &size, &distance, &pitch, &position, &stretch, &scatter, &tail };
            for (int i = 0; i < 7; ++i)
                grain[i]->place (kGrainX + i * kStep, y, kW, kDialH, s);

            freezeBtn.setBounds (S (kGrainX + 7 * kStep + 16), S (y + 50), S (68), S (36));

            typeBox.setBounds (S (kFilterX + 60), S (3), S (150), S (22));
            cutoff.place (kFilterX,                y, kW, kDialH, s);
            reso  .place (kFilterX + kStep,        y, kW, kDialH, s);
            drive .place (kFilterX + 2 * kStep,    y, kW, kDialH, s);
        }

    private:
        FxUI::Knob size, distance, pitch, position, stretch, scatter, tail, cutoff, reso, drive;
        juce::TextButton freezeBtn;
        juce::ComboBox typeBox;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> freezeA;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> typeA;
    };
}

// ============================================================================
class ReverbEditorComponent final : public juce::Component, private juce::Timer
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 330;

    explicit ReverbEditorComponent (juce::AudioProcessorValueTreeState& apvts)
        : gatePanel (apvts), shimmerPanel (apvts), cloudsPanel (apvts)
    {
        using namespace FxUI;
        using namespace ReverbUI;

        rawAlgo = apvts.getRawParameterValue (ReverbParams::kAlgo);

        onBtn.setButtonText ("ON");
        onBtn.setClickingTogglesState (true);
        onBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        onBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (onBtn);
        onA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, ReverbParams::kOn, onBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (ReverbParams::kAlgo)))
            algoBox.addItemList (choice->choices, 1);
        addAndMakeVisible (algoBox);
        algoA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, ReverbParams::kAlgo, algoBox);

        preDelay .setup (*this, apvts, "PRE-DELAY", ReverbParams::kPreDelay,  kGreen, Display::Unipolar);
        decay    .setup (*this, apvts, "DECAY",     ReverbParams::kDecay,     kGreen, Display::Unipolar);
        damping  .setup (*this, apvts, "DAMPING",   ReverbParams::kDamping,   kGreen, Display::Unipolar);
        diffusion.setup (*this, apvts, "DIFFUSION", ReverbParams::kDiffusion, kGreen, Display::Unipolar);
        width    .setup (*this, apvts, "WIDTH",     ReverbParams::kWidth,     kGreen, Display::Unipolar);
        mix      .setup (*this, apvts, "MIX",       ReverbParams::kMix,       kAmber, Display::Unipolar);
        output   .setup (*this, apvts, "OUTPUT",    ReverbParams::kOutput,    kAmber, Display::Integer);

        descriptionLabel.setJustificationType (juce::Justification::centredLeft);
        descriptionLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.45f));
        addAndMakeVisible (descriptionLabel);

        generalLabel.setText ("This algorithm uses the general controls above.", juce::dontSendNotification);
        generalLabel.setJustificationType (juce::Justification::centredLeft);
        generalLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.4f));
        addChildComponent (generalLabel);

        panels = { &gatePanel, &shimmerPanel, &cloudsPanel };
        for (auto* p : panels)
            addChildComponent (*p);
    }

    ~ReverbEditorComponent() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        const juce::Colour title = juce::Colours::white.withAlpha (0.65f);

        g.setColour (title);
        g.setFont (juce::Font (juce::FontOptions (12.5f * s, juce::Font::bold)));
        g.drawText ("REVERB", S (20), S (9), S (60), S (18), juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawHorizontalLine (S (176), 0.0f, (float) getWidth());

        if (cachedAlgo != (int) ReverbAlgo::Clouds)     // Clouds dibuja GRAIN y FILTER dentro de su panel
        {
            const juce::String name = juce::String (ReverbParams::getAlgoNames()[cachedAlgo < 0 ? 0 : cachedAlgo]).toUpperCase();
            g.setColour (title);
            g.drawText (name + " SETTINGS", S (20), S (182), S (300), S (18), juce::Justification::left);
        }
    }

    void resized() override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        onBtn.setBounds (S (88), S (4), S (56), S (26));
        algoBox.setBounds (S (160), S (4), S (170), S (26));

        descriptionLabel.setFont (juce::Font (juce::FontOptions (11.5f * s)));
        descriptionLabel.setBounds (S (346), S (6), S (634), S (24));

        layoutGeneral (s);

        generalLabel.setFont (juce::Font (juce::FontOptions (13.0f * s)));
        generalLabel.setBounds (S (20), S (230), S (600), S (24));

        for (auto* p : panels)
            p->setBounds (0, S (204), S (kDesignW), S (ReverbUI::Panel::kDesignH));

        cloudsPanel.setBounds (0, S (178), S (kDesignW), S (ReverbUI::CloudsPanel::kDesignH));
    }

    void visibilityChanged() override
    {
        if (isVisible())
        {
            cachedAlgo = -1;
            timerCallback();
            startTimerHz (15);
        }
        else
        {
            stopTimer();
        }
    }

private:
    void layoutGeneral (float s)
    {
        const bool clouds = cachedAlgo == (int) ReverbAlgo::Clouds;

        preDelay.place (20,  44, 80, 96, s);
        decay   .place (110, 44, 80, 96, s);
        if (clouds)
        {
            diffusion.place (200, 44, 80, 96, s);
            width    .place (290, 44, 80, 96, s);
        }
        else
        {
            damping  .place (200, 44, 80, 96, s);
            diffusion.place (290, 44, 80, 96, s);
            width    .place (380, 44, 80, 96, s);
        }
        mix   .place (520, 44, 80, 96, s);
        output.place (610, 44, 80, 96, s);
    }

    void timerCallback() override
    {
        if (! isShowing())
            return;

        const int algo = juce::jlimit (0, kNumReverbAlgos - 1, (int) rawAlgo->load());
        if (algo == cachedAlgo)
            return;

        cachedAlgo = algo;
        const auto a = (ReverbAlgo) algo;

        gatePanel.setVisible (a == ReverbAlgo::Gate);
        shimmerPanel.setVisible (a == ReverbAlgo::Shimmer);
        cloudsPanel.setVisible (a == ReverbAlgo::Clouds);
        generalLabel.setVisible (a != ReverbAlgo::Gate && a != ReverbAlgo::Shimmer && a != ReverbAlgo::Clouds);

        // En Clouds no hay DAMPING (el tono lo da el filtro): los knobs generales se recolocan sin hueco
        damping.setShown (a != ReverbAlgo::Clouds);
        layoutGeneral ((float) getWidth() / (float) kDesignW);
        descriptionLabel.setText (ReverbUI::getDescription (a), juce::dontSendNotification);
        repaint();
    }

    FxUI::Knob preDelay, decay, damping, diffusion, width, mix, output;
    juce::TextButton onBtn;
    juce::ComboBox algoBox;
    juce::Label descriptionLabel, generalLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> algoA;

    ReverbUI::GatePanel gatePanel;
    ReverbUI::ShimmerPanel shimmerPanel;
    ReverbUI::CloudsPanel cloudsPanel;
    std::array<juce::Component*, 3> panels {};

    std::atomic<float>* rawAlgo = nullptr;
    int cachedAlgo = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReverbEditorComponent)
};
