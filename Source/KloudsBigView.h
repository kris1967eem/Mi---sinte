#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "DiffraktParams.h"
#include "KloudsCore.h"
#include "KloudsDisplay.h"
#include <functional>
#include <memory>

class KloudsBigView final : public juce::Component,
                            public juce::FileDragAndDropTarget
{
public:
    KloudsBigView (juce::AudioProcessorValueTreeState& state,
                   std::function<int()> layerFn,
                   std::function<klouds::KloudsStore* (int)> storeFn,
                   std::function<void()> loadFileFn,
                   std::function<void()> closeFn)
        : apvts (state),
          getLayer (std::move (layerFn)),
          getStore (std::move (storeFn)),
          onLoadFile (std::move (loadFileFn)),
          onClose (std::move (closeFn)),
          display (state)
    {
        setWantsKeyboardFocus (true);
        display.onSelectionChanged = [this]
        {
            syncNodeKnobsFromStore();
            if (onNodeEditedFromBig)
                onNodeEditedFromBig();
        };
        addAndMakeVisible (display);

        const juce::Colour accent (0xff38bdf8);
        const juce::Colour warm   (0xfff59e0b);
        const juce::Colour danger (0xfff43f5e);
        const juce::Colour dark   (0xff07131d);

        auto setupBtn = [&] (FlatPillButton& b, const juce::String& text, juce::Colour col, std::function<void()> fn)
        {
            b.setButtonText (text);
            b.setOnColour (col, dark);
            b.onClick = std::move (fn);
            addAndMakeVisible (b);
        };

        setupBtn (loadBtn,      "LOAD",       accent, [this] { if (onLoadFile) onLoadFile(); });
        setupBtn (saveGrainBtn, "SAVE GRAIN", warm,   [this] { saveSelectedGrainPreset(); });
        setupBtn (grainsDirBtn, "GRAINS DIR", warm,   [this] { klouds::getDefaultGrainsFolder().revealToUser(); });
        setupBtn (sliceMinusBtn,"SL -",       accent, [this] { changeSliceCount (-2); });
        setupBtn (slicePlusBtn, "SL +",       accent, [this] { changeSliceCount (+2); });
        setupBtn (autoBtn,      "AUTO",       accent, [this] { if (auto* s = activeStore()) { s->autoPopulateAllSlices(); syncNodeKnobsFromStore(); } });
        setupBtn (delBtn,       "DEL",        accent, [this] { if (auto* s = activeStore()) { s->removeNode (s->getSelectedNodeIndex()); syncNodeKnobsFromStore(); } });
        setupBtn (resetBtn,     "RESET",      danger, [this] { if (auto* s = activeStore()) { s->clearAll(); syncNodeKnobsFromStore(); if (onNodeEditedFromBig) onNodeEditedFromBig(); } });
        setupBtn (closeBtn,     "CLOSE",      accent, [this] { if (onClose) onClose(); });

        auto setupNodeKnob = [&] (NodeKnob& k, const juce::String& name, double minV, double maxV, double defV,
                                  double step, bool bipolar, juce::Colour col,
                                  std::function<juce::String (double)> fmtFn = nullptr)
        {
            k.label.setText (name, juce::dontSendNotification);
            k.label.setJustificationType (juce::Justification::centred);
            k.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.78f));
            k.label.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
            addAndMakeVisible (k.label);

            k.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
            k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 16);
            k.slider.setRange (minV, maxV, step);
            k.slider.setValue (defV, juce::dontSendNotification);
            k.slider.setDoubleClickReturnValue (true, defV);
            k.slider.setColour (juce::Slider::rotarySliderFillColourId, col);
            k.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
            k.slider.setColour (juce::Slider::thumbColourId, col.brighter (0.5f));
            k.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            k.slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.88f));
            if (bipolar)
                k.slider.getProperties().set ("bipolarArc", true);
            if (fmtFn)
                k.slider.textFromValueFunction = std::move (fmtFn);
            else
                k.slider.textFromValueFunction = [&s = k.slider] (double v)
                {
                    return juce::String (juce::roundToInt (s.valueToProportionOfLength (v) * 100.0)) + "%";
                };

            k.slider.onValueChange = [this] { pushNodeKnobsToStore(); };
            addAndMakeVisible (k.slider);
        };

        kPos.label.setText ("POS", juce::dontSendNotification);
        kPos.label.setJustificationType (juce::Justification::centred);
        kPos.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.85f));
        kPos.label.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
        addAndMakeVisible (kPos.label);
        kPos.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        kPos.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 16);
        kPos.slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
        kPos.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
        kPos.slider.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
        kPos.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        kPos.slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.88f));
        kPos.slider.textFromValueFunction = [&s = kPos.slider] (double v)
        {
            return juce::String (juce::roundToInt (s.valueToProportionOfLength (v) * 100.0)) + "%";
        };
        addAndMakeVisible (kPos.slider);

        setupNodeKnob (kPitch,   "PITCH",  -24.0,  24.0,   0.0, 1.0,  true,  juce::Colour (0xfff2ba49),
                       [] (double v) { const int st = juce::roundToInt (v); return (st > 0 ? "+" : "") + juce::String (st) + " st"; });

        setupNodeKnob (kSize,    "SIZE",    15.0, 600.0, 180.0, 1.0,  false, juce::Colour (0xff36d8e6),
                       [] (double v) { return juce::String (juce::roundToInt (v)) + " ms"; });

        setupNodeKnob (kDensity, "DENSITY",  1.0,  80.0,  24.0, 0.5,  false, juce::Colour (0xff2ee6a6),
                       [] (double v) { return juce::String (v, 1) + " Hz"; });

        setupNodeKnob (kSpray,   "SPRAY",    0.0,   1.0,  0.20, 0.01, false, juce::Colour (0xfff5842a));
        setupNodeKnob (kSpread,  "SPREAD",   0.0,   1.0,  0.45, 0.01, false, juce::Colour (0xff56b4ff));
        setupNodeKnob (kDetail,  "DETAIL",   0.0,   1.0,  1.00, 0.01, false, juce::Colour (0xff8be04e));
        setupNodeKnob (kNoise,   "NOISE",    0.0,   1.0,  0.00, 0.01, false, juce::Colour (0xffe85ca8));

        setupNodeKnob (kPan,     "PAN",     -1.0,   1.0,  0.00, 0.01, true,  juce::Colour (0xffb48cff),
                       [] (double v)
                       {
                           if (std::abs (v) < 0.015) return juce::String ("C");
                           return (v < 0.0 ? "L" : "R") + juce::String (juce::roundToInt (std::abs (v) * 100.0));
                       });

        setupNodeKnob (kLevel,   "LEVEL",    0.0,   1.5,  1.00, 0.01, false, accent);

        setupNodeKnob (kGain,    "GAIN",     0.0,   8.0,  3.00, 0.01, false, warm,
                       [] (double v) { return juce::String (v, 2) + "x"; });
        kGain.slider.onValueChange = [this]
        {
            if (updatingFromStore)
                return;
            if (auto* s = activeStore())
            {
                s->setMasterGain (static_cast<float> (kGain.slider.getValue()));
                display.repaint();
                if (onNodeEditedFromBig)
                    onNodeEditedFromBig();
            }
        };

        grainInfoLabel.setJustificationType (juce::Justification::centredLeft);
        grainInfoLabel.setColour (juce::Label::textColourId, accent);
        grainInfoLabel.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
        addAndMakeVisible (grainInfoLabel);
    }

    std::function<void()> onNodeEditedFromBig;

    void setAudioDropCallback (std::function<void (const juce::File&)> fn)
    {
        dropAudioFn = std::move (fn);
        display.onAudioFile = dropAudioFn;
    }

    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (const auto& f : files)
            if (KloudsDisplay::isSupportedAudioFile (f) || KloudsDisplay::isGrainPresetFile (f))
                return true;
        return false;
    }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        for (const auto& f : files)
        {
            if (KloudsDisplay::isGrainPresetFile (f))
            {
                if (auto* s = activeStore())
                {
                    if (s->loadGrainFileAtPos (juce::File (f), 0.5f) >= 0)
                    {
                        syncNodeKnobsFromStore();
                        if (onNodeEditedFromBig)
                            onNodeEditedFromBig();
                    }
                }
                break;
            }
            if (KloudsDisplay::isSupportedAudioFile (f))
            {
                if (dropAudioFn)
                    dropAudioFn (juce::File (f));
                break;
            }
        }
    }

    void setUnitPrefix (const juce::String& prefix)
    {
        display.setStore (activeStore(), prefix, true);
        if (boundPrefix != prefix)
        {
            boundPrefix = prefix;
            posA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, prefix + "kld_pos", kPos.slider);
        }
        syncNodeKnobsFromStore();
        repaint();
    }

    void syncNodeKnobsFromStore()
    {
        auto* s = activeStore();
        if (s == nullptr) return;
        updatingFromStore = true;
        kGain.slider.setValue (s->getMasterGain(), juce::dontSendNotification);
        if (const auto* n = s->getSelectedNode())
        {
            kLevel.slider.setValue   (n->level,      juce::dontSendNotification);
            kPitch.slider.setValue   (n->pitchSemis, juce::dontSendNotification);
            kSize.slider.setValue    (n->sizeMs,     juce::dontSendNotification);
            kDensity.slider.setValue (n->densityHz,  juce::dontSendNotification);
            kSpray.slider.setValue   (n->spray,      juce::dontSendNotification);
            kSpread.slider.setValue  (n->spread,     juce::dontSendNotification);
            kDetail.slider.setValue  (n->detail,     juce::dontSendNotification);
            kNoise.slider.setValue   (n->noise,      juce::dontSendNotification);
            kPan.slider.setValue     (n->pan,        juce::dontSendNotification);
            updatingFromStore = false;

            const int inPct  = juce::roundToInt ((n->timelinePos - n->regionStart01) * 100.0f);
            const int outPct = juce::roundToInt ((n->regionEnd01 - n->timelinePos) * 100.0f);
            grainInfoLabel.setText ("SELECTED NODE #" + juce::String (s->getSelectedNodeIndex() + 1)
                                    + "  (" + n->name + " / " + juce::String (s->getSliceCount()) + " slices)  @  "
                                    + juce::String (juce::roundToInt (n->timelinePos * 100.0f))
                                    + "%  |  IN " + juce::String (inPct) + "%  /  OUT " + juce::String (outPct) + "%",
                                    juce::dontSendNotification);
            grainInfoLabel.setColour (juce::Label::textColourId, n->colour);
        }
        else
        {
            updatingFromStore = false;
            grainInfoLabel.setText ("EMPTY  -  LOAD AUDIO SAMPLE OR .KLDGRAIN", juce::dontSendNotification);
            grainInfoLabel.setColour (juce::Label::textColourId, juce::Colour (0xff38bdf8));
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xf4070a11));
        g.setColour (juce::Colour (0xff38bdf8));
        g.setFont (juce::Font (juce::FontOptions (14.5f, juce::Font::bold)));
        g.drawText ("KLOUDS SLICER - LAYER " + juce::String (getLayer() == 0 ? "A" : "B"),
                    16, 10, 220, 22, juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.45f));
        g.setFont (juce::Font (juce::FontOptions (10.5f)));
        g.drawText ("Hold slice = audition  |  Drag region handles = In/Out envelope  |  Right-click node = delete  |  Esc = close",
                    16, getHeight() - 22, getWidth() - 32, 16, juce::Justification::left);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (14, 10);
        auto top = r.removeFromTop (24);
        top.removeFromLeft (222);

        closeBtn.setBounds      (top.removeFromRight (56));  top.removeFromRight (4);
        resetBtn.setBounds      (top.removeFromRight (56));  top.removeFromRight (4);
        delBtn.setBounds        (top.removeFromRight (46));  top.removeFromRight (4);
        autoBtn.setBounds       (top.removeFromRight (52));  top.removeFromRight (4);
        slicePlusBtn.setBounds  (top.removeFromRight (46));  top.removeFromRight (3);
        sliceMinusBtn.setBounds (top.removeFromRight (46));  top.removeFromRight (4);
        grainsDirBtn.setBounds  (top.removeFromRight (78));  top.removeFromRight (4);
        saveGrainBtn.setBounds  (top.removeFromRight (80));  top.removeFromRight (4);
        loadBtn.setBounds       (top.removeFromRight (54));

        r.removeFromBottom (18);
        auto knobsRow = r.removeFromBottom (104);
        auto infoRow  = r.removeFromBottom (22);
        grainInfoLabel.setBounds (infoRow);

        r.removeFromTop (6);
        r.removeFromBottom (6);
        display.setBounds (r);

        NodeKnob* allKnobs[11] = { &kPos, &kPitch, &kSize, &kDensity, &kSpray,
                                   &kSpread, &kDetail, &kNoise, &kPan, &kLevel, &kGain };
        const int colW = knobsRow.getWidth() / 11;
        for (int i = 0; i < 11; ++i)
        {
            auto cell = knobsRow.removeFromLeft (colW);
            allKnobs[i]->label.setBounds  (cell.removeFromTop (18));
            allKnobs[i]->slider.setBounds (cell);
        }
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey)
        {
            if (onClose) onClose();
            return true;
        }
        return false;
    }

