#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "FxKnob.h"
#include "RingModDsp.h"
#include "RingModParameters.h"

// ============================================================================
//  RingModEditorComponent
//  Interfaz del Ring Modulator (pestana EFFECTS):
//    - Cabecera: ON, MODE, SYNC + DIV, KEY TRK y descripcion del algoritmo.
//    - Fila superior: FREQ, RATIO, DEPTH, CHARACTER, STEREO, MIX, OUTPUT.
//    - Fila inferior: osciloscopio en vivo de modulacion (L/R) +
//      CARRIER WAVE, LOW-CUT, HIGH-CUT e INVERT.
//  Espacio de diseno de 1000 x 330. Solo cabecera.
// ============================================================================
namespace RingModUI
{
    inline const juce::Colour kAmber  { 0xffe9b44c };
    inline const juce::Colour kCyan   { 0xff3fd0d4 };
    inline const juce::Colour kOrange { 0xfff08a5d };

    inline const char* getDescription (RingModMode m) noexcept
    {
        switch (m)
        {
            case RingModMode::ClassicRing:  return "Bipolar carrier multiplication. CHAR adds analog drive & saturation.";
            case RingModMode::DiodeRing:    return "4-diode bridge ring modulator. CHAR controls nonlinear diode asymmetry.";
            case RingModMode::AmTremolo:    return "Unipolar AM / tremolo keeping fundamental weight. CHAR shapes pulse curve.";
            case RingModMode::FreqShifter:  return "Hilbert SSB Bode frequency shifter. CHAR adds feedback; INVERT flips +/-Hz.";
            case RingModMode::SelfRing:     return "Zero-oscillator self-modulation (octave grit). CHAR morphs odd/even symmetry.";
            case RingModMode::Wavefolder:   return "West-Coast sine wavefolder with carrier bias. CHAR increases fold stages.";
            case RingModMode::LoFiCrush:    return "Sample-rate decimator (FREQ) & bitcrusher (CHAR) for digital grit.";
            case RingModMode::PitchShifter: return "Dual-tap pitch shifter (RATIO=pitch, FREQ=grain). SYNC=semitones; CHAR=feedback.";
        }
        return "";
    }

    inline void setEnabledDimmed (juce::Component& c, bool enabled)
    {
        c.setEnabled (enabled);
        c.setAlpha (enabled ? 1.0f : 0.4f);
    }

    // Visor en tiempo real de la forma de onda modulada (L y R)
    class RingModDisplay final : public juce::Component
    {
    public:
        explicit RingModDisplay (const RingModParams::RawParams& rawParams)
            : raw (rawParams)
        {
            setInterceptsMouseClicks (false, false);
        }

