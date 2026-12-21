#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include "DiffraktParams.h"
#include "CreativeFilter.h"
#include "CustomFilterDSP.h"

struct FilterDisplayState
{
    std::atomic<float> cutoff { 20000.0f };
    std::atomic<float> reso   { 0.1f };
    std::atomic<float> morph  { 0.0f };
    std::atomic<int> writes   { 0 };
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

    void setAccentColour (juce::Colour col)
    {
        if (accent != col) { accent = col; repaint(); }
    }

    void setActiveUnit (int layer, int osc)
    {
        const int l = juce::jlimit (0, diffrakt::kNumLayers - 1, layer);
        const int o = juce::jlimit (0, diffrakt::kNumOscKinds - 1, osc);
        setAccentColour (diffrakt::oscAccent (o));
        setCustomPrefix (diffrakt::unitPrefix (l, o), displays[(size_t) l][(size_t) o], nullptr);
    }

    void setCustomPrefix (const juce::String& prefix, FilterDisplayState& stateRef,
                          custom_filter::CustomFilterStore* storePtr = nullptr)
    {
        activeDisplay = &stateRef;
        if (storePtr != nullptr) customStore = storePtr;
        typeRaw   = apvts.getRawParameterValue (prefix + "ftype");
        cutoffRaw = apvts.getRawParameterValue (prefix + "cutoff");
        resoRaw   = apvts.getRawParameterValue (prefix + "resonance");
        morphRaw  = apvts.getRawParameterValue (prefix + "cf_morph");
        activePrefix = prefix;

        if (cutoffRaw != nullptr)
            smoothLogCutoff = std::log (juce::jlimit (20.0, 20000.0, (double) cutoffRaw->load()));
        if (resoRaw != nullptr) smoothReso = (double) resoRaw->load();
        if (morphRaw != nullptr) smoothMorph = (double) morphRaw->load();

        drawnLogCutoff = -1000.0;
        drawnReso = -1.0;
        drawnMorph = -1.0;
        drawnType = -1;
        drawnStoreVer = 0;
        lastWrites = activeDisplay->writes.load (std::memory_order_relaxed);
        idleTicks = 1000;
        repaint();
    }

    void setCustomStore (custom_filter::CustomFilterStore* storePtr)
    {
        customStore = storePtr;
        drawnStoreVer = 0;
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);

        juce::ColourGradient bg (juce::Colour (0xff191b1f), bounds.getX(), bounds.getY(),
                                 juce::Colour (0xff121417), bounds.getX(), bounds.getBottom(), false);
        g.setGradientFill (bg);
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (juce::Colour (0xff2c313c));
        g.drawRoundedRectangle (bounds, 6.0f, 1.1f);

        const auto area = bounds.reduced (10.0f, 12.0f);
        if (area.getWidth() <= 16.0f || area.getHeight() <= 16.0f) return;

        g.setColour (juce::Colours::white.withAlpha (0.045f));
        for (int i = 1; i < 6; ++i)
        {
            const float gx = area.getX() + area.getWidth() * ((float) i / 6.0f);
            g.drawVerticalLine (juce::roundToInt (gx), area.getY(), area.getBottom());
        }
        for (int i = 1; i < 4; ++i)
        {
            const float gy = area.getY() + area.getHeight() * ((float) i / 4.0f);
            g.drawHorizontalLine (juce::roundToInt (gy), area.getX(), area.getRight());
        }

        if (typeRaw == nullptr || cutoffRaw == nullptr || resoRaw == nullptr || activeDisplay == nullptr)
            return;

        const int type = (int) typeRaw->load();
        const double fs = (double) activeDisplay->sampleRate.load();
        const double fc = std::exp (smoothLogCutoff);

        constexpr double dbMin = -36.0;
        constexpr double dbMax = 24.0;
        auto dbToY = [&] (double db)
        {
            const double t = (juce::jlimit (dbMin, dbMax, db) - dbMin) / (dbMax - dbMin);
            return (float) ((double) area.getBottom() - t * (double) area.getHeight());
        };

        g.setColour (juce::Colours::white.withAlpha (0.09f));
        g.drawHorizontalLine (juce::roundToInt (dbToY (0.0)), area.getX(), area.getRight());

        if (type == CreativeFilter::Custom)
        {
            paintCustomCurve (g, area, fc, smoothReso, smoothMorph, dbToY);
            return;
        }