private:
    struct NodeKnob
    {
        juce::Slider slider;
        juce::Label label;
    };

    klouds::KloudsStore* activeStore() const
    {
        return getStore ? getStore (getLayer()) : nullptr;
    }

    void saveSelectedGrainPreset()
    {
        auto* s = activeStore();
        if (s == nullptr) return;
        const int selIdx = s->getSelectedNodeIndex();
        const auto* node = s->getSelectedNode();
        if (selIdx < 0 || node == nullptr) return;

        auto defaultDir = klouds::getDefaultGrainsFolder();
        auto baseName = node->name.isNotEmpty() ? node->name.retainCharacters ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_- ") : juce::String ("Grain");
        auto initialFile = defaultDir.getNonexistentChildFile (baseName.trim().isNotEmpty() ? baseName.trim() : "Grain", ".kldgrain", false);

        grainChooser = std::make_unique<juce::FileChooser> ("Save Klouds Grain Preset", initialFile, "*.kldgrain");
        grainChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                                   [this, s, selIdx] (const juce::FileChooser& fc)
                                   {
                                       auto file = fc.getResult();
                                       if (file == juce::File{})
                                           return;
                                       if (! file.hasFileExtension (".kldgrain"))
                                           file = file.withFileExtension (".kldgrain");
                                       s->saveNodeToGrainFile (selIdx, file);
                                   });
    }

    void changeSliceCount (int delta)
    {
        if (auto* s = activeStore())
        {
            const int next = juce::jlimit (2, klouds::kMaxSlices, s->getSliceCount() + delta);
            s->reslice (next);
            syncNodeKnobsFromStore();
            if (onNodeEditedFromBig)
                onNodeEditedFromBig();
        }
    }

    void pushNodeKnobsToStore()
    {
        if (updatingFromStore)
            return;
        if (auto* s = activeStore())
        {
            s->updateSelectedNode (static_cast<float> (kLevel.slider.getValue()),
                                   static_cast<float> (kPitch.slider.getValue()),
                                   static_cast<float> (kSize.slider.getValue()),
                                   static_cast<float> (kDensity.slider.getValue()),
                                   static_cast<float> (kSpray.slider.getValue()),
                                   static_cast<float> (kSpread.slider.getValue()),
                                   static_cast<float> (kDetail.slider.getValue()),
                                   static_cast<float> (kNoise.slider.getValue()),
                                   static_cast<float> (kPan.slider.getValue()));
            if (onNodeEditedFromBig)
                onNodeEditedFromBig();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    std::function<int()> getLayer;
    std::function<klouds::KloudsStore* (int)> getStore;
    std::function<void()> onLoadFile;
    std::function<void()> onClose;
    std::function<void (const juce::File&)> dropAudioFn;

    KloudsDisplay display;
    FlatPillButton loadBtn, saveGrainBtn, grainsDirBtn, sliceMinusBtn, slicePlusBtn, autoBtn, delBtn, resetBtn, closeBtn;
    NodeKnob kPos, kPitch, kSize, kDensity, kSpray, kSpread, kDetail, kNoise, kPan, kLevel, kGain;
    juce::Label grainInfoLabel;

    std::unique_ptr<juce::FileChooser> grainChooser;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> posA;
    juce::String boundPrefix;
    bool updatingFromStore = false;
};