        void tick()
        {
            const auto cfg = raw.read();
            const float rate = (cfg.mode == RingModMode::PitchShifter)
                                   ? (1.5f * cfg.ratio)
                                   : (cfg.sync ? RingModParams::getSyncedRateHz (cfg.division, 120.0)
                                               : std::clamp (cfg.freqHz * cfg.ratio, 0.2f, 4000.0f));
            // Velocidad visual agradable independiente de si es LFO o audio-rate
            const float visStep = std::clamp (0.015f + 0.03f * std::log10 (1.0f + rate), 0.015f, 0.14f);
            visualPhase = ringmod_dsp::wrap01 (visualPhase + visStep);
            cached = cfg;
            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour (juce::Colour (0xff1a1b22));
            g.fillRoundedRectangle (b, 6.0f);
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawRoundedRectangle (b.reduced (0.5f), 6.0f, 1.0f);

            const auto a = b.reduced (10.0f);
            const float midY = a.getCentreY();

            g.setColour (juce::Colours::white.withAlpha (0.08f));
            g.drawLine (a.getX(), midY, a.getRight(), midY, 1.0f);
            g.drawLine (a.getCentreX(), a.getY(), a.getCentreX(), a.getBottom(), 1.0f);

            const float cycles = std::clamp (1.0f + 1.8f * std::log10 (1.0f + cached.freqHz * 0.05f), 1.0f, 6.0f);

            float pitchVisRatio = std::clamp (cached.ratio, 0.25f, 8.0f);
            if (cached.sync)
                pitchVisRatio = std::exp2 (std::round (12.0f * std::log2 (pitchVisRatio)) / 12.0f);
            pitchVisRatio = std::clamp (std::exp2 (std::log2 (pitchVisRatio) * cached.depth), 0.3f, 4.0f);

            auto drawWave = [&] (float phaseOffset, float stereoSign, juce::Colour col, float strokeW)
            {
                constexpr int kPoints = 140;
                juce::Path path;
                for (int i = 0; i <= kPoints; ++i)
                {
                    const float xNorm = static_cast<float> (i) / static_cast<float> (kPoints);
                    const float testIn = std::sin (ringmod_dsp::kTwoPi * xNorm * 2.0f);
                    const float ph = ringmod_dsp::wrap01 (visualPhase + phaseOffset + xNorm * cycles);
                    const float sh = std::sin (ringmod_dsp::kTwoPi * ph * 1.7f);
                    const float mod = ringmod_dsp::evalCarrier (ph, 0.01f, cached.wave, sh);

                    float yVal = testIn;
                    switch (cached.mode)
                    {
                        case RingModMode::ClassicRing:
                            yVal = testIn * ((1.0f - cached.depth) + cached.depth * mod);
                            break;
                        case RingModMode::DiodeRing:
                            yVal = ringmod_dsp::fastTanh (testIn * ((1.0f - cached.depth) + cached.depth * (mod + 0.35f * cached.character * mod * mod)));
                            break;
                        case RingModMode::AmTremolo:
                            yVal = testIn * ((1.0f - cached.depth) + cached.depth * (0.5f + 0.5f * mod));
                            break;
                        case RingModMode::FreqShifter:
                            yVal = testIn * (1.0f - cached.depth) + cached.depth * std::sin (ringmod_dsp::kTwoPi * (xNorm * (2.0f + (cached.invert ? -0.8f : 0.8f)) + visualPhase + phaseOffset));
                            break;
                        case RingModMode::SelfRing:
                        {
                            const float drv = testIn * (1.0f + 2.5f * cached.character);
                            const float s = ringmod_dsp::fastTanh (drv);
                            yVal = testIn * (1.0f - cached.depth) + cached.depth * (s * ((1.0f - cached.character) * std::abs (s) + cached.character * s));
                            break;
                        }
                        case RingModMode::Wavefolder:
                        {
                            const float fg = 1.0f + 3.5f * cached.depth + 4.5f * cached.character;
                            yVal = testIn * (1.0f - cached.depth) + cached.depth * std::sin (testIn * fg + 0.55f * cached.depth * mod);
                            break;
                        }
                        case RingModMode::LoFiCrush:
                        {
                            const float steps = std::max (4.0f, 24.0f - cycles * 3.0f);
                            const float qx = std::floor (xNorm * steps) / steps;
                            const float rawS = std::sin (ringmod_dsp::kTwoPi * qx * 2.0f);
                            const float bits = std::max (2.0f, 12.0f - cached.character * 9.5f);
                            const float qS = std::round (rawS * bits) / bits;
                            yVal = testIn * (1.0f - cached.depth) + cached.depth * qS;
                            break;
                        }
                        case RingModMode::PitchShifter:
                        {
                            const float detune = 1.0f + stereoSign * 0.12f * cached.spread;
                            const float f1 = 2.0f * pitchVisRatio * detune;
                            const float p1 = std::sin (ringmod_dsp::kTwoPi * (xNorm * f1 + visualPhase + phaseOffset));
                            const float p2 = std::sin (ringmod_dsp::kTwoPi * (xNorm * f1 * pitchVisRatio + visualPhase * 1.3f));
                            yVal = ringmod_dsp::fastTanh (p1 + 0.55f * cached.character * p2);
                            break;
                        }
                    }

                    if (cached.invert && cached.mode != RingModMode::FreqShifter)
                        yVal = -yVal;

                    const float wet = std::clamp (testIn * (1.0f - cached.mix) + yVal * cached.mix, -1.0f, 1.0f);
                    const float px = a.getX() + a.getWidth() * xNorm;
                    const float py = midY - wet * (a.getHeight() * 0.42f);

                    if (i == 0) path.startNewSubPath (px, py);
                    else        path.lineTo (px, py);
                }

                g.setColour (col.withAlpha (cached.on ? 0.92f : 0.35f));
                g.strokePath (path, juce::PathStrokeType (strokeW));
            };

            drawWave (0.5f * cached.spread, -1.0f, kCyan,  1.6f);
            drawWave (0.0f,                 1.0f, kAmber, 2.0f);
        }

    private:
        const RingModParams::RawParams& raw;
        RingModParams::Settings cached;
        float visualPhase = 0.0f;
    };
}

