#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <cmath>
#include "DiffraktParams.h"

class MainPage final : public juce::Component, private juce::Timer
{
public:
    static constexpr int kDesignW = 1000;
    static constexpr int kDesignH = 478;

    MainPage()
    {
        for (int i = 0; i < kNumCategories; ++i)
        {
            auto& btn = categoryBtns[(size_t) i];
            btn.setButtonText (kCategoryNames[(size_t) i]);
            btn.setOnColour (diffrakt::kWarmWhite, juce::Colour (0xff12141a));
            btn.setGlowColour (diffrakt::kWarmGlow);
            btn.setFontScale (0.44f);
            btn.setClickingTogglesState (false);
            btn.onClick = [this, i] { selectCategory (i); };
            addAndMakeVisible (btn);
        }

        ambientFxBtn.setButtonText ("BG FX ON");
        ambientFxBtn.setOnColour (diffrakt::kWarmWhite, juce::Colour (0xff12141a));
        ambientFxBtn.setGlowColour (diffrakt::kWarmGlow);
        ambientFxBtn.setFontScale (0.44f);
        ambientFxBtn.setClickingTogglesState (true);
        ambientFxBtn.setToggleState (true, juce::dontSendNotification);
        ambientFxBtn.onClick = [this]
        {
            ambientEnabled = ambientFxBtn.getToggleState();
            ambientFxBtn.setButtonText (ambientEnabled ? "BG FX ON" : "BG FX OFF");
            updateTimerState();
            repaint();
        };
        addAndMakeVisible (ambientFxBtn);

        selectCategory (0);
    }

    ~MainPage() override
    {
        stopTimer();
    }

    void visibilityChanged() override
    {
        updateTimerState();
    }

    void paint (juce::Graphics& g) override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (float v) { return juce::roundToInt (v * s); };
        const auto bounds = getLocalBounds().toFloat();

        // Fondo base oscuro
        juce::ColourGradient baseGrad (juce::Colour (0xff0f1116), 0.0f, 0.0f,
                                       juce::Colour (0xff14171f), 0.0f, bounds.getBottom(), false);
        g.setGradientFill (baseGrad);
        g.fillAll();

        // Animacion ambiental reactiva opcional (suave y de bajo consumo)
        if (ambientEnabled)
        {
            const auto catCol = categoryAccent (selectedCategory);
            const float cx1 = bounds.getWidth()  * (0.28f + 0.14f * std::sin (animPhase * 0.55f));
            const float cy1 = bounds.getHeight() * (0.45f + 0.18f * std::cos (animPhase * 0.42f));
            const float r1  = bounds.getWidth()  * 0.38f;
            juce::ColourGradient glow1 (catCol.withAlpha (0.09f), cx1, cy1,
                                        catCol.withAlpha (0.0f), cx1 + r1, cy1, true);
            g.setGradientFill (glow1);
            g.fillRect (bounds);

            const float cx2 = bounds.getWidth()  * (0.72f + 0.12f * std::cos (animPhase * 0.37f));
            const float cy2 = bounds.getHeight() * (0.56f + 0.16f * std::sin (animPhase * 0.51f));
            const float r2  = bounds.getWidth()  * 0.34f;
            juce::ColourGradient glow2 (diffrakt::kWarmGlow.withAlpha (0.06f), cx2, cy2,
                                        diffrakt::kWarmGlow.withAlpha (0.0f), cx2 + r2, cy2, true);
            g.setGradientFill (glow2);
            g.fillRect (bounds);

            // Anillos concentricos sutiles en el centro del navegador
            const float pcx = (float) S (492.0f);
            const float pcy = (float) S (246.0f);
            for (int ring = 0; ring < 3; ++ring)
            {
                const float pulse = 0.5f + 0.5f * std::sin (animPhase * 0.9f + (float) ring * 1.4f);
                const float rr = (58.0f + (float) ring * 34.0f + pulse * 6.0f) * s;
                g.setColour (catCol.withAlpha (0.055f + 0.035f * pulse));
                g.drawEllipse (pcx - rr, pcy - rr, rr * 2.0f, rr * 2.0f, 1.0f);
            }
        }

