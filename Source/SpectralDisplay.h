#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "SpectralParams.h"
#include <functional>
#include <memory>

// Editor del espectro: barras de armonicos 1..128. Arrastra para dibujar, clic derecho
// o Alt para borrar. Muestra tenue el espectro que estas editando (A o B) y brillante
// el resultado final tras MORPH, TILT, FORMANT, COMB, BLUR y SHIFT.
class SpectralDisplay : public juce::Component,
                        public juce::FileDragAndDropTarget,
                        private juce::Timer
{
public:
    // Se llama al soltar un archivo de audio sobre el visor
    std::function<void (const juce::File&)> onAudioFile;

    explicit SpectralDisplay (juce::AudioProcessorValueTreeState& state) : apvts (state)
    {
        startTimerHz (20);
    }

    void setUnit (spectral::SpectrumStore* newStore, const juce::String& prefix)
    {
        store = newStore;
        ptrs.bind (apvts, prefix);
        repaint();
    }

    // Analisis de la muestra cargada (modo RESYNTH): se dibuja como espectrograma
    void setAnalysis (std::shared_ptr<const resynth::Analysis> a)
    {
        analysis = a;
        buildSpectrogram();
        repaint();
    }

    void setEditSlot (int slot)
    {
        editSlot = juce::jlimit (0, spectral::kNumSlots - 1, slot);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        const auto accent = juce::Colour (0xffb48cff);

        g.setColour (juce::Colour (0xff0f1119));
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (juce::Colour (0xff2e3447));
        g.drawRoundedRectangle (bounds, 6.0f, 1.2f);

        if (store == nullptr || ptrs.morph == nullptr)
            return;

        if (ptrs.isResynth())
        {
            paintResynth (g, bounds, accent);
            return;
        }

        const auto area = plotArea();
        const float colW = area.getWidth() / (float) spectral::kSrcHarm;

        // rejilla
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        for (int h : { 8, 16, 32, 64 })
            g.drawVerticalLine (juce::roundToInt (area.getX() + colW * (float) (h - 1)), area.getY(), area.getBottom());
        g.setFont (juce::Font (juce::FontOptions (9.0f)));
        g.setColour (juce::Colours::white.withAlpha (0.35f));
        for (int h : { 1, 8, 16, 32, 64, 128 })
            g.drawText (juce::String (h), juce::roundToInt (area.getX() + colW * (float) (h - 1)) - 2,
                        juce::roundToInt (area.getBottom()) + 1, 26, 11, juce::Justification::left);

        const auto prm = ptrs.read();
        const bool audioA = prm.audio && store->hasAudio();

        float a[spectral::kSrcHarm], b[spectral::kSrcHarm];
        if (audioA)
            store->getFrame (prm.scan, a);
        else
            store->copy (0, a);
        store->copy (1, b);

        // espectro en edicion (tenue)
        const float* edit = (editSlot == 0) ? a : b;
        g.setColour (accent.withAlpha (0.38f));
        for (int i = 0; i < spectral::kSrcHarm; ++i)
        {
            const float hgt = std::sqrt (juce::jlimit (0.0f, 1.0f, edit[i])) * area.getHeight();
            g.fillRect (area.getX() + colW * (float) i, area.getBottom() - hgt, juce::jmax (1.0f, colW - 0.6f), hgt);
        }

        // resultado final (brillante)
        float amp[spectral::kMaxHarm + 2];
        spectral::shapeSpectrum (a, b, prm, spectral::kSrcHarm, amp);

        float peak = 1.0e-6f;
        for (int h = 1; h <= spectral::kSrcHarm; ++h)
            peak = juce::jmax (peak, amp[h]);

        juce::Path line;
        for (int h = 1; h <= spectral::kSrcHarm; ++h)
        {
            const float v = std::sqrt (juce::jlimit (0.0f, 1.0f, amp[h] / peak));
            const float x = area.getX() + colW * ((float) h - 0.5f);
            const float y = area.getBottom() - v * area.getHeight();
            if (h == 1) line.startNewSubPath (x, y); else line.lineTo (x, y);
        }
        g.setColour (juce::Colour (0xffffd24a));
        g.strokePath (line, juce::PathStrokeType (1.4f));

        g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        g.setColour (accent.withAlpha (0.9f));
        juce::String title = (editSlot == 0) ? "EDIT A (draw)" : "EDIT B (draw)";
        if (editSlot == 0 && audioA)
            title = "A = AUDIO";
        g.drawText (title, juce::roundToInt (bounds.getX()) + 112,
                    juce::roundToInt (bounds.getY()) + 3, 110, 12, juce::Justification::left);
        g.setColour (juce::Colours::white.withAlpha (0.35f));
        g.drawText ("drop audio here", juce::roundToInt (bounds.getRight()) - 100,
                    juce::roundToInt (bounds.getY()) + 3, 94, 12, juce::Justification::right);

        // marca de version: permite saber que compilacion se esta ejecutando
        g.setFont (juce::Font (juce::FontOptions (8.5f)));
        g.setColour (juce::Colours::white.withAlpha (0.22f));
        g.drawText ("SP v5", juce::roundToInt (bounds.getRight()) - 40, juce::roundToInt (bounds.getBottom()) - 11,
                    36, 10, juce::Justification::right);

        if (dragHover)
        {
            g.setColour (accent.withAlpha (0.22f));
            g.fillRoundedRectangle (bounds, 6.0f);
            g.setColour (accent);
            g.drawRoundedRectangle (bounds, 6.0f, 2.0f);
            g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
            g.drawText ("DROP AUDIO TO ANALYSE", juce::roundToInt (bounds.getX()), juce::roundToInt (bounds.getY()),
                        juce::roundToInt (bounds.getWidth()), juce::roundToInt (bounds.getHeight()),
                        juce::Justification::centred);
        }
    }

    void paintResynth (juce::Graphics& g, juce::Rectangle<float> bounds, juce::Colour accent)
    {
        const auto area = plotArea();

        if (analysis != nullptr && spectro.isValid())
        {
            g.drawImage (spectro, area);
            g.setColour (juce::Colour (0xffffd24a));
            const float x = area.getX() + (float) ptrs.readPos() * area.getWidth();
            g.drawVerticalLine (juce::roundToInt (x), area.getY(), area.getBottom());
        }
        else
        {
            g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
            g.setColour (accent.withAlpha (0.8f));
            g.drawText ("DROP AN AUDIO FILE HERE", juce::roundToInt (area.getX()), juce::roundToInt (area.getY()),
                        juce::roundToInt (area.getWidth()), juce::roundToInt (area.getHeight()), juce::Justification::centred);
        }

        g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        g.setColour (accent.withAlpha (0.9f));
        g.drawText (analysis != nullptr ? "RESYNTH  " + juce::String (analysis->lengthSec, 1) + " s" : juce::String ("RESYNTH"),
                    juce::roundToInt (bounds.getX()) + 112, juce::roundToInt (bounds.getY()) + 3, 110, 12, juce::Justification::left);
        g.setColour (juce::Colours::white.withAlpha (0.35f));
        g.drawText ("drop audio here", juce::roundToInt (bounds.getRight()) - 100,
                    juce::roundToInt (bounds.getY()) + 3, 94, 12, juce::Justification::right);

        g.setFont (juce::Font (juce::FontOptions (8.5f)));
        g.setColour (juce::Colours::white.withAlpha (0.22f));
        g.drawText ("SP v5", juce::roundToInt (bounds.getRight()) - 40, juce::roundToInt (bounds.getBottom()) - 11,
                    36, 10, juce::Justification::right);

        if (dragHover)
        {
            g.setColour (accent.withAlpha (0.22f));
            g.fillRoundedRectangle (bounds, 6.0f);
            g.setColour (accent);
            g.drawRoundedRectangle (bounds, 6.0f, 2.0f);
            g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
            g.drawText ("DROP AUDIO TO ANALYSE", juce::roundToInt (bounds.getX()), juce::roundToInt (bounds.getY()),
                        juce::roundToInt (bounds.getWidth()), juce::roundToInt (bounds.getHeight()),
                        juce::Justification::centred);
        }
    }

    // Espectrograma: tiempo en horizontal, frecuencia (logaritmica) en vertical
    void buildSpectrogram()
    {
        spectro = juce::Image();
        if (analysis == nullptr || analysis->numFrames < 1)
            return;

        const int W = 300, H = 90;
        spectro = juce::Image (juce::Image::ARGB, W, H, true);

        float ref = 1.0e-9f;
        const int step = juce::jmax (1, analysis->numFrames / 64);
        for (int f = 0; f < analysis->numFrames; f += step)
        {
            const float* m = analysis->frame (f);
            for (int k = 1; k < resynth::kBins; ++k)
                ref = juce::jmax (ref, m[k]);
        }

        const double binHz = analysis->sampleRate / (double) resynth::kN;
        const double fLo = 40.0, fHi = juce::jmin (16000.0, 0.48 * analysis->sampleRate);
        auto binAt = [&] (double y)
        {
            const double fr = fLo * std::pow (fHi / fLo, 1.0 - y / (double) (H - 1));
            return juce::jlimit (1, resynth::kBins - 1, (int) std::lround (fr / binHz));
        };

        const juce::Colour c0 (0xff0f1119), c1 (0xff5a3d9a), c2 (0xffb48cff), c3 (0xffffd24a);
        for (int x = 0; x < W; ++x)
        {
            const int f = juce::jlimit (0, analysis->numFrames - 1,
                                        (int) ((double) x / (double) (W - 1) * (double) (analysis->numFrames - 1)));
            const float* m = analysis->frame (f);

            for (int y = 0; y < H; ++y)
            {
                const int kLo = binAt ((double) y), kHi = binAt ((double) y - 1.0);
                float v = 0.0f;
                for (int k = juce::jmin (kLo, kHi); k <= juce::jmax (kLo, kHi); ++k)
                    v = juce::jmax (v, m[k]);

                const float db = 20.0f * std::log10 (juce::jmax (v, 1.0e-9f) / ref);
                const float t = juce::jlimit (0.0f, 1.0f, (db + 70.0f) / 70.0f);
                const juce::Colour c = t < 0.4f  ? c0.interpolatedWith (c1, t / 0.4f)
                                     : t < 0.75f ? c1.interpolatedWith (c2, (t - 0.4f) / 0.35f)
                                                 : c2.interpolatedWith (c3, (t - 0.75f) / 0.25f);
                spectro.setPixelAt (x, y, c);
            }
        }
    }

    // --- Arrastrar y soltar audio para analizarlo ---
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        if (files.isEmpty())
            return false;
        const auto ext = juce::File (files[0]).getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac" || ext == ".mp3";
    }
    void fileDragEnter (const juce::StringArray&, int, int) override { dragHover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override            { dragHover = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override
    {
        dragHover = false;
        if (! files.isEmpty() && onAudioFile)
            onAudioFile (juce::File (files[0]));
        repaint();
    }

    void mouseDown (const juce::MouseEvent& e) override { lastIndex = -1; paintAt (e); }
    void mouseDrag (const juce::MouseEvent& e) override { paintAt (e); }
    void mouseUp (const juce::MouseEvent&) override { lastIndex = -1; }

private:
    juce::Rectangle<float> plotArea() const
    {
        return getLocalBounds().toFloat().reduced (8.0f, 8.0f).withTrimmedTop (10.0f).withTrimmedBottom (10.0f);
    }

    void paintAt (const juce::MouseEvent& e)
    {
        if (store == nullptr)
            return;

        // Con el audio activo, el espectro A lo marca el audio: no se dibuja encima
        if (editSlot == 0 && ptrs.audio != nullptr && ptrs.audio->load (std::memory_order_relaxed) > 0.5f && store->hasAudio())
            return;

        const auto area = plotArea();
        const float colW = area.getWidth() / (float) spectral::kSrcHarm;
        const int idx = juce::jlimit (0, spectral::kSrcHarm - 1, (int) ((e.position.x - area.getX()) / colW));
        const bool erase = e.mods.isRightButtonDown() || e.mods.isAltDown();
        const float t = juce::jlimit (0.0f, 1.0f, (area.getBottom() - e.position.y) / area.getHeight());
        const float value = erase ? 0.0f : t * t;               // la altura se dibuja con raiz cuadrada

        if (lastIndex < 0 || lastIndex == idx)
        {
            store->setHarmonic (editSlot, idx, value);
        }
        else
        {
            const int step = (idx > lastIndex) ? 1 : -1;
            for (int i = lastIndex + step; i != idx + step; i += step)
            {
                const float f = (float) (i - lastIndex) / (float) (idx - lastIndex);
                store->setHarmonic (editSlot, i, lastValue + (value - lastValue) * f);
            }
        }

        lastIndex = idx;
        lastValue = value;
        repaint();
    }

    void timerCallback() override
    {
        if (! isVisible() || store == nullptr || ptrs.morph == nullptr)
            return;

        const auto p = ptrs.read();
        const float key = (float) ptrs.readPos() * 37.0f + (ptrs.isResynth() ? 1000.0f : 0.0f) + p.morph * 3.0f + p.tilt * 5.0f + p.formPos * 7.0f + p.formAmt * 11.0f
                        + p.comb * 13.0f + p.blur * 17.0f + p.shift * 19.0f + p.scan * 23.0f + (p.audio ? 29.0f : 0.0f)
                        + (float) store->getVersion() * 0.001f + (float) editSlot * 100.0f;
        if (key != lastKey)
        {
            lastKey = key;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    spectral::SpectrumStore* store = nullptr;
    spectral::UnitParamPtrs ptrs;
    int editSlot = 0, lastIndex = -1;
    bool dragHover = false;
    std::shared_ptr<const resynth::Analysis> analysis;
    juce::Image spectro;
    float lastValue = 0.0f, lastKey = -1.0f;
};
