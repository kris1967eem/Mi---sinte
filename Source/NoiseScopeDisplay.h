#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

// Buffer lock-free de un solo productor (hilo de audio) y un solo consumidor (UI)
// para capturar la salida real post-filtro del bus de NOISE.
class NoiseScopeBuffer
{
public:
    static constexpr int kRingSize = 2048;
    static constexpr std::uint32_t kMask = static_cast<std::uint32_t> (kRingSize - 1);

    void setCaptureEnabled (bool enabled) noexcept
    {
        captureEnabled.store (enabled, std::memory_order_relaxed);
    }

    bool isCaptureEnabled() const noexcept
    {
        return captureEnabled.load (std::memory_order_relaxed);
    }

    std::uint32_t getWritePos() const noexcept
    {
        return writePos.load (std::memory_order_acquire);
    }

    void pushStereo (const float* left, const float* right, int numSamples) noexcept
    {
        if (! captureEnabled.load (std::memory_order_relaxed) || left == nullptr || numSamples <= 0)
            return;

        std::uint32_t w = writePos.load (std::memory_order_relaxed);
        if (right != nullptr)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const float mono = 0.5f * (left[i] + right[i]);
                samples[static_cast<size_t> (w & kMask)].store (mono, std::memory_order_relaxed);
                ++w;
            }
        }
        else
        {
            for (int i = 0; i < numSamples; ++i)
            {
                samples[static_cast<size_t> (w & kMask)].store (left[i], std::memory_order_relaxed);
                ++w;
            }
        }
        writePos.store (w, std::memory_order_release);
    }

    void copyRecent (float* dest, int count) const noexcept
    {
        if (dest == nullptr || count <= 0)
            return;

        const int clamped = std::clamp (count, 1, kRingSize);
        const std::uint32_t endPos = writePos.load (std::memory_order_acquire);
        const std::uint32_t startPos = endPos - static_cast<std::uint32_t> (clamped);

        for (int i = 0; i < clamped; ++i)
        {
            const std::uint32_t idx = (startPos + static_cast<std::uint32_t> (i)) & kMask;
            dest[i] = samples[static_cast<size_t> (idx)].load (std::memory_order_relaxed);
        }
    }

private:
    std::array<std::atomic<float>, static_cast<size_t> (kRingSize)> samples {};
    std::atomic<std::uint32_t> writePos { 0u };
    std::atomic<bool> captureEnabled { false };
};

// Boton de congelar/reanudar con la estetica exacta del orb amarillo de VOL/PAN
// (solo la esfera luminosa, sin carril de slider).
// Toggle ON  = activo (captura en vivo, orb ambar encendido).
// Toggle OFF = congelado / pausado (0% CPU, orb apagado).
class NoiseScopeOrbButton : public juce::Button
{
public:
    NoiseScopeOrbButton()
        : juce::Button ("NoiseScopeFreeze")
    {
        setClickingTogglesState (true);
        setToggleState (true, juce::dontSendNotification);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setRepaintsOnMouseActivity (true);
    }

    void paintButton (juce::Graphics& g, bool shouldDrawButtonAsHighlighted,
                      bool shouldDrawButtonAsDown) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const float cx = bounds.getCentreX();
        const float cy = bounds.getCentreY();
        const float side = juce::jmin (bounds.getWidth(), bounds.getHeight());
        if (side <= 4.0f)
            return;

        const bool live = getToggleState();
        const juce::Colour amber (0xfff2ba49);
        const float pressScale = shouldDrawButtonAsDown ? 0.92f : 1.0f;
        const float coreR = side * 0.30f * pressScale;

