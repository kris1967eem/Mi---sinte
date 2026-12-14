#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "SpectralDisplay.h"

// Editor espectral a pantalla completa (EXPAND).
// Si ya tienes una clase equivalente en SpectralDisplay.h, no subas este archivo
// y ajusta el tipo de spBig en PluginEditor.h al nombre que uses.
class SpectralBigEditor final : public juce::Component
{
public:
    SpectralBigEditor (MiSinteProcessor& p,
                       std::function<int()> layerFn,
                       std::function<void()> onClose)
        : proc (p),
          getLayer (std::move (layerFn)),
          closeFn (std::move (onClose)),
          display (p.apvts)
    {
        addAndMakeVisible (display);
        addAndMakeVisible (closeBtn);
        closeBtn.setButtonText ("CLOSE");
        closeBtn.onClick = [this]
        {
            if (closeFn)
                closeFn();
        };
        setVisible (false);
        setWantsKeyboardFocus (true);
    }

    void refresh()
    {
        const int layer = getLayer ? getLayer() : 0;
        display.setAnalysis (proc.getSpectralData (layer));
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff05070c));
        g.setColour (juce::Colour (0xffb48cff).withAlpha (0.35f));
        g.drawRect (getLocalBounds().toFloat().reduced (1.0f), 1.5f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10);
        closeBtn.setBounds (r.removeFromTop (28).removeFromRight (90));
        r.removeFromTop (6);
        display.setBounds (r);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey)
        {
            if (closeFn)
                closeFn();
            return true;
        }
        return false;
    }

private:
    MiSinteProcessor& proc;
    std::function<int()> getLayer;
    std::function<void()> closeFn;
    SpectralDisplay display;
    juce::TextButton closeBtn;
};
