#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>

#include "CompressorDsp.h"
#include "CompressorParameters.h"
#include "FxKnob.h"

// ============================================================================
//  CompressorEditorComponent
//  Interfaz del Compressor (pestana EFFECTS):
//    - Cabecera: ON, MODE, AUTO REL, AUTO GAIN y descripcion del algoritmo.
//    - Fila superior: THRESH, RATIO, ATTACK, RELEASE, KNEE, MIX, MAKEUP.
//    - Fila inferior: curva de transferencia + medidor en vivo de GR +
//      DETECTOR, SC HPF, LINK, WARMTH y CLIP.
//  Espacio de diseno de 1000 x 330. Solo cabecera.
// ============================================================================
namespace CompressorUI
{
    inline const juce::Colour kAmber  { 0xffe9b44c };
    inline const juce::Colour kCyan   { 0xff3fd0d4 };
    inline const juce::Colour kOrange { 0xfff08a5d };

    inline const char* getDescription (CompressorMode m) noexcept
    {
        switch (m)
        {
            case CompressorMode::CleanVCA: return "Precision modern VCA compressor with clean transient control.";
            case CompressorMode::Opto:     return "Optical tube leveling with smooth dual-stage program release & warmth.";
            case CompressorMode::FET:      return "Fast-attack aggressive FET punch with class-A harmonic bite.";
            case CompressorMode::Limiter:  return "Zero-latency brickwall peak limiter with soft -0.1 dBFS safety ceiling.";
            case CompressorMode::Upward:   return "Upward & downward dynamics: lifts quiet tails and glues peaks.";
            case CompressorMode::Glue:     return "Analog console bus glue with adaptive release for cohesive mixes.";
        }
        return "";
    }

    inline void setEnabledDimmed (juce::Component& c, bool enabled)
    {
        c.setEnabled (enabled);
        c.setAlpha (enabled ? 1.0f : 0.4f);
    }

    // Visor en tiempo real: curva de transferencia estatica/dinamica + medidor vertical de GR
    class CompressorDisplay final : public juce::Component
    {
    public:
        CompressorDisplay (const CompressorParams::RawParams& rawParams,
                           const std::atomic<float>* grPtr,
                           const std::atomic<float>* inPtr)
            : raw (rawParams), grDbPtr (grPtr), inDbPtr (inPtr)
        {
            setInterceptsMouseClicks (false, false);
        }