        if (live)
        {
            // Halo exterior ambar suave identico al orb de VOL/PAN
            const float haloR = side * (shouldDrawButtonAsHighlighted ? 0.50f : 0.46f);
            juce::ColourGradient halo (amber.withAlpha (shouldDrawButtonAsHighlighted ? 0.44f : 0.32f),
                                       cx, cy,
                                       amber.withAlpha (0.0f),
                                       cx + haloR, cy,
                                       true);
            g.setGradientFill (halo);
            g.fillEllipse (cx - haloR, cy - haloR, haloR * 2.0f, haloR * 2.0f);

            // Esfera dorada/ambar
            juce::ColourGradient body (amber.brighter (0.32f),
                                       cx - coreR * 0.25f, cy - coreR * 0.28f,
                                       amber.darker (0.22f),
                                       cx + coreR * 0.72f, cy + coreR * 0.75f,
                                       true);
            g.setGradientFill (body);
            g.fillEllipse (cx - coreR, cy - coreR, coreR * 2.0f, coreR * 2.0f);

            // Brillo central calido caracteristico del orb de VOL/PAN
            const float specR = coreR * 0.56f;
            juce::ColourGradient spec (juce::Colour (0xfffffae0),
                                       cx - coreR * 0.14f, cy - coreR * 0.16f,
                                       amber.withAlpha (0.0f),
                                       cx + specR * 0.85f, cy + specR * 0.85f,
                                       true);
            g.setGradientFill (spec);
            g.fillEllipse (cx - coreR * 0.14f - specR, cy - coreR * 0.16f - specR,
                           specR * 2.0f, specR * 2.0f);

            if (shouldDrawButtonAsHighlighted)
            {
                g.setColour (juce::Colours::white.withAlpha (0.45f));
                g.drawEllipse (cx - coreR, cy - coreR, coreR * 2.0f, coreR * 2.0f, 0.9f);
            }
        }
        else
        {
            // Estado congelado (0% CPU): esfera gris apagada sin halo ambar
            juce::ColourGradient body (juce::Colour (0xff434957),
                                       cx - coreR * 0.25f, cy - coreR * 0.25f,
                                       juce::Colour (0xff232730),
                                       cx + coreR * 0.75f, cy + coreR * 0.75f,
                                       true);
            g.setGradientFill (body);
            g.fillEllipse (cx - coreR, cy - coreR, coreR * 2.0f, coreR * 2.0f);

            g.setColour (shouldDrawButtonAsHighlighted
                             ? amber.withAlpha (0.55f)
                             : juce::Colour (0xff5c6475));
            g.drawEllipse (cx - coreR, cy - coreR, coreR * 2.0f, coreR * 2.0f, 1.0f);

            const float dotR = coreR * 0.34f;
            g.setColour (juce::Colours::white.withAlpha (shouldDrawButtonAsHighlighted ? 0.38f : 0.18f));
            g.fillEllipse (cx - dotR, cy - dotR, dotR * 2.0f, dotR * 2.0f);
        }
    }
};

// Osciloscopio real post-filtro del generador NOISE.
// Replica exactamente el fondo, borde, cuadricula, color y degradado de FilterResponseDisplay.
class NoiseScopeDisplay : public juce::Component, private juce::Timer
{
public:
    explicit NoiseScopeDisplay (NoiseScopeBuffer& bufferRef)
        : scope (bufferRef)
    {
        setOpaque (false);
    }

    ~NoiseScopeDisplay() override
    {
        stopTimer();
        scope.setCaptureEnabled (false);
    }

    void setFrozen (bool shouldFreeze)
    {
        if (frozen == shouldFreeze)
            return;

        frozen = shouldFreeze;
        syncRunningState();
        repaint();
    }

    bool isFrozen() const noexcept { return frozen; }

    void visibilityChanged() override
    {
        syncRunningState();
    }

