#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

// Ventana MULTI: carga de carpeta y vista del mapa (teclado x velocity).
class MultisamplePanel final : public juce::Component,
                               public juce::FileDragAndDropTarget,
                               private juce::Timer
{
public:
    explicit MultisamplePanel (MiSinteProcessor& p)
        : proc (p), loopAttach (p.apvts, "smp_loop", loopBtn)
    {
        for (auto* b : { static_cast<juce::Button*> (&loopBtn), static_cast<juce::Button*> (&loadBtn),
                         static_cast<juce::Button*> (&octBtn), static_cast<juce::Button*> (&closeBtn) })
            addAndMakeVisible (*b);

        loadBtn.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Select a sample folder");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      const auto dir = fc.getResult();
                                      if (dir.isDirectory())
                                          proc.loadMultisampleFolder (dir);
                                  });
        };
        octBtn.onClick = [this] { proc.setMultisampleMiddleC (proc.getMultisampleMiddleC() == 3 ? 4 : 3); };
        closeBtn.onClick = [this] { setVisible (false); };
        startTimerHz (10);
    }

    bool isInterestedInFileDrag (const juce::StringArray& f) override
    {
        return f.size() == 1 && juce::File (f[0]).isDirectory();
    }

    void filesDropped (const juce::StringArray& f, int, int) override
    {
        proc.loadMultisampleFolder (juce::File (f[0]));
    }

    void resized() override
    {
        auto top = getLocalBounds().reduced (16).removeFromTop (28);
        loopBtn.setBounds (top.removeFromLeft (130));
        loadBtn.setBounds (top.removeFromLeft (130).reduced (4, 0));
        octBtn.setBounds (top.removeFromLeft (130).reduced (4, 0));
        closeBtn.setBounds (top.removeFromRight (80));
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff15161a));
        auto area = getLocalBounds().reduced (16);
        area.removeFromTop (36);

        const auto inst = proc.getMultisample();
        g.setColour (juce::Colours::white);
        const juce::String title = inst != nullptr ? juce::String (inst->name) + "  -  " : juce::String();
        g.drawText (title + proc.getMultisampleStatus(), area.removeFromTop (24), juce::Justification::centredLeft);

        const auto map = area.reduced (0, 8).toFloat();
        g.setColour (juce::Colour (0xff23252b));
        g.fillRect (map);

        const float keyW = map.getWidth() / 128.0f;
        for (int k = 0; k <= 120; k += 12)
        {
            const float x = map.getX() + (float) k * keyW;
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawVerticalLine ((int) x, map.getY(), map.getBottom());
            g.setColour (juce::Colours::white.withAlpha (0.5f));
            g.drawText ("C" + juce::String (k / 12 + proc.getMultisampleMiddleC() - 5),
                        (int) x + 2, (int) map.getBottom() - 16, 30, 14, juce::Justification::left);
        }

        if (inst == nullptr)
        {
            g.setColour (juce::Colours::grey);
            g.drawText ("Drop a sample folder here", map, juce::Justification::centred);
            return;
        }

        for (const auto& z : inst->zones)
        {
            const juce::Rectangle<float> r (map.getX() + (float) z.loKey * keyW,
                                            map.getBottom() - (float) z.hiVel / 127.0f * map.getHeight(),
                                            (float) (z.hiKey - z.loKey + 1) * keyW,
                                            (float) (z.hiVel - z.loVel + 1) / 127.0f * map.getHeight());
            g.setColour (juce::Colour (0xfff2ba49).withAlpha (0.25f));
            g.fillRect (r);
            g.setColour (juce::Colour (0xfff2ba49));
            g.drawRect (r, 1.0f);
            g.fillRect (map.getX() + (float) z.rootKey * keyW, r.getY() + 2.0f, juce::jmax (1.0f, keyW), 4.0f);
        }
    }

private:
    void timerCallback() override
    {
        if (! isShowing())
            return;
        octBtn.setButtonText ("Middle C = C" + juce::String (proc.getMultisampleMiddleC()));
        repaint();
    }

    MiSinteProcessor& proc;
    juce::ToggleButton loopBtn { "LOOP" };
    juce::TextButton loadBtn { "LOAD FOLDER" }, octBtn { "Middle C = C3" }, closeBtn { "CLOSE" };
    juce::AudioProcessorValueTreeState::ButtonAttachment loopAttach;
    std::unique_ptr<juce::FileChooser> chooser;
};
