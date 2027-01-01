#pragma once
// ============================================================================
//  GranularWaveDisplay.h  -  Visor en tiempo real del oscilador granular
//
//  - Forma de onda del sample cargado (pares min/max cacheados al ancho en pixeles:
//    pintar cuesta casi 0 % de CPU; solo se recalcula si cambia el sample o el ancho).
//  - Marcador de Position (arrastrable con el raton) y cabezal de recorrido en vivo (Scan).
//  - Granos vivos como particulas luminosas: X = posicion en el audio, Y = panorama,
//    tamano/opacidad = envolvente. Los datos llegan por atomics (sin bloqueos).
//  - Arrastrar archivos .wav/.aif/.aiff (tambien .flac/.mp3) encima del visor para cargarlos.
//  - Timer a 30 FPS solo mientras el visor es visible.
// ============================================================================
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <functional>
#include <memory>
#include <vector>
#include "DiffraktParams.h"
#include "GranularOscillator.h"
#include "NoiseSamplerEngine.h"

class GranularWaveDisplay final : public juce::Component,
                                  public juce::FileDragAndDropTarget,
                                  private juce::Timer
{
public:
    using DataGetter  = std::function<std::shared_ptr<const SamplerData> (int, int)>;
    using StateGetter = std::function<const granular::GranularDisplayState& (int, int)>;
    using DropFn      = std::function<void (int, int, const juce::File&)>;

    GranularWaveDisplay (juce::AudioProcessorValueTreeState& state,
                         DataGetter dataGetterFn,
                         StateGetter stateGetterFn,
                         DropFn onDropFn)
        : apvts (state),
          getData (std::move (dataGetterFn)),
          getState (std::move (stateGetterFn)),
          onFileDrop (std::move (onDropFn))
    {
        setActiveUnit (0, 0);
    }

    ~GranularWaveDisplay() override { stopTimer(); }

    void setActiveUnit (int newLayer, int newSlot)
    {
        layer = juce::jlimit (0, diffrakt::kNumLayers - 1, newLayer);
        slot  = juce::jlimit (0, diffrakt::kNumSlots - 1, newSlot);
        const auto p = diffrakt::unitPrefix (layer, slot);
        onRaw    = apvts.getRawParameterValue (p + "on");
        posRaw   = apvts.getRawParameterValue (p + "pos");
        posParam = apvts.getParameter (p + "pos");
        lastWrites = -1;
        idleTicks = 99;
        cachedData.reset();
        repaint();
    }

    // --- Drag & drop de archivos ---
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        if (files.isEmpty())
            return false;
        const auto ext = juce::File (files[0]).getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac" || ext == ".mp3";
    }

    void fileDragEnter (const juce::StringArray&, int, int) override { dragHover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override             { dragHover = false; repaint(); }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        dragHover = false;
        if (! files.isEmpty() && onFileDrop)
            onFileDrop (layer, slot, juce::File (files[0]));
        repaint();
    }

    // --- Interaccion: clic / arrastre horizontal mueve Position ---
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (posParam == nullptr || ! getWaveArea().expanded (4.0f).contains (e.position))
            return;

        dragging = true;
        posParam->beginChangeGesture();
        setPositionFromX (e.position.x);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragging)
            setPositionFromX (e.position.x);
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragging && posParam != nullptr)
            posParam->endChangeGesture();
        dragging = false;
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (posParam == nullptr)
            return;
        posParam->beginChangeGesture();
        posParam->setValueNotifyingHost (posParam->getDefaultValue());
        posParam->endChangeGesture();
    }

    void visibilityChanged() override
    {
        if (isVisible())
            startTimerHz (30);
        else
            stopTimer();
    }

    void paint (juce::Graphics& g) override
    {
        const auto accent = diffrakt::oscAccent (diffrakt::OscGRA);
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);

        g.setColour (juce::Colour (0xff0b0e16));
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (dragHover ? accent : juce::Colour (0xff2b466b));
        g.drawRoundedRectangle (bounds, 6.0f, dragHover ? 2.2f : 1.1f);

        const auto data = getData ? getData (layer, slot) : nullptr;
        const bool isOn = (onRaw != nullptr) && (onRaw->load (std::memory_order_relaxed) > 0.5f);

        // Nombre del sample
        g.setColour (juce::Colours::white.withAlpha (data != nullptr ? 0.85f : 0.45f));
        g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
        const juce::String title = (data != nullptr) ? juce::String (data->name) : juce::String ("DROP WAV / AIFF");
        g.drawText (title, 8, 3, juce::jmax (20, getWidth() - 16), 15, juce::Justification::centredLeft, true);

        const auto wave = getWaveArea();
        g.setColour (juce::Colour (0xff07090f));
        g.fillRoundedRectangle (wave, 4.0f);

        if (data == nullptr || data->numSamples < 8)
        {
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            g.setFont (juce::Font (juce::FontOptions (11.0f)));
            g.drawText ("Drop a .WAV or .AIFF here", wave.toNearestInt(), juce::Justification::centred);
            return;
        }

        rebuildPeaksIfNeeded (data, (int) wave.getWidth());

        // Forma de onda (columnas min/max ya calculadas al ancho en pixeles)
        const float cy = wave.getCentreY();
        const float halfH = wave.getHeight() * 0.46f;
        g.setColour (accent.withAlpha (isOn ? 0.55f : 0.20f));
        for (size_t x = 0; x < colMin.size(); ++x)
        {
            const float px = wave.getX() + (float) x;
            const float yTop = cy - colMax[x] * halfH;
            const float yBot = cy - colMin[x] * halfH;
            g.drawVerticalLine (juce::roundToInt (px), yTop, std::max (yTop + 1.0f, yBot));
        }

        // Linea central tenue
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        g.drawHorizontalLine (juce::roundToInt (cy), wave.getX(), wave.getRight());

        // Marcador de Position (valor del parametro)
        const float pos = (posRaw != nullptr) ? posRaw->load (std::memory_order_relaxed) : 0.0f;
        const float px = wave.getX() + juce::jlimit (0.0f, 1.0f, pos) * wave.getWidth();
        g.setColour (accent.withAlpha (0.35f));
        g.drawVerticalLine (juce::roundToInt (px), wave.getY(), wave.getBottom());
        juce::Path tri;
        tri.addTriangle (px - 4.0f, wave.getY(), px + 4.0f, wave.getY(), px, wave.getY() + 6.0f);
        g.setColour (accent);
        g.fillPath (tri);

        if (playing)
        {
            const auto& ds = getState (layer, slot);

            // Granos vivos: X = posicion, Y = panorama, tamano/opacidad = envolvente
            for (int i = 0; i < granular::kMaxGrains; ++i)
            {
                const float a = ds.gAlpha[(size_t) i].load (std::memory_order_relaxed);
                if (a < 0.02f)
                    continue;

                const float gx = wave.getX() + juce::jlimit (0.0f, 1.0f, ds.gPos[(size_t) i].load (std::memory_order_relaxed)) * wave.getWidth();
                const float gy = cy - juce::jlimit (-1.0f, 1.0f, ds.gPan[(size_t) i].load (std::memory_order_relaxed)) * wave.getHeight() * 0.42f;
                const float r  = 1.6f + a * 3.6f;
                const bool reversed = ds.gRev[(size_t) i].load (std::memory_order_relaxed) > 0.5f;

                g.setColour (accent.withAlpha (0.14f * a));
                g.fillEllipse (gx - r * 2.0f, gy - r * 2.0f, r * 4.0f, r * 4.0f);

                if (reversed)
                {
                    // Granos invertidos: anillo hueco con una marca hacia la izquierda
                    g.setColour (juce::Colour (0xff5cd0e8).withAlpha (0.35f + 0.60f * a));
                    g.drawEllipse (gx - r, gy - r, r * 2.0f, r * 2.0f, 1.4f);
                    g.drawLine (gx - r * 2.4f, gy, gx - r, gy, 1.2f);
                }
                else
                {
                    g.setColour (juce::Colours::white.withAlpha (0.25f + 0.65f * a));
                    g.fillEllipse (gx - r * 0.5f, gy - r * 0.5f, r, r);
                    g.setColour (accent.withAlpha (0.30f + 0.60f * a));
                    g.fillEllipse (gx - r, gy - r, r * 2.0f, r * 2.0f);
                }
            }

            // Cabezal de recorrido (incluye Scan Speed y modulaciones)
            const float hx = wave.getX() + juce::jlimit (0.0f, 1.0f, ds.head.load (std::memory_order_relaxed)) * wave.getWidth();
            g.setColour (juce::Colours::white.withAlpha (0.16f));
            g.fillRect (hx - 2.0f, wave.getY(), 4.0f, wave.getHeight());
            g.setColour (juce::Colours::white.withAlpha (0.92f));
            g.drawVerticalLine (juce::roundToInt (hx), wave.getY(), wave.getBottom());
        }
    }