    void parentHierarchyChanged() override
    {
        syncRunningState();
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
        if (area.getWidth() <= 16.0f || area.getHeight() <= 16.0f)
            return;

        // Cuadricula identica a FilterResponseDisplay
        g.setColour (juce::Colours::white.withAlpha (0.045f));
        for (int i = 1; i < 6; ++i)
        {
            const float gx = area.getX() + area.getWidth() * (static_cast<float> (i) / 6.0f);
            g.drawVerticalLine (juce::roundToInt (gx), area.getY(), area.getBottom());
        }
        for (int i = 1; i < 4; ++i)
        {
            const float gy = area.getY() + area.getHeight() * (static_cast<float> (i) / 4.0f);
            g.drawHorizontalLine (juce::roundToInt (gy), area.getX(), area.getRight());
        }

        const float midY = area.getCentreY();
        g.setColour (juce::Colours::white.withAlpha (0.09f));
        g.drawHorizontalLine (juce::roundToInt (midY), area.getX(), area.getRight());

        const float halfH = area.getHeight() * 0.46f;
        const juce::Colour amber (0xfff2ba49);

        const int cols = juce::jlimit (64, 300, juce::roundToInt (area.getWidth()));
        juce::Path curve;
        float minY = area.getBottom();

        const bool hasSignal = ! lastWasFlat;
        if (hasSignal)
        {
            constexpr float kDisplayGain = 2.0f;
            for (int c = 0; c < cols; ++c)
            {
                const int s0 = (c * kWindowSamples) / cols;
                const int s1 = std::max (s0 + 1, ((c + 1) * kWindowSamples) / cols);

                float vMin = displaySamples[static_cast<size_t> (s0)];
                float vMax = vMin;
                int minIdx = s0;
                int maxIdx = s0;

                for (int s = s0 + 1; s < s1 && s < kWindowSamples; ++s)
                {
                    const float v = displaySamples[static_cast<size_t> (s)];
                    if (v < vMin) { vMin = v; minIdx = s; }
                    if (v > vMax) { vMax = v; maxIdx = s; }
                }

                const float x = area.getX() + area.getWidth() * (static_cast<float> (c) / static_cast<float> (cols - 1));
                const float yA = midY - std::clamp ((minIdx <= maxIdx ? vMin : vMax) * kDisplayGain, -1.0f, 1.0f) * halfH;
                const float yB = midY - std::clamp ((minIdx <= maxIdx ? vMax : vMin) * kDisplayGain, -1.0f, 1.0f) * halfH;

                minY = std::min (minY, std::min (yA, yB));
                if (c == 0)
                    curve.startNewSubPath (x, yA);
                else
                    curve.lineTo (x, yA);

                if (std::abs (yB - yA) > 0.35f)
                    curve.lineTo (x, yB);
            }
        }
        else
        {
            minY = midY;
            curve.startNewSubPath (area.getX(), midY);
            curve.lineTo (area.getRight(), midY);
        }

        // Relleno vertical degradado y resplandor de 3 capas coherente con FilterResponseDisplay
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (area.toNearestInt().expanded (1, 1));

        juce::Path fill (curve);
        fill.lineTo (area.getRight(), area.getBottom());
        fill.lineTo (area.getX(), area.getBottom());
        fill.closeSubPath();

        const float gradTopY = juce::jmax (area.getY(), minY);
        juce::ColourGradient grad (amber.withAlpha (0.34f), 0.0f, gradTopY,
                                   amber.withAlpha (0.00f), 0.0f, area.getBottom(), false);
        g.setGradientFill (grad);
        g.fillPath (fill);

        g.setColour (amber.withAlpha (0.16f));
        g.strokePath (curve, juce::PathStrokeType (4.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (amber.withAlpha (0.32f));
        g.strokePath (curve, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (amber.brighter (0.35f));
        g.strokePath (curve, juce::PathStrokeType (1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

private:
    static constexpr int kWindowSamples = 1024;

    void syncRunningState()
    {
        const bool shouldRun = isShowing() && ! frozen;
        scope.setCaptureEnabled (shouldRun);

        if (shouldRun)
        {
            if (! isTimerRunning())
                startTimerHz (30);
        }
        else
        {
            stopTimer();
        }
    }

    void timerCallback() override
    {
        if (! isShowing() || frozen)
        {
            syncRunningState();
            return;
        }

        const std::uint32_t curPos = scope.getWritePos();
        if (curPos == lastWritePos)
            return;
        lastWritePos = curPos;

        scope.copyRecent (displaySamples.data(), kWindowSamples);

        float maxAbs = 0.0f;
        for (int i = 0; i < kWindowSamples; ++i)
        {
            float v = displaySamples[static_cast<size_t> (i)];
            if (! std::isfinite (v))
            {
                v = 0.0f;
                displaySamples[static_cast<size_t> (i)] = 0.0f;
            }
            const float a = std::abs (v);
            if (a > maxAbs)
                maxAbs = a;
        }

        const bool isFlat = (maxAbs < 1.0e-5f);
        if (isFlat && lastWasFlat)
            return;

        if (isFlat)
            displaySamples.fill (0.0f);

        lastWasFlat = isFlat;
        repaint();
    }

    NoiseScopeBuffer& scope;
    std::array<float, static_cast<size_t> (kWindowSamples)> displaySamples {};
    std::uint32_t lastWritePos = 0u;
    bool frozen = false;
    bool lastWasFlat = true;
};