        void tick()
        {
            cached = raw.read();

            const float rawGr = (cached.on && grDbPtr != nullptr) ? grDbPtr->load (std::memory_order_relaxed) : 0.0f;
            const float rawIn = (cached.on && inDbPtr != nullptr) ? inDbPtr->load (std::memory_order_relaxed) : -90.0f;

            // Caida visual suave para lectura comoda a 15 Hz
            if (std::abs (rawGr) >= std::abs (visGrDb))
                visGrDb = rawGr;
            else
                visGrDb *= 0.72f;

            if (rawIn >= visInDb)
                visInDb = rawIn;
            else
                visInDb = visInDb + 0.35f * (rawIn - visInDb);

            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour (juce::Colour (0xff1a1b22));
            g.fillRoundedRectangle (b, 6.0f);
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawRoundedRectangle (b.reduced (0.5f), 6.0f, 1.0f);

            const auto inner = b.reduced (8.0f);
            const float meterW = 46.0f;
            const auto graph = inner.withTrimmedRight (meterW + 10.0f);
            const auto meter = inner.withLeft (graph.getRight() + 10.0f);

            // ---- Curva de Transferencia (-48 .. 0 dB In, -48 .. +12 dB Out) ----
            constexpr float kMinDb = -48.0f;
            constexpr float kMaxIn = 0.0f;
            constexpr float kMaxOut = 12.0f;

            auto xFromDb = [&] (float db)
            {
                const float norm = std::clamp ((db - kMinDb) / (kMaxIn - kMinDb), 0.0f, 1.0f);
                return graph.getX() + norm * graph.getWidth();
            };
            auto yFromDb = [&] (float db)
            {
                const float norm = std::clamp ((db - kMinDb) / (kMaxOut - kMinDb), 0.0f, 1.0f);
                return graph.getBottom() - norm * graph.getHeight();
            };

            // Rejilla (-36, -24, -12, 0 dB)
            g.setColour (juce::Colours::white.withAlpha (0.07f));
            for (float db : { -36.0f, -24.0f, -12.0f, 0.0f })
            {
                const float gx = xFromDb (db);
                const float gy = yFromDb (db);
                g.drawLine (gx, graph.getY(), gx, graph.getBottom(), 1.0f);
                g.drawLine (graph.getX(), gy, graph.getRight(), gy, 1.0f);
            }

            // Linea diagonal 1:1 (referencia sin compresion)
            g.setColour (juce::Colours::white.withAlpha (0.16f));
            g.drawLine (xFromDb (kMinDb), yFromDb (kMinDb), xFromDb (kMaxIn), yFromDb (kMaxIn), 1.0f);

            // Linea vertical de umbral (Threshold)
            const float tx = xFromDb (cached.threshDb);
            g.setColour (kCyan.withAlpha (0.28f));
            g.drawLine (tx, graph.getY(), tx, graph.getBottom(), 1.0f);

            const float autoDb = cached.autoGain
                                     ? comp_dsp::computeAutoMakeupDb (cached.mode, cached.threshDb, cached.ratio, cached.kneeDb)
                                     : 0.0f;
            const float totalMakeup = cached.makeupDb + autoDb;

            constexpr int kPoints = 96;
            juce::Path curve;
            for (int i = 0; i <= kPoints; ++i)
            {
                const float inDb = kMinDb + (static_cast<float> (i) / static_cast<float> (kPoints)) * (kMaxIn - kMinDb);
                const float gr   = comp_dsp::computeTargetGrDb (inDb, cached.mode, cached.threshDb, cached.ratio, cached.kneeDb);
                float outDb = inDb + gr + totalMakeup;
                if (cached.clip || cached.mode == CompressorMode::Limiter)
                    outDb = std::min (outDb, 0.0f);

                const float px = xFromDb (inDb);
                const float py = yFromDb (outDb);
                if (i == 0) curve.startNewSubPath (px, py);
                else        curve.lineTo (px, py);
            }

            g.setColour (kAmber.withAlpha (cached.on ? 0.94f : 0.35f));
            g.strokePath (curve, juce::PathStrokeType (2.0f));

            // Punto operativo en vivo sobre la curva
            if (cached.on && visInDb > kMinDb)
            {
                const float clampedIn = std::clamp (visInDb, kMinDb, kMaxIn);
                const float outLive   = clampedIn + visGrDb + totalMakeup;
                const float dotX = xFromDb (clampedIn);
                const float dotY = yFromDb (outLive);
                g.setColour (kCyan);
                g.fillEllipse (dotX - 3.5f, dotY - 3.5f, 7.0f, 7.0f);
            }

            // ---- Medidor vertical de Gain Reduction ----
            const auto barArea = meter.withTrimmedBottom (16.0f).reduced (8.0f, 2.0f);
            g.setColour (juce::Colour (0xff121318));
            g.fillRoundedRectangle (barArea, 3.0f);
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawRoundedRectangle (barArea, 3.0f, 1.0f);

            const float absGr = std::clamp (std::abs (visGrDb), 0.0f, 24.0f);
            const float normGr = absGr / 24.0f;
            if (normGr > 0.005f)
            {
                const bool isBoost = (visGrDb > 0.05f);
                const float fillH = barArea.getHeight() * normGr;
                const auto fillRect = isBoost
                                          ? barArea.withTop (barArea.getBottom() - fillH)
                                          : barArea.withHeight (fillH);
                g.setColour (isBoost ? kCyan : kOrange);
                g.fillRoundedRectangle (fillRect.reduced (1.5f), 2.0f);
            }

            g.setColour (juce::Colours::white.withAlpha (0.72f));
            g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
            const juce::String grText = (std::abs (visGrDb) < 0.05f)
                                            ? "0.0 dB"
                                            : juce::String (visGrDb, 1) + " dB";
            g.drawText (grText, meter.withTop (meter.getBottom() - 14.0f), juce::Justification::centred);
        }