        auto drawGlass = [&] (int x, int y, int w, int h, const juce::String& title)
        {
            const auto r = juce::Rectangle<float> ((float) S ((float) x), (float) S ((float) y),
                                                   (float) S ((float) w), (float) S ((float) h));
            const float rad = 9.0f * s;
            g.setColour (juce::Colours::black.withAlpha (0.28f));
            g.drawRoundedRectangle (r.expanded (1.0f), rad + 1.0f, 1.8f);

            juce::ColourGradient glass (juce::Colour (0xff191c22).withAlpha (0.90f), r.getX(), r.getY(),
                                        juce::Colour (0xff121419).withAlpha (0.92f), r.getX(), r.getBottom(), false);
            g.setGradientFill (glass);
            g.fillRoundedRectangle (r, rad);

            juce::ColourGradient rim (juce::Colour (0xff3c414d), r.getX(), r.getY(),
                                      juce::Colour (0xff252932), r.getX(), r.getBottom(), false);
            g.setGradientFill (rim);
            g.drawRoundedRectangle (r, rad, 1.1f);

            if (title.isNotEmpty())
            {
                g.setColour (juce::Colours::white.withAlpha (0.72f));
                g.setFont (juce::Font (juce::FontOptions (10.5f * s, juce::Font::bold)));
                g.drawText (title, S ((float) (x + 12)), S ((float) (y + 8)), S ((float) (w - 24)), S (16.0f),
                            juce::Justification::centredLeft);
            }
        };

        // Columna izquierda: Folders / Categories
        drawGlass (12, 12, 210, 454, "CATEGORIES");

        // Indicador de color de cada categoria
        for (int i = 0; i < kNumCategories; ++i)
        {
            const auto b = categoryBtns[(size_t) i].getBounds().toFloat();
            const bool isSel = (i == selectedCategory);
            const auto dotCol = categoryAccent (i);
            const float d = 5.5f * s;
            g.setColour (dotCol.withAlpha (isSel ? 0.95f : 0.45f));
            g.fillEllipse (b.getX() - 10.0f * s, b.getCentreY() - d * 0.5f, d, d);
        }

        // Columna central: Preset Browser
        drawGlass (232, 12, 520, 454, "PRESET BROWSER");

        // Barra de encabezados de columnas
        const auto hdr = juce::Rectangle<float> ((float) S (244.0f), (float) S (40.0f),
                                                 (float) S (496.0f), (float) S (22.0f));
        g.setColour (juce::Colour (0xff101218));
        g.fillRoundedRectangle (hdr, 4.0f * s);
        g.setColour (juce::Colour (0xff2b303c));
        g.drawRoundedRectangle (hdr, 4.0f * s, 0.8f);

        g.setColour (juce::Colours::white.withAlpha (0.48f));
        g.setFont (juce::Font (juce::FontOptions (9.2f * s, juce::Font::bold)));
        g.drawText ("NAME",     S (256.0f), S (40.0f), S (200.0f), S (22.0f), juce::Justification::centredLeft);
        g.drawText ("BANK",     S (456.0f), S (40.0f), S (100.0f), S (22.0f), juce::Justification::centredLeft);
        g.drawText ("CATEGORY", S (556.0f), S (40.0f), S (100.0f), S (22.0f), juce::Justification::centredLeft);
        g.drawText ("AUTHOR",   S (656.0f), S (40.0f), S (76.0f),  S (22.0f), juce::Justification::centredLeft);

        // Estado vacio limpio (sin presets aun)
        const float cx = (float) S (492.0f);
        const float cy = (float) S (224.0f);
        const auto accent = categoryAccent (selectedCategory);

