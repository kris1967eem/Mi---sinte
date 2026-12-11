#pragma once
// ============================================================================
//  LfoWaveDisplay.h  -  Visor interactivo de forma de onda para cada LFO
//
//  - Dibuja la forma seleccionada: Sin, Tri, Saw, Sqr, S&H o la onda real de
//    2048 muestras cargada en modo Custom.
//  - Muestra una marca vertical con el punto de inicio del parametro PHASE.
//  - Clic para elegir forma de onda (o cargar archivo Custom).
//  - Arrastrar y soltar .wav/.aif/.aiff/.flac encima para cargarlo como Custom.
// ============================================================================
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>

class LfoWaveDisplay final : public juce::Component,
                             public juce::FileDragAndDropTarget,
                             private juce::Timer
{
public:
    using TableGetter   = std::function<const std::atomic<float>* (int)>;
    using LoadedGetter  = std::function<bool (int)>;
    using NameGetter    = std::function<juce::String (int)>;
    using DropFn        = std::function<void (int, const juce::File&)>;
    using LoadRequestFn = std::function<void (int)>;

    LfoWaveDisplay() = default;
    ~LfoWaveDisplay() override { stopTimer(); }

    void setup (juce::AudioProcessorValueTreeState& state,
                int index,
                TableGetter tableGetterFn,
                LoadedGetter loadedGetterFn,
                NameGetter nameGetterFn,
                DropFn onDropFn,
                LoadRequestFn onLoadReqFn)
    {
        lfoIndex       = index;
        getTable       = std::move (tableGetterFn);
        isCustomLoaded = std::move (loadedGetterFn);
        getCustomName  = std::move (nameGetterFn);
        onFileDrop     = std::move (onDropFn);
        onLoadRequest  = std::move (onLoadReqFn);

        const juce::String n (lfoIndex + 1);
        waveParam = state.getParameter ("lfo" + n + "wave");
        waveRaw   = state.getRawParameterValue ("lfo" + n + "wave");
        phaseRaw  = state.getRawParameterValue ("lfo" + n + "phase");
        retrigRaw = state.getRawParameterValue ("lfo" + n + "retrig");

        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        repaint();
    }

    void refresh()
    {
        lastWave = -1;
        repaint();
    }

    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        if (files.isEmpty())
            return false;

        const auto ext = juce::File (files[0]).getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac";
    }

    void fileDragEnter (const juce::StringArray&, int, int) override { dragHover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override             { dragHover = false; repaint(); }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        dragHover = false;
        if (! files.isEmpty() && onFileDrop)
            onFileDrop (lfoIndex, juce::File (files[0]));
        refresh();
    }

    void mouseDown (const juce::MouseEvent&) override
    {
        showWaveMenu();
    }

    void visibilityChanged() override
    {
        if (isVisible())
            startTimerHz (24);
        else
            stopTimer();
    }

    void paint (juce::Graphics& g) override
    {
        const juce::Colour cyan (0xff36d8e6);
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);

        g.setColour (juce::Colour (0xff0b0e16));
        g.fillRoundedRectangle (bounds, 5.5f);
        g.setColour (dragHover ? cyan : juce::Colour (0xff2b466b));
        g.drawRoundedRectangle (bounds, 5.5f, dragHover ? 2.0f : 1.1f);

        const int wave = (waveRaw != nullptr)
            ? juce::jlimit (0, 5, (int) waveRaw->load (std::memory_order_relaxed))
            : 0;
        const float phase01 = (phaseRaw != nullptr)
            ? std::clamp (phaseRaw->load (std::memory_order_relaxed) / 360.0f, 0.0f, 1.0f)
            : 0.0f;
        const bool retrig = (retrigRaw != nullptr)
            && (retrigRaw->load (std::memory_order_relaxed) > 0.5f);

        static const char* kWaveLabels[6] = { "SIN", "TRI", "SAW", "SQR", "S&H", "CUSTOM" };
        juce::String badge = kWaveLabels[wave];
        const bool customReady = (isCustomLoaded != nullptr) && isCustomLoaded (lfoIndex);
        if (wave == 5 && customReady && getCustomName != nullptr)
        {
            const auto nm = getCustomName (lfoIndex);
            if (nm.isNotEmpty())
                badge = "CUSTOM: " + nm;
        }

        // Cabecera del visor
        g.setColour (cyan.withAlpha (0.90f));
        g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
        g.drawText (badge,
                    juce::Rectangle<int> (7, 3, juce::jmax (20, getWidth() - 52), 13),
                    juce::Justification::centredLeft, true);

        g.setColour (juce::Colours::white.withAlpha (0.28f));
        g.setFont (juce::Font (juce::FontOptions (8.0f, juce::Font::bold)));
        g.drawText ("CLICK",
                    juce::Rectangle<int> (getWidth() - 44, 3, 38, 13),
                    juce::Justification::centredRight, false);

        const auto area = bounds.reduced (6.0f, 7.0f).withTrimmedTop (11.0f);
        if (area.getWidth() < 8.0f || area.getHeight() < 8.0f)
            return;

        // Rejilla sutil
        const float cy = area.getCentreY();
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawHorizontalLine (juce::roundToInt (cy), area.getX(), area.getRight());
        g.setColour (juce::Colours::white.withAlpha (0.04f));
        for (int q = 1; q <= 3; ++q)
            g.drawVerticalLine (juce::roundToInt (area.getX() + area.getWidth() * ((float) q * 0.25f)),
                                area.getY(), area.getBottom());

        const std::atomic<float>* table = (getTable != nullptr) ? getTable (lfoIndex) : nullptr;
        if (wave == 5 && (! customReady || table == nullptr))
        {
            g.setColour (juce::Colours::white.withAlpha (0.42f));
            g.setFont (juce::Font (juce::FontOptions (10.0f)));
            g.drawText ("Drop 1-cycle WAV or click LOAD",
                        area.toNearestInt(), juce::Justification::centred, true);
        }
        else
        {
            const float amp = area.getHeight() * 0.44f;
            const int steps = juce::jmax (96, (int) area.getWidth() * 2);
            juce::Path path;

            if (wave == 2)
            {
                // Sierra ascendente (-1 -> +1): empieza abajo y cae verticalmente al final del ciclo
                path.startNewSubPath (area.getX(), cy + amp);
                path.lineTo (area.getRight(), cy - amp);
                path.lineTo (area.getRight(), cy + amp);
            }
            else if (wave == 4)
            {
                // Sample & Hold: escalones nitidos
                static constexpr float kShLevels[8] = { 0.68f, -0.46f, 0.92f, -0.86f, 0.30f, -0.22f, 0.78f, -0.64f };
                for (int s = 0; s < 8; ++s)
                {
                    const float x0 = area.getX() + area.getWidth() * ((float) s / 8.0f);
                    const float x1 = area.getX() + area.getWidth() * ((float) (s + 1) / 8.0f);
                    const float y  = cy - kShLevels[s] * amp;
                    if (s == 0) path.startNewSubPath (x0, y);
                    else        path.lineTo (x0, y);
                    path.lineTo (x1, y);
                }
            }
            else
            {
                for (int i = 0; i <= steps; ++i)
                {
                    const float ph = (float) i / (float) steps;
                    float v = 0.0f;
                    switch (wave)
                    {
                        case 0: v = std::sin (juce::MathConstants<float>::twoPi * ph); break;
                        case 1: v = ph < 0.25f ? 4.0f * ph : (ph < 0.75f ? 2.0f - 4.0f * ph : 4.0f * ph - 4.0f); break;
                        case 3: v = ph < 0.5f ? 1.0f : -1.0f; break;
                        case 5:
                        {
                            constexpr int kSize = 2048;
                            const float pos = ph * (float) kSize;
                            const int i0 = ((int) pos) & (kSize - 1);
                            const int i1 = (i0 + 1) & (kSize - 1);
                            const float fr = pos - std::floor (pos);
                            const float a = table[i0].load (std::memory_order_relaxed);
                            const float b = table[i1].load (std::memory_order_relaxed);
                            v = std::clamp (a + (b - a) * fr, -1.0f, 1.0f);
                            break;
                        }
                        default: break;
                    }

                    const float x = area.getX() + area.getWidth() * ph;
                    const float y = cy - v * amp;
                    if (i == 0) path.startNewSubPath (x, y);
                    else        path.lineTo (x, y);
                }
            }

            g.setColour (cyan.withAlpha (0.20f));
            g.strokePath (path, juce::PathStrokeType (3.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (cyan.withAlpha (0.95f));
            g.strokePath (path, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            // Marcador de fase inicial (PHASE)
            const float px = area.getX() + phase01 * area.getWidth();
            const juce::Colour phCol = retrig ? juce::Colour (0xfff2ba49) : juce::Colours::white.withAlpha (0.35f);
            g.setColour (phCol.withAlpha (retrig ? 0.75f : 0.28f));
            g.drawVerticalLine (juce::roundToInt (px), area.getY(), area.getBottom());
            if (retrig)
            {
                juce::Path tri;
                tri.addTriangle (px - 3.5f, area.getY(), px + 3.5f, area.getY(), px, area.getY() + 5.0f);
                g.setColour (phCol);
                g.fillPath (tri);
            }
        }

        if (dragHover)
        {
            g.setColour (juce::Colour (0xff0b0e16).withAlpha (0.85f));
            g.fillRoundedRectangle (bounds.reduced (2.0f), 4.5f);
            g.setColour (cyan);
            g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
            g.drawText ("DROP 1-CYCLE WAVE", bounds.toNearestInt(), juce::Justification::centred);
        }
    }

private:
    void showWaveMenu()
    {
        if (waveParam == nullptr)
            return;

        const int current = (waveRaw != nullptr)
            ? juce::jlimit (0, 5, (int) waveRaw->load (std::memory_order_relaxed))
            : 0;

        juce::String customItem ("Custom");
        if (isCustomLoaded != nullptr && isCustomLoaded (lfoIndex) && getCustomName != nullptr)
        {
            const auto nm = getCustomName (lfoIndex);
            if (nm.isNotEmpty())
                customItem << " (" << nm << ")";
        }

        juce::PopupMenu menu;
        menu.addItem (1, "Sin",      true, current == 0);
        menu.addItem (2, "Tri",      true, current == 1);
        menu.addItem (3, "Saw",      true, current == 2);
        menu.addItem (4, "Sqr",      true, current == 3);
        menu.addItem (5, "S&H",      true, current == 4);
        menu.addItem (6, customItem, true, current == 5);
        menu.addSeparator();
        menu.addItem (7, "Load Custom Wave...", true, false);

        juce::Component::SafePointer<LfoWaveDisplay> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                            [safe] (int result)
        {
            if (safe == nullptr || result <= 0)
                return;

            if (result == 7)
            {
                if (safe->onLoadRequest)
                    safe->onLoadRequest (safe->lfoIndex);
                return;
            }

            if (auto* param = safe->waveParam)
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost (param->convertTo0to1 (static_cast<float> (result - 1)));
                param->endChangeGesture();
            }
            safe->repaint();
        });
    }

    void timerCallback() override
    {
        const int w = (waveRaw != nullptr) ? (int) waveRaw->load (std::memory_order_relaxed) : 0;
        const float ph = (phaseRaw != nullptr) ? phaseRaw->load (std::memory_order_relaxed) : 0.0f;
        const bool r = (retrigRaw != nullptr) && (retrigRaw->load (std::memory_order_relaxed) > 0.5f);
        const bool cl = (isCustomLoaded != nullptr) && isCustomLoaded (lfoIndex);

        if (w != lastWave || std::abs (ph - lastPhase) > 0.25f || r != lastRetrig || cl != lastCustomLoaded)
        {
            lastWave = w;
            lastPhase = ph;
            lastRetrig = r;
            lastCustomLoaded = cl;
            repaint();
        }
    }

    int lfoIndex = 0;
    juce::RangedAudioParameter* waveParam = nullptr;
    std::atomic<float>* waveRaw   = nullptr;
    std::atomic<float>* phaseRaw  = nullptr;
    std::atomic<float>* retrigRaw = nullptr;

    TableGetter   getTable;
    LoadedGetter  isCustomLoaded;
    NameGetter    getCustomName;
    DropFn        onFileDrop;
    LoadRequestFn onLoadRequest;

    int   lastWave = -1;
    float lastPhase = -1.0f;
    bool  lastRetrig = false;
    bool  lastCustomLoaded = false;
    bool  dragHover = false;
};