private:
    juce::Rectangle<float> getWaveArea() const
    {
        return getLocalBounds().toFloat().reduced (5.0f).withTrimmedTop (16.0f);
    }

    void setPositionFromX (float x)
    {
        const auto wave = getWaveArea();
        if (posParam == nullptr || wave.getWidth() < 1.0f)
            return;

        const float v = juce::jlimit (0.0f, 1.0f, (x - wave.getX()) / wave.getWidth());
        posParam->setValueNotifyingHost (posParam->convertTo0to1 (v));
    }

    void rebuildPeaksIfNeeded (const std::shared_ptr<const SamplerData>& data, int width)
    {
        width = juce::jmax (1, width);
        if (cachedData == data && cachedWidth == width)
            return;

        cachedData = data;
        cachedWidth = width;
        colMin.assign ((size_t) width, 0.0f);
        colMax.assign ((size_t) width, 0.0f);

        constexpr int kB = SamplerData::kPeakBuckets;
        for (int x = 0; x < width; ++x)
        {
            const int b0 = juce::jlimit (0, kB - 1, (x * kB) / width);
            const int b1 = juce::jlimit (b0 + 1, kB, ((x + 1) * kB) / width);
            float mn = 1.0f, mx = -1.0f;
            for (int b = b0; b < b1; ++b)
            {
                mn = std::min (mn, data->peaksMin[(size_t) b]);
                mx = std::max (mx, data->peaksMax[(size_t) b]);
            }
            colMin[(size_t) x] = mn;
            colMax[(size_t) x] = mx;
        }
    }

    void timerCallback() override
    {
        const int w = getState (layer, slot).writes.load (std::memory_order_relaxed);
        if (w != lastWrites)
        {
            lastWrites = w;
            idleTicks = 0;
        }
        else if (idleTicks < 99)
        {
            ++idleTicks;
        }

        const bool nowPlaying = (idleTicks < 4);
        if (nowPlaying || playing || dragging)
        {
            playing = nowPlaying;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    DataGetter  getData;
    StateGetter getState;
    DropFn      onFileDrop;

    int layer = 0;
    int slot = 0;
    std::atomic<float>* onRaw  = nullptr;
    std::atomic<float>* posRaw = nullptr;
    juce::RangedAudioParameter* posParam = nullptr;

    std::shared_ptr<const SamplerData> cachedData;
    int cachedWidth = 0;
    std::vector<float> colMin, colMax;

    int lastWrites = -1;
    int idleTicks = 99;
    bool playing = false;
    bool dragHover = false;
    bool dragging = false;
};
