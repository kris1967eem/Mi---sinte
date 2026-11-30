#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include "DiffraktParams.h"

struct FilterDisplayState
{
    std::atomic<float> cutoff { 20000.0f };
    std::atomic<float> reso { 0.1f };
    std::atomic<int> writes { 0 };
    std::atomic<float> sampleRate { 44100.0f };
};

class FilterResponseDisplay : public juce::Component, private juce::Timer
{
public:
    using DisplayMatrix = std::array<std::array<FilterDisplayState, diffrakt::kNumOscKinds>, diffrakt::kNumLayers>;

    FilterResponseDisplay (juce::AudioProcessorValueTreeState& state, DisplayMatrix& sharedMatrix)
        : apvts (state), displays (sharedMatrix)
    {
        setActiveUnit (0, 0);
        startTimerHz (30);
    }

    void setActiveUnit (int layer, int osc)
    {
        const int l = juce::jlimit (0, diffrakt::kNumLayers - 1, layer);
        const int o = juce::jlimit (0, diffrakt::kNumOscKinds - 1, osc);
        setCustomPrefix (diffrakt::unitPrefix (l, o), displays[(size_t) l][(size_t) o]);
    }

    void setCustomPrefix (const juce::String& prefix, FilterDisplayState& stateRef)
    {
        activeDisplay = &stateRef;
        typeRaw   = apvts.getRawParameterValue (prefix + "ftype");
        cutoffRaw = apvts.getRawParameterValue (prefix + "cutoff");
        resoRaw   = apvts.getRawParameterValue (prefix + "resonance");

        if (cutoffRaw != nullptr)
            smoothLogCutoff = std::log (juce::jlimit (20.0, 20000.0, (double) cutoffRaw->load()));
        if (resoRaw != nullptr)
            smoothReso = (double) resoRaw->load();

        drawnLogCutoff = -1000.0;
        drawnReso = -1.0;
        drawnType = -1;
        lastWrites = activeDisplay->writes.load (std::memory_order_relaxed);
        idleTicks = 1000;
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);

        g.setColour (juce::Colour (0xff0f1119));
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (juce::Colour (0xff2e3447));
        g.drawRoundedRectangle (bounds, 6.0f, 1.2f);

        if (typeRaw == nullptr || cutoffRaw == nullptr || resoRaw == nullptr || activeDisplay == nullptr)
            return;

        const auto area = bounds.reduced (12.0f, 14.0f);
        const int type = (int) typeRaw->load();
        const double fs = (double) activeDisplay->sampleRate.load();
        const double fc = std::exp (smoothLogCutoff);
        const double k = 1.0 / (0.5 * std::pow (40.0, smoothReso));

        constexpr double dbMin = -40.0;
        constexpr double dbMax = 30.0;

        auto dbToY = [&] (double db)
        {
            const double t = (juce::jlimit (dbMin, dbMax, db) - dbMin) / (dbMax - dbMin);
            return (float) ((double) area.getBottom() - t * (double) area.getHeight());
        };

        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawHorizontalLine ((int) dbToY (0.0), area.getX(), area.getRight());

        juce::Path p;
        const int steps = juce::jmax (16, (int) area.getWidth());
        for (int i = 0; i <= steps; ++i)
        {
            const double t = (double) i / (double) steps;
            const double f = 20.0 * std::pow (1000.0, t);

            const float x = area.getX() + area.getWidth() * (float) t;
            const float y = dbToY (responseDb (type, f, fc, k, fs));

            if (i == 0) p.startNewSubPath (x, y);
            else        p.lineTo (x, y);
        }

        const juce::PathStrokeType glow (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        const juce::PathStrokeType line (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        g.setColour (juce::Colours::white.withAlpha (0.18f));
        g.strokePath (p, glow);
        g.setColour (juce::Colours::white.withAlpha (0.95f));
        g.strokePath (p, line);
    }

private:
    static double responseDb (int type, double f, double fc, double k, double fs)
    {
        const double pi = juce::MathConstants<double>::pi;
        const double wc = std::tan (pi * juce::jmin (fc, 0.45 * fs) / fs);
        const double wf = std::tan (pi * juce::jmin (f, 0.49 * fs) / fs);
        const double x = wf / wc;

        const std::complex<double> s (0.0, x);
        const std::complex<double> den = s * s + k * s + 1.0;

        std::complex<double> num;
        switch (type)
        {
            case 0:  num = 1.0; break;
            case 1:  num = s * s; break;
            case 2:  num = k * s; break;
            default: num = s * s + 1.0; break;
        }

        const double mag = std::abs (num / den);
        return 20.0 * std::log10 (juce::jmax (mag, 1.0e-6));
    }

    void timerCallback() override
    {
        if (typeRaw == nullptr || cutoffRaw == nullptr || resoRaw == nullptr || activeDisplay == nullptr)
            return;

        const int w = activeDisplay->writes.load (std::memory_order_relaxed);
        if (w != lastWrites)
        {
            lastWrites = w;
            idleTicks = 0;
        }
        else if (idleTicks < 1000)
        {
            ++idleTicks;
        }
        const bool active = idleTicks < 4;

        const double targetCutoff = active ? (double) activeDisplay->cutoff.load (std::memory_order_relaxed)
                                           : (double) cutoffRaw->load();
        const double targetReso = active ? (double) activeDisplay->reso.load (std::memory_order_relaxed)
                                         : (double) resoRaw->load();

        const double targetLog = std::log (juce::jlimit (20.0, 20000.0, targetCutoff));
        smoothLogCutoff += (targetLog - smoothLogCutoff) * 0.4;
        smoothReso += (juce::jlimit (0.0, 1.0, targetReso) - smoothReso) * 0.4;

        const int type = (int) typeRaw->load();

        if (std::abs (smoothLogCutoff - drawnLogCutoff) > 0.002
            || std::abs (smoothReso - drawnReso) > 0.002
            || type != drawnType)
        {
            drawnLogCutoff = smoothLogCutoff;
            drawnReso = smoothReso;
            drawnType = type;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    DisplayMatrix& displays;
    FilterDisplayState* activeDisplay = nullptr;

    std::atomic<float>* typeRaw = nullptr;
    std::atomic<float>* cutoffRaw = nullptr;
    std::atomic<float>* resoRaw = nullptr;

    double smoothLogCutoff = 0.0;
    double smoothReso = 0.0;
    double drawnLogCutoff = -1000.0;
    double drawnReso = -1.0;
    int drawnType = -1;
    int lastWrites = 0;
    int idleTicks = 1000;
};
