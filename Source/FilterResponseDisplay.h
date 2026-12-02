#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include "DiffraktParams.h"
#include "CreativeFilter.h"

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
        const int steps = juce::jmax (32, (int) area.getWidth());
        for (int i = 0; i <= steps; ++i)
        {
            const double t = (double) i / (double) steps;
            const double f = 20.0 * std::pow (1000.0, t);

            const float x = area.getX() + area.getWidth() * (float) t;
            const float y = dbToY (responseDb (type, f, fc, smoothReso, fs));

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
    static std::complex<double> svfH (int svfType, double f, double fc, double k, double fs)
    {
        const double pi = juce::MathConstants<double>::pi;
        const double wc = std::tan (pi * juce::jmin (fc, 0.45 * fs) / fs);
        const double wf = std::tan (pi * juce::jmin (f, 0.49 * fs) / fs);
        const double x = wf / wc;

        const std::complex<double> s (0.0, x);
        const std::complex<double> den = s * s + k * s + 1.0;

        std::complex<double> num;
        switch (svfType)
        {
            case 0:  num = 1.0; break;
            case 1:  num = s * s; break;
            case 2:  num = k * s; break;
            case 3:  num = s * s + 1.0; break;
            default: num = s * s - k * s + 1.0; break;
        }
        return num / den;
    }

    static double responseDb (int type, double f, double fc, double reso, double fs)
    {
        const double k = 1.0 / (0.5 * std::pow (40.0, reso));
        const double pi = juce::MathConstants<double>::pi;

        switch (type)
        {
            case CreativeFilter::LP12:
            case CreativeFilter::HP12:
            case CreativeFilter::BP12:
            case CreativeFilter::Notch:
                return 20.0 * std::log10 (juce::jmax (std::abs (svfH (type, f, fc, k, fs)), 1.0e-6));

            case CreativeFilter::LP24:
            {
                const auto h1 = svfH (0, f, fc, k, fs);
                const auto h2 = svfH (0, f, fc, std::max (0.6, std::sqrt (k)), fs);
                return 20.0 * std::log10 (juce::jmax (std::abs (h1 * h2), 1.0e-6));
            }

            case CreativeFilter::HP24:
            {
                const auto h1 = svfH (1, f, fc, k, fs);
                const auto h2 = svfH (1, f, fc, std::max (0.6, std::sqrt (k)), fs);
                return 20.0 * std::log10 (juce::jmax (std::abs (h1 * h2), 1.0e-6));
            }

            case CreativeFilter::Acid:
            {
                const double kAcid = 1.0 / (0.6 + reso * 14.0);
                const auto h1 = svfH (0, f, fc, 1.2, fs);
                const auto h2 = svfH (0, f, fc, kAcid, fs);
                return 20.0 * std::log10 (juce::jmax (std::abs (h1 * h2) * (1.0 + 0.5 * reso), 1.0e-6));
            }

            case CreativeFilter::CombPlus:
            case CreativeFilter::CombMinus:
            {
                const double D = std::clamp (fs / std::max (fc, 20.0), 2.0, 4090.0);
                const double fb = (type == CreativeFilter::CombPlus ? 1.0 : -1.0) * (0.12 + 0.85 * reso);
                const double w = 2.0 * pi * f / fs;
                const std::complex<double> zD (std::cos (-w * D), std::sin (-w * D));
                const std::complex<double> H = 0.55 * (1.0 / (1.0 - fb * zD));
                return 20.0 * std::log10 (juce::jmax (std::abs (H), 1.0e-6));
            }

            case CreativeFilter::Formant:
            {
                const double norm = std::clamp (std::log (fc / 20.0) / 6.907755278982137, 0.0, 1.0);
                static constexpr double f1Tbl[5] = { 300.0, 450.0, 730.0, 530.0, 270.0 };
                static constexpr double f2Tbl[5] = { 870.0, 800.0, 1090.0, 1840.0, 2290.0 };
                static constexpr double f3Tbl[5] = { 2240.0, 2830.0, 2440.0, 2480.0, 3010.0 };
                const double sc = norm * 4.0;
                const int idx = std::min (3, (int) sc);
                const double t = sc - (double) idx;
                const double f1 = f1Tbl[idx] + (f1Tbl[idx + 1] - f1Tbl[idx]) * t;
                const double f2 = f2Tbl[idx] + (f2Tbl[idx + 1] - f2Tbl[idx]) * t;
                const double f3 = f3Tbl[idx] + (f3Tbl[idx + 1] - f3Tbl[idx]) * t;
                const double q = 1.0 / (3.2 + reso * 12.0);
                const double dry = 0.12 * (1.0 - 0.6 * reso);
                const auto H = 0.55 * (std::complex<double> (dry, 0.0)
                               + 0.90 * svfH (2, f, f1, q, fs)
                               + 0.75 * svfH (2, f, f2, q, fs)
                               + 0.45 * svfH (2, f, f3, q * 1.2, fs));
                return 20.0 * std::log10 (juce::jmax (std::abs (H), 1.0e-6));
            }

            case CreativeFilter::Phaser:
            {
                const double g = std::tan (pi * juce::jmin (fc, 0.45 * fs) / fs);
                const double wf = std::tan (pi * juce::jmin (f, 0.49 * fs) / fs);
                const std::complex<double> s (0.0, wf / std::max (g, 1.0e-6));
                const std::complex<double> ap1 = (1.0 - s) / (1.0 + s);
                const auto ap6 = std::pow (ap1, 6);
                const double fb = reso * 0.86;
                const auto H = 0.55 * (1.0 + ap6) / (1.0 + fb * ap6);
                return 20.0 * std::log10 (juce::jmax (std::abs (H), 1.0e-6));
            }

            case CreativeFilter::AllPass:
            {
                // Muestra la rotacion de fase dispersiva alrededor de fc (magnitud real = 0 dB)
                const double kAp = 1.0 / (0.6 + reso * 6.0);
                const auto h1 = svfH (4, f, fc, kAp, fs);
                const auto h2 = svfH (4, f, std::min (fc * 1.25, 0.45 * fs), kAp, fs);
                const double phaseRad = std::arg (h1 * h2);
                return 10.0 * std::sin (phaseRad);
            }

            case CreativeFilter::Flanger:
            {
                const double norm = std::clamp (std::log (fc / 20.0) / 6.907755278982137, 0.0, 1.0);
                const double ms = 12.0 * std::pow (0.15 / 12.0, norm);
                const double D = std::clamp (ms * 0.001 * fs, 2.0, 4090.0);
                const double fb = 0.15 + 0.80 * reso;
                const double w = 2.0 * pi * f / fs;
                const std::complex<double> zD (std::cos (-w * D), std::sin (-w * D));
                const auto H = 0.58 * (1.0 + zD) / (1.0 - fb * zD);
                return 20.0 * std::log10 (juce::jmax (std::abs (H), 1.0e-6));
            }

            case CreativeFilter::DjFilter:
            {
                const double norm = std::clamp (std::log (fc / 20.0) / 6.907755278982137, 0.0, 1.0);
                if (norm < 0.48)
                {
                    const double fcDj = 20.0 * std::pow (1000.0, norm / 0.48);
                    return 20.0 * std::log10 (juce::jmax (std::abs (svfH (0, f, fcDj, k, fs)), 1.0e-6));
                }
                if (norm > 0.52)
                {
                    const double fcDj = 20.0 * std::pow (1000.0, (norm - 0.52) / 0.48);
                    return 20.0 * std::log10 (juce::jmax (std::abs (svfH (1, f, fcDj, k, fs)), 1.0e-6));
                }
                return 0.0;
            }

            case CreativeFilter::DualNotch:
            {
                const double kDn = 1.0 / (0.7 + reso * 8.0);
                const auto h1 = svfH (3, f, std::max (20.0, fc * 0.65), kDn, fs);
                const auto h2 = svfH (3, f, std::min (0.45 * fs, fc * 1.55), kDn, fs);
                return 20.0 * std::log10 (juce::jmax (std::abs (h1 * h2), 1.0e-6));
            }

            case CreativeFilter::Modal:
            {
                const double qm = 1.0 / (4.0 + reso * 42.0);
                const double dry = 0.25 * (1.0 - 0.85 * reso);
                const auto H = 0.60 * (std::complex<double> (dry, 0.0)
                               + 0.70 * svfH (2, f, fc, qm, fs)
                               + 0.50 * svfH (2, f, std::min (0.45 * fs, fc * 1.5), qm, fs)
                               + 0.35 * svfH (2, f, std::min (0.45 * fs, fc * 2.0), qm * 1.2, fs));
                return 20.0 * std::log10 (juce::jmax (std::abs (H), 1.0e-6));
            }

            case CreativeFilter::LoFiSH:
            default:
                return 20.0 * std::log10 (juce::jmax (std::abs (svfH (0, f, fc, k, fs)), 1.0e-6));
        }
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
