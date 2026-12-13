#pragma once
#include "PluginProcessor.h"
#include "DiffraktParams.h"
#include "SpectralDisplay.h"
#include <functional>
#include <memory>

// Editor grande del oscilador espectral. Es una capa que cubre el editor del plugin (no una
// ventana aparte): forma de onda con marcadores de bucle, espectrograma con color por
// frecuencia, seleccion de regiones y herramientas de edicion espectral.
class SpectralBigView : public juce::Component
{
public:
    SpectralBigView (MiSinteProcessor& p, std::function<int()> layerFn, std::function<void()> closeFn)
        : proc (p), getLayer (std::move (layerFn)), onClose (std::move (closeFn)), display (p.apvts)
    {
        setWantsKeyboardFocus (true);
        display.setBigMode (true);
        display.onSelectionChanged = [this] { updateStatus(); };
        display.onAudioFile = [this] (const juce::File& f)
        {
            if (proc.loadSpectralFile (getLayer(), f))
                refresh();
        };
        addAndMakeVisible (display);

        const juce::Colour accent (0xffb48cff), dark (0xff140e22);
        auto setup = [&] (FlatPillButton& b, const juce::String& text, std::function<void()> fn)
        {
            b.setButtonText (text);
            b.setOnColour (accent, dark);
            b.onClick = std::move (fn);
            addAndMakeVisible (b);
        };

        setup (eraseBtn,  "ERASE", [this] { applyToSelection ('E', 0.0f); });
        setup (copyBtn,   "COPY",  [this] { copySelection (false); });
        setup (cutBtn,    "CUT",   [this] { copySelection (true); });
        setup (pasteBtn,  "PASTE", [this] { pasteClipboard(); });
        setup (volDownBtn, "REGION -", [this] { applyToSelection ('G', 0.5f); });
        setup (volUpBtn,   "REGION +", [this] { applyToSelection ('G', 2.0f); });
        setup (undoBtn,   "UNDO",  [this] { if (proc.undoSpectralEdit (getLayer())) { cancelCut(); refresh(); } });
        setup (redoBtn,   "REDO",  [this] { if (proc.redoSpectralEdit (getLayer())) { cancelCut(); refresh(); } });
        setup (colourBtn, "COLOR BY FREQ", [this]
        {
            display.setColourByFrequency (colourBtn.getToggleState());
        });
        colourBtn.setClickingTogglesState (true);
        setup (loopBtn,   "LOOP", {});
        loopBtn.setClickingTogglesState (true);
        setup (closeBtn,  "CLOSE", [this] { if (onClose) onClose(); });

        gainSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        gainSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 18);
        gainSlider.setTextValueSuffix (" dB");
        addAndMakeVisible (gainSlider);
        gainLabel.setText ("GAIN", juce::dontSendNotification);
        gainLabel.setJustificationType (juce::Justification::centredRight);
        gainLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.7f));
        addAndMakeVisible (gainLabel);

        statusLabel.setJustificationType (juce::Justification::centredLeft);
        statusLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
        addAndMakeVisible (statusLabel);
    }

    // Se llama al abrir y despues de cada cambio: reconecta con los datos de la capa activa
    void refresh()
    {
        const int layer = getLayer();
        const auto prefix = diffrakt::unitPrefix (layer, diffrakt::OscSP);

        display.setUnit (&proc.getSpectrumStore (layer), prefix);
        display.setAnalysis (proc.getSpectralData (layer));

        if (boundPrefix != prefix)
        {
            boundPrefix = prefix;
            loopA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, prefix + "sp_loop", loopBtn);
            gainA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, prefix + "sp_rgain", gainSlider);
        }

        undoBtn.setEnabled (proc.canUndoSpectral (layer));
        redoBtn.setEnabled (proc.canRedoSpectral (layer));
        updateStatus();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xf2090b12));
        g.setColour (juce::Colour (0xffb48cff));
        g.setFont (juce::Font (juce::FontOptions (14.0f, juce::Font::bold)));
        g.drawText ("SPECTRAL EDITOR  -  LAYER " + juce::String (getLayer() == 0 ? "A" : "B"),
                    16, 8, 320, 20, juce::Justification::left);
        g.setFont (juce::Font (juce::FontOptions (10.0f)));
        g.setColour (juce::Colours::white.withAlpha (0.4f));
        g.drawText ("Shift+drag on the waveform = new loop   |   drag the gold markers = loop points   |   "
                    "Del = erase   Ctrl+C / X / V = copy / cut / paste   Ctrl+Z / Y = undo / redo   Esc = close",
                    16, getHeight() - 22, getWidth() - 32, 16, juce::Justification::left);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 8);
        auto top = r.removeFromTop (22);
        top.removeFromLeft (330);                                    // el titulo ocupa el principio de la fila

        closeBtn.setBounds (top.removeFromRight (64));
        top.removeFromRight (6);
        colourBtn.setBounds (top.removeFromRight (110));
        top.removeFromRight (6);
        loopBtn.setBounds (top.removeFromRight (52));
        top.removeFromRight (14);
        redoBtn.setBounds (top.removeFromRight (52));
        top.removeFromRight (4);
        undoBtn.setBounds (top.removeFromRight (52));

        // segunda fila: herramientas de edicion y ganancia
        r.removeFromTop (6);
        auto tools = r.removeFromTop (24);
        for (auto* b : { &eraseBtn, &copyBtn, &cutBtn, &pasteBtn })
        {
            b->setBounds (tools.removeFromLeft (64));
            tools.removeFromLeft (4);
        }
        tools.removeFromLeft (10);
        volDownBtn.setBounds (tools.removeFromLeft (84));
        tools.removeFromLeft (4);
        volUpBtn.setBounds (tools.removeFromLeft (84));
        tools.removeFromLeft (20);
        gainLabel.setBounds (tools.removeFromLeft (40));
        gainSlider.setBounds (tools.removeFromLeft (juce::jmin (260, tools.getWidth())));

        auto bottom = r.removeFromBottom (44);
        statusLabel.setBounds (bottom.removeFromTop (20));
        r.removeFromTop (6);
        display.setBounds (r);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        const bool ctrl = key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown();

        if (key == juce::KeyPress::escapeKey)                       { if (onClose) onClose(); return true; }
        if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) { applyToSelection ('E', 0.0f); return true; }
        if (ctrl && key.isKeyCode ('C'))                            { copySelection (false); return true; }
        if (ctrl && key.isKeyCode ('X'))                            { copySelection (true); return true; }
        if (ctrl && key.isKeyCode ('V'))                            { pasteClipboard(); return true; }
        if (ctrl && key.isKeyCode ('Z'))                            { if (proc.undoSpectralEdit (getLayer())) { cancelCut(); refresh(); } return true; }
        if (ctrl && key.isKeyCode ('Y'))                            { if (proc.redoSpectralEdit (getLayer())) { cancelCut(); refresh(); } return true; }
        return false;
    }

