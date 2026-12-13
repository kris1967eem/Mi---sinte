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
        activePrefix = prefix;
        for (int point = 0; point < 8; ++point)
        {
            const auto suffix = juce::String (point);
            customFreqRaw[(size_t) point] = apvts.getRawParameterValue (prefix + "cf" + suffix + "x");
            customGainRaw[(size_t) point] = apvts.getRawParameterValue (prefix + "cf" + suffix + "g");
            customEnabledRaw[(size_t) point] = apvts.getRawParameterValue (prefix + "cf" + suffix + "on");
        }
        selectedPoint = -1;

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

        if (type == CreativeFilter::Custom)
        {
            juce::Path customPath;
            const int customSteps = juce::jmax (64, (int) area.getWidth());
            for (int i = 0; i <= customSteps; ++i)
            {
                const double xNorm = (double) i / (double) customSteps;
                const double freqHz = 20.0 * std::pow (1000.0, xNorm);
                const double fc = cutoffRaw != nullptr ? juce::jlimit (20.0, 20000.0, (double) cutoffRaw->load()) : 20000.0;
                const double reso = resoRaw != nullptr ? juce::jlimit (0.0, 1.0, (double) resoRaw->load()) : 0.1;
                const double ratio = freqHz / fc;
                double db = -10.0 * std::log10 (1.0 + ratio * ratio * ratio * ratio);
                const double resonanceWidth = 0.18 + 0.18 * (1.0 - reso);
                const double resonancePos = std::log2 (freqHz / fc) / resonanceWidth;
                db += 12.0 * reso * std::exp (-0.5 * resonancePos * resonancePos);
                for (int point = 0; point < 8; ++point)
                {
                    const double px = customFreqRaw[(size_t) point] ? customFreqRaw[(size_t) point]->load() : (double) point / 7.0;
                    const double pg = customGainRaw[(size_t) point] ? customGainRaw[(size_t) point]->load() : 0.0;
                    const bool enabled = customEnabledRaw[(size_t) point] && customEnabledRaw[(size_t) point]->load() > 0.5f;
                    if (enabled)
                    {
                        const double d = (xNorm - px) * 7.0;
                        db += pg * std::exp (-0.5 * d * d / (0.32 * 0.32));
                    }
                }
                const float x = area.getX() + area.getWidth() * (float) xNorm;
                const float y = dbToY (db);
                if (i == 0) customPath.startNewSubPath (x, y); else customPath.lineTo (x, y);
            }
            g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.18f));
            g.strokePath (customPath, juce::PathStrokeType (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (juce::Colour (0xff36d8e6));
            g.strokePath (customPath, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            for (int point = 0; point < 8; ++point)
            {
                const float px = customFreqRaw[(size_t) point] ? customFreqRaw[(size_t) point]->load() : (float) point / 7.0f;
                const float pg = customGainRaw[(size_t) point] ? customGainRaw[(size_t) point]->load() : 0.0f;
                const bool enabled = customEnabledRaw[(size_t) point] && customEnabledRaw[(size_t) point]->load() > 0.5f;
                if (enabled)
                {
                    const float x = area.getX() + area.getWidth() * px;
                    const float y = dbToY (pg);
                    g.setColour (juce::Colour (0xff0f1119)); g.fillEllipse (x - 4.0f, y - 4.0f, 8.0f, 8.0f);
                    g.setColour (juce::Colour (0xff36d8e6)); g.drawEllipse (x - 4.0f, y - 4.0f, 8.0f, 8.0f, 1.5f);
                }
            }
            g.setColour (juce::Colours::white.withAlpha (0.42f));
            g.setFont (8.0f);
            g.drawText ("Doble clic: añadir  ·  Arrastrar: editar  ·  Clic derecho: eliminar",
                        area.toNearestInt().removeFromBottom (11), juce::Justification::centred, false);
            return;
        }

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

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (typeRaw == nullptr || (int) typeRaw->load() != CreativeFilter::Custom)
            return;
        const auto area = getLocalBounds().toFloat().reduced (13.0f, 15.0f);
        float best = 14.0f;
        selectedPoint = -1;
        for (int i = 0; i < 8; ++i)
        {
            if (customFreqRaw[(size_t) i] == nullptr || customGainRaw[(size_t) i] == nullptr
                || customEnabledRaw[(size_t) i] == nullptr || customEnabledRaw[(size_t) i]->load() < 0.5f)
                continue;
            const float x = area.getX() + area.getWidth() * customFreqRaw[(size_t) i]->load();
            const float y = area.getCentreY() - (customGainRaw[(size_t) i]->load() / 36.0f) * area.getHeight();
            const float d = e.position.getDistanceFrom ({ x, y });
            if (d < best) { best = d; selectedPoint = i; }
        }
        if (selectedPoint >= 0 && e.mods.isRightButtonDown())
        {
            setCustomEnabled (selectedPoint, false);
            selectedPoint = -1;
            repaint();
            return;
        }
        if (selectedPoint < 0 && ! e.mods.isRightButtonDown())
        {
            // Single-click on empty space creates a new node; keep dragging to draw it.
            for (int i = 0; i < 8; ++i)
                if (customEnabledRaw[(size_t) i] == nullptr || customEnabledRaw[(size_t) i]->load() < 0.5f)
                {
                    selectedPoint = i;
                    setCustomEnabled (selectedPoint, true);
                    break;
                }
        }
        if (selectedPoint >= 0)
        {
            beginCustomGesture (selectedPoint, true);
            beginCustomGesture (selectedPoint, false);
            updateSelectedPoint (e.position, area);
        }
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (typeRaw == nullptr || (int) typeRaw->load() != CreativeFilter::Custom || selectedPoint >= 0)
            return;
        int freePoint = -1;
        for (int i = 0; i < 8; ++i)
            if (customEnabledRaw[(size_t) i] == nullptr || customEnabledRaw[(size_t) i]->load() < 0.5f) { freePoint = i; break; }
        if (freePoint < 0) return;
        const auto area = getLocalBounds().toFloat().reduced (13.0f, 15.0f);
        const float x = juce::jlimit (0.0f, 1.0f, (e.position.x - area.getX()) / area.getWidth());
        const float gain = juce::jlimit (-18.0f, 18.0f, (area.getCentreY() - e.position.y) / area.getHeight() * 36.0f);
        beginCustomGesture (freePoint, true);
        beginCustomGesture (freePoint, false);
        setCustomValue (freePoint, false, x);
        setCustomValue (freePoint, true, gain);
        setCustomEnabled (freePoint, true);
        endCustomGesture (freePoint, true);
        endCustomGesture (freePoint, false);
        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (selectedPoint < 0) return;
        updateSelectedPoint (e.position, getLocalBounds().toFloat().reduced (13.0f, 15.0f));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (selectedPoint >= 0)
        {
            endCustomGesture (selectedPoint, true);
            endCustomGesture (selectedPoint, false);
            selectedPoint = -1;
        }
    }

private:
    void updateSelectedPoint (juce::Point<float> pos, juce::Rectangle<float> area)
    {
        if (selectedPoint < 0 || area.isEmpty()) return;
        const float x = juce::jlimit (0.0f, 1.0f, (pos.x - area.getX()) / area.getWidth());
        const float gain = juce::jlimit (-18.0f, 18.0f, (area.getCentreY() - pos.y) / area.getHeight() * 36.0f);
        setCustomValue (selectedPoint, false, x);
        setCustomValue (selectedPoint, true, gain);
        repaint();
    }

    void setCustomValue (int point, bool gain, float value)
    {
        const auto id = activePrefix + "cf" + juce::String (point) + (gain ? "g" : "x");
        if (auto* parameter = apvts.getParameter (id))
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
    }

    void setCustomEnabled (int point, bool enabled)
    {
        const auto id = activePrefix + "cf" + juce::String (point) + "on";
        if (auto* parameter = apvts.getParameter (id))
            parameter->setValueNotifyingHost (enabled ? 1.0f : 0.0f);
    }

    void beginCustomGesture (int point, bool gain)
    {
        const auto id = activePrefix + "cf" + juce::String (point) + (gain ? "g" : "x");
        if (auto* parameter = apvts.getParameter (id)) parameter->beginChangeGesture();
    }

    void endCustomGesture (int point, bool gain)
    {
        const auto id = activePrefix + "cf" + juce::String (point) + (gain ? "g" : "x");
        if (auto* parameter = apvts.getParameter (id)) parameter->endChangeGesture();
    }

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
        const double qMain = 0.7071067811865476
                           * std::pow (12.0 / 0.7071067811865476, std::pow (reso, 1.12));
        const double k = 1.0 / qMain;
        const double pi = juce::MathConstants<double>::pi;

        switch (type)
        {
            case CreativeFilter::LP12:
            case CreativeFilter::HP12:
            case CreativeFilter::BP12:
                return 20.0 * std::log10 (juce::jmax (std::abs (svfH (type, f, fc, k, fs)), 1.0e-6));

            case CreativeFilter::Notch:
            {
                const auto notch = svfH (3, f, fc, k, fs);
                const auto peak = svfH (2, f, fc, k, fs) * (10.0 * std::pow (reso, 1.25));
                return 20.0 * std::log10 (juce::jmax (std::abs (notch + peak), 1.0e-6));
            }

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
                const double fb = 0.10 + 0.78 * reso;
                const double polarity = (type == CreativeFilter::CombMinus) ? -1.0 : 1.0;
                const double w = 2.0 * pi * f / fs;
                const std::complex<double> zD (std::cos (-w * D), std::sin (-w * D));
                const std::complex<double> H = 0.5 * (1.0 + polarity * zD) / (1.0 - fb * zD);
                return 20.0 * std::log10 (juce::jmax (std::abs (H), 1.0e-6));
            }

            case CreativeFilter::Formant:
            {
                static constexpr double formants[5][5] = {
                    { 800.0, 1200.0, 2500.0, 3500.0, 4500.0 },
                    { 400.0, 2000.0, 2600.0, 3500.0, 4500.0 },
                    { 300.0, 2300.0, 3000.0, 3800.0, 4600.0 },
                    { 500.0,  900.0, 2500.0, 3500.0, 4500.0 },
                    { 350.0,  800.0, 2200.0, 3300.0, 4300.0 }
                };
                static constexpr double gains[5] = { 1.00, 0.86, 0.66, 0.43, 0.28 };
                const double position = std::clamp (std::log (fc / 20.0) / 6.907755278982137, 0.0, 1.0) * 4.0;
                const int vowel = std::min (3, (int) position);
                const double morph = position - (double) vowel;
                const double q = 2.4 + reso * 3.6;
                std::complex<double> H (0.12, 0.0);
                for (int band = 0; band < 5; ++band)
                {
                    const double fBand = formants[vowel][band] + (formants[vowel + 1][band] - formants[vowel][band]) * morph;
                    H += 0.88 * (gains[band] / 3.23) * svfH (2, f, fBand, 1.0 / q, fs);
                }
                return 20.0 * std::log10 (juce::jmax (std::abs (H), 1.0e-6));
            }

            case CreativeFilter::Resonator:
            {
                static constexpr double ratios[5] = { 1.0, 2.0, 3.0, 4.0, 5.0 };
                static constexpr double gains[5] = { 1.00, 0.72, 0.52, 0.38, 0.28 };
                const double q = 2.2 + 22.0 * std::pow (reso, 1.35);
                std::complex<double> H (0.0, 0.0);
                for (int band = 0; band < 5; ++band)
                {
                    const double fBand = std::min (0.45 * fs, fc * ratios[band]);
                    H += 0.68 * gains[band] * svfH (2, f, fBand, 1.0 / q, fs);
                }
                H = 0.32 * std::complex<double> (1.0, 0.0) + H;
                H *= std::pow ((2.2 + reso * 3.8) / 2.2, 0.20);
                return 20.0 * std::log10 (juce::jmax (std::abs (H), 1.0e-6));
            }

            case CreativeFilter::Phaser:
            {
                const double g = std::tan (pi * juce::jmin (fc, 0.45 * fs) / fs);
                const double wf = std::tan (pi * juce::jmin (f, 0.49 * fs) / fs);
                const std::complex<double> s (0.0, wf / std::max (g, 1.0e-6));
                const std::complex<double> ap1 = (1.0 - s) / (1.0 + s);
                const auto ap6 = std::pow (ap1, 6);
                const double fb = 0.965 * std::pow (reso, 1.45);
                const auto H = 0.55 * (1.0 + ap6) / (1.0 + fb * ap6);
                return 20.0 * std::log10 (juce::jmax (std::abs (H), 1.0e-6));
            }


            case CreativeFilter::Flanger:
            {
                const double norm = std::clamp (std::log (fc / 20.0) / 6.907755278982137, 0.0, 1.0);
                const double ms = 12.0 * std::pow (0.15 / 12.0, norm);
                const double D = std::clamp (ms * 0.001 * fs, 2.0, 4090.0);
                const double fb = 0.10 + 0.78 * reso;
                const double w = 2.0 * pi * f / fs;
                const std::complex<double> zD (std::cos (-w * D), std::sin (-w * D));
                const auto H = 0.5 * (1.0 + zD) / (1.0 - fb * zD);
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



            case CreativeFilter::LoFiSH:
                return 20.0 * std::log10 (juce::jmax (std::abs (svfH (0, f, std::min (fc, 0.45 * std::min (fc * 2.4, fs)), k, fs)), 1.0e-6));

            default:
                return 0.0;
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
        if (type == CreativeFilter::Custom) { repaint(); return; }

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

    // Active filter namespace and the eight persistent custom-curve control points.
    // These are pointers to APVTS-owned atomics; this component does not own them.
    juce::String activePrefix;
    std::array<std::atomic<float>*, 8> customFreqRaw {};
    std::array<std::atomic<float>*, 8> customGainRaw {};
    std::array<std::atomic<float>*, 8> customEnabledRaw {};
    int selectedPoint = -1;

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