        juce::Path p;
        const int steps = juce::jmax (48, (int) area.getWidth());
        float minY = area.getBottom();
        for (int i = 0; i <= steps; ++i)
        {
            const double t = (double) i / (double) steps;
            const double f = 20.0 * std::pow (1000.0, t);
            const float x = area.getX() + area.getWidth() * (float) t;
            const float y = dbToY (responseDb (type, f, fc, smoothReso, fs));
            minY = std::min (minY, y);
            if (i == 0) p.startNewSubPath (x, y);
            else        p.lineTo (x, y);
        }
        drawStyledCurve (g, p, area, minY, accent);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        isDrawing = false;
        lastDrawIdx = -1;
        if (typeRaw == nullptr || (int) typeRaw->load() != CreativeFilter::Custom || customStore == nullptr)
            return;

        if (! e.mods.isLeftButtonDown())
        {
            if (e.mods.isRightButtonDown()) showToolsMenu();
            return;
        }

        if (btnSlotA.expanded (2.0f).contains (e.position)) { editSlot = 0; showMorphedPreview = false; repaint(); return; }
        if (btnSlotB.expanded (2.0f).contains (e.position)) { editSlot = 1; showMorphedPreview = false; repaint(); return; }
        if (btnReset.expanded (2.0f).contains (e.position)) { customStore->resetSlot (editSlot); showMorphedPreview = false; repaint(); return; }
        if (btnTools.expanded (2.0f).contains (e.position)) { showToolsMenu(); return; }

        showMorphedPreview = false;
        isDrawing = true;
        applyBrushAt (e.position);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! isDrawing) return;
        if (! e.mods.isLeftButtonDown()) { isDrawing = false; lastDrawIdx = -1; return; }
        applyBrushAt (e.position);
    }

    void mouseUp (const juce::MouseEvent&) override { isDrawing = false; lastDrawIdx = -1; }
    void mouseExit (const juce::MouseEvent&) override { isDrawing = false; lastDrawIdx = -1; }
    void focusLost (FocusChangeType) override { isDrawing = false; lastDrawIdx = -1; }