        juce::Path prism;
        prism.startNewSubPath (cx, cy - 26.0f * s);
        prism.lineTo (cx + 28.0f * s, cy + 16.0f * s);
        prism.lineTo (cx - 28.0f * s, cy + 16.0f * s);
        prism.closeSubPath();
        g.setColour (accent.withAlpha (0.10f));
        g.fillPath (prism);
        g.setColour (diffrakt::kWarmWhite.withAlpha (0.42f));
        g.strokePath (prism, juce::PathStrokeType (1.4f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        g.setColour (accent.withAlpha (0.65f));
        g.drawLine (cx - 40.0f * s, cy - 2.0f * s, cx - 10.0f * s, cy - 2.0f * s, 1.3f * s);
        g.drawLine (cx + 10.0f * s, cy - 2.0f * s, cx + 40.0f * s, cy - 11.0f * s, 1.1f * s);
        g.setColour (diffrakt::kWarmGlow.withAlpha (0.55f));
        g.drawLine (cx + 10.0f * s, cy + 2.0f * s, cx + 40.0f * s, cy + 10.0f * s, 1.1f * s);

        g.setColour (juce::Colours::white.withAlpha (0.82f));
        g.setFont (juce::Font (juce::FontOptions (14.5f * s, juce::Font::bold)));
        g.drawText ("No presets yet", S (260.0f), S (262.0f), S (464.0f), S (22.0f), juce::Justification::centred);

        g.setColour (juce::Colours::white.withAlpha (0.46f));
        g.setFont (juce::Font (juce::FontOptions (10.5f * s)));
        g.drawText ("Preset browser ready for future updates",
                    S (260.0f), S (286.0f), S (464.0f), S (18.0f), juce::Justification::centred);

        g.setColour (accent.withAlpha (0.65f));
        g.setFont (juce::Font (juce::FontOptions (9.5f * s, juce::Font::bold)));
        g.drawText ("FILTER: " + juce::String (kCategoryNames[(size_t) selectedCategory]),
                    S (260.0f), S (310.0f), S (464.0f), S (16.0f), juce::Justification::centred);

        // Columna derecha: Inspector + Bg FX toggle
        drawGlass (762, 12, 226, 454, "PATCH INFO");

        const auto infoCard = juce::Rectangle<float> ((float) S (774.0f), (float) S (40.0f),
                                                      (float) S (202.0f), (float) S (116.0f));
        g.setColour (juce::Colour (0xff101218));
        g.fillRoundedRectangle (infoCard, 6.0f * s);
        g.setColour (juce::Colour (0xff2b303c));
        g.drawRoundedRectangle (infoCard, 6.0f * s, 0.9f);

        g.setColour (diffrakt::kWarmWhite.withAlpha (0.90f));
        g.setFont (juce::Font (juce::FontOptions (13.0f * s, juce::Font::bold)));
        g.drawText ("Default Init", S (786.0f), S (52.0f), S (178.0f), S (20.0f), juce::Justification::centredLeft);

        g.setColour (juce::Colours::white.withAlpha (0.45f));
        g.setFont (juce::Font (juce::FontOptions (9.5f * s)));
        g.drawText ("Bank: Factory (Empty)", S (786.0f), S (78.0f), S (178.0f), S (16.0f), juce::Justification::centredLeft);
        g.drawText ("Category: " + juce::String (kCategoryNames[(size_t) selectedCategory]),
                    S (786.0f), S (96.0f), S (178.0f), S (16.0f), juce::Justification::centredLeft);
        g.drawText ("Slots: 4 Assignable + SMPL + NSE",
                    S (786.0f), S (114.0f), S (178.0f), S (16.0f), juce::Justification::centredLeft);
        g.drawText ("Save/Load coming in future update",
                    S (786.0f), S (132.0f), S (178.0f), S (16.0f), juce::Justification::centredLeft);

        // Separador inferior del panel derecho
        g.setColour (juce::Colour (0xff2b303c));
        g.drawHorizontalLine (S (394.0f), (float) S (774.0f), (float) S (976.0f));

        g.setColour (juce::Colours::white.withAlpha (0.52f));
        g.setFont (juce::Font (juce::FontOptions (9.2f * s, juce::Font::bold)));
        g.drawText ("AMBIENT BACKGROUND", S (774.0f), S (404.0f), S (202.0f), S (16.0f), juce::Justification::centredLeft);
    }

    void resized() override
    {
        const float s = (float) getWidth() / (float) kDesignW;
        auto S = [s] (float v) { return juce::roundToInt (v * s); };

        for (int i = 0; i < kNumCategories; ++i)
        {
            categoryBtns[(size_t) i].setBounds (S (36.0f), S (42.0f + (float) i * 36.0f), S (172.0f), S (28.0f));
        }

        ambientFxBtn.setBounds (S (774.0f), S (424.0f), S (202.0f), S (26.0f));
    }

private:
    static constexpr int kNumCategories = 9;
    static constexpr const char* kCategoryNames[kNumCategories] = {
        "ALL", "BASS", "LEADS", "PADS", "KEYS", "PLUCKS", "FX", "ARP / SEQ", "USER"
    };

    static juce::Colour categoryAccent (int index) noexcept
    {
        static const juce::uint32 colours[kNumCategories] = {
            0xfffff2dc, // ALL (warm white)
            0xfff5842a, // BASS (VA orange)
            0xff36d8e6, // LEADS (WT cyan)
            0xffb48cff, // PADS (violet)
            0xfff2ba49, // KEYS (amber)
            0xff8be04e, // PLUCKS (FM green)
            0xffe85ca8, // FX (GRA pink)
            0xff2ee6a6, // ARP / SEQ (FRK mint)
            0xffffb86b  // USER (warm glow)
        };
        return juce::Colour (colours[(size_t) juce::jlimit (0, kNumCategories - 1, index)]);
    }

    void selectCategory (int index)
    {
        selectedCategory = juce::jlimit (0, kNumCategories - 1, index);
        for (int i = 0; i < kNumCategories; ++i)
            categoryBtns[(size_t) i].setToggleState (i == selectedCategory, juce::dontSendNotification);
        repaint();
    }

    void updateTimerState()
    {
        if (isVisible() && ambientEnabled)
            startTimerHz (30);
        else
            stopTimer();
    }

    void timerCallback() override
    {
        animPhase += 0.032f;
        if (animPhase > juce::MathConstants<float>::twoPi * 100.0f)
            animPhase -= juce::MathConstants<float>::twoPi * 100.0f;
        repaint();
    }

    std::array<FlatPillButton, kNumCategories> categoryBtns;
    FlatPillButton ambientFxBtn { "BG FX ON" };
    int selectedCategory = 0;
    bool ambientEnabled = true;
    float animPhase = 0.0f;
};