// ============================================================================
class RingModEditorComponent final : public juce::Component, private juce::Timer
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 330;

    explicit RingModEditorComponent (juce::AudioProcessorValueTreeState& apvts)
        : raw (apvts), display (raw)
    {
        using namespace FxUI;
        using namespace RingModUI;

        rawMode     = apvts.getRawParameterValue (RingModParams::kMode);
        rawSync     = apvts.getRawParameterValue (RingModParams::kSync);
        rawKeyTrack = apvts.getRawParameterValue (RingModParams::kKeyTrack);

        onBtn.setButtonText ("ON");
        onBtn.setClickingTogglesState (true);
        onBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        onBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (onBtn);
        onA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, RingModParams::kOn, onBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (RingModParams::kMode)))
            modeBox.addItemList (choice->choices, 1);
        addAndMakeVisible (modeBox);
        modeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, RingModParams::kMode, modeBox);

        syncBtn.setButtonText ("SYNC");
        syncBtn.setClickingTogglesState (true);
        syncBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        syncBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (syncBtn);
        syncA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, RingModParams::kSync, syncBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (RingModParams::kDiv)))
            divBox.addItemList (choice->choices, 1);
        addAndMakeVisible (divBox);
        divA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, RingModParams::kDiv, divBox);

        keyTrackBtn.setButtonText ("KEY TRK");
        keyTrackBtn.setClickingTogglesState (true);
        keyTrackBtn.setColour (juce::TextButton::buttonOnColourId, kCyan);
        keyTrackBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff0b181c));
        addAndMakeVisible (keyTrackBtn);
        keyTrackA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, RingModParams::kKeyTrack, keyTrackBtn);

        freq     .setup (*this, apvts, "FREQ",      RingModParams::kFreq,      kAmber,  Display::Unipolar);
        ratio    .setup (*this, apvts, "RATIO",     RingModParams::kRatio,     kCyan,   Display::Unipolar);
        ratio.slider.setDoubleClickReturnValue (true, 1.0);
        depth    .setup (*this, apvts, "DEPTH",     RingModParams::kDepth,     kAmber,  Display::Unipolar);
        character.setup (*this, apvts, "CHARACTER", RingModParams::kCharacter, kOrange, Display::Unipolar);
        spread   .setup (*this, apvts, "STEREO",    RingModParams::kSpread,    kAmber,  Display::Unipolar);
        mix      .setup (*this, apvts, "MIX",       RingModParams::kMix,       kAmber,  Display::Unipolar);
        output   .setup (*this, apvts, "OUTPUT",    RingModParams::kOutput,    kOrange, Display::Integer);

        waveLabel.setText ("CARRIER WAVE", juce::dontSendNotification);
        waveLabel.setJustificationType (juce::Justification::centredLeft);
        waveLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (waveLabel);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (RingModParams::kWave)))
            waveBox.addItemList (choice->choices, 1);
        addAndMakeVisible (waveBox);
        waveA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, RingModParams::kWave, waveBox);

        lowCut .setup (*this, apvts, "LOW-CUT",  RingModParams::kLowCut,  kCyan, Display::Unipolar);
        highCut.setup (*this, apvts, "HIGH-CUT", RingModParams::kHighCut, kCyan, Display::Unipolar);

        invertBtn.setButtonText ("INVERT");
        invertBtn.setClickingTogglesState (true);
        invertBtn.setColour (juce::TextButton::buttonOnColourId, kAmber);
        invertBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (invertBtn);
        invertA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, RingModParams::kInvert, invertBtn);

        descriptionLabel.setJustificationType (juce::Justification::centredLeft);
        descriptionLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.45f));
        addAndMakeVisible (descriptionLabel);

        addAndMakeVisible (display);
    }

    ~RingModEditorComponent() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        const float s = static_cast<float> (getWidth()) / static_cast<float> (kDesignW);
        auto S = [s] (int v) { return juce::roundToInt (static_cast<float> (v) * s); };

        const juce::Colour title = juce::Colours::white.withAlpha (0.65f);

        g.setColour (title);
        g.setFont (juce::Font (juce::FontOptions (12.5f * s, juce::Font::bold)));
        g.drawText ("RING MOD", S (20), S (9), S (74), S (18), juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawHorizontalLine (S (176), 0.0f, static_cast<float> (getWidth()));

        g.setColour (title);
        g.drawText ("MODULATION SCOPE", S (20), S (182), S (200), S (18), juce::Justification::left);
        g.drawText ("CARRIER & TONE", S (390), S (182), S (300), S (18), juce::Justification::left);
    }

    void resized() override
    {
        const float s = static_cast<float> (getWidth()) / static_cast<float> (kDesignW);
        auto S = [s] (int v) { return juce::roundToInt (static_cast<float> (v) * s); };

        onBtn      .setBounds (S (98),  S (4), S (48),  S (26));
        modeBox    .setBounds (S (152), S (4), S (134), S (26));
        syncBtn    .setBounds (S (292), S (4), S (54),  S (26));
        divBox     .setBounds (S (352), S (4), S (72),  S (26));
        keyTrackBtn.setBounds (S (430), S (4), S (76),  S (26));

        descriptionLabel.setFont (juce::Font (juce::FontOptions (11.5f * s)));
        descriptionLabel.setBounds (S (514), S (6), S (466), S (24));

        freq     .place (20,  44, 80, 96, s);
        ratio    .place (110, 44, 80, 96, s);
        depth    .place (200, 44, 80, 96, s);
        character.place (290, 44, 80, 96, s);
        spread   .place (380, 44, 80, 96, s);
        mix      .place (520, 44, 80, 96, s);
        output   .place (610, 44, 80, 96, s);

        display.setBounds (S (20), S (204), S (330), S (118));

        waveLabel.setFont (juce::Font (juce::FontOptions (13.0f * s)));
        waveLabel.setBounds (S (390), S (204), S (122), S (22));
        waveBox  .setBounds (S (390), S (242), S (122), S (26));

        lowCut .place (530, 204, 80, 96, s);
        highCut.place (620, 204, 80, 96, s);
        invertBtn.setBounds (S (720), S (242), S (92), S (26));
    }

    void visibilityChanged() override
    {
        if (isVisible())
        {
            cacheValid = false;
            timerCallback();
            startTimerHz (15);
        }
        else
        {
            stopTimer();
        }
    }