private:
    void drawStyledCurve (juce::Graphics& g, const juce::Path& curve, juce::Rectangle<float> area,
                          float peakY, juce::Colour col) const
    {
        juce::Path fill (curve);
        fill.lineTo (area.getRight(), area.getBottom());
        fill.lineTo (area.getX(), area.getBottom());
        fill.closeSubPath();

        juce::ColourGradient grad (col.withAlpha (0.34f), 0.0f, juce::jmax (area.getY(), peakY),
                                   col.withAlpha (0.00f), 0.0f, area.getBottom(), false);
        g.setGradientFill (grad);
        g.fillPath (fill);

        g.setColour (col.withAlpha (0.16f));
        g.strokePath (curve, juce::PathStrokeType (6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (col.withAlpha (0.32f));
        g.strokePath (curve, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (col.brighter (0.35f));
        g.strokePath (curve, juce::PathStrokeType (1.65f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    template <typename DbToYFn>
    void paintCustomCurve (juce::Graphics& g, juce::Rectangle<float> area,
                           double fc, double reso, double morph, DbToYFn&& dbToY)
    {
        std::array<float, custom_filter::kTableSize> tA {}, tB {};
        if (customStore != nullptr)
        {
            customStore->copySlot (0, tA);
            customStore->copySlot (1, tB);
        }

        const int steps = juce::jmax (64, (int) area.getWidth());
        const double fcShift = std::log (fc / 20000.0) / 6.907755278982137;
        const double resoBoost = 1.0 + 0.45 * reso;

        juce::Path mainPath, otherSlotPath;
        float minY = area.getBottom();
        const auto& activeTbl = (editSlot == 0) ? tA : tB;
        const auto& otherTbl  = (editSlot == 0) ? tB : tA;

        for (int i = 0; i <= steps; ++i)
        {
            const double xNorm = (double) i / (double) steps;
            const float x = area.getX() + area.getWidth() * (float) xNorm;

            const double oIdxF = xNorm * (double) (custom_filter::kTableSize - 1);
            const int o0 = juce::jlimit (0, custom_filter::kTableSize - 1, (int) oIdxF);
            const int o1 = std::min (o0 + 1, custom_filter::kTableSize - 1);
            const double oFr = oIdxF - (double) o0;
            const double otherDb = (double) otherTbl[(size_t) o0] + ((double) otherTbl[(size_t) o1] - (double) otherTbl[(size_t) o0]) * oFr;
            const float oy = dbToY (otherDb);
            if (i == 0) otherSlotPath.startNewSubPath (x, oy);
            else        otherSlotPath.lineTo (x, oy);

            const double shiftedX = std::clamp (xNorm - fcShift * 0.65, 0.0, 1.0);
            const double idxF = shiftedX * (double) (custom_filter::kTableSize - 1);
            const int i0 = juce::jlimit (0, custom_filter::kTableSize - 1, (int) idxF);
            const int i1 = std::min (i0 + 1, custom_filter::kTableSize - 1);
            const double fr = idxF - (double) i0;

            double db = 0.0;
            if (showMorphedPreview)
            {
                const double vA = (double) tA[(size_t) i0] + ((double) tA[(size_t) i1] - (double) tA[(size_t) i0]) * fr;
                const double vB = (double) tB[(size_t) i0] + ((double) tB[(size_t) i1] - (double) tB[(size_t) i0]) * fr;
                db = (vA + (vB - vA) * morph) * resoBoost;
            }
            else
            {
                const double vAct = (double) activeTbl[(size_t) i0] + ((double) activeTbl[(size_t) i1] - (double) activeTbl[(size_t) i0]) * fr;
                db = vAct * resoBoost;
            }

            const double ratio = (20.0 * std::pow (1000.0, xNorm)) / fc;
            db -= 3.5 * std::log10 (1.0 + ratio * ratio);

            const float y = dbToY (db);
            minY = std::min (minY, y);
            if (i == 0) mainPath.startNewSubPath (x, y);
            else        mainPath.lineTo (x, y);
        }

        g.setColour (juce::Colours::white.withAlpha (0.14f));
        g.strokePath (otherSlotPath, juce::PathStrokeType (1.0f));
        drawStyledCurve (g, mainPath, area, minY, accent);

        const float topY = area.getY() - 7.0f;
        btnSlotA = { area.getX(), topY, 20.0f, 14.0f };
        btnSlotB = { area.getX() + 23.0f, topY, 20.0f, 14.0f };
        btnReset = { area.getRight() - 82.0f, topY, 32.0f, 14.0f };
        btnTools = { area.getRight() - 46.0f, topY, 46.0f, 14.0f };

        auto drawMiniBtn = [&] (juce::Rectangle<float> r, const juce::String& txt, bool on)
        {
            g.setColour (on ? accent : juce::Colour (0xff232730));
            g.fillRoundedRectangle (r, 3.0f);
            g.setColour (on ? juce::Colour (0xff0c0e12) : juce::Colours::white.withAlpha (0.85f));
            g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::bold)));
            g.drawText (txt, r.toNearestInt(), juce::Justification::centred, false);
        };

        drawMiniBtn (btnSlotA, "A", editSlot == 0);
        drawMiniBtn (btnSlotB, "B", editSlot == 1);
        drawMiniBtn (btnReset, "RST", false);
        drawMiniBtn (btnTools, "TOOLS", false);
    }

    void applyBrushAt (juce::Point<float> pos)
    {
        if (customStore == nullptr) return;
        const auto area = getLocalBounds().toFloat().reduced (10.0f, 12.0f);
        if (area.getWidth() <= 8.0f || area.getHeight() <= 8.0f) return;

        const double fc = std::exp (smoothLogCutoff);
        const double fcShift = std::log (fc / 20000.0) / 6.907755278982137;
        const double resoBoost = 1.0 + 0.45 * smoothReso;

        const double xNorm = juce::jlimit (0.0, 1.0, (double) (pos.x - area.getX()) / (double) area.getWidth());
        const double shiftedX = std::clamp (xNorm - fcShift * 0.65, 0.0, 1.0);

        const double yNorm = juce::jlimit (0.0, 1.0, (double) (area.getBottom() - pos.y) / (double) area.getHeight());
        double dbScreen = -36.0 + yNorm * 60.0;
        const double ratio = (20.0 * std::pow (1000.0, xNorm)) / fc;
        dbScreen += 3.5 * std::log10 (1.0 + ratio * ratio);
        const float db = (float) std::clamp (dbScreen / resoBoost, -24.0, 24.0);

        const int idx = juce::jlimit (0, custom_filter::kTableSize - 1,
                                      juce::roundToInt (shiftedX * (double) (custom_filter::kTableSize - 1)));
        const int a = (lastDrawIdx < 0) ? idx : std::min (lastDrawIdx, idx);
        const int b = (lastDrawIdx < 0) ? idx : std::max (lastDrawIdx, idx);

        for (int i = a; i <= b; ++i)
        {
            const float t = (b > a) ? (float) (i - lastDrawIdx) / (float) (idx - lastDrawIdx) : 1.0f;
            const float centerDb = (lastDrawIdx < 0) ? db : (lastDrawDb + (db - lastDrawDb) * t);
            for (int k = -10; k <= 10; ++k)
            {
                const int wIdx = i + k;
                if (wIdx >= 0 && wIdx < custom_filter::kTableSize)
                    customStore->setSample (editSlot, wIdx, centerDb);
            }
        }
        lastDrawIdx = idx;
        lastDrawDb = db;
        customStore->notifyChanged();
        repaint();
    }

    void showToolsMenu()
    {
        isDrawing = false;
        lastDrawIdx = -1;
        if (customStore == nullptr) return;
        juce::PopupMenu m;
        m.addItem (1, "Smooth (Suavizar)");
        m.addItem (2, "Symmetry (Simetria)");
        m.addItem (3, "Invert (Invertir)");
        m.addItem (4, "Normalize (Normalizar)");
        m.addSeparator();
        m.addItem (5, "Gen: Comb (Peine)");
        m.addItem (6, "Gen: Formants");
        m.addItem (7, "Gen: Steps (Escalon)");
        m.addItem (10, "Reset Flat");
        m.addSeparator();
        m.addItem (20, "Load Single-Cycle WAV...");
        m.addItem (21, "Save Filter Preset...");
        m.addItem (22, "Load Filter Preset...");

        juce::Component::SafePointer<FilterResponseDisplay> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe] (int res)
        {
            if (safe == nullptr || safe->customStore == nullptr || res <= 0) return;
            safe->isDrawing = false;
            safe->lastDrawIdx = -1;
            safe->showMorphedPreview = false;
            if (res <= 7) { safe->customStore->applyTool (safe->editSlot, res); safe->repaint(); return; }
            if (res == 10) { safe->customStore->resetSlot (safe->editSlot); safe->repaint(); return; }

            if (res == 20)
            {
                safe->chooser = std::make_unique<juce::FileChooser> ("Load Single-Cycle WAV", juce::File(), "*.wav;*.aif;*.flac");
                safe->chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                    [safe] (const juce::FileChooser& fc)
                    {
                        if (safe != nullptr && safe->customStore != nullptr && fc.getResult().existsAsFile())
                        {
                            safe->isDrawing = false;
                            safe->lastDrawIdx = -1;
                            safe->showMorphedPreview = false;
                            safe->customStore->loadWavCycle (safe->editSlot, fc.getResult());
                            safe->repaint();
                        }
                    });
            }
            else if (res == 21)
            {
                safe->chooser = std::make_unique<juce::FileChooser> ("Save Custom Filter Preset",
                    custom_filter::CustomFilterStore::getPresetsDirectory(), "*.frkfilter");
                safe->chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                    [safe] (const juce::FileChooser& fc)
                    {
                        if (safe != nullptr && safe->customStore != nullptr && fc.getResult() != juce::File())
                            safe->customStore->savePreset (safe->editSlot, fc.getResult().withFileExtension (".frkfilter"));
                    });
            }
            else if (res == 22)
            {
                safe->chooser = std::make_unique<juce::FileChooser> ("Load Custom Filter Preset",
                    custom_filter::CustomFilterStore::getPresetsDirectory(), "*.frkfilter");
                safe->chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                    [safe] (const juce::FileChooser& fc)
                    {
                        if (safe != nullptr && safe->customStore != nullptr && fc.getResult().existsAsFile())
                        {
                            safe->isDrawing = false;
                            safe->lastDrawIdx = -1;
                            safe->showMorphedPreview = false;
                            safe->customStore->loadPreset (safe->editSlot, fc.getResult());
                            safe->repaint();
                        }
                    });
            }
        });
    }

    static std::complex<double> svfH (int svfType, double f, double fc, double k, double fs)
    {
        const double pi = juce::MathConstants<double>::pi;
        const double wc = std::tan (pi * juce::jmin (fc, 0.45 * fs) / fs);
        const double wf = std::tan (pi * juce::jmin (f, 0.49 * fs) / fs);
        const std::complex<double> s (0.0, wf / wc);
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
        const double qMain = 0.7071067811865476 * std::pow (12.0 / 0.7071067811865476, std::pow (reso, 1.12));
        const double k = 1.0 / qMain;
        const double pi = juce::MathConstants<double>::pi;

        switch (type)
        {
            case CreativeFilter::LP12: case CreativeFilter::HP12: case CreativeFilter::BP12:
                return 20.0 * std::log10 (juce::jmax (std::abs (svfH (type, f, fc, k, fs)), 1.0e-6));
            case CreativeFilter::Notch:
                return 20.0 * std::log10 (juce::jmax (std::abs (svfH (3, f, fc, k, fs) + svfH (2, f, fc, k, fs) * (10.0 * std::pow (reso, 1.25))), 1.0e-6));
            case CreativeFilter::LP24:
                return 20.0 * std::log10 (juce::jmax (std::abs (svfH (0, f, fc, k, fs) * svfH (0, f, fc, std::max (0.6, std::sqrt (k)), fs)), 1.0e-6));
            case CreativeFilter::HP24:
                return 20.0 * std::log10 (juce::jmax (std::abs (svfH (1, f, fc, k, fs) * svfH (1, f, fc, std::max (0.6, std::sqrt (k)), fs)), 1.0e-6));
            case CreativeFilter::Acid:
                return 20.0 * std::log10 (juce::jmax (std::abs (svfH (0, f, fc, 1.2, fs) * svfH (0, f, fc, 1.0 / (0.6 + reso * 14.0), fs)) * (1.0 + 0.5 * reso), 1.0e-6));
            case CreativeFilter::CombPlus: case CreativeFilter::CombMinus:
            {
                const double D = std::clamp (fs / std::max (fc, 20.0), 2.0, 4090.0);
                const double fb = 0.10 + 0.78 * reso;
                const double polarity = (type == CreativeFilter::CombMinus) ? -1.0 : 1.0;
                const double w = 2.0 * pi * f / fs;
                const std::complex<double> zD (std::cos (-w * D), std::sin (-w * D));
                return 20.0 * std::log10 (juce::jmax (std::abs (0.5 * (1.0 + polarity * zD) / (1.0 - fb * zD)), 1.0e-6));
            }
            case CreativeFilter::Formant:
            {
                static constexpr double formants[5][5] = { { 800, 1200, 2500, 3500, 4500 }, { 400, 2000, 2600, 3500, 4500 }, { 300, 2300, 3000, 3800, 4600 }, { 500, 900, 2500, 3500, 4500 }, { 350, 800, 2200, 3300, 4300 } };
                static constexpr double gains[5] = { 1.00, 0.86, 0.66, 0.43, 0.28 };
                const double pos = std::clamp (std::log (fc / 20.0) / 6.907755278982137, 0.0, 1.0) * 4.0;
                const int v = std::min (3, (int) pos);
                const double m = pos - (double) v;
                const double q = 2.4 + reso * 3.6;
                std::complex<double> H (0.12, 0.0);
                for (int b = 0; b < 5; ++b) H += 0.88 * (gains[b] / 3.23) * svfH (2, f, formants[v][b] + (formants[v + 1][b] - formants[v][b]) * m, 1.0 / q, fs);
                return 20.0 * std::log10 (juce::jmax (std::abs (H), 1.0e-6));
            }
            case CreativeFilter::Phaser:
            {
                const double g = std::tan (pi * juce::jmin (fc, 0.45 * fs) / fs);
                const double wf = std::tan (pi * juce::jmin (f, 0.49 * fs) / fs);
                const std::complex<double> s (0.0, wf / std::max (g, 1.0e-6));
                const auto ap6 = std::pow ((1.0 - s) / (1.0 + s), 6);
                const double fb = 0.965 * std::pow (reso, 1.45);
                return 20.0 * std::log10 (juce::jmax (std::abs (0.55 * (1.0 + ap6) / (1.0 + fb * ap6)), 1.0e-6));
            }
            case CreativeFilter::Flanger:
            {
                const double norm = std::clamp (std::log (fc / 20.0) / 6.907755278982137, 0.0, 1.0);
                const double D = std::clamp (12.0 * std::pow (0.15 / 12.0, norm) * 0.001 * fs, 2.0, 4090.0);
                const double fb = 0.10 + 0.78 * reso;
                const double w = 2.0 * pi * f / fs;
                const std::complex<double> zD (std::cos (-w * D), std::sin (-w * D));
                return 20.0 * std::log10 (juce::jmax (std::abs (0.5 * (1.0 + zD) / (1.0 - fb * zD)), 1.0e-6));
            }
            case CreativeFilter::DjFilter:
            {
                const double norm = std::clamp (std::log (fc / 20.0) / 6.907755278982137, 0.0, 1.0);
                if (norm < 0.48) return 20.0 * std::log10 (juce::jmax (std::abs (svfH (0, f, 20.0 * std::pow (1000.0, norm / 0.48), k, fs)), 1.0e-6));
                if (norm > 0.52) return 20.0 * std::log10 (juce::jmax (std::abs (svfH (1, f, 20.0 * std::pow (1000.0, (norm - 0.52) / 0.48), k, fs)), 1.0e-6));
                return 0.0;
            }
            case CreativeFilter::LoFiSH:
                return 20.0 * std::log10 (juce::jmax (std::abs (svfH (0, f, std::min (fc, 0.45 * std::min (fc * 2.4, fs)), k, fs)), 1.0e-6));
            default: return 0.0;
        }
    }

    void timerCallback() override
    {
        if (typeRaw == nullptr || cutoffRaw == nullptr || resoRaw == nullptr || activeDisplay == nullptr) return;
        const int w = activeDisplay->writes.load (std::memory_order_relaxed);
        if (w != lastWrites) { lastWrites = w; idleTicks = 0; }
        else if (idleTicks < 1000) { ++idleTicks; }
        const bool active = idleTicks < 4;

        const double targetCutoff = active ? (double) activeDisplay->cutoff.load (std::memory_order_relaxed) : (double) cutoffRaw->load();
        const double targetReso   = active ? (double) activeDisplay->reso.load (std::memory_order_relaxed)   : (double) resoRaw->load();
        const double targetMorph  = active ? (double) activeDisplay->morph.load (std::memory_order_relaxed)
                                           : (morphRaw != nullptr ? (double) morphRaw->load() : 0.0);

        smoothLogCutoff += (std::log (juce::jlimit (20.0, 20000.0, targetCutoff)) - smoothLogCutoff) * 0.4;
        smoothReso      += (juce::jlimit (0.0, 1.0, targetReso) - smoothReso) * 0.4;
        smoothMorph     += (juce::jlimit (0.0, 1.0, targetMorph) - smoothMorph) * 0.4;

        const int type = (int) typeRaw->load();
        const uint32_t ver = (customStore != nullptr) ? customStore->getVersion() : 0;
        if (std::abs (smoothMorph - drawnMorph) > 0.004) showMorphedPreview = true;

        if (std::abs (smoothLogCutoff - drawnLogCutoff) > 0.002 || std::abs (smoothReso - drawnReso) > 0.002
            || std::abs (smoothMorph - drawnMorph) > 0.002 || type != drawnType || ver != drawnStoreVer)
        {
            drawnLogCutoff = smoothLogCutoff; drawnReso = smoothReso; drawnMorph = smoothMorph;
            drawnType = type; drawnStoreVer = ver;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    DisplayMatrix& displays;
    FilterDisplayState* activeDisplay = nullptr;
    custom_filter::CustomFilterStore* customStore = nullptr;
    juce::Colour accent { 0xff36d8e6 };
    juce::String activePrefix;
    std::atomic<float>* typeRaw = nullptr;
    std::atomic<float>* cutoffRaw = nullptr;
    std::atomic<float>* resoRaw = nullptr;
    std::atomic<float>* morphRaw = nullptr;
    int editSlot = 0;
    bool showMorphedPreview = false, isDrawing = false;
    int lastDrawIdx = -1;
    float lastDrawDb = 0.0f;
    juce::Rectangle<float> btnSlotA, btnSlotB, btnReset, btnTools;
    std::unique_ptr<juce::FileChooser> chooser;
    double smoothLogCutoff = 0.0, smoothReso = 0.0, smoothMorph = 0.0;
    double drawnLogCutoff = -1000.0, drawnReso = -1.0, drawnMorph = -1.0;
    int drawnType = -1;
    uint32_t drawnStoreVer = 0;
    int lastWrites = 0, idleTicks = 1000;
};