private:
    void cancelCut()
    {
        clipCut = false;
        display.setCutPending (false, {});
    }

    void applyToSelection (char type, float gain)
    {
        resynth::EditOp op;
        if (! display.getSelectionRegion (op))
            return;

        op.type = type;
        op.gain = gain;
        if (proc.applySpectralEdit (getLayer(), op))
            refresh();
    }

    void copySelection (bool cut)
    {
        resynth::EditOp region;
        if (! display.getSelectionRegion (region))
            return;

        clip = region;
        hasClip = true;
        clipCut = cut;
        display.setCutPending (cut, region);
        updateStatus();
    }

    void pasteClipboard()
    {
        if (! hasClip)
            return;

        int frame = 0, bin = 1;
        display.getPasteAnchor (frame, bin);
        if (frame < 0)
        {
            resynth::EditOp sel;
            if (display.getSelectionRegion (sel)) { frame = sel.t0; bin = sel.b0; }
            else { frame = clip.t0; bin = clip.b0; }
        }

        resynth::EditOp op = clip;
        op.type = 'P';
        op.dt = frame;
        op.db = bin;
        op.cut = clipCut;

        if (proc.applySpectralEdit (getLayer(), op))
        {
            if (clipCut) { hasClip = false; cancelCut(); }      // lo cortado se pega una sola vez
            refresh();
        }
    }

    void updateStatus()
    {
        juce::String s = display.describeSelection();
        if (hasClip)
            s += clipCut ? "     [clipboard: CUT region - click where to paste, then PASTE]"
                         : "     [clipboard: copied region]";
        statusLabel.setText (s, juce::dontSendNotification);
    }

    MiSinteProcessor& proc;
    std::function<int()> getLayer;
    std::function<void()> onClose;

    SpectralDisplay display;
    FlatPillButton eraseBtn, copyBtn, cutBtn, pasteBtn, volDownBtn, volUpBtn, undoBtn, redoBtn, colourBtn, loopBtn, closeBtn;
    juce::Slider gainSlider;
    juce::Label gainLabel, statusLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> loopA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> gainA;
    juce::String boundPrefix;

    resynth::EditOp clip;
    bool hasClip = false, clipCut = false;
};