private:
    void timerCallback() override
    {
        if (! isShowing())
            return;

        display.tick();

        const int  mode = std::clamp (static_cast<int> (rawMode->load (std::memory_order_relaxed)), 0, kNumRingModModes - 1);
        const bool sync = rawSync->load (std::memory_order_relaxed) > 0.5f;
        const bool kt   = rawKeyTrack->load (std::memory_order_relaxed) > 0.5f;

        if (cacheValid && mode == cachedMode && sync == cachedSync && kt == cachedKeyTrack)
            return;

        const bool modeChanged = (! cacheValid) || (mode != cachedMode);

        cacheValid     = true;
        cachedMode     = mode;
        cachedSync     = sync;
        cachedKeyTrack = kt;

        const auto m = static_cast<RingModMode> (mode);
        const bool isPitch     = (m == RingModMode::PitchShifter);
        const bool usesOscFreq = (m != RingModMode::SelfRing);
        const bool usesWave    = (m == RingModMode::ClassicRing || m == RingModMode::DiodeRing
                               || m == RingModMode::AmTremolo   || m == RingModMode::Wavefolder);

        freq.setActive (usesOscFreq && (isPitch ? ! kt : (! sync && ! kt)));
        ratio.setActive (usesOscFreq);
        RingModUI::setEnabledDimmed (syncBtn, usesOscFreq);
        RingModUI::setEnabledDimmed (divBox, (! isPitch) && usesOscFreq && sync);
        RingModUI::setEnabledDimmed (keyTrackBtn, usesOscFreq && (isPitch || ! sync));
        RingModUI::setEnabledDimmed (waveBox, usesWave);
        RingModUI::setEnabledDimmed (waveLabel, usesWave);

        if (modeChanged)
        {
            descriptionLabel.setText (RingModUI::getDescription (m), juce::dontSendNotification);
            repaint();
        }
    }

    RingModParams::RawParams raw;
    RingModUI::RingModDisplay display;

    FxUI::Knob freq, ratio, depth, character, spread, mix, output, lowCut, highCut;
    juce::TextButton onBtn, syncBtn, keyTrackBtn, invertBtn;
    juce::ComboBox modeBox, divBox, waveBox;
    juce::Label waveLabel, descriptionLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA, syncA, keyTrackA, invertA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeA, divA, waveA;

    std::atomic<float>* rawMode     = nullptr;
    std::atomic<float>* rawSync     = nullptr;
    std::atomic<float>* rawKeyTrack = nullptr;

    int cachedMode      = -1;
    bool cachedSync     = false;
    bool cachedKeyTrack = false;
    bool cacheValid     = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RingModEditorComponent)
};