    private:
        const CompressorParams::RawParams& raw;
        const std::atomic<float>* grDbPtr = nullptr;
        const std::atomic<float>* inDbPtr = nullptr;
        CompressorParams::Settings cached;
        float visGrDb = 0.0f;
        float visInDb = -90.0f;
    };
}

// ============================================================================
class CompressorEditorComponent final : public juce::Component, private juce::Timer
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 330;

    explicit CompressorEditorComponent (juce::AudioProcessorValueTreeState& apvts,
                                        const std::atomic<float>* grPtr = nullptr,
                                        const std::atomic<float>* inPtr = nullptr)
        : raw (apvts), display (raw, grPtr, inPtr)
    {
        using namespace FxUI;
        using namespace CompressorUI;

        rawMode = apvts.getRawParameterValue (CompressorParams::kMode);

        onBtn.setButtonText ("ON");
        onBtn.setClickingTogglesState (true);
        onBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe9843a));
        onBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (onBtn);
        onA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, CompressorParams::kOn, onBtn);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (CompressorParams::kMode)))
            modeBox.addItemList (choice->choices, 1);
        addAndMakeVisible (modeBox);
        modeA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, CompressorParams::kMode, modeBox);

        autoRelBtn.setButtonText ("AUTO REL");
        autoRelBtn.setClickingTogglesState (true);
        autoRelBtn.setColour (juce::TextButton::buttonOnColourId, kAmber);
        autoRelBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (autoRelBtn);
        autoRelA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, CompressorParams::kAutoRel, autoRelBtn);

        autoGainBtn.setButtonText ("AUTO GAIN");
        autoGainBtn.setClickingTogglesState (true);
        autoGainBtn.setColour (juce::TextButton::buttonOnColourId, kCyan);
        autoGainBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff0b181c));
        addAndMakeVisible (autoGainBtn);
        autoGainA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, CompressorParams::kAutoGain, autoGainBtn);

        thresh .setup (*this, apvts, "THRESH",  CompressorParams::kThresh,  kAmber,  Display::Unipolar);
        ratio  .setup (*this, apvts, "RATIO",   CompressorParams::kRatio,   kCyan,   Display::Unipolar);
        attack .setup (*this, apvts, "ATTACK",  CompressorParams::kAttack,  kAmber,  Display::Unipolar);
        release.setup (*this, apvts, "RELEASE", CompressorParams::kRelease, kAmber,  Display::Unipolar);
        knee   .setup (*this, apvts, "KNEE",    CompressorParams::kKnee,    kCyan,   Display::Unipolar);
        mix    .setup (*this, apvts, "MIX",     CompressorParams::kMix,     kAmber,  Display::Unipolar);
        makeup .setup (*this, apvts, "MAKEUP",  CompressorParams::kMakeup,  kOrange, Display::Integer);
        makeup.slider.setDoubleClickReturnValue (true, 0.0);

        detectLabel.setText ("DETECTOR", juce::dontSendNotification);
        detectLabel.setJustificationType (juce::Justification::centredLeft);
        detectLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (detectLabel);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (CompressorParams::kDetect)))
            detectBox.addItemList (choice->choices, 1);
        addAndMakeVisible (detectBox);
        detectA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, CompressorParams::kDetect, detectBox);

        scHpf .setup (*this, apvts, "SC HPF", CompressorParams::kScHpf,  kCyan,   Display::Unipolar);
        link  .setup (*this, apvts, "LINK",   CompressorParams::kLink,   kCyan,   Display::Unipolar);
        warmth.setup (*this, apvts, "WARMTH", CompressorParams::kWarmth, kOrange, Display::Unipolar);

        clipBtn.setButtonText ("CLIP 0dB");
        clipBtn.setClickingTogglesState (true);
        clipBtn.setColour (juce::TextButton::buttonOnColourId, kOrange);
        clipBtn.setColour (juce::TextButton::textColourOnId, juce::Colour (0xff1a1208));
        addAndMakeVisible (clipBtn);
        clipA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, CompressorParams::kClip, clipBtn);

        descriptionLabel.setJustificationType (juce::Justification::centredLeft);
        descriptionLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.45f));
        addAndMakeVisible (descriptionLabel);

        addAndMakeVisible (display);
    }

    ~CompressorEditorComponent() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        const float s = static_cast<float> (getWidth()) / static_cast<float> (kDesignW);
        auto S = [s] (int v) { return juce::roundToInt (static_cast<float> (v) * s); };

        const juce::Colour title = juce::Colours::white.withAlpha (0.65f);

        g.setColour (title);
        g.setFont (juce::Font (juce::FontOptions (12.5f * s, juce::Font::bold)));
        g.drawText ("COMPRESSOR", S (20), S (9), S (92), S (18), juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawHorizontalLine (S (176), 0.0f, static_cast<float> (getWidth()));

        g.setColour (title);
        g.drawText ("TRANSFER & GR", S (20), S (182), S (200), S (18), juce::Justification::left);
        g.drawText ("SIDECHAIN & COLOR", S (390), S (182), S (300), S (18), juce::Justification::left);
    }

    void resized() override
    {
        const float s = static_cast<float> (getWidth()) / static_cast<float> (kDesignW);
        auto S = [s] (int v) { return juce::roundToInt (static_cast<float> (v) * s); };

        onBtn      .setBounds (S (116), S (4), S (48),  S (26));
        modeBox    .setBounds (S (170), S (4), S (132), S (26));
        autoRelBtn .setBounds (S (308), S (4), S (78),  S (26));
        autoGainBtn.setBounds (S (392), S (4), S (84),  S (26));

        descriptionLabel.setFont (juce::Font (juce::FontOptions (11.5f * s)));
        descriptionLabel.setBounds (S (486), S (6), S (494), S (24));

        thresh .place (20,  44, 80, 96, s);
        ratio  .place (110, 44, 80, 96, s);
        attack .place (200, 44, 80, 96, s);
        release.place (290, 44, 80, 96, s);
        knee   .place (380, 44, 80, 96, s);
        mix    .place (520, 44, 80, 96, s);
        makeup .place (610, 44, 80, 96, s);

        display.setBounds (S (20), S (204), S (330), S (118));

        detectLabel.setFont (juce::Font (juce::FontOptions (13.0f * s)));
        detectLabel.setBounds (S (390), S (204), S (122), S (22));
        detectBox  .setBounds (S (390), S (242), S (122), S (26));

        scHpf .place (530, 204, 80, 96, s);
        link  .place (620, 204, 80, 96, s);
        warmth.place (710, 204, 80, 96, s);
        clipBtn.setBounds (S (812), S (242), S (92), S (26));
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

        const int mode = std::clamp (static_cast<int> (rawMode->load (std::memory_order_relaxed)), 0, kNumCompressorModes - 1);
        if (cacheValid && mode == cachedMode)
            return;

        cacheValid = true;
        cachedMode = mode;

        const auto m = static_cast<CompressorMode> (mode);
        const bool isLimiter  = (m == CompressorMode::Limiter);
        const bool customDet  = (m == CompressorMode::CleanVCA || m == CompressorMode::Upward || m == CompressorMode::Glue);
        const bool fixedAutoR = (m == CompressorMode::Opto || m == CompressorMode::Glue);

        ratio.setActive (! isLimiter);
        CompressorUI::setEnabledDimmed (detectBox,   customDet);
        CompressorUI::setEnabledDimmed (detectLabel, customDet);
        CompressorUI::setEnabledDimmed (autoRelBtn,  ! fixedAutoR);
        CompressorUI::setEnabledDimmed (clipBtn,     ! isLimiter);

        descriptionLabel.setText (CompressorUI::getDescription (m), juce::dontSendNotification);
        repaint();
    }

    CompressorParams::RawParams raw;
    CompressorUI::CompressorDisplay display;

    FxUI::Knob thresh, ratio, attack, release, knee, mix, makeup, scHpf, link, warmth;
    juce::TextButton onBtn, autoRelBtn, autoGainBtn, clipBtn;
    juce::ComboBox modeBox, detectBox;
    juce::Label detectLabel, descriptionLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onA, autoRelA, autoGainA, clipA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeA, detectA;

    std::atomic<float>* rawMode = nullptr;
    int cachedMode = -1;
    bool cacheValid = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CompressorEditorComponent)
};