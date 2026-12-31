#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include "PluginProcessor.h"

// Mapa compacto del multisample en el panel SAMPLER. Admite arrastrar muestras.
class MultisampleMiniMap final : public juce::Component,
                                 public juce::FileDragAndDropTarget,
                                 private juce::Timer
{
public:
    explicit MultisampleMiniMap (MiSinteProcessor& p) : proc (p) { startTimerHz (8); }

    std::function<void()> onEdit;

    bool isInterestedInFileDrag (const juce::StringArray& paths) override
    {
        for (const auto& p : paths)
            if (juce::File (p).isDirectory() || juce::File (p).hasFileExtension ("wav;aif;aiff;flac;ogg;mp3"))
                return true;
        return false;
    }

    void fileDragEnter (const juce::StringArray&, int x, int) override { hoverKey = keyAt ((float) x); repaint(); }
    void fileDragMove (const juce::StringArray&, int x, int) override  { hoverKey = keyAt ((float) x); repaint(); }
    void fileDragExit (const juce::StringArray&) override              { hoverKey = -1; repaint(); }

    void filesDropped (const juce::StringArray& paths, int x, int) override
    {
        hoverKey = -1;
        if (paths.size() == 1 && juce::File (paths[0]).isDirectory())
        {
            proc.loadMultisampleFolder (juce::File (paths[0]));
            return;
        }
        juce::Array<juce::File> files;
        for (const auto& p : paths)
            if (juce::File (p).existsAsFile())
                files.add (juce::File (p));
        if (! files.isEmpty())
            proc.addMultisampleFiles (files, keyAt ((float) x));
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (onEdit != nullptr)
            onEdit();
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
    {
        if (w.deltaY == 0.0f)
            return;
        firstRow += w.deltaY > 0.0f ? -1 : 1; // se limita al dibujar
        repaint();
    }

    // Mismo aspecto que la ventana EDIT: teclado arriba y una linea por muestra
    void paint (juce::Graphics& g) override
    {
        const float u = unit();
        auto area = getLocalBounds().toFloat();
        g.setColour (juce::Colour (0xff15161a));
        g.fillRect (area);

        const auto inst = proc.getMultisample();
        auto keys = area.removeFromTop (30.0f * u);
        const auto corner = keys.removeFromLeft (nameWidth());

        // Solo avisos temporales o problemas, en el hueco junto al teclado
        const auto status = proc.getMultisampleStatus();
        juce::String notice;
        if (hoverKey >= 0)
            notice = "DROP AT " + noteName (hoverKey);
        else if (status.startsWith ("Loading") || status.startsWith ("Error"))
            notice = status;
        else if (status.contains ("missing") || status.contains ("did not fit"))
            notice = "Some files missing";
        g.setColour (juce::Colours::white);
        g.setFont (juce::Font (juce::FontOptions (9.5f * u)));
        g.drawFittedText (notice, corner.reduced (3.0f * u).toNearestInt(), juce::Justification::centredLeft, 2);
        drawKeyboard (g, keys, u);
        area.removeFromTop (2.0f * u);

        g.setColour (juce::Colour (0xff1f2126));
        g.fillRect (area);
        if (inst == nullptr || inst->zones.empty())
        {
            g.setColour (juce::Colours::grey);
            g.setFont (juce::Font (juce::FontOptions (12.0f * u)));
            g.drawText ("Drop samples or a folder here", area, juce::Justification::centred);
            return;
        }

        const float keyW = keys.getWidth() / 128.0f;
        g.setColour (juce::Colours::white.withAlpha (0.12f));
        for (int k = 0; k < 128; k += 12)
            g.drawVerticalLine ((int) (keys.getX() + (float) k * keyW), area.getY(), area.getBottom());

        const float rowH = 17.0f * u;
        const int rows = juce::jmax (1, (int) (area.getHeight() / rowH));
        const int total = (int) inst->zones.size();
        firstRow = juce::jlimit (0, juce::jmax (0, total - rows), firstRow);

        for (int i = firstRow; i < juce::jmin (total, firstRow + rows); ++i)
        {
            const auto& z = inst->zones[(size_t) i];
            const float y = area.getY() + (float) (i - firstRow) * rowH;
            const juce::Colour colour (z.release ? 0xffc48bff : 0xfff2ba49);
            const auto file = juce::File (juce::String::fromUTF8 (inst->samples[(size_t) z.sample]->path.c_str()));

            g.setColour (juce::Colours::white.withAlpha (0.8f));
            g.setFont (juce::Font (juce::FontOptions (9.5f * u)));
            g.drawText (file.getFileName(),
                        juce::Rectangle<float> (area.getX() + 3.0f * u, y, nameWidth() - 6.0f * u, rowH),
                        juce::Justification::centredLeft, true);

            const juce::Rectangle<float> r (keys.getX() + (float) z.loKey * keyW, y + 2.0f * u,
                                            juce::jmax (3.0f, (float) (z.hiKey - z.loKey + 1) * keyW), rowH - 4.0f * u);
            g.setColour (colour.withAlpha (0.45f));
            g.fillRect (r);
            g.setColour (colour);
            g.drawRect (r, 1.0f);
            g.fillRect (keys.getX() + (float) z.rootKey * keyW, r.getY(), juce::jmax (2.0f, keyW), r.getHeight());
            if (r.getWidth() > 56.0f * u)
            {
                g.setColour (juce::Colours::white);
                g.drawText (noteName (z.loKey) + " - " + noteName (z.hiKey), r, juce::Justification::centred);
            }
        }

        if (total > rows) // indicador de desplazamiento
        {
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            g.fillRect (area.getRight() - 3.0f * u, area.getY() + area.getHeight() * (float) firstRow / (float) total,
                        3.0f * u, area.getHeight() * (float) rows / (float) total);
        }
    }

private:
    float unit() const      { return juce::jmax (0.5f, (float) getWidth() / 392.0f); }
    float nameWidth() const { return 76.0f * unit(); }

    int keyAt (float x) const
    {
        const float w = juce::jmax (1.0f, (float) getWidth() - nameWidth());
        return juce::jlimit (0, 127, (int) ((x - nameWidth()) / w * 128.0f));
    }

    void drawKeyboard (juce::Graphics& g, juce::Rectangle<float> area, float u) const
    {
        const float keyW = area.getWidth() / 128.0f;
        g.setColour (juce::Colour (0xffd8d8dc));
        g.fillRect (area);
        for (int k = 0; k < 128; ++k)
        {
            const int n = k % 12;
            const float x = area.getX() + (float) k * keyW;
            const bool black = n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
            if (black)
            {
                g.setColour (juce::Colour (0xff26272c));
                g.fillRect (x, area.getY(), keyW, area.getHeight() * 0.6f);
            }
            g.setColour (juce::Colours::black.withAlpha (0.25f));
            g.drawVerticalLine ((int) x, n == 0 || n == 5 ? area.getY() : area.getY() + area.getHeight() * 0.6f, area.getBottom());
        }
        if (hoverKey >= 0)
        {
            g.setColour (juce::Colour (0xff36d8e6));
            g.fillRect (area.getX() + (float) hoverKey * keyW, area.getY(), juce::jmax (2.0f, keyW), area.getHeight());
        }
        g.setColour (juce::Colours::black);
        g.setFont (juce::Font (juce::FontOptions (8.5f * u, juce::Font::bold)));
        for (int k = 0; k < 128; k += 12)
            g.drawText (noteName (k), juce::Rectangle<float> (area.getX() + (float) k * keyW + 1.0f,
                                                             area.getBottom() - 10.0f * u, 28.0f * u, 10.0f * u),
                        juce::Justification::centredLeft);
    }

    juce::String noteName (int n) const
    {
        static const char* names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        return juce::String (names[n % 12]) + juce::String (n / 12 + proc.getMultisampleMiddleC() - 5);
    }

    void timerCallback() override
    {
        if (isShowing())
            repaint();
    }

    MiSinteProcessor& proc;
    int hoverKey = -1;
    int firstRow = 0;
};
