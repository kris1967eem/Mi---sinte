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

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();
        g.setColour (juce::Colour (0xff0d0e12));
        g.fillRect (area);

        const float unit = juce::jmax (0.5f, area.getHeight() / 116.0f);
        g.setFont (juce::Font (juce::FontOptions (11.0f * unit)));
        const auto inst = proc.getMultisample();
        auto header = area.removeFromTop (16.0f * unit);
        juce::String title = inst != nullptr ? juce::String::fromUTF8 (inst->name.c_str()) + "  -  " : juce::String();
        title << proc.getMultisampleStatus();
        if (hoverKey >= 0)
            title = "DROP AT " + noteName (hoverKey);
        g.setColour (juce::Colours::white.withAlpha (0.85f));
        g.drawText (title, header.reduced (4.0f, 0.0f), juce::Justification::centredLeft);

        const auto keys = area.removeFromBottom (24.0f * unit);
        const float keyW = keys.getWidth() / 128.0f;

        if (inst == nullptr || inst->zones.empty())
        {
            g.setColour (juce::Colours::grey);
            g.drawText ("Drop samples or a folder here", area, juce::Justification::centred);
        }
        else
        {
            for (const auto& z : inst->zones)
            {
                const juce::Rectangle<float> r (keys.getX() + (float) z.loKey * keyW,
                                                area.getBottom() - (float) z.hiVel / 127.0f * area.getHeight(),
                                                (float) (z.hiKey - z.loKey + 1) * keyW,
                                                (float) (z.hiVel - z.loVel + 1) / 127.0f * area.getHeight());
                const juce::Colour colour (z.release ? 0xffc48bff : 0xfff2ba49);
                g.setColour (colour.withAlpha (0.3f));
                g.fillRect (r);
                g.setColour (colour);
                g.drawRect (r, 1.0f);
                g.fillRect (keys.getX() + (float) z.rootKey * keyW, r.getY() + 1.0f, juce::jmax (1.5f, keyW), 4.0f * unit);
            }
        }

        g.setColour (juce::Colour (0xffd8d8dc));
        g.fillRect (keys);
        for (int k = 0; k < 128; ++k)
        {
            const int n = k % 12;
            const float x = keys.getX() + (float) k * keyW;
            if (n == 1 || n == 3 || n == 6 || n == 8 || n == 10)
            {
                g.setColour (juce::Colour (0xff26272c));
                g.fillRect (x, keys.getY(), keyW, keys.getHeight() * 0.55f);
            }
        }
        if (hoverKey >= 0)
        {
            g.setColour (juce::Colour (0xff36d8e6));
            g.fillRect (keys.getX() + (float) hoverKey * keyW, keys.getY(), juce::jmax (2.0f, keyW), keys.getHeight());
        }
        g.setColour (juce::Colours::black);
        g.setFont (juce::Font (juce::FontOptions (9.0f * unit, juce::Font::bold)));
        for (int k = 0; k < 128; k += 12)
            g.drawText (noteName (k), juce::Rectangle<float> (keys.getX() + (float) k * keyW + 1.0f,
                                                             keys.getBottom() - 11.0f * unit, 30.0f * unit, 10.0f * unit),
                        juce::Justification::centredLeft);
    }

private:
    int keyAt (float x) const
    {
        return juce::jlimit (0, 127, (int) (x / (float) juce::jmax (1, getWidth()) * 128.0f));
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
};
