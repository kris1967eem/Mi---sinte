#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "SpectralParams.h"
#include "SpectralEdit.h"
#include <functional>
#include <memory>
#include <vector>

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
    std::function<void()> onExpand;             // doble clic en el visor pequeno: abrir el editor grande
    std::function<void()> onSelectionChanged;   // cambia la seleccion (editor grande)

    explicit SpectralDisplay (juce::AudioProcessorValueTreeState& state) : apvts (state)
    {
        startTimerHz (20);
    }

    void setUnit (spectral::SpectrumStore* newStore, const juce::String& newPrefix)
    {
        store = newStore;
        prefix = newPrefix;
        ptrs.bind (apvts, prefix);
        repaint();
    }

    // --- Modo editor grande: seleccion de regiones tiempo x frecuencia ---
    void setBigMode (bool big) { bigMode = big; spectroKey = {}; repaint(); }
    void setColourByFrequency (bool byFreq) { colourByFreq = byFreq; spectroKey = {}; repaint(); }
    bool getColourByFrequency() const noexcept { return colourByFreq; }
    bool hasSelection() const noexcept { return selValid; }
    void clearSelection() { selValid = false; repaint(); if (onSelectionChanged) onSelectionChanged(); }

    bool getSelectionRegion (resynth::EditOp& out) const
    {
        if (! selValid)
            return false;
        out = resynth::EditOp();
        out.t0 = selT0; out.t1 = selT1; out.b0 = selB0; out.b1 = selB1;
        return true;
    }

    // Region cortada pendiente de pegar (se dibuja atenuada)
    void setCutPending (bool pending, const resynth::EditOp& region)
    {
        cutPending = pending;
        cutRegion = region;
        repaint();
    }

    // Punto donde se pega: ultimo clic sobre el espectrograma
    void getPasteAnchor (int& frame, int& bin) const noexcept { frame = pasteFrame; bin = pasteBin; }

    juce::String describeSelection() const
    {
        if (analysis == nullptr || ! selValid)
            return "no selection  (drag on the spectrogram)";

        const double t0 = resynth::positionForFrame (*analysis, selT0) * analysis->lengthSec;
        const double t1 = resynth::positionForFrame (*analysis, selT1) * analysis->lengthSec;
        const double f0 = resynth::hzForBin (*analysis, selB0), f1 = resynth::hzForBin (*analysis, selB1);
        auto khz = [] (double hz) { return hz >= 1000.0 ? juce::String (hz / 1000.0, 2) + " kHz" : juce::String (juce::roundToInt (hz)) + " Hz"; };
        return "time " + juce::String (t0, 2) + " - " + juce::String (t1, 2) + " s     freq " + khz (f0) + " - " + khz (f1);
    }

    // Analisis de la muestra cargada (modo RESYNTH): se dibuja como espectrograma
    void setAnalysis (std::shared_ptr<const resynth::Analysis> a)
    {
        analysis = a;
        spectroKey = {};
        waveKey = {};
        if (analysis == nullptr)
            selValid = false;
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
        g.drawText ("SP v6", juce::roundToInt (bounds.getRight()) - 40, juce::roundToInt (bounds.getBottom()) - 11,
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
        const auto z = zones();

        if (analysis != nullptr)
        {
            paintWave (g, z.wave);
            paintSpectrogram (g, z.spec);
            paintOverlays (g, z, accent);
        }
        else
        {
            g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
            g.setColour (accent.withAlpha (0.8f));
            g.drawText ("DROP AN AUDIO FILE HERE", juce::roundToInt (z.wave.getX()), juce::roundToInt (z.wave.getY()),
                        juce::roundToInt (z.wave.getWidth()), juce::roundToInt (z.spec.getBottom() - z.wave.getY()),
                        juce::Justification::centred);
        }

        g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        g.setColour (accent.withAlpha (0.9f));
        g.drawText (analysis != nullptr ? "RESYNTH  " + juce::String (analysis->lengthSec, 1) + " s" : juce::String ("RESYNTH"),
                    juce::roundToInt (bounds.getX()) + (bigMode ? 8 : 112), juce::roundToInt (bounds.getY()) + 3, 140, 12,
                    juce::Justification::left);
        g.setColour (juce::Colours::white.withAlpha (0.35f));
        g.drawText (bigMode ? "drag = select region   |   click = paste point"
                            : "double-click = expand   |   drop audio",
                    juce::roundToInt (bounds.getRight()) - (bigMode ? 300 : 190), juce::roundToInt (bounds.getY()) + 3,
                    bigMode ? 294 : 184, 12, juce::Justification::right);

        g.setFont (juce::Font (juce::FontOptions (8.5f)));
        g.setColour (juce::Colours::white.withAlpha (0.22f));
        g.drawText ("SP v6", juce::roundToInt (bounds.getRight()) - 40, juce::roundToInt (bounds.getBottom()) - 11,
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

    // ---------------------------------------------------------------- geometria
    static constexpr double kFLo = 40.0;

    struct Zones { juce::Rectangle<float> wave, spec; };

    Zones zones() const
    {
        auto a = plotArea();
        if (bigMode)
            a.removeFromLeft (34.0f);                              // sitio para las etiquetas de frecuencia
        const float waveH = std::floor (a.getHeight() * (bigMode ? 0.28f : 0.38f));
        Zones z;
        z.wave = a.removeFromTop (waveH);
        a.removeFromTop (3.0f);
        z.spec = a;
        return z;
    }

    double fHi() const noexcept { return analysis != nullptr ? juce::jmin (16000.0, 0.48 * analysis->sampleRate) : 16000.0; }

    static double xToPos (float x, const juce::Rectangle<float>& r) noexcept
    {
        return juce::jlimit (0.0, 1.0, (double) ((x - r.getX()) / juce::jmax (1.0f, r.getWidth())));
    }
    static float posToX (double pos, const juce::Rectangle<float>& r) noexcept
    {
        return r.getX() + (float) pos * r.getWidth();
    }
    double hzAtY (float y, const juce::Rectangle<float>& r) const noexcept
    {
        const double yr = juce::jlimit (0.0, 1.0, (double) ((y - r.getY()) / juce::jmax (1.0f, r.getHeight())));
        return kFLo * std::pow (fHi() / kFLo, 1.0 - yr);
    }
    float yAtHz (double hz, const juce::Rectangle<float>& r) const noexcept
    {
        const double v = std::log (juce::jmax (kFLo, hz) / kFLo) / std::log (fHi() / kFLo);
        return r.getBottom() - (float) juce::jlimit (0.0, 1.0, v) * r.getHeight();
    }
    float xAtFrame (int frame, const juce::Rectangle<float>& r) const noexcept
    {
        return posToX (resynth::positionForFrame (*analysis, frame), r);
    }

    // ---------------------------------------------------------------- forma de onda
    void paintWave (juce::Graphics& g, const juce::Rectangle<float>& r)
    {
        g.setColour (juce::Colour (0xff0b0d14));
        g.fillRect (r);

        const int columns = juce::jmax (8, (int) r.getWidth());
        const void* key = analysis.get();
        if (key != waveKey.ptr || columns != waveKey.w)
        {
            resynth::waveOverview (*analysis, columns, 1.0f, wMins, wMaxs);
            waveKey = { key, columns, 0 };
        }

        const float gain = ptrs.rgain != nullptr ? std::pow (10.0f, ptrs.rgain->load (std::memory_order_relaxed) / 20.0f) : 1.0f;
        const float cy = r.getCentreY(), half = r.getHeight() * 0.5f - 1.0f;

        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawHorizontalLine (juce::roundToInt (cy), r.getX(), r.getRight());

        for (int c = 0; c < columns; ++c)
        {
            const float hi = wMaxs[(size_t) c] * gain, lo = wMins[(size_t) c] * gain;
            const float x = r.getX() + (float) c * r.getWidth() / (float) columns;
            const float w = juce::jmax (1.0f, r.getWidth() / (float) columns);

            const float hiC = juce::jlimit (-1.0f, 1.0f, hi), loC = juce::jlimit (-1.0f, 1.0f, lo);
            g.setColour (juce::Colour (0xffb48cff).withAlpha (0.85f));
            g.fillRect (x, cy - hiC * half, w, juce::jmax (1.0f, (hiC - loC) * half));

            if (hi > 1.0f || lo < -1.0f)          // recorte: lo que sobrepasa el maximo se pinta en rojo
            {
                g.setColour (juce::Colour (0xffff4a4a));
                if (hi > 1.0f) g.fillRect (x, r.getY(), w, 2.0f);
                if (lo < -1.0f) g.fillRect (x, r.getBottom() - 2.0f, w, 2.0f);
            }
        }
    }

    // ---------------------------------------------------------------- espectrograma
    struct ImageKey
    {
        const void* ptr = nullptr;
        int w = 0, h = 0;
        bool operator== (const ImageKey& o) const noexcept { return ptr == o.ptr && w == o.w && h == o.h; }
    };

    void paintSpectrogram (juce::Graphics& g, const juce::Rectangle<float>& r)
    {
        const int W = juce::jmax (8, (int) r.getWidth()), H = juce::jmax (8, (int) r.getHeight());
        const ImageKey key { analysis.get(), W, H + (colourByFreq ? 100000 : 0) };
        if (! (key == spectroKey) || ! spectro.isValid())
        {
            buildSpectrogram (W, H);
            spectroKey = key;
        }

        g.drawImage (spectro, r);

        // Escala de frecuencias con los mismos colores que el modo "por frecuencia"
        g.setFont (juce::Font (juce::FontOptions (bigMode ? 10.0f : 8.5f)));
        for (double hz : { 100.0, 1000.0, 10000.0 })
        {
            if (hz > fHi()) continue;
            const float y = yAtHz (hz, r);
            const float yr = juce::jlimit (0.0f, 1.0f, (y - r.getY()) / r.getHeight());
            const juce::Colour c = colourByFreq ? juce::Colour::fromHSV (0.78f * (1.0f - yr), 0.9f, 1.0f, 1.0f)
                                                : juce::Colours::white.withAlpha (0.6f);
            g.setColour (c.withAlpha (0.35f));
            g.drawHorizontalLine (juce::roundToInt (y), r.getX(), r.getRight());
            g.setColour (c);
            const juce::String label = hz >= 1000.0 ? juce::String (juce::roundToInt (hz / 1000.0)) + "k" : juce::String (juce::roundToInt (hz));
            if (bigMode)
                g.drawText (label, juce::roundToInt (r.getX()) - 32, juce::roundToInt (y) - 6, 29, 12, juce::Justification::right);
            else
                g.drawText (label, juce::roundToInt (r.getX()) + 2, juce::roundToInt (y) - 11, 28, 10, juce::Justification::left);
        }
    }

    // Espectrograma: tiempo en horizontal, frecuencia (logaritmica) en vertical. Los colores indican
    // la intensidad (modo normal) o la frecuencia: grave rojo, medio verde, agudo azul/violeta.
    void buildSpectrogram (int W, int H)
    {
        spectro = juce::Image (juce::Image::ARGB, W, H, true);
        if (analysis == nullptr || analysis->numFrames < 1)
            return;

        constexpr float ref = 500.0f;                           // la muestra esta normalizada, la referencia es fija
        const double binHz = analysis->sampleRate / (double) resynth::kN;
        const double top = fHi();
        auto binAt = [&] (double y)
        {
            const double fr = kFLo * std::pow (top / kFLo, 1.0 - y / (double) juce::jmax (1, H - 1));
            return juce::jlimit (1, resynth::kBins - 1, (int) std::lround (fr / binHz));
        };

        const juce::Colour c0 (0xff0f1119), c1 (0xff5a3d9a), c2 (0xffb48cff), c3 (0xffffd24a);
        for (int x = 0; x < W; ++x)
        {
            const int f = resynth::frameForPosition (*analysis, ((double) x + 0.5) / (double) W);
            const float* m = analysis->frame (f);

            for (int y = 0; y < H; ++y)
            {
                const int kLo = binAt ((double) y), kHi = binAt ((double) y - 1.0);
                float v = 0.0f;
                for (int k = juce::jmin (kLo, kHi); k <= juce::jmax (kLo, kHi); ++k)
                    v = juce::jmax (v, m[k]);

                const float db = 20.0f * std::log10 (juce::jmax (v, 1.0e-9f) / ref);
                const float t = juce::jlimit (0.0f, 1.0f, (db + 70.0f) / 70.0f);

                juce::Colour c;
                if (colourByFreq)
                {
                    const float yr = (float) y / (float) juce::jmax (1, H - 1);
                    c = juce::Colour::fromHSV (0.78f * (1.0f - yr), 0.9f, 0.04f + 0.96f * std::pow (t, 0.8f), 1.0f);
                }
                else
                {
                    c = t < 0.4f  ? c0.interpolatedWith (c1, t / 0.4f)
                      : t < 0.75f ? c1.interpolatedWith (c2, (t - 0.4f) / 0.35f)
                                  : c2.interpolatedWith (c3, (t - 0.75f) / 0.25f);
                }
                spectro.setPixelAt (x, y, c);
            }
        }
    }

    // ---------------------------------------------------------------- bucle, posicion, seleccion
    void paintOverlays (juce::Graphics& g, const Zones& z, juce::Colour accent)
    {
        const double ls = ptrs.lstart != nullptr ? (double) ptrs.lstart->load (std::memory_order_relaxed) : 0.0;
        const double le = ptrs.lend != nullptr ? (double) ptrs.lend->load (std::memory_order_relaxed) : 1.0;
        const bool loopOn = ptrs.loop != nullptr && ptrs.loop->load (std::memory_order_relaxed) > 0.5f;
        const float xs = posToX (ls, z.wave), xe = posToX (juce::jmax (ls, le), z.wave);
        const float top = z.wave.getY(), bottom = z.spec.getBottom();

        if (loopOn)
        {
            g.setColour (juce::Colour (0xffffd24a).withAlpha (0.10f));
            g.fillRect (xs, top, xe - xs, bottom - top);
        }
        const float markAlpha = loopOn ? 0.95f : 0.30f;
        g.setColour (juce::Colour (0xffffd24a).withAlpha (markAlpha));
        g.drawVerticalLine (juce::roundToInt (xs), top, bottom);
        g.drawVerticalLine (juce::roundToInt (xe), top, bottom);
        g.fillRect (xs, top, 5.0f, 5.0f);                           // asas de los marcadores
        g.fillRect (xe - 5.0f, top, 5.0f, 5.0f);

        // posicion de lectura
        g.setColour (juce::Colours::white.withAlpha (0.9f));
        g.drawVerticalLine (juce::roundToInt (posToX (ptrs.readPos(), z.wave)), top, bottom);

        // region cortada pendiente de pegar
        if (cutPending)
        {
            const auto rr = regionRect (cutRegion.t0, cutRegion.t1, cutRegion.b0, cutRegion.b1, z.spec);
            g.setColour (juce::Colours::black.withAlpha (0.55f));
            g.fillRect (rr);
            g.setColour (juce::Colours::white.withAlpha (0.55f));
            g.drawRect (rr, 1.0f);
        }

        // seleccion
        if (selValid)
        {
            const auto rr = regionRect (selT0, selT1, selB0, selB1, z.spec);
            g.setColour (accent.withAlpha (0.28f));
            g.fillRect (rr);
            g.setColour (juce::Colours::white);
            g.drawRect (rr, 1.4f);
            g.setColour (accent.withAlpha (0.20f));
            g.fillRect (rr.getX(), z.wave.getY(), rr.getWidth(), z.wave.getHeight());
        }
        else if (bigMode && pasteFrame >= 0)
        {
            const float x = xAtFrame (pasteFrame, z.spec);
            const float y = yAtHz (resynth::hzForBin (*analysis, pasteBin), z.spec);
            g.setColour (juce::Colours::white.withAlpha (0.8f));
            g.drawLine (x - 6.0f, y, x + 6.0f, y, 1.0f);
            g.drawLine (x, y - 6.0f, x, y + 6.0f, 1.0f);
        }
    }

    juce::Rectangle<float> regionRect (int t0, int t1, int b0, int b1, const juce::Rectangle<float>& spec) const
    {
        const float xa = xAtFrame (t0, spec), xb = xAtFrame (t1, spec);
        const float ya = yAtHz (resynth::hzForBin (*analysis, b1), spec);     // frecuencia alta = arriba
        const float yb = yAtHz (resynth::hzForBin (*analysis, b0), spec);
        return juce::Rectangle<float> (juce::jmin (xa, xb), juce::jmin (ya, yb),
                                       juce::jmax (2.0f, std::abs (xb - xa)), juce::jmax (2.0f, std::abs (yb - ya)));
    }

    void setParam (const char* id, float realValue)
    {
        if (auto* p = apvts.getParameter (prefix + id))
            p->setValueNotifyingHost (p->convertTo0to1 (realValue));
    }

    void gesture (const char* id, bool begin)
    {
        if (auto* p = apvts.getParameter (prefix + id))
        {
            if (begin) p->beginChangeGesture();
            else       p->endChangeGesture();
        }
    }

    enum DragMode { DragNone, DragPosition, DragLoopStart, DragLoopEnd, DragLoopNew, DragSelect };

    void resynthMouseDown (const juce::MouseEvent& e)
    {
        dragMode = DragNone;
        if (analysis == nullptr)
            return;

        const auto z = zones();
        const double ls = ptrs.lstart != nullptr ? (double) ptrs.lstart->load() : 0.0;
        const double le = ptrs.lend != nullptr ? (double) ptrs.lend->load() : 1.0;

        if (z.wave.expanded (0.0f, 4.0f).contains (e.position))
        {
            if (e.mods.isShiftDown())                                      // Mays + arrastrar: nuevo bucle
            {
                dragMode = DragLoopNew;
                loopAnchor = xToPos (e.position.x, z.wave);
                gesture ("sp_lstart", true); gesture ("sp_lend", true); gesture ("sp_loop", true);
            }
            else if (std::abs (e.position.x - posToX (ls, z.wave)) <= 6.0f)
            {
                dragMode = DragLoopStart;
                gesture ("sp_lstart", true);
            }
            else if (std::abs (e.position.x - posToX (le, z.wave)) <= 6.0f)
            {
                dragMode = DragLoopEnd;
                gesture ("sp_lend", true);
            }
            else
            {
                dragMode = DragPosition;
                gesture ("sp_rpos", true);
            }
        }
        else if (z.spec.contains (e.position))
        {
            if (bigMode)
            {
                dragMode = DragSelect;
                selAnchor = e.position;
                pasteFrame = resynth::frameForPosition (*analysis, xToPos (e.position.x, z.spec));
                pasteBin = resynth::binForHz (*analysis, hzAtY (e.position.y, z.spec));
                selValid = false;
                if (onSelectionChanged) onSelectionChanged();
            }
            else
            {
                dragMode = DragPosition;
                gesture ("sp_rpos", true);
            }
        }
        resynthMouseDrag (e);
    }

    void resynthMouseDrag (const juce::MouseEvent& e)
    {
        if (analysis == nullptr || dragMode == DragNone)
            return;

        const auto z = zones();
        const double pos = xToPos (e.position.x, z.wave);

        switch (dragMode)
        {
            case DragPosition:  setParam ("sp_rpos", (float) pos); break;
            case DragLoopStart:
            {
                const double le = ptrs.lend != nullptr ? (double) ptrs.lend->load() : 1.0;
                setParam ("sp_lstart", (float) juce::jmin (pos, le - 0.005));
                break;
            }
            case DragLoopEnd:
            {
                const double ls = ptrs.lstart != nullptr ? (double) ptrs.lstart->load() : 0.0;
                setParam ("sp_lend", (float) juce::jmax (pos, ls + 0.005));
                break;
            }
            case DragLoopNew:
            {
                const double a = juce::jmin (loopAnchor, pos), b = juce::jmax (loopAnchor, pos);
                if (b - a > 0.005)
                {
                    setParam ("sp_lstart", (float) a);
                    setParam ("sp_lend", (float) b);
                    setParam ("sp_loop", 1.0f);
                }
                break;
            }
            case DragSelect:
            {
                const float x0 = juce::jlimit (z.spec.getX(), z.spec.getRight(), juce::jmin (selAnchor.x, e.position.x));
                const float x1 = juce::jlimit (z.spec.getX(), z.spec.getRight(), juce::jmax (selAnchor.x, e.position.x));
                const float y0 = juce::jlimit (z.spec.getY(), z.spec.getBottom(), juce::jmin (selAnchor.y, e.position.y));
                const float y1 = juce::jlimit (z.spec.getY(), z.spec.getBottom(), juce::jmax (selAnchor.y, e.position.y));
                if (x1 - x0 >= 3.0f && y1 - y0 >= 3.0f)
                {
                    selT0 = resynth::frameForPosition (*analysis, xToPos (x0, z.spec));
                    selT1 = resynth::frameForPosition (*analysis, xToPos (x1, z.spec));
                    selB1 = resynth::binForHz (*analysis, hzAtY (y0, z.spec));      // arriba = frecuencia alta
                    selB0 = resynth::binForHz (*analysis, hzAtY (y1, z.spec));
                    selValid = true;
                }
                break;
            }
            default: break;
        }
        repaint();
    }

    void resynthMouseUp()
    {
        switch (dragMode)
        {
            case DragPosition:  gesture ("sp_rpos", false); break;
            case DragLoopStart: gesture ("sp_lstart", false); break;
            case DragLoopEnd:   gesture ("sp_lend", false); break;
            case DragLoopNew:   gesture ("sp_lstart", false); gesture ("sp_lend", false); gesture ("sp_loop", false); break;
            case DragSelect:    if (onSelectionChanged) onSelectionChanged(); break;
            default: break;
        }
        dragMode = DragNone;
        repaint();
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

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (ptrs.morph != nullptr && ptrs.isResynth()) { resynthMouseDown (e); return; }
        lastIndex = -1;
        paintAt (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (ptrs.morph != nullptr && ptrs.isResynth()) { resynthMouseDrag (e); return; }
        paintAt (e);
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (ptrs.morph != nullptr && ptrs.isResynth()) { resynthMouseUp(); return; }
        lastIndex = -1;
    }
    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (ptrs.morph != nullptr && ptrs.isResynth() && ! bigMode && onExpand)
            onExpand();
    }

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
        const float extra = ptrs.rgain != nullptr
                          ? ptrs.rgain->load() * 0.37f + ptrs.lstart->load() * 41.0f + ptrs.lend->load() * 43.0f + ptrs.loop->load() * 47.0f
                          : 0.0f;
        const float key = extra + (float) ptrs.readPos() * 37.0f + (ptrs.isResynth() ? 1000.0f : 0.0f) + p.morph * 3.0f + p.tilt * 5.0f + p.formPos * 7.0f + p.formAmt * 11.0f
                        + p.comb * 13.0f + p.blur * 17.0f + p.shift * 19.0f + p.scan * 23.0f + (p.audio ? 29.0f : 0.0f)
                        + (float) store->getVersion() * 0.001f + (float) editSlot * 100.0f;
        if (key != lastKey)
        {
            lastKey = key;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    juce::String prefix;
    spectral::SpectrumStore* store = nullptr;
    spectral::UnitParamPtrs ptrs;
    int editSlot = 0, lastIndex = -1;
    bool dragHover = false;
    std::shared_ptr<const resynth::Analysis> analysis;
    juce::Image spectro;
    ImageKey spectroKey, waveKey;
    std::vector<float> wMins, wMaxs;
    bool bigMode = false, colourByFreq = false, cutPending = false, selValid = false;
    int selT0 = 0, selT1 = 0, selB0 = 1, selB1 = 1, pasteFrame = -1, pasteBin = 1;
    resynth::EditOp cutRegion;
    DragMode dragMode = DragNone;
    juce::Point<float> selAnchor;
    double loopAnchor = 0.0;
    float lastValue = 0.0f, lastKey = -1.0f;
};
